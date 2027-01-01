#!/usr/bin/env python3
"""Offline Windows/macOS shader pack builder for VictoryiOS (no LLVM/WSL required).

Reads carved DXBCs (from shaders.rpf) and optional embedded DXBCs (from
game_scarlett_master.exe), strictly read-only against source game files, and produces:
  <out>/manifest.tsv          (Catalog v3, root=., references cas/<k[:2]>/<k>.metallib)
  <out>/spirv/index.json      (ShaderLibrary FSSM index for main shaders)
  <out>/spirv/exe/index.json  (ShaderLibrary FSSM index for exe-embedded shaders)
  <out>/cas/<k[:2]>/<k>.msl   (deduplicated Metal 3.1 source files; iOS compiles lazily)

Never writes copyrighted shader assets inside the git repo.
"""
from __future__ import annotations

import argparse
import collections
import concurrent.futures as cf
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

UI_RE = re.compile(r"^.?(V|F|CF)[A-Z][A-Za-z0-9]*_[0-9a-f]{8}_Wrapped")
MENU_KW_RE = re.compile(
    r"(Blit|Bink|Movie|Video|YUV|ImGui|Font|Splash|Scaleform|Cursor|Logo|Present|Tonemap|FullScreen|Clear|"
    r"Gamma|SRGB|Overlay|Fade|Hud|Menu|Quad|Rect|Composite|Copy)",
    re.I,
)
DROP_WORLD_RE = re.compile(
    r"(RTShadow|Raytrac|clearcoat|indirect_light_probes|ScreenProbes|directionalshadows|vehicle_|weapon_|"
    r"terrain|water_|foliage|vegetation|glass|hair|skin|ped_|cloud|volum)",
    re.I,
)
MAX_MENU_MSL_BYTES = 2 * 1024 * 1024
TIGHT_KW_RE = re.compile(
    r"(Blit|Bink|Movie|Video|YUV|ImGui|Font|Splash|Scaleform|Cursor|Logo|Present|Tonemap|FullScreen|Clear)",
    re.I,
)


def select_names(dxbc_dir: Path, profile: str) -> list[str]:
    names = sorted(p.stem for p in dxbc_dir.glob("*.dxbc"))
    if profile == "all":
        return names
    if profile == "menu":
        return [n for n in names if (UI_RE.match(n) or TIGHT_KW_RE.search(n)) and not DROP_WORLD_RE.search(n)]
    if profile == "expanded":
        return [n for n in names if (UI_RE.match(n) or MENU_KW_RE.search(n)) and not DROP_WORLD_RE.search(n)]
    raise ValueError(f"unknown profile: {profile}")


def copy_or_link(src: Path, dst: Path) -> None:
    if dst.exists():
        return
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def run_step(cmd: list[str], env: dict[str, str], desc: str) -> None:
    t0 = time.monotonic()
    print(f"[shaders] {desc}...", flush=True)
    res = subprocess.run(cmd, env=env)
    if res.returncode != 0:
        raise RuntimeError(f"{desc} failed with rc={res.returncode}")
    print(f"[shaders] {desc} done in {time.monotonic() - t0:.1f}s", flush=True)


def run_rdna2spirv_parallel(
    disasm_dir: Path,
    spv_out: Path,
    translator_tools: Path,
    jobs: int,
    env: dict[str, str],
    extra_flags: list[str],
) -> dict:
    spv_out.mkdir(parents=True, exist_ok=True)
    s_files = [p for p in disasm_dir.iterdir() if p.suffix == ".s" and p.is_file()]
    if not s_files:
        return {}
    rdna_script = str(translator_tools / "rdna2spirv.py")
    base_cmd = [
        sys.executable,
        "-I",
        rdna_script,
        str(disasm_dir),
        "--out",
        str(spv_out),
        "--apple-float-controls",
        "--no-validate",
        *extra_flags,
    ]
    nshards = min(max(1, jobs), max(1, len(s_files)))
    if nshards == 1:
        run_step(base_cmd, env, f"rdna2spirv ({len(s_files)} files)")
    else:
        t0 = time.monotonic()
        print(f"[shaders] rdna2spirv ({len(s_files)} files, {nshards} shards)...", flush=True)
        procs = []
        for idx in range(nshards):
            cmd = [*base_cmd, "--shard", f"{idx}/{nshards}"]
            log_path = spv_out / f".shard{idx}.log"
            lf = open(log_path, "w", encoding="utf-8", errors="replace")
            procs.append((idx, subprocess.Popen(cmd, env=env, stdout=lf, stderr=subprocess.STDOUT), lf, log_path))
        failed = []
        for idx, p, lf, lp in procs:
            rc = p.wait()
            lf.close()
            if rc != 0:
                tail = lp.read_text(encoding="utf-8", errors="replace")[-600:]
                failed.append((idx, rc, tail))
            else:
                lines = [x for x in lp.read_text(encoding="utf-8", errors="replace").splitlines() if x.strip()]
                print(f"  shard {idx}: {lines[-2] if len(lines) >= 2 else (lines[-1] if lines else 'ok')}", flush=True)
        if failed:
            for idx, rc, tail in failed:
                print(f"ERROR shard {idx} rc={rc}:\n{tail}", file=sys.stderr)
            raise RuntimeError(f"rdna2spirv failed in {len(failed)} shard(s)")
        run_step([*base_cmd, "--merge"], env, "rdna2spirv merge")
        print(f"[shaders] rdna2spirv total {time.monotonic() - t0:.1f}s", flush=True)
    idx_file = spv_out / "index.json"
    return json.loads(idx_file.read_text(encoding="utf-8")) if idx_file.exists() else {}


