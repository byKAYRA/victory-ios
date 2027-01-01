#!/usr/bin/env python3
"""Read-only LAN HTTP/1.1 server for VictoryiOS.

Serves:
  - GET /manifest.json     incremental manifest of --dir
  - GET /<rel>             files inside --dir (Wi-Fi Sync)
  - HEAD /raw/<rel>        existence & original size inside --raw-dir (optional)
  - GET /raw/<rel>         byte-range reads (HTTP 206) for sparse RPF/TTPF stubs

Never uploads anything to the internet. Strictly read-only, unauthenticated:
binds to 127.0.0.1 by default; use --host only on a trusted local network.
"""
from __future__ import annotations

import argparse
import functools
import hashlib
import http.server
import json
import os
import posixpath
import re
import socket
import threading
import time
import urllib.parse
from pathlib import Path

RANGE_RE = re.compile(r"^bytes=(\d*)-(\d*)$")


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
            if fn.endswith(".tmp") or fn == "lan_range_trace.log":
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
            else:
                try:
                    h = hashlib.sha256()
                    with fp.open("rb") as f:
                        while chunk := f.read(65536):
                            h.update(chunk)
                    entry["sha256"] = h.hexdigest()
                except OSError:
                    pass
            files.append(entry)
    return {"version": 1, "files": files}


class RawStore:
    def __init__(self, root: Path | None, trace_path: Path):
        self.root = root.resolve() if root and root.is_dir() else None
        self.trace_path = trace_path
        self._lock = threading.Lock()
        self._dir_cache: dict[Path, dict[str, str]] = {}
        self._file_bytes: dict[str, int] = {}
        self._total_bytes = 0
        self._total_reqs = 0
        self._last_log_t = 0.0

    def resolve_file(self, rel: str) -> tuple[Path, str] | None:
        if not self.root:
            return None
        clean = posixpath.normpath("/" + rel.replace("\\", "/")).lstrip("/")
        if not clean or clean == "." or clean.startswith("..") or "/../" in f"/{clean}/":
            return None
        parts = [p for p in clean.split("/") if p and p != "."]
        if not parts:
            return None
        cur = self.root
        actual_parts: list[str] = []
        for part in parts:
            cand = cur / part
            if cand.exists():
                cur = cand
                actual_parts.append(part)
                continue
            with self._lock:
                listing = self._dir_cache.get(cur)
                if listing is None:
                    listing = {}
                    try:
                        for entry in os.scandir(cur):
                            listing[entry.name.lower()] = entry.name
                    except OSError:
                        return None
                    self._dir_cache[cur] = listing
            actual = listing.get(part.lower())
            if not actual:
                return None
            cur = cur / actual
            actual_parts.append(actual)
        try:
            resolved = cur.resolve()
            resolved.relative_to(self.root)
        except (OSError, ValueError):
            return None
        if not resolved.is_file():
            return None
        return resolved, "/".join(actual_parts)

    def record_range(self, rel: str, start: int, end: int) -> None:
        length = end - start + 1
        with self._lock:
            self._total_reqs += 1
            self._total_bytes += length
            prev = self._file_bytes.get(rel, 0)
            self._file_bytes[rel] = prev + length
            now = time.monotonic()
            line = f"{time.strftime('%H:%M:%S')} {rel} {start}-{end} len={length} total_mib={self._total_bytes / (1024*1024):.2f}\n"
            try:
                with self.trace_path.open("a", encoding="utf-8") as tf:
                    tf.write(line)
            except OSError:
                pass
            if prev == 0 or now - self._last_log_t >= 0.5 or length >= 1024 * 1024:
                self._last_log_t = now
                print(
                    f"[lan-raw] {rel} [{start}..{end}] ({length/1024:.1f} KiB) "
                    f"file={self._file_bytes[rel]/(1024*1024):.2f} MiB total={self._total_bytes/(1024*1024):.2f} MiB reqs={self._total_reqs}",
                    flush=True,
                )


