#!/usr/bin/env python3
"""Create tiny sparse RPF9 TOC-stub packs (.rpftoc) for missing world/audio/anim RPFs.

Reads the source game directory strictly read-only. Writes <dst>/rpf_stubs/<rel>.rpftoc
containing:
  magic       8 bytes  b"RPFSTUB1"
  orig_size   u64 LE   exact original archive size (expanded sparsely via ftruncate on iOS)
  prefix_len  u32 LE   authentic header + TOC prefix bytes preserved verbatim
  prefix      bytes    raw bytes [0 .. prefix_len] from the original archive

For small archives (<= 64 KiB), prefix_len == orig_size (the full authentic file).
"""
from __future__ import annotations

import argparse
import os
import shutil
import struct
from pathlib import Path

STUB_MAGIC = b"RPFSTUB1"
ALIGN = 4096
MIN_PREFIX = 65536


def align_up(n: int, a: int) -> int:
    return (n + a - 1) & ~(a - 1)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", type=Path, required=True, help="Source game directory (read-only)")
    ap.add_argument("--dst", type=Path, required=True, help="Output directory for iOS dataset")
    args = ap.parse_args()

    src_root = args.src.resolve()
    dst_root = args.dst.resolve()
    stubs_root = dst_root / "rpf_stubs"
    stubs_root.mkdir(parents=True, exist_ok=True)

    existing_vvfs = {p.name[:-5].lower() for p in dst_root.glob("*.vvfs")}
    count = 0
    total_stub_bytes = 0
    total_logical_bytes = 0

    for p in sorted(src_root.rglob("*.rpf")):
        rel = p.relative_to(src_root).as_posix()
        # Skip top-level RPFs already shipped as real .vvfs files.
        if "/" not in rel and rel.lower() in existing_vvfs:
            print(f"[SKIP] {rel} (already in {dst_root.name} as .vvfs)")
            continue
        orig_size = p.stat().st_size
        with p.open("rb") as f:
            hdr = f.read(32)
            if len(hdr) >= 8 and hdr[:4] in (b"9FPR", b"RPF9"):
                d0 = struct.unpack_from("<I", hdr, 4)[0]
                want = max(align_up(d0, ALIGN), MIN_PREFIX)
            else:
                want = MIN_PREFIX
            prefix_len = min(orig_size, want)
            f.seek(0)
            prefix = f.read(prefix_len)
        out_path = stubs_root / f"{rel}.rpftoc"
        out_path.parent.mkdir(parents=True, exist_ok=True)
        tmp = out_path.with_suffix(".rpftoc.tmp")
        with tmp.open("wb") as fout:
            fout.write(struct.pack("<8sQI", STUB_MAGIC, orig_size, len(prefix)))
            fout.write(prefix)
        os.replace(tmp, out_path)
        sz = out_path.stat().st_size
        count += 1
        total_stub_bytes += sz
        total_logical_bytes += orig_size
        print(f"[STUB] {rel:55s} {orig_size / (1024**3):6.2f} GiB -> {sz / 1024:6.1f} KiB")

    # Copy tiny UI metadata TTPF (218 KiB) directly if present.
    ui_plat = src_root / "data" / "ttdb" / "ui" / "platform.ttpf"
    if ui_plat.is_file():
        dst_ui = dst_root / "data" / "ttdb" / "ui" / "platform.ttpf"
        dst_ui.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ui_plat, dst_ui)
        print(f"[COPY] data/ttdb/ui/platform.ttpf ({ui_plat.stat().st_size / 1024:.1f} KiB)")

    print(f"\nCreated {count} RPF9 TOC stubs: {total_logical_bytes / (1024**3):.2f} GiB logical -> {total_stub_bytes / 1024:.1f} KiB on wire")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
