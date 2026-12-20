//! Phase 3 iOS core for Victory-iOS:
//! - Metal + Unified Memory zero-copy + `mach_vm_remap` probes
//! - `victory-platform` iOS memory & `__ulock` conformance tests
//! - `victory-hle-ios` virtual drive translation & hardware LZFSE compression tests
//! - `victory-pe` read-only PE32+ image inspector for Xbox Series executables

use std::ffi::{CStr, c_char, c_void};

#[repr(C)]
pub struct VictoryProbeResult {
    pub metal_ok: bool,
    pub supports_mesh_shaders: bool,
    pub supports_apple7: bool,
    pub supports_apple8: bool,
    pub zero_copy_ok: bool,
    pub vm_remap_ok: bool,
    pub increased_memory_entitlement: bool,
    pub platform_tests_passed: u32,
    pub platform_tests_total: u32,
    pub vfs_tests_passed: u32,
    pub vfs_tests_total: u32,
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
            increased_memory_entitlement: false,
            platform_tests_passed: 0,
            platform_tests_total: 0,
            vfs_tests_passed: 0,
            vfs_tests_total: 0,
            recommended_working_set_mb: 0,
            max_buffer_length_mb: 0,
            phys_footprint_mb: 0,
            available_memory_mb: 0,
            device_name: [0; 128],
            status_msg: [0; 256],
        }
    }
}

#[repr(C)]
pub struct VictoryPeSummary {
    pub ok: bool,
    pub machine: u16,
    pub sections: u32,
    pub import_modules: u32,
    pub import_symbols: u32,
    pub size_of_image_mb: u32,
    pub entry_rva: u32,
    pub has_tls: bool,
    pub has_pdata: bool,
    pub summary: [c_char; 256],
}

