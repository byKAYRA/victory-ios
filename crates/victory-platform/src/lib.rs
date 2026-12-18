//! Phase 2 iOS/macOS platform primitives for Victory-iOS:
//! - 64 KiB-granular virtual memory (`reserve`, `commit`, `decommit`, `protect`)
//! - `PagePool` physical page allocation + `mach_vm_remap` scatter/alias
//! - Darwin `__ulock_wait` / `__ulock_wake` futex (`wait_on_address` / `wake_*`)

use std::ffi::c_void;
use std::ptr::NonNull;
use std::sync::atomic::{AtomicU32, Ordering};

pub const CONSOLE_PAGE_SIZE: usize = 64 * 1024;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Protect {
    NoAccess,
    ReadOnly,
    ReadWrite,
}

impl Protect {
    fn to_posix(self) -> libc::c_int {
        match self {
            Self::NoAccess => libc::PROT_NONE,
            Self::ReadOnly => libc::PROT_READ,
            Self::ReadWrite => libc::PROT_READ | libc::PROT_WRITE,
        }
    }
}

#[cfg(any(target_os = "macos", target_os = "ios"))]
mod apple {
    use super::*;

    unsafe extern "C" {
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
        fn __ulock_wait(operation: u32, addr: *const c_void, value: u64, timeout_us: u32) -> i32;
        fn __ulock_wake(operation: u32, addr: *const c_void, wake_value: u64) -> i32;
    }

    const VM_FLAGS_ANYWHERE: libc::c_int = 0x0001;
    const VM_FLAGS_FIXED: libc::c_int = 0x0000;
    const VM_FLAGS_OVERWRITE: libc::c_int = 0x4000;
    const VM_INHERIT_NONE: libc::c_uint = 2;

    const UL_COMPARE_AND_WAIT: u32 = 1;
    const ULF_NO_ERRNO: u32 = 0x0100_0000;
    const ULF_WAKE_ALL: u32 = 0x0000_0100;

    /// Reserves `size` bytes of `PROT_NONE` virtual address space (64 KiB aligned).
    pub fn reserve(size: usize) -> Option<NonNull<u8>> {
        let size = size.next_multiple_of(CONSOLE_PAGE_SIZE);
        // SAFETY: anonymous private reservation with PROT_NONE.
        let p = unsafe {
            libc::mmap(
                std::ptr::null_mut(),
                size,
                libc::PROT_NONE,
                libc::MAP_PRIVATE | libc::MAP_ANON,
                -1,
                0,
            )
        };
        if p == libc::MAP_FAILED {
            None
        } else {
            NonNull::new(p.cast())
        }
    }

    /// Commits `[ptr, ptr + size)` with `protect` permissions.
    pub fn commit(ptr: NonNull<u8>, size: usize, protect: Protect) -> bool {
        // SAFETY: caller owns the reserved region.
        unsafe { libc::mprotect(ptr.as_ptr().cast(), size, protect.to_posix()) == 0 }
    }

    /// Changes protection on `[ptr, ptr + size)`.
    pub fn protect(ptr: NonNull<u8>, size: usize, protect: Protect) -> bool {
        // SAFETY: caller owns the mapped region.
        unsafe { libc::mprotect(ptr.as_ptr().cast(), size, protect.to_posix()) == 0 }
    }

    /// Releases physical backing for `[ptr, ptr + size)` while keeping the reservation.
    pub fn decommit(ptr: NonNull<u8>, size: usize) -> bool {
        // SAFETY: caller owns the region; MADV_FREE + PROT_NONE drops physical pages.
        unsafe {
            let _ = libc::madvise(ptr.as_ptr().cast(), size, libc::MADV_FREE);
            libc::mprotect(ptr.as_ptr().cast(), size, libc::PROT_NONE) == 0
        }
    }

    /// Unmaps `[ptr, ptr + size)`.
    pub fn release(ptr: NonNull<u8>, size: usize) -> bool {
        // SAFETY: caller owns the region.
        unsafe { libc::munmap(ptr.as_ptr().cast(), size) == 0 }
    }

    /// Physical page pool backed by `mach_vm_allocate` that supports aliasing
    /// pages into reserved virtual ranges (`mach_vm_remap` with `VM_FLAGS_OVERWRITE`).
    pub struct PagePool {
        base: u64,
        size: u64,
    }

    impl PagePool {
        pub fn new(size: usize) -> Option<Self> {
            let size = size.next_multiple_of(CONSOLE_PAGE_SIZE) as u64;
            let mut base: u64 = 0;
            #[allow(deprecated)]
            // SAFETY: allocates anonymous Mach VM pages in our own task.
            let kr = unsafe {
                mach_vm_allocate(libc::mach_task_self(), &raw mut base, size, VM_FLAGS_ANYWHERE)
            };
            (kr == 0 && base != 0).then_some(Self { base, size })
        }

        pub fn base(&self) -> *mut u8 {
            self.base as *mut u8
        }

