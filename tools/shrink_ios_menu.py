#!/usr/bin/env python3
"""
Aggressive Menu-Only Shrinker for iOS menu dataset.

Reads the source game directory strictly read-only and produces VVFS0001 packs
with zero-chunk elision (comp_size=0) and movies.rpf payload elision so the
entire iOS menu-boot dataset fits comfortably on a 4 GB RAM iPhone 13.
"""
from __future__ import annotations

import argparse
import os
import struct
import zlib
from pathlib import Path

VVFS_MAGIC = b"VVFS0001"
ALGO_ZLIB = 1
CHUNK_SIZE = 65536

# Menu-boot required files relative to the source game directory.
# Excludes world-only archives: levels.rpf (70.9 GiB), audio.rpf (26.6 GiB),
# story000.rpf (19.1 GiB), core_bvh4.rpf (7.9 GiB), navmeshes.rpf (6.25 GiB),
# packs.rpf (4.5 GiB), anim.rpf (4.1 GiB), and data/ttdb/*.ttpf (57.1 GiB).
MENU_FILES = [
    "game_scarlett_master.exe",
    "amd_fidelityfx_loader_xbox.dll",
    "amd_fidelityfx_upscaler_xbox.dll",
    "Bink2Scarlett.dll",
    "concrt140.dll",
    "libHttpClient.GDK.dll",
    "msvcp140.dll",
    "msvcp140_1.dll",
    "msvcp140_2.dll",
    "msvcp140_atomic_wait.dll",
    "msvcp140_codecvt_ids.dll",
    "vccorlib140.dll",
    "vcomp140.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "XboxBvhBuilder.dll",
    "XCurl.dll",
    "appxmanifest.xml",
    "Catalog000.bin",
    "layout_3202719e-b4b4-421c-9f8f-70d1c4a7d60b_xs.xml",
    "MicrosoftGame.Config",
    "microsoft_gameconfig.bin",
    "resources.pri",
    "xbs_logo_150.png",
    "xbs_logo_44.png",
    "xbs_logo_480.png",
    "xbs_logo_store.png",
    "xbs_splash.png",
    "appdata0.rpf",
    "common.rpf",
    "data.rpf",
    "movies.rpf",
    "script.rpf",
    "shaders.rpf",
    "textures.rpf",
]

# For movies.rpf (8.42 GiB), preserve the first 2 MiB (RPF9 header + TOC) and
# any chunk containing a Bink2 "KB2" signature header, eliding pure video stream
# payloads to comp_size=0 zero-fill chunks (~4 MiB total).
MOVIES_PRESERVE_PREFIX_BYTES = 2 * 1024 * 1024


def pack_vvfs(src_path: Path, dst_path: Path, elide_movies: bool = False) -> tuple[int, int]:
    raw_size = src_path.stat().st_size
    n_chunks = (raw_size + CHUNK_SIZE - 1) // CHUNK_SIZE if raw_size > 0 else 0

    header_size = 32
    table_size = n_chunks * 16
    data_offset = header_size + table_size

    dst_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = dst_path.with_suffix(dst_path.suffix + ".tmp")

    entries: list[tuple[int, int, int]] = []
    cur_offset = data_offset

    with src_path.open("rb") as fin, tmp_path.open("wb") as fout:
        fout.write(b"\x00" * data_offset)
        for idx in range(n_chunks):
            chunk = fin.read(CHUNK_SIZE)
            raw_len = len(chunk)
            file_pos = idx * CHUNK_SIZE

            if elide_movies and file_pos >= MOVIES_PRESERVE_PREFIX_BYTES and b"KB2" not in chunk:
                entries.append((0, 0, raw_len))
                continue

            if chunk == b"\x00" * raw_len:
                entries.append((0, 0, raw_len))
                continue

            comp = zlib.compress(chunk, level=6)
            if len(comp) < raw_len:
                payload = comp
                comp_len = len(comp)
            else:
                payload = chunk
                comp_len = raw_len

            fout.write(payload)
            entries.append((cur_offset, comp_len, raw_len))
            cur_offset += comp_len

        fout.seek(0)
        fout.write(struct.pack("<8sIIQQ", VVFS_MAGIC, CHUNK_SIZE, ALGO_ZLIB, raw_size, n_chunks))
        for off, comp_len, raw_len in entries:
            fout.write(struct.pack("<QII", off, comp_len, raw_len))

    os.replace(tmp_path, dst_path)
    return raw_size, dst_path.stat().st_size


def main() -> int:
    parser = argparse.ArgumentParser(description="Shrink game files for iOS menu boot.")
    parser.add_argument("--src", type=Path, required=True, help="Source game directory (read-only)")
    parser.add_argument("--dst", type=Path, required=True, help="Output directory for iOS menu dataset")
    args = parser.parse_args()

    if not args.src.is_dir():
        raise SystemExit(f"Source directory not found: {args.src}")

    args.dst.mkdir(parents=True, exist_ok=True)
    total_raw = 0
    total_out = 0

    for rel in MENU_FILES:
        src_file = args.src / rel
        if not src_file.is_file():
            print(f"[SKIP] missing {src_file}")
            continue
        dst_file = args.dst / f"{rel}.vvfs"
        is_movies = rel.lower() == "movies.rpf"
        if dst_file.is_file() and not is_movies:
            raw_sz = src_file.stat().st_size
            out_sz = dst_file.stat().st_size
            print(f"[KEEP] {rel}.vvfs ({raw_sz / 1048576:.2f} MB -> {out_sz / 1048576:.2f} MB)")
            total_raw += raw_sz
            total_out += out_sz
            continue
        raw_sz, out_sz = pack_vvfs(src_file, dst_file, elide_movies=is_movies)
        print(f"[PACK] {rel}.vvfs ({raw_sz / 1048576:.2f} MB -> {out_sz / 1048576:.2f} MB)")
        total_raw += raw_sz
        total_out += out_sz

    print(f"\nTotal menu set: {total_raw / 1073741824:.2f} GiB -> {total_out / 1048576:.2f} MiB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