class SyncHandler(http.server.SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def __init__(self, *args, root_dir: Path, raw_store: RawStore, **kwargs):
        self._root_dir = root_dir
        self._raw_store = raw_store
        super().__init__(*args, directory=str(root_dir), **kwargs)

    def _send_empty(self, code: int, extra_headers: dict[str, str] | None = None) -> None:
        self.send_response(code)
        self.send_header("Content-Length", "0")
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.end_headers()

    def _handle_raw(self, is_head: bool, raw_rel: str) -> None:
        hit = self._raw_store.resolve_file(raw_rel)
        if hit is None:
            self._send_empty(404, {"Accept-Ranges": "bytes"})
            return
        fp, actual_rel = hit
        try:
            file_size = fp.stat().st_size
        except OSError:
            self._send_empty(404)
            return
        if is_head:
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Length", str(file_size))
            self.end_headers()
            return

        range_hdr = self.headers.get("Range")
        if range_hdr:
            m = RANGE_RE.match(range_hdr.strip())
            if not m:
                self._send_empty(416, {"Content-Range": f"bytes */{file_size}"})
                return
            s_str, e_str = m.group(1), m.group(2)
            if not s_str and not e_str:
                self._send_empty(416, {"Content-Range": f"bytes */{file_size}"})
                return
            if s_str:
                start = int(s_str)
                end = int(e_str) if e_str else file_size - 1
            else:
                suffix = int(e_str)
                start = max(0, file_size - suffix)
                end = file_size - 1
            if file_size == 0 or start >= file_size or start > end:
                self._send_empty(416, {"Content-Range": f"bytes */{file_size}"})
                return
            end = min(end, file_size - 1)
            status = 206
        else:
            start = 0
            end = file_size - 1 if file_size > 0 else -1
            status = 200

        length = (end - start + 1) if end >= start else 0
        self.send_response(status)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Accept-Ranges", "bytes")
        if status == 206:
            self.send_header("Content-Range", f"bytes {start}-{end}/{file_size}")
        self.send_header("Content-Length", str(length))
        self.end_headers()
        if length == 0:
            return
        self._raw_store.record_range(actual_rel, start, end)
        remaining = length
        try:
            with fp.open("rb") as f:
                f.seek(start)
                while remaining > 0:
                    chunk = f.read(min(remaining, 256 * 1024))
                    if not chunk:
                        self.close_connection = True
                        break
                    self.wfile.write(chunk)
                    remaining -= len(chunk)
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True

    def do_HEAD(self):
        parsed = urllib.parse.urlparse(self.path)
        decoded = urllib.parse.unquote(parsed.path)
        if decoded.startswith("/raw/"):
            self._handle_raw(True, decoded[5:])
            return
        if parsed.path == "/manifest.json":
            payload = json.dumps(build_manifest(self._root_dir)).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            return
        clean = posixpath.normpath(decoded).lstrip("/")
        if clean.startswith("..") or "/../" in f"/{clean}/":
            self._send_empty(403)
            return
        super().do_HEAD()

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        decoded = urllib.parse.unquote(parsed.path)
        if decoded.startswith("/raw/"):
            self._handle_raw(False, decoded[5:])
            return
        if parsed.path == "/manifest.json":
            payload = json.dumps(build_manifest(self._root_dir)).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return
        clean = posixpath.normpath(decoded).lstrip("/")
        if clean.startswith("..") or "/../" in f"/{clean}/":
            self._send_empty(403)
            return
        super().do_GET()

    def log_message(self, fmt, *args):
        msg = fmt % args
        if "/raw/" in msg:
            return
        print(f"[lan-sync] {self.address_string()} - {msg}", flush=True)


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Serve an iOS sync directory and optional raw range reads over HTTP."
    )
    ap.add_argument("--dir", type=Path, required=True, help="Directory of prepared iOS files to serve")
    ap.add_argument("--raw-dir", type=Path, default=None, help="Optional source game directory for /raw/<rel> range reads")
    ap.add_argument(
        "--host",
        default="127.0.0.1",
        help="Bind address (default: 127.0.0.1). Pass 0.0.0.0 or a LAN IP ONLY on a trusted network; no authentication is performed.",
    )
    ap.add_argument("--port", type=int, default=8765)
    args = ap.parse_args()
    root = args.dir.resolve()
    if not root.is_dir():
        raise SystemExit(f"Folder not found: {root}")
    raw_store = RawStore(args.raw_dir, root / "lan_range_trace.log")
    handler = functools.partial(SyncHandler, root_dir=root, raw_store=raw_store)
    server = http.server.ThreadingHTTPServer((args.host, args.port), handler)
    manifest = build_manifest(root)
    total_mb = sum(f["size"] for f in manifest["files"]) / (1024 * 1024)
    print(f"Serving {root} ({len(manifest['files'])} files, {total_mb:.1f} MiB)")
    print(f"Raw range store: {raw_store.root if raw_store.root else 'DISABLED'}")
    if args.host == "127.0.0.1" or args.host == "localhost":
        print(f"Bound to {args.host}:{args.port} (local-only). Pass --host 0.0.0.0 on a trusted network for Wi-Fi Sync.")
    else:
        print(
            f"WARNING: Unauthenticated file server bound to {args.host}:{args.port}. "
            "Use ONLY on a trusted local network!",
            flush=True,
        )
        if args.host == "0.0.0.0":
            for ip in local_ips():
                print(f"  VictoryiOS Sync URL: http://{ip}:{args.port}")
        else:
            print(f"  VictoryiOS Sync URL: http://{args.host}:{args.port}")
    print("Press Ctrl+C to stop.", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopped.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