_WORKER_CFG: dict = {}


def _init_cross_worker(shaderc_tools: str, spirv_cross: str, cas_dir: str, tmp_root: str) -> None:
    if shaderc_tools not in sys.path:
        sys.path.insert(0, shaderc_tools)
    import spv  # noqa: F401
    import shaderc_msl  # noqa: F401

    my_tmp = Path(tmp_root) / str(os.getpid())
    my_tmp.mkdir(parents=True, exist_ok=True)
    _WORKER_CFG["spirv_cross"] = spirv_cross
    _WORKER_CFG["cas_dir"] = Path(cas_dir)
    _WORKER_CFG["tmp"] = my_tmp


def _publish_cas(tmp_path: Path, dst_path: Path) -> None:
    try:
        if dst_path.exists() and dst_path.stat().st_size > 0:
            return
        try:
            os.replace(tmp_path, dst_path)
        except OSError:
            if not (dst_path.exists() and dst_path.stat().st_size > 0):
                raise
    finally:
        if tmp_path.exists():
            try:
                tmp_path.unlink()
            except OSError:
                pass


def _convert_one(item: tuple[str, str, str]) -> dict:
    name, spv_path, stage = item
    import spv
    import shaderc_msl as S

    if stage == "gs":
        return {"name": name, "stage": stage, "status": "unsupported_gs", "error": "no Metal geometry stage"}
    t0 = time.monotonic()
    try:
        words = spv.load(spv_path)
        w2, passes, extra = S.prepare(words, stage, {"vs_route": "lane"})
        blob = spv.to_bytes(w2)
        key = hashlib.sha256(
            json.dumps(
                {"spv": hashlib.sha256(blob).hexdigest(), "recipe": S.RECIPE, "passes": passes, "extra": extra},
                sort_keys=True,
            ).encode()
        ).hexdigest()
        cas_sub = _WORKER_CFG["cas_dir"] / key[:2]
        cas_sub.mkdir(parents=True, exist_ok=True)
        msl_dst = cas_sub / f"{key}.msl"
        plan_dst = cas_sub / f"{key}.plan.json"
        if msl_dst.exists() and plan_dst.exists():
            plan = json.loads(plan_dst.read_text(encoding="utf-8"))
            return {
                "name": name,
                "stage": stage,
                "status": "ok",
                "key": key,
                "plan": plan,
                "passes": passes,
                "cross_extra": extra,
                "cached": True,
                "wall_s": round(time.monotonic() - t0, 3),
            }
        tmp_base = _WORKER_CFG["tmp"] / key[:16]
        tmp_spv = str(tmp_base) + ".spv"
        tmp_msl = str(tmp_base) + ".msl"
        spv.save(w2, tmp_spv)
        cmd = [
            _WORKER_CFG["spirv_cross"],
            tmp_spv,
            *S.RECIPE["cross"],
            "--msl-version",
            str(S.RECIPE["msl_version"]),
            *extra,
            "--output",
            tmp_msl,
        ]
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        if res.returncode != 0:
            err = (res.stderr or res.stdout or f"rc={res.returncode}").strip().replace("\n", " ")[:220]
            return {"name": name, "stage": stage, "status": "spirv_cross_error", "error": err}
        msl = Path(tmp_msl).read_text(encoding="utf-8")
        fixed, _ = S.msl_fixups(msl, passes)
        if fixed is not None:
            msl = fixed
        plan = S.msl_plan(msl)
        if not plan.get("entry"):
            return {"name": name, "stage": stage, "status": "no_entry", "error": "main0 entry not found"}
        # Atomic publish with PID-scoped temp name + Windows race-safe content-addressed replace
        pid = os.getpid()
        part = msl_dst.with_name(f"{key}.{pid}.msl.tmp")
        part.write_text(msl, encoding="utf-8", newline="\n")
        _publish_cas(part, msl_dst)
        # Drop large main0_in string before saving compact cached plan
        compact_plan = {k: v for k, v in plan.items() if k != "features"}
        plan_part = plan_dst.with_name(f"{key}.{pid}.plan.tmp")
        plan_part.write_text(json.dumps(compact_plan), encoding="utf-8")
        _publish_cas(plan_part, plan_dst)
        for p in (tmp_spv, tmp_msl):
            try:
                os.remove(p)
            except OSError:
                pass
        return {
            "name": name,
            "stage": stage,
            "status": "ok",
            "key": key,
            "plan": compact_plan,
            "passes": passes,
            "cross_extra": extra,
            "cached": False,
            "wall_s": round(time.monotonic() - t0, 3),
        }
    except Exception as exc:  # noqa: BLE001
        return {"name": name, "stage": stage, "status": "error", "error": repr(exc)[:220]}