impl Default for VictoryPeSummary {
    fn default() -> Self {
        Self {
            ok: false,
            machine: 0,
            sections: 0,
            import_modules: 0,
            import_symbols: 0,
            size_of_image_mb: 0,
            entry_rva: 0,
            has_tls: false,
            has_pdata: false,
            summary: [0; 256],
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

    fn has_increased_memory_entitlement() -> bool {
        use objc2_foundation::NSString;
        type SecTaskCreateFromSelfFn = unsafe extern "C" fn(*const c_void) -> *mut c_void;
        type SecTaskCopyValueFn =
            unsafe extern "C" fn(*mut c_void, *const c_void, *mut *mut c_void) -> *mut c_void;
        type CFBooleanGetValueFn = unsafe extern "C" fn(*const c_void) -> u8;
        type CFReleaseFn = unsafe extern "C" fn(*const c_void);

        unsafe {
            let create_sym = libc::dlsym(libc::RTLD_DEFAULT, c"SecTaskCreateFromSelf".as_ptr());
            let copy_sym =
                libc::dlsym(libc::RTLD_DEFAULT, c"SecTaskCopyValueForEntitlement".as_ptr());
            let bool_sym = libc::dlsym(libc::RTLD_DEFAULT, c"CFBooleanGetValue".as_ptr());
            let release_sym = libc::dlsym(libc::RTLD_DEFAULT, c"CFRelease".as_ptr());
            if create_sym.is_null() || copy_sym.is_null() || bool_sym.is_null() || release_sym.is_null()
            {
                return false;
            }
            let create_fn: SecTaskCreateFromSelfFn = std::mem::transmute(create_sym);
            let copy_fn: SecTaskCopyValueFn = std::mem::transmute(copy_sym);
            let bool_fn: CFBooleanGetValueFn = std::mem::transmute(bool_sym);
            let release_fn: CFReleaseFn = std::mem::transmute(release_sym);

            let task = create_fn(std::ptr::null());
            if task.is_null() {
                return false;
            }
            let key = NSString::from_str("com.apple.developer.kernel.increased-memory-limit");
            let key_ptr: *const c_void = (&*key as *const NSString).cast();
            let val = copy_fn(task, key_ptr, std::ptr::null_mut());
            let granted = if !val.is_null() {
                let b = bool_fn(val) != 0;
                release_fn(val);
                b
            } else {
                false
            };
            release_fn(task);
            granted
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
                0,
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
        res.increased_memory_entitlement = has_increased_memory_entitlement();
        res.vm_remap_ok = test_vm_remap();

        let (p_ok, p_tot) = victory_platform::run_conformance_tests();
        res.platform_tests_passed = p_ok;
        res.platform_tests_total = p_tot;

        let (v_ok, v_tot) = victory_hle_ios::run_vfs_tests();
        res.vfs_tests_passed = v_ok;
        res.vfs_tests_total = v_tot;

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
        res.supports_mesh_shaders = res.supports_apple7;
        res.recommended_working_set_mb = device.recommendedMaxWorkingSetSize() >> 20;
        res.max_buffer_length_mb = (device.maxBufferLength() as u64) >> 20;
        res.zero_copy_ok = test_zero_copy_metal(&device);

        write_cstr(
            &mut res.status_msg,
            if res.metal_ok
                && res.zero_copy_ok
                && res.vm_remap_ok
                && res.supports_mesh_shaders
                && res.platform_tests_passed == res.platform_tests_total
                && res.vfs_tests_passed == res.vfs_tests_total
            {
                "PHASE 3 READY: Metal + Platform + VFS/LZFSE + PE OK"
            } else {
                "PARTIAL: Check flags above"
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
pub extern "C" fn victory_ios_inspect_pe(path: *const c_char) -> VictoryPeSummary {
    let mut out = VictoryPeSummary::default();
    if path.is_null() {
        write_cstr(&mut out.summary, "null path");
        return out;
    }
    let path_str = unsafe { CStr::from_ptr(path) }.to_string_lossy();
    let bytes = match std::fs::read(path_str.as_ref()) {
        Ok(b) => b,
        Err(e) => {
            write_cstr(&mut out.summary, &format!("read error: {e}"));
            return out;
        }
    };
    match victory_pe::ImageInfo::parse(&bytes) {
        Ok(info) => {
            out.ok = true;
            out.machine = info.machine;
            out.sections = info.sections.len() as u32;
            out.import_modules = info.imports.len() as u32;
            out.import_symbols = info.imports.iter().map(|m| m.entries.len() as u32).sum();
            out.size_of_image_mb = info.size_of_image >> 20;
            out.entry_rva = info.entry_rva;
            out.has_tls = info.tls.is_some();
            out.has_pdata = info.has_exception_table;
            let mods: Vec<&str> = info.imports.iter().take(4).map(|m| m.dll.as_str()).collect();
            write_cstr(
                &mut out.summary,
                &format!(
                    "PE32+ OK: {}MB, {} secs, {} DLLs ({} syms) [{}...]",
                    out.size_of_image_mb,
                    out.sections,
                    out.import_modules,
                    out.import_symbols,
                    mods.join(", ")
                ),
            );
        }
        Err(e) => {
            write_cstr(&mut out.summary, &format!("PE parse error: {e}"));
        }
    }
    out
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

#[unsafe(no_mangle)]
pub extern "C" fn victory_ios_unpack_vvfs(src_vvfs: *const c_char, dst_raw: *const c_char) -> bool {
    use std::io::Write;
    if src_vvfs.is_null() || dst_raw.is_null() {
        return false;
    }
    let Ok(src_s) = unsafe { CStr::from_ptr(src_vvfs) }.to_str() else {
        return false;
    };
    let Ok(dst_s) = unsafe { CStr::from_ptr(dst_raw) }.to_str() else {
        return false;
    };
    let Ok(mut vfs) = victory_hle_ios::VvfsFile::open(std::path::Path::new(src_s)) else {
        return false;
    };
    let dst_path = std::path::Path::new(dst_s);
    if let Some(parent) = dst_path.parent() {
        let _ = std::fs::create_dir_all(parent);
    }
    let Ok(mut out) = std::fs::File::create(dst_path) else {
        return false;
    };
    let mut buf = vec![0u8; 65536];
    let mut offset = 0u64;
    let total = vfs.orig_size;
    while offset < total {
        let Ok(n) = vfs.read_at(offset, &mut buf) else {
            return false;
        };
        if n == 0 {
            break;
        }
        if buf[..n].iter().all(|&b| b == 0) {
            use std::io::Seek;
            if out.seek(std::io::SeekFrom::Current(n as i64)).is_err() {
                return false;
            }
        } else if out.write_all(&buf[..n]).is_err() {
            return false;
        }
        offset += n as u64;
    }
    if out.set_len(total).is_err() {
        return false;
    }
    out.flush().is_ok()
}
