//! Phase 3/4 iOS HLE foundation:
//! - Xbox virtual drive path translation (`G:\`, `T:\`, `D:\`) to iOS app sandbox
//! - Hardware-accelerated LZFSE / ZLIB / LZ4 block decompression via Apple's
//!   built-in `libcompression` (`Compression.framework`)
//! - Random-access `.vvfs` chunk reader (`VVFS0001`, matches `tools/pack_vfs.py`)

use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

pub const VVFS_MAGIC: &[u8; 8] = b"VVFS0001";
pub const VVFS_ALGO_ZLIB: u32 = 1;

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

#[derive(Clone, Copy)]
struct VvfsChunk {
    offset: u64,
    comp_size: u32,
    raw_size: u32,
}

/// Random-access reader for `.vvfs` compressed game files created by `tools/pack_vfs.py`.
pub struct VvfsFile {
    file: File,
    pub chunk_size: u32,
    pub algo: u32,
    pub orig_size: u64,
    chunks: Vec<VvfsChunk>,
}

impl VvfsFile {
    pub fn open(path: &Path) -> std::io::Result<Self> {
        let mut file = File::open(path)?;
        let mut hdr = [0u8; 32];
        file.read_exact(&mut hdr)?;
        if &hdr[0..8] != VVFS_MAGIC {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "invalid VVFS magic",
            ));
        }
        let chunk_size = u32::from_le_bytes(hdr[8..12].try_into().unwrap());
        let algo = u32::from_le_bytes(hdr[12..16].try_into().unwrap());
        let orig_size = u64::from_le_bytes(hdr[16..24].try_into().unwrap());
        let num_chunks = u64::from_le_bytes(hdr[24..32].try_into().unwrap()) as usize;

        let mut raw_idx = vec![0u8; num_chunks * 16];
        file.read_exact(&mut raw_idx)?;
        let mut chunks = Vec::with_capacity(num_chunks);
        for i in 0..num_chunks {
            let b = &raw_idx[i * 16..(i + 1) * 16];
            chunks.push(VvfsChunk {
                offset: u64::from_le_bytes(b[0..8].try_into().unwrap()),
                comp_size: u32::from_le_bytes(b[8..12].try_into().unwrap()),
                raw_size: u32::from_le_bytes(b[12..16].try_into().unwrap()),
            });
        }

        Ok(Self {
            file,
            chunk_size,
            algo,
            orig_size,
            chunks,
        })
    }

    /// Reads `out.len()` bytes starting at uncompressed byte `offset`.
    pub fn read_at(&mut self, offset: u64, out: &mut [u8]) -> std::io::Result<usize> {
        if offset >= self.orig_size || out.is_empty() || self.chunk_size == 0 {
            return Ok(0);
        }
        let to_read = out.len().min((self.orig_size - offset) as usize);
        let mut written = 0usize;
        let cs = u64::from(self.chunk_size);

        while written < to_read {
            let cur = offset + written as u64;
            let idx = (cur / cs) as usize;
            let in_chunk = (cur % cs) as usize;
            let Some(&entry) = self.chunks.get(idx) else {
                break;
            };
            if entry.comp_size == 0 {
                let avail = (entry.raw_size as usize).saturating_sub(in_chunk);
                let n = avail.min(to_read - written);
                out[written..written + n].fill(0);
                written += n;
                continue;
            }

            let mut blob = vec![0u8; entry.comp_size as usize];
            self.file.seek(SeekFrom::Start(entry.offset))?;
            self.file.read_exact(&mut blob)?;

            let decoded = if entry.comp_size == entry.raw_size {
                blob
            } else {
                // Python zlib.compress emits a 2-byte zlib header + raw deflate stream + 4-byte adler32.
                // Apple libcompression's COMPRESSION_ZLIB decodes raw deflate streams directly.
                #[cfg(any(target_os = "macos", target_os = "ios"))]
                {
                    let deflate = if self.algo == VVFS_ALGO_ZLIB && blob.len() > 6 {
                        &blob[2..blob.len() - 4]
                    } else {
                        &blob[..]
                    };
                    compression::decompress(deflate, entry.raw_size as usize, compression::Algorithm::Zlib)
                        .ok_or_else(|| {
                            std::io::Error::new(
                                std::io::ErrorKind::InvalidData,
                                "libcompression zlib decode failed",
                            )
                        })?
                }
                #[cfg(not(any(target_os = "macos", target_os = "ios")))]
                {
                    return Err(std::io::Error::new(
                        std::io::ErrorKind::Unsupported,
                        "zlib decode requires Apple libcompression",
                    ));
                }
            };

            let avail = decoded.len().saturating_sub(in_chunk);
            let n = avail.min(to_read - written);
            out[written..written + n].copy_from_slice(&decoded[in_chunk..in_chunk + n]);
            written += n;
        }
        Ok(written)
    }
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

    pub fn compress(src: &[u8], algo: Algorithm) -> Option<Vec<u8>> {
        let mut dst = vec![0u8; src.len().saturating_add(4096)];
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

    pub fn decompress(src: &[u8], expected_len: usize, algo: Algorithm) -> Option<Vec<u8>> {
        let mut dst = vec![0u8; expected_len];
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
