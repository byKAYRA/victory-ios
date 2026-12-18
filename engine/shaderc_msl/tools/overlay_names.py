#!/usr/bin/env python3
"""Overlay bookkeeping for the defaults manifest (d3d12_metal/tools/default_overlays.txt) and tools/setup.sh.

  overlay_names.py resolve WORK NAMES_FILE [--stages ps,cs] WORK/plan.json of NAMES resolved through the defaults
                                                            manifest's overlays (in order) and the store, one job per
                                                            library of the given stages
  overlay_names.py stack WORK OVERLAY... [--stages ps,cs]   WORK/plan.json (wired2_rebuild / rehash_world layout) of the
                                                            OVERLAYs' rows, the first listed winning a name, with one
                                                            job per library of the given stages
  overlay_names.py restrict WORK NAMES_FILE                 keep only those names' rows and jobs in WORK/plan.json
  overlay_names.py merge OUT IN...                          one overlay of the INs, the first listed winning a name;
                                                            library paths rewritten for OUT's place
  overlay_names.py check [MANIFEST]                         every path the defaults manifest names: exists or MISSING
                                                            (exit 1 when an overlay or tier is missing)
"""
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(PORT, "d3d12_metal", "tools"))
import rehash_world as RW  # noqa: E402


def rows_of(path):
    root = RW.manifest_root(path)
    for line in open(path):
        if (line.startswith("#") and "\t" not in line) or not line.strip():
            continue
        yield root, line.rstrip("\n").split("\t")


def stack(work, overlays, stages):
    os.makedirs(work, exist_ok=True)
    keep = set(stages.split(",")) if stages else None
    rows, jobs, skipped = {}, {}, set()
    for ov in overlays:
        ov = os.path.abspath(ov)
        for root, f in rows_of(ov):
            if f[0] in rows or f[0] in skipped:
                continue
            if keep and f[2] not in keep:
                skipped.add(f[0])
                continue
            rows[f[0]] = {"manifest": ov, "root": root, "row": f}
            for c in RW.LIB_COLS:
                if c < len(f) and f[c] not in ("-", ""):
                    lib = os.path.normpath(os.path.join(root, f[c]))
                    jobs.setdefault(lib, {"lib": lib, "stage": f[2], "names": []})["names"].append(f[0])
    p = {"names": len(rows), "resolved": len(rows), "unresolved": [], "rows": rows, "jobs": list(jobs.values())}
    json.dump(p, open(os.path.join(work, "plan.json"), "w"))
    print("stack: %d rows, %d libraries (stages %s)" % (len(rows), len(jobs), stages or "all"))


def resolve(work, names_file, stages):
    want = [l.rstrip("\n") for l in open(names_file) if l.strip()]
    overlays = [o if os.path.isabs(o) else os.path.join(PORT, o) for o in RW.DEFAULT_OVERLAYS]
    stack(work, [o for o in overlays if os.path.exists(o)] + [RW.MAIN], stages)
    p = json.load(open(os.path.join(work, "plan.json")))
    p["overlays"] = RW.DEFAULT_OVERLAYS
    json.dump(p, open(os.path.join(work, "plan.json"), "w"))
    tmp = os.path.join(work, "names.txt")
    open(tmp, "w").write("\n".join(want) + "\n")
    return restrict(work, tmp)


def restrict(work, names_file):
    want = {l.rstrip("\n") for l in open(names_file) if l.strip()}
    path = os.path.join(work, "plan.json")
    p = json.load(open(path))
    p["rows"] = {n: w for n, w in p["rows"].items() if n in want}
    jobs = []
    for j in p["jobs"]:
        j["names"] = [n for n in j["names"] if n in want]
        if j["names"]:
            jobs.append(j)
    p["jobs"] = jobs
    missing = sorted(want - set(p["rows"]))
    p["unresolved"] = missing
    json.dump(p, open(path, "w"))
    print("restrict: %d rows, %d libraries; %d names not in the plan" % (len(p["rows"]), len(jobs), len(missing)))
    for n in missing[:10]:
        print("  not in the plan: " + n)
    return 0


def merge(out, inputs):
    out = os.path.abspath(out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    store = RW.manifest_root(RW.MAIN)
    with open(RW.MAIN) as f:
        f.readline()
        cols = f.readline()
    seen, lines = set(), []
    for src in inputs:
        for root, f in rows_of(os.path.abspath(src)):
            if f[0] in seen:
                continue
            seen.add(f[0])
            for c in RW.LIB_COLS:
                if c < len(f) and f[c] not in ("-", ""):
                    f[c] = os.path.relpath(os.path.normpath(os.path.join(root, f[c])), store)
            lines.append("\t".join(f) + "\n")
    with open(out + ".part", "w") as o:
        o.write("# shaderc_msl manifest v3 root=%s\n" % os.path.relpath(store, os.path.dirname(out)))
        o.write(cols)
        o.writelines(sorted(lines))
    os.replace(out + ".part", out)
    print("merge: %d rows -> %s" % (len(lines), out))


def check(manifest):
    """Every overlay and the first tier are needed; a later tier only adds pipelines of newer overlays to a workspace
    whose first tier predates them (tools/setup.sh builds the first tier with every overlay); fmix32-* are optional
    (without them the table hashes with fnv1a), but the overlay and its tier go together."""
    d = RW.read_defaults(manifest)
    bad = 0
    for kw in ("overlay", "tier", "fmix32-overlay", "fmix32-tier"):
        for i, p in enumerate(d[kw]):
            full = p if os.path.isabs(p) else os.path.join(PORT, p)
            ok = os.path.isdir(full) if kw.endswith("tier") else os.path.isfile(full)
            need = kw == "overlay" or (kw == "tier" and i == 0)
            print("  %-8s %-14s %s" % ("ok" if ok else "MISSING" if need else "absent", kw, p))
            bad += int(need and not ok)
    fo = [os.path.isfile(p if os.path.isabs(p) else os.path.join(PORT, p)) for p in d["fmix32-overlay"]]
    ft = [os.path.isdir(p if os.path.isabs(p) else os.path.join(PORT, p)) for p in d["fmix32-tier"]]
    if any(fo) and not all(ft):
        print("  MISSING  the fmix32 tier of an fmix32 overlay that exists (its pipelines would compile at first use)")
        bad += 1
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["resolve", "stack", "restrict", "merge", "check"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--stages", default="")
    a = ap.parse_args()
    if a.cmd == "resolve":
        return resolve(a.args[0], a.args[1], a.stages)
    if a.cmd == "stack":
        return stack(a.args[0], a.args[1:], a.stages)
    if a.cmd == "restrict":
        return restrict(a.args[0], a.args[1])
    if a.cmd == "merge":
        return merge(a.args[0], a.args[1:])
    return check(a.args[0] if a.args else RW.DEFAULTS)


if __name__ == "__main__":
    sys.exit(main() or 0)