        /// Aliases `len` bytes starting at `pool_offset` into `dst` (which must
        /// lie inside a `reserve()`d region) with zero copy.
        pub fn map_alias(&self, pool_offset: usize, dst: NonNull<u8>, len: usize) -> bool {
            let src = self.base.saturating_add(pool_offset as u64);
            if pool_offset as u64 + len as u64 > self.size {
                return false;
            }
            let mut target = dst.as_ptr() as u64;
            let mut cur_prot: libc::c_int = 0;
            let mut max_prot: libc::c_int = 0;
            #[allow(deprecated)]
            // SAFETY: overwrites a reserved slice in our own task with shared physical pages.
            let kr = unsafe {
                let task = libc::mach_task_self();
                mach_vm_remap(
                    task,
                    &raw mut target,
                    len as u64,
                    0,
                    VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE,
                    task,
                    src,
                    0,
                    &raw mut cur_prot,
                    &raw mut max_prot,
                    VM_INHERIT_NONE,
                )
            };
            kr == 0
        }
    }

    impl Drop for PagePool {
        fn drop(&mut self) {
            #[allow(deprecated)]
            unsafe {
                let _ = mach_vm_deallocate(libc::mach_task_self(), self.base, self.size);
            }
        }
    }

    pub fn wait_on_address(atom: &AtomicU32, expected: u32, timeout_us: u32) -> bool {
        if atom.load(Ordering::Acquire) != expected {
            return true;
        }
        // SAFETY: `atom` is 4-byte aligned; `__ulock_wait` compares `*addr == expected`.
        let rc = unsafe {
            __ulock_wait(
                UL_COMPARE_AND_WAIT | ULF_NO_ERRNO,
                (&raw const *atom).cast(),
                u64::from(expected),
                timeout_us,
            )
        };
        rc >= 0 || rc == -(libc::ETIMEDOUT)
    }

    pub fn wake_one(atom: &AtomicU32) {
        // SAFETY: wakes one waiter on `atom`.
        unsafe {
            let _ = __ulock_wake(UL_COMPARE_AND_WAIT | ULF_NO_ERRNO, (&raw const *atom).cast(), 0);
        }
    }

    pub fn wake_all(atom: &AtomicU32) {
        // SAFETY: wakes all waiters on `atom`.
        unsafe {
            let _ = __ulock_wake(
                UL_COMPARE_AND_WAIT | ULF_NO_ERRNO | ULF_WAKE_ALL,
                (&raw const *atom).cast(),
                0,
            );
        }
    }
}

#[cfg(any(target_os = "macos", target_os = "ios"))]
pub use apple::*;

/// Runs the in-app Phase 2 `victory-platform` conformance suite and returns
/// `(passed, total)`.
#[cfg(any(target_os = "macos", target_os = "ios"))]
pub fn run_conformance_tests() -> (u32, u32) {
    let mut passed = 0u32;
    let total = 3u32;

    // 1. Reserve -> commit -> write -> read -> decommit -> release
    if let Some(base) = reserve(CONSOLE_PAGE_SIZE * 2) {
        let ok = commit(base, CONSOLE_PAGE_SIZE, Protect::ReadWrite)
            && unsafe {
                base.as_ptr().cast::<u32>().write_volatile(0xA5A5_5A5A);
                base.as_ptr().cast::<u32>().read_volatile() == 0xA5A5_5A5A
            }
            && protect(base, CONSOLE_PAGE_SIZE, Protect::ReadOnly)
            && decommit(base, CONSOLE_PAGE_SIZE);
        let rel = release(base, CONSOLE_PAGE_SIZE * 2);
        if ok && rel {
            passed += 1;
        }
    }

    // 2. PagePool + map_alias into reserved virtual address space (xmem scatter/alias)
    if let (Some(pool), Some(va)) = (PagePool::new(CONSOLE_PAGE_SIZE * 2), reserve(CONSOLE_PAGE_SIZE * 2)) {
        let dst = unsafe { NonNull::new_unchecked(va.as_ptr().add(CONSOLE_PAGE_SIZE)) };
        let ok = pool.map_alias(CONSOLE_PAGE_SIZE, dst, CONSOLE_PAGE_SIZE) && unsafe {
            let p_pool = pool.base().add(CONSOLE_PAGE_SIZE).cast::<u32>();
            let p_alias = dst.as_ptr().cast::<u32>();
            p_pool.write_volatile(0xDEAD_C0DE);
            p_alias.read_volatile() == 0xDEAD_C0DE
        };
        let _ = release(va, CONSOLE_PAGE_SIZE * 2);
        if ok {
            passed += 1;
        }
    }

    // 3. Darwin __ulock_wait / __ulock_wake across threads
    {
        use std::sync::Arc;
        let flag = Arc::new(AtomicU32::new(0));
        let f2 = Arc::clone(&flag);
        let t = std::thread::spawn(move || {
            std::thread::sleep(std::time::Duration::from_millis(10));
            f2.store(1, Ordering::Release);
            wake_all(&f2);
        });
        let waited = wait_on_address(&flag, 0, 500_000);
        let _ = t.join();
        if waited && flag.load(Ordering::Acquire) == 1 {
            passed += 1;
        }
    }

    (passed, total)
}

#[cfg(not(any(target_os = "macos", target_os = "ios")))]
pub fn run_conformance_tests() -> (u32, u32) {
    (0, 0)
}