MANIFEST_COLUMNS = (
    "# name key stage entry metallib push tables(binding:buffer) vertex_as_kernel passes "
    "descriptor_arrays(binding:buffer) mesh_route(hw|split64|mesh_as_compute|unresolved) "
    "split_metallib split_object_metallib split_chunks split_vmax split_pmax split_push split_tables "
    "msc_cs_metallib msc_vs_metallib msc_cs_push msc_vs_push msc_cs_tables msc_vs_tables "
    "msc_layout(slot_bytes,vertices,vertex_stride,primitives,primitive_stride,max_vertices,max_primitives,"
    "address_dword,push_bytes,local_x) msc_params(loc:offset;...) cs_route(x_buf_device|-) x_buf_words\n"
)


def _discrete_of(plan: dict) -> dict:
    if plan.get("discrete") is not None:
        return {int(k): v for k, v in plan["discrete"].items()}
    out = {}
    for b in plan.get("other_buffers", []):
        m = re.search(r"\bspvDescriptorSet(\d+)Binding0\b", b["param"])
        if m:
            out[int(m.group(1))] = b["index"]
    return out


def _tables_of(sets: dict | None) -> str:
    return ",".join(f"{int(s) - 1}:{i}" for s, i in sorted((sets or {}).items(), key=lambda kv: int(kv[0]))) or "-"


