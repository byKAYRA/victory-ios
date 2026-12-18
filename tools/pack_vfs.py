#!/usr/bin/env python3
"""Read-only chunked VFS packer for D:\\6\\GTA6.Xbox.v1.0.2.1 -> iOS (.vvfs).

Format (little-endian):
  magic:      8 bytes  b"VVFS0001"
  chunk_size: u32      (default 65536)
  algo:       u32      (1 = zlib/deflate, matches Apple libcompression)
  orig_size:  u64
  num_chunks: u64
  index:      num_chunks * (offset: u64, comp_size: u32, raw_size: u32)
  payload:    concatenated chunk blobs (stored raw if compressed >= raw)

Usage:
  python tools/pack_vfs.py --src "D:\\6\\GTA6.Xbox.v1.0.2.1" --out "D:\\6_ios_menu" --profile menu
"""

from __future__ import annotations

import argparse
import os
import struct
import zlib
from pathlib import Path

MAGIC = b"VVFS0001"
ALGO_ZLIB = 1
CHUNK_SIZE = 65536

MENU_EXTRA_EXTS = {".exe", ".dll", ".bin", ".xml", ".config", ".pri"}
MENU_RPFS = {
    "appdata0.rpf",
    "common.rpf",
    "script.rpf",
    "data.rpf",
    "textures.rpf",
    "shaders.rpf",
}


def should_include(path: Path, profile: str) -> bool:
    name_low = path.name.lower()
    ext_low = path.suffix.lower()
    if profile == "menu":
        if ext_low in MENU_EXTRA_EXTS:
            return True
        if name_low in MENU_RPFS:
            return True
        return False
    return True


def pack_file(src: Path, dst: Path, level: int = 6) -> tuple[int, int]:
    orig_size = src.stat().st_size
    num_chunks = (orig_size + CHUNK_SIZE - 1) // CHUNK_SIZE
    dst.parent.mkdir(parents=True, exist_ok=True)

    header_size = 8 + 4 + 4 + 8 + 8 + (num_chunks * 16)
    comp_total = 0

    with src.open("rb") as fin, dst.open("wb") as fout:
        fout.write(b"\x00" * header_size)
        index = []
        offset = header_size
        while True:
            raw = fin.read(CHUNK_SIZE)
            if not raw:
                break
            comp = zlib.compress(raw, level)
            if len(comp) < len(raw):
                blob = comp
            else:
                blob = raw
            fout.write(blob)
            index.append((offset, len(blob), len(raw)))
            offset += len(blob)
            comp_total += len(blob)

        fout.seek(0)
        fout.write(struct.pack("<8sIIQQ", MAGIC, CHUNK_SIZE, ALGO_ZLIB, orig_size, len(index)))
        for off, csz, rsz in index:
            fout.write(struct.pack("<QII", off, csz, rsz))

    return orig_size, offset


def main() -> int:
    ap = argparse.ArgumentParser(description="Pack D:\\6 game files into random-access .vvfs chunks")
    ap.add_argument("--src", required=True, help="Source game folder (read-only, e.g. D:\\6\\GTA6.Xbox.v1.0.2.1)")
    ap.add_argument("--out", required=True, help="Output folder for packed .vvfs files")
    ap.add_argument("--profile", choices=["menu", "full"], default="menu")
    ap.add_argument("--level", type=int, default=6, help="zlib compression level (1-9)")
    args = ap.parse_args()

    src_root = Path(args.src)
    out_root = Path(args.out)
    if not src_root.is_dir():
        print(f"ERROR: source folder not found: {src_root}")
        return 1

    total_orig = 0
    total_packed = 0
    count = 0

    for entry in sorted(src_root.iterdir() if args.profile == "menu" else src_root.rglob("*")):
        if not entry.is_file():
            continue
        if not should_include(entry, args.profile):
            continue
        rel = entry.relative_to(src_root)
        dst = out_root / (str(rel) + ".vvfs")
        orig, packed = pack_file(entry, dst, level=args.level)
        total_orig += orig
        total_packed += packed
        count += 1
        pct = (packed / orig * 100.0) if orig else 100.0
        print(f"  {rel}: {orig / (1024*1024):.2f} MB -> {packed / (1024*1024):.2f} MB ({pct:.1f}%)")

    overall = (total_packed / total_orig * 100.0) if total_orig else 100.0
    print(f"\nPacked {count} files ({args.profile}): {total_orig / (1024*1024):.2f} MB -> {total_packed / (1024*1024):.2f} MB ({overall:.1f}%)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
