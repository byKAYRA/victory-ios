//! Milestone 1 iOS diagnostic core for Victory-iOS.
//!
//! Verifies the two foundational primitives required by the VIvid/Metal
//! architecture on iPhone (A15+ / iOS):
//! 1. Unified Memory zero-copy MTLBuffer (`newBufferWithBytesNoCopy` + `StorageModeShared`)
//! 2. `mach_vm_allocate` + `mach_vm_remap` aliased physical pages
//! 3. `MTLDevice` capabilities (Mesh Shaders / Apple7+ / Apple8+) & Jetsam memory headroom

use std::ffi::{CStr, c_char, c_void};

#[repr(C)]
pub struct VictoryProbeResult {
    pub metal_ok: bool,
    pub supports_mesh_shaders: bool,
    pub supports_apple7: bool,
    pub supports_apple8: bool,
    pub zero_copy_ok: bool,
    pub vm_remap_ok: bool,
    pub recommended_working_set_mb: u64,
    pub max_buffer_length_mb: u64,
    pub phys_footprint_mb: u64,
    pub available_memory_mb: u64,
    pub device_name: [c_char; 128],
    pub status_msg: [c_char; 256],
}

impl Default for VictoryProbeResult {
    fn default() -> Self {
        Self {
            metal_ok: false,
            supports_mesh_shaders: false,
            supports_apple7: false,
            supports_apple8: false,
            zero_copy_ok: false,
            vm_remap_ok: false,
            recommended_working_set_mb: 0,
            max_buffer_length_mb: 0,
            phys_footprint_mb: 0,
            available_memory_mb: 0,
            device_name: [0; 128],
            status_msg: [0; 256],
        }
    }
}

fn write_cstr(dst: &mut [c_char], s: &str) {
    let bytes = s.as_bytes();
    let n = bytes.len().min(dst.len().saturating_sub(1));
    for (i, &b) in bytes[..n].iter().enumerate() {
        dst[i] = b as c_char;
    }
    if !dst.is_empty() {
        dst[n] = 0;
    }
}

#[cfg(any(target_os = "macos", target_os = "ios"))]
mod apple {
    use super::*;
    use core::ptr::NonNull;
    use objc2::runtime::ProtocolObject;
    use objc2_metal::*;
    use objc2_quartz_core::{CAMetalDrawable, CAMetalLayer};

    unsafe extern "C" {
        fn os_proc_available_memory() -> usize;
        fn mach_vm_allocate(
            target: libc::mach_port_t,
            address: *mut u64,
            size: u64,
            flags: libc::c_int,
        ) -> libc::kern_return_t;
        fn mach_vm_deallocate(
            target: libc::mach_port_t,
            address: u64,
            size: u64,
        ) -> libc::kern_return_t;
        fn mach_vm_remap(
            target_task: libc::mach_port_t,
            target_address: *mut u64,
            size: u64,
            mask: u64,
            flags: libc::c_int,
            src_task: libc::mach_port_t,
            src_address: u64,
            copy: libc::boolean_t,
            cur_protection: *mut libc::c_int,
            max_protection: *mut libc::c_int,
            inheritance: libc::c_uint,
        ) -> libc::kern_return_t;
    }

    const VM_FLAGS_ANYWHERE: libc::c_int = 0x0001;
    const VM_INHERIT_NONE: libc::c_uint = 2;

    fn phys_footprint_bytes() -> u64 {
        #[repr(C)]
        struct TaskVmInfo {
            virtual_size: u64,
            region_count: i32,
            page_size: i32,
            resident_size: u64,
            resident_size_peak: u64,
            device: u64,
            device_peak: u64,
            internal: u64,
            internal_peak: u64,
            external: u64,
            external_peak: u64,
            reusable: u64,
            reusable_peak: u64,
            purgeable_volatile_pmap: u64,
            purgeable_volatile_resident: u64,
            purgeable_volatile_virtual: u64,
            compressed: u64,
            compressed_peak: u64,
            compressed_lifetime: u64,
            phys_footprint: u64,
        }
        const TASK_VM_INFO: u32 = 22;
        #[allow(deprecated)]
        unsafe {
            let mut info: TaskVmInfo = std::mem::zeroed();
            let mut count = (std::mem::size_of::<TaskVmInfo>() / 4) as u32;
            let kr = libc::task_info(
                libc::mach_task_self(),
                TASK_VM_INFO,
                (&raw mut info).cast(),
                &raw mut count,
            );
            if kr == 0 { info.phys_footprint } else { 0 }
        }
    }

    fn test_vm_remap() -> bool {
        let size: u64 = 64 * 1024;
        let mut src: u64 = 0;
        let mut alias: u64 = 0;
        #[allow(deprecated)]
        unsafe {
            let task = libc::mach_task_self();
            if mach_vm_allocate(task, &raw mut src, size, VM_FLAGS_ANYWHERE) != 0 {
                return false;
            }
            let mut cur_prot: libc::c_int = 0;
            let mut max_prot: libc::c_int = 0;
            let kr = mach_vm_remap(
                task,
                &raw mut alias,
                size,
                0,
                VM_FLAGS_ANYWHERE,
                task,
                src,
                0, // copy = FALSE -> shared physical pages
                &raw mut cur_prot,
                &raw mut max_prot,
                VM_INHERIT_NONE,
            );
            let ok = if kr == 0 {
                let p1 = src as *mut u32;
                let p2 = alias as *const u32;
                p1.write_volatile(0xCAFE_BABE);
                p2.read_volatile() == 0xCAFE_BABE
            } else {
                false
            };
            if alias != 0 {
                let _ = mach_vm_deallocate(task, alias, size);
            }
            let _ = mach_vm_deallocate(task, src, size);
            ok
        }
    }