def write_manifest(
    out_dir: Path,
    results: list[dict],
) -> tuple[int, dict]:
    ok_entries = {}
    counts: collections.Counter[str] = collections.Counter()
    fail_samples: dict[str, str] = {}
    for r in results:
        st = f"{r['stage']}:{r['status']}"
        counts[st] += 1
        if r["status"] == "ok":
            plan = r.get("plan") or {}
            ok_entries[r["name"]] = {
                "key": r["key"],
                "stage": r["stage"],
                "metallib": f"cas/{r['key'][:2]}/{r['key']}.metallib",
                "entry": plan.get("entry"),
                "sets": plan.get("sets"),
                "push": plan.get("push"),
                "passes": [p["pass"] for p in r.get("passes", [])],
                "descriptor_arrays": _discrete_of(plan),
                "mesh_route": "hw" if r["stage"] == "ms" else None,
                "vertex_as_kernel": "--msl-vertex-for-tessellation" in r.get("cross_extra", []),
            }
        elif st not in fail_samples:
            fail_samples[st] = f"{r['name']}: {r.get('error', '')}"

    manifest_path = out_dir / "manifest.tsv"
    part = manifest_path.with_suffix(".tsv.tmp")
    with open(part, "w", encoding="utf-8", newline="\n") as f:
        f.write("# shaderc_msl manifest v3 root=.\n")
        f.write(MANIFEST_COLUMNS)
        for name in sorted(ok_entries):
            if "\t" in name or "\n" in name:
                continue
            m = ok_entries[name]
            desc_arr = ",".join(
                f"{int(k) - 1}:{v}" for k, v in sorted(m["descriptor_arrays"].items(), key=lambda kv: int(kv[0]))
            ) or "-"
            row = [
                name,
                m["key"],
                m["stage"],
                m["entry"] or "-",
                m["metallib"],
                str(m["push"]) if m["push"] is not None else "-",
                _tables_of(m.get("sets")),
                "1" if m["vertex_as_kernel"] else "0",
                ",".join(m["passes"]) or "-",
                desc_arr,
                m["mesh_route"] or "-",
                *(["-"] * 15),
                "-",
                "-",
                "-",
            ]
            f.write("\t".join(row) + "\n")
    os.replace(part, manifest_path)

    # Clean cached *.plan.json files so Wi-Fi Sync only transfers manifest.tsv, index.json, and .msl files.
    for pf in (out_dir / "cas").rglob("*.plan.json"):
        try:
            pf.unlink()
        except OSError:
            pass
    return len(ok_entries), {"counts": dict(sorted(counts.items())), "sample_errors": fail_samples}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dxbc-dir", type=Path, required=True, help="Directory with carved *.dxbc files from shaders.rpf")
    ap.add_argument("--exe", type=Path, default=None, help="Optional game_scarlett_master.exe (read-only) for inline DXBCs")
    ap.add_argument("--out", type=Path, required=True, help="Output directory for built iOS shader pack")
    ap.add_argument("--work", type=Path, required=True, help="Scratch workspace outside the git repo")
    ap.add_argument("--translator-tools", type=Path, required=True)
    ap.add_argument("--shaderc-tools", type=Path, required=True)
    ap.add_argument("--spirv-bin", type=Path, required=True, help="Folder containing spirv-as.exe and spirv-cross.exe")
    ap.add_argument("--profile", choices=("menu", "expanded", "all"), default="menu")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 4) - 1))
    args = ap.parse_args()

    t_all = time.monotonic()
    out_dir = args.out.resolve()
    work_dir = args.work.resolve()
    tools = args.translator_tools.resolve()
    shaderc_tools = args.shaderc_tools.resolve()
    spirv_bin = args.spirv_bin.resolve()
    spirv_cross = str(spirv_bin / ("spirv-cross.exe" if os.name == "nt" else "spirv-cross"))

    env = os.environ.copy()
    env["PATH"] = f"{spirv_bin}{os.pathsep}{env.get('PATH', '')}"
    env["PYTHONUTF8"] = "1"

    # Stage 1: link selected carved DXBCs + filtered carve index.json into work/main_dxbc
    main_dxbc = work_dir / "main_dxbc"
    if main_dxbc.exists():
        shutil.rmtree(main_dxbc)
    main_dxbc.mkdir(parents=True)
    selected = select_names(args.dxbc_dir, args.profile)
    selected_set = set(selected)
    print(f"[shaders] profile={args.profile}: selected {len(selected)} shaders from {args.dxbc_dir}", flush=True)
    for name in selected:
        copy_or_link(args.dxbc_dir / f"{name}.dxbc", main_dxbc / f"{name}.dxbc")
    src_carve_index = args.dxbc_dir / "index.json"
    carve_index_args: list[str] = []
    if src_carve_index.is_file():
        all_rows = json.loads(src_carve_index.read_text(encoding="utf-8"))
        if isinstance(all_rows, list):
            filtered = [r for r in all_rows if Path(r.get("file", "")).stem in selected_set or r.get("name") in selected_set]
            out_idx = main_dxbc / "index.json"
            out_idx.write_text(json.dumps(filtered), encoding="utf-8")
            carve_index_args = ["--carve-index", str(out_idx)]
            print(f"[shaders] filtered carve index.json: {len(filtered)} rows", flush=True)

    # Stage 2: unpack + pure-Python disassemble + translate to SPIR-V
    run_step([sys.executable, "-I", str(tools / "fssm_unpack.py"), str(main_dxbc), *carve_index_args], env, "fssm_unpack (main)")
    run_step(
        [
            sys.executable,
            "-I",
            str(tools / "shader_disasm.py"),
            str(main_dxbc / "fssm"),
            "--unpack-index",
            str(main_dxbc / "fssm_index.json"),
            "--out",
            str(main_dxbc / "disasm"),
            "--backend",
            "python",
            "--mcpu",
            "gfx1013",
            "--jobs",
            str(args.jobs),
        ],
        env,
        "shader_disasm python (main)",
    )
    main_spv = work_dir / "main_spv"
    if main_spv.exists():
        shutil.rmtree(main_spv)
    main_index = run_rdna2spirv_parallel(main_dxbc / "disasm", main_spv, tools, args.jobs, env, [])

    # Optional Stage 2b: inline DXBC containers inside game_scarlett_master.exe
    exe_index = {}
    exe_spv = work_dir / "exe_spv"
    if args.exe and args.exe.is_file():
        exe_dxbc = work_dir / "exe_dxbc"
        if exe_dxbc.exists():
            shutil.rmtree(exe_dxbc)
        exe_dxbc.mkdir(parents=True)
        run_step(
            [sys.executable, "-I", str(tools / "pe_shader_containers.py"), str(args.exe), "--extract", str(exe_dxbc)],
            env,
            "pe_shader_containers (exe)",
        )
        if any(exe_dxbc.glob("*.dxbc")):
            run_step(
                [
                    sys.executable,
                    "-I",
                    str(tools / "fssm_unpack.py"),
                    str(exe_dxbc),
                    "--carve-index",
                    str(exe_dxbc / "index.json"),
                ],
                env,
                "fssm_unpack (exe)",
            )
            run_step(
                [
                    sys.executable,
                    "-I",
                    str(tools / "shader_disasm.py"),
                    str(exe_dxbc / "fssm"),
                    "--unpack-index",
                    str(exe_dxbc / "fssm_index.json"),
                    "--out",
                    str(exe_dxbc / "disasm"),
                    "--backend",
                    "python",
                    "--mcpu",
                    "gfx1013",
                    "--jobs",
                    str(min(4, args.jobs)),
                ],
                env,
                "shader_disasm python (exe)",
            )
            if exe_spv.exists():
                shutil.rmtree(exe_spv)
            exe_index = run_rdna2spirv_parallel(exe_dxbc / "disasm", exe_spv, tools, min(4, args.jobs), env, [])

    # Stage 3: publish ShaderLibrary index.json files
    spirv_out = out_dir / "spirv"
    if out_dir.exists():
        shutil.rmtree(out_dir)
    spirv_out.mkdir(parents=True)
    (spirv_out / "index.json").write_text(json.dumps(main_index, sort_keys=True), encoding="utf-8", newline="\n")
    if exe_index:
        exe_out = spirv_out / "exe"
        exe_out.mkdir(parents=True)
        (exe_out / "index.json").write_text(json.dumps(exe_index, sort_keys=True), encoding="utf-8", newline="\n")

    # Stage 4: split_bindings + spirv-cross -> cas/<k[:2]>/<k>.msl
    items: list[tuple[str, str, str]] = []
    for name, meta in sorted(main_index.items()):
        p = main_spv / f"{name}.spv"
        if p.is_file():
            items.append((name, str(p), meta.get("stage", "")))
    for name, meta in sorted(exe_index.items()):
        p = exe_spv / f"{name}.spv"
        if p.is_file():
            items.append((f"exe/{name}", str(p), meta.get("stage", "")))

    cas_dir = out_dir / "cas"
    cas_dir.mkdir(parents=True)
    cross_tmp = work_dir / "cross_tmp"
    cross_tmp.mkdir(parents=True, exist_ok=True)
    results: list[dict] = []
    t_cross = time.monotonic()
    print(f"[shaders] spirv-cross -> MSL ({len(items)} modules, {args.jobs} jobs)...", flush=True)
    with cf.ProcessPoolExecutor(
        max_workers=args.jobs,
        initializer=_init_cross_worker,
        initargs=(str(shaderc_tools), spirv_cross, str(cas_dir), str(cross_tmp)),
    ) as ex:
        for i, r in enumerate(ex.map(_convert_one, items), 1):
            results.append(r)
            if i % 250 == 0 or i == len(items):
                print(f"  spirv-cross {i}/{len(items)} ({time.monotonic() - t_cross:.1f}s)", flush=True)

    ok_count, stats = write_manifest(out_dir, results)
    msl_files = list(cas_dir.rglob("*.msl"))
    total_mb = sum(p.stat().st_size for p in msl_files) / (1024 * 1024)
    summary = {
        "profile": args.profile,
        "selected_dxbc": len(selected),
        "main_spirv": len(main_index),
        "exe_spirv": len(exe_index),
        "manifest_ok": ok_count,
        "unique_msl_files": len(msl_files),
        "msl_total_mb": round(total_mb, 2),
        "elapsed_s": round(time.monotonic() - t_all, 1),
        **stats,
    }
    (work_dir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2), flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
