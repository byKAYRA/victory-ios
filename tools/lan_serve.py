#!/usr/bin/env python3
"""Tiny read-only LAN HTTP server for syncing D:\\6_ios_menu directly to VictoryiOS over Wi-Fi.

Never uploads anything to the internet. Serves only the chosen local folder on your LAN.
Usage:
  python tools/lan_serve.py --dir "D:\\6_ios_menu" --port 8765
"""
from __future__ import annotations

import argparse
import functools
import http.server
import json
import os
import posixpath
import socket
import urllib.parse
from pathlib import Path


def local_ips() -> list[str]:
    ips: list[str] = []
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if not ip.startswith("127.") and not ip.startswith("169.254.") and ip not in ips:
                ips.append(ip)
    except OSError:
        pass
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("192.168.1.1", 80))
            ip = s.getsockname()[0]
            if ip not in ips and not ip.startswith("127."):
                ips.insert(0, ip)
    except OSError:
        pass
    return ips or ["127.0.0.1"]


def build_manifest(root: Path) -> dict:
    files = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for fn in sorted(filenames):
            if fn.endswith(".tmp"):
                continue
            fp = Path(dirpath) / fn
            if not fp.is_file():
                continue
            rel = fp.relative_to(root).as_posix()
            entry = {"path": rel, "size": fp.stat().st_size}
            if fn.lower().endswith(".vvfs"):
                try:
                    with fp.open("rb") as f:
                        hdr = f.read(24)
                    if len(hdr) == 24 and hdr[:8] == b"VVFS0001":
                        entry["orig_size"] = int.from_bytes(hdr[16:24], "little")
                        entry["hdr_hex"] = hdr.hex()
                except OSError:
                    pass
            files.append(entry)
    return {"version": 1, "files": files}


class SyncHandler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, root_dir: Path, **kwargs):
        self._root_dir = root_dir
        super().__init__(*args, directory=str(root_dir), **kwargs)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == "/manifest.json":
            payload = json.dumps(build_manifest(self._root_dir)).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return
        clean = posixpath.normpath(urllib.parse.unquote(parsed.path)).lstrip("/")
        if clean.startswith("..") or "/../" in f"/{clean}/":
            self.send_error(403)
            return
        super().do_GET()

    def log_message(self, fmt, *args):
        print(f"[lan-sync] {self.address_string()} - {fmt % args}", flush=True)


def main() -> int:
    ap = argparse.ArgumentParser(description="Serve D:\\6_ios_menu over local Wi-Fi for VictoryiOS.")
    ap.add_argument("--dir", type=Path, default=Path(r"D:\6_ios_menu"))
    ap.add_argument("--port", type=int, default=8765)
    args = ap.parse_args()
    root = args.dir.resolve()
    if not root.is_dir():
        raise SystemExit(f"Folder not found: {root}")
    handler = functools.partial(SyncHandler, root_dir=root)
    server = http.server.ThreadingHTTPServer(("0.0.0.0", args.port), handler)
    manifest = build_manifest(root)
    total_mb = sum(f["size"] for f in manifest["files"]) / (1024 * 1024)
    print(f"Serving {root} ({len(manifest['files'])} files, {total_mb:.1f} MiB)")
    for ip in local_ips():
        print(f"  VictoryiOS Sync URL: http://{ip}:{args.port}")
    print("Press Ctrl+C to stop.", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopped.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