    fn test_zero_copy_metal(device: &ProtocolObject<dyn MTLDevice>) -> bool {
        let size: u64 = 64 * 1024;
        let mut addr: u64 = 0;
        #[allow(deprecated)]
        unsafe {
            let task = libc::mach_task_self();
            if mach_vm_allocate(task, &raw mut addr, size, VM_FLAGS_ANYWHERE) != 0 {
                return false;
            }
            let ptr = NonNull::new(addr as *mut c_void);
            let ok = if let Some(ptr) = ptr {
                let buf = device.newBufferWithBytesNoCopy_length_options_deallocator(
                    ptr,
                    size as usize,
                    MTLResourceOptions::StorageModeShared,
                    None,
                );
                if let Some(buf) = buf {
                    let host_ptr = addr as *mut u32;
                    host_ptr.write_volatile(0x1337_BEEF);
                    let gpu_ptr = buf.contents().as_ptr().cast::<u32>();
                    gpu_ptr.read_volatile() == 0x1337_BEEF
                } else {
                    false
                }
            } else {
                false
            };
            let _ = mach_vm_deallocate(task, addr, size);
            ok
        }
    }

    pub fn run_probe() -> VictoryProbeResult {
        let mut res = VictoryProbeResult::default();
        res.phys_footprint_mb = phys_footprint_bytes() >> 20;
        res.available_memory_mb = unsafe { os_proc_available_memory() as u64 } >> 20;
        res.vm_remap_ok = test_vm_remap();

        let Some(device) = MTLCreateSystemDefaultDevice() else {
            write_cstr(&mut res.status_msg, "MTLCreateSystemDefaultDevice returned nil");
            return res;
        };
        res.metal_ok = true;
        let name = device.name();
        let name_c = unsafe { CStr::from_ptr(name.UTF8String()) };
        write_cstr(&mut res.device_name, &name_c.to_string_lossy());

        res.supports_apple7 = device.supportsFamily(MTLGPUFamily::Apple7);
        res.supports_apple8 = device.supportsFamily(MTLGPUFamily::Apple8);
        // Apple7 (A14/M1) and newer support Metal Mesh Shaders on Apple GPUs.
        res.supports_mesh_shaders = res.supports_apple7;
        res.recommended_working_set_mb = device.recommendedMaxWorkingSetSize() >> 20;
        res.max_buffer_length_mb = (device.maxBufferLength() as u64) >> 20;
        res.zero_copy_ok = test_zero_copy_metal(&device);

        write_cstr(
            &mut res.status_msg,
            if res.metal_ok && res.zero_copy_ok && res.vm_remap_ok && res.supports_mesh_shaders {
                "READY: Apple GPU + Unified Memory zero-copy + vm_remap OK"
            } else {
                "PARTIAL: Check individual flags above"
            },
        );
        res
    }

    pub fn render_layer(layer_ptr: *mut c_void) -> bool {
        if layer_ptr.is_null() {
            return false;
        }
        let Some(device) = MTLCreateSystemDefaultDevice() else {
            return false;
        };
        let Some(queue) = device.newCommandQueue() else {
            return false;
        };
        let layer: &CAMetalLayer = unsafe { &*(layer_ptr.cast::<CAMetalLayer>()) };
        layer.setDevice(Some(&device));
        layer.setPixelFormat(MTLPixelFormat::BGRA8Unorm);

        let Some(drawable) = layer.nextDrawable() else {
            return false;
        };
        let Some(cmd) = queue.commandBuffer() else {
            return false;
        };
        let pass = MTLRenderPassDescriptor::renderPassDescriptor();
        let color_att = unsafe { pass.colorAttachments().objectAtIndexedSubscript(0) };
        let tex = drawable.texture();
        color_att.setTexture(Some(&tex));
        color_att.setLoadAction(MTLLoadAction::Clear);
        color_att.setClearColor(MTLClearColor {
            red: 0.06,
            green: 0.12,
            blue: 0.22,
            alpha: 1.0,
        });
        color_att.setStoreAction(MTLStoreAction::Store);
        let Some(enc) = cmd.renderCommandEncoderWithDescriptor(&pass) else {
            return false;
        };
        enc.endEncoding();
        let drawable_proto: &ProtocolObject<dyn MTLDrawable> = ProtocolObject::from_ref(&*drawable);
        cmd.presentDrawable(drawable_proto);
        cmd.commit();
        true
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn victory_ios_run_probe() -> VictoryProbeResult {
    #[cfg(any(target_os = "macos", target_os = "ios"))]
    {
        apple::run_probe()
    }
    #[cfg(not(any(target_os = "macos", target_os = "ios")))]
    {
        let mut res = VictoryProbeResult::default();
        write_cstr(&mut res.status_msg, "Non-Apple target");
        res
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn victory_ios_render_layer(ca_metal_layer: *mut c_void) -> bool {
    #[cfg(any(target_os = "macos", target_os = "ios"))]
    {
        apple::render_layer(ca_metal_layer)
    }
    #[cfg(not(any(target_os = "macos", target_os = "ios")))]
    {
        let _ = ca_metal_layer;
        false
    }
}
