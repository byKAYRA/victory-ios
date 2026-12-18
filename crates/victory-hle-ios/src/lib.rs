//! Phase 3 iOS HLE foundation:
//! - Xbox virtual drive path translation (`G:\`, `T:\`, `D:\`) to iOS app sandbox
//! - Hardware-accelerated LZFSE / LZ4 block decompression via Apple's
//!   built-in `libcompression` (`Compression.framework`) for shrunk RPF/TTPF assets

use std::path::{Path, PathBuf};

/// Translates Xbox/Windows title paths (`G:\...`, `T:\...`, `D:\...`) to the
/// iOS app's `Documents/` game & save directories.
pub fn translate_title_path(
    title_path: &str,
    game_root: &Path,
    save_root: &Path,
) -> PathBuf {
    let norm = title_path.replace('\\', "/");
    let lower = norm.to_ascii_lowercase();
    let (base, rest) = if let Some(r) = lower.strip_prefix("g:/") {
        (game_root, &norm[norm.len() - r.len()..])
    } else if let Some(r) = lower.strip_prefix("d:/") {
        (game_root, &norm[norm.len() - r.len()..])
    } else if let Some(r) = lower.strip_prefix("t:/") {
        (save_root, &norm[norm.len() - r.len()..])
    } else {
        (game_root, norm.trim_start_matches('/'))
    };
    let mut out = base.to_path_buf();
    for part in rest.split('/').filter(|p| !p.is_empty() && *p != ".") {
        if part != ".." {
            out.push(part);
        }
    }
    out
}

#[cfg(any(target_os = "macos", target_os = "ios"))]
mod compression {
    use std::ffi::c_void;
    use std::path::Path;

    #[repr(C)]
    #[derive(Clone, Copy)]
    #[allow(dead_code)]
    pub enum Algorithm {
        Lz4 = 0x100,
        Zlib = 0x205,
        Lzfse = 0x801,
    }

    #[link(name = "compression")]
    unsafe extern "C" {
        fn compression_encode_buffer(
            dst_buffer: *mut u8,
            dst_size: usize,
            src_buffer: *const u8,
            src_size: usize,
            scratch_buffer: *mut c_void,
            algorithm: u32,
        ) -> usize;

        fn compression_decode_buffer(
            dst_buffer: *mut u8,
            dst_size: usize,
            src_buffer: *const u8,
            src_size: usize,
            scratch_buffer: *mut c_void,
            algorithm: u32,
        ) -> usize;
    }

    /// Compresses `src` with Apple's hardware-accelerated `LZFSE` / `LZ4` codec.
    pub fn compress(src: &[u8], algo: Algorithm) -> Option<Vec<u8>> {
        let mut dst = vec![0u8; src.len().saturating_add(4096)];
        // SAFETY: valid buffers passed to libcompression.
        let written = unsafe {
            compression_encode_buffer(
                dst.as_mut_ptr(),
                dst.len(),
                src.as_ptr(),
                src.len(),
                std::ptr::null_mut(),
                algo as u32,
            )
        };
        if written == 0 {
            return None;
        }
        dst.truncate(written);
        Some(dst)
    }

    /// Decompresses `src` into a buffer of `expected_len` bytes.
    pub fn decompress(src: &[u8], expected_len: usize, algo: Algorithm) -> Option<Vec<u8>> {
        let mut dst = vec![0u8; expected_len];
        // SAFETY: valid buffers passed to libcompression.
        let written = unsafe {
            compression_decode_buffer(
                dst.as_mut_ptr(),
                dst.len(),
                src.as_ptr(),
                src.len(),
                std::ptr::null_mut(),
                algo as u32,
            )
        };
        if written != expected_len {
            return None;
        }
        Some(dst)
    }

    pub fn run_vfs_tests() -> (u32, u32) {
        let mut passed = 0u32;
        let total = 2u32;

        // 1. Virtual drive translation
        let mapped = super::translate_title_path(
            r"G:\x64\levels\gta6\common.rpf",
            Path::new("/var/mobile/Documents/Game"),
            Path::new("/var/mobile/Documents/Save"),
        );
        if mapped == Path::new("/var/mobile/Documents/Game/x64/levels/gta6/common.rpf") {
            passed += 1;
        }

        // 2. LZFSE roundtrip via Apple Compression.framework
        let sample = b"Victory-iOS RPF9/TTPF transparent block compression test! ".repeat(64);
        if let Some(compressed) = compress(&sample, Algorithm::Lzfse)
            && compressed.len() < sample.len()
            && let Some(restored) = decompress(&compressed, sample.len(), Algorithm::Lzfse)
            && restored == sample
        {
            passed += 1;
        }

        (passed, total)
    }
}

#[cfg(any(target_os = "macos", target_os = "ios"))]
pub use compression::run_vfs_tests;

#[cfg(not(any(target_os = "macos", target_os = "ios")))]
pub fn run_vfs_tests() -> (u32, u32) {
    (0, 0)
}
