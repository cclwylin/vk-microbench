#!/usr/bin/env python3
"""Run a catalog of fixed simulator workloads and check the manifests."""

import argparse
import json
import math
from pathlib import Path
import shlex
import subprocess
import sys

if __package__:
    from .captures import check_manifest, unique_keys
else:
    from captures import check_manifest, unique_keys


# One small representative per selected topic, in catalog order.
SMOKE = {int(name[:2]): name for name in (
    "01-after-trace", "06-fma-16-c1", "08-chase-4k", "09-copy-r1", "10-base-1",
    "14-half", "19-ssbo-group",
    "32-read-vs", "39-clear-single-1x-store",
    "44-draw-generated", "46-shuffle-1",
    "58-vs-d1-event", "64-lane-discard",
    "78-64-halve", "85-16-instance",
    "89-512tris", "95-query",
)}


def timeout_seconds(value):
    seconds = float(value)
    if not math.isfinite(seconds) or seconds <= 0:
        raise argparse.ArgumentTypeError("must be a positive finite number of seconds")
    return seconds


def add_options(parser, suite, first, last):
    parser.add_argument("--bin", default="./build/vk-microbench")
    default_out = "captures" if suite == "p0" else "captures-" + suite
    parser.add_argument("--out", type=Path, default=Path(default_out))
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--id", type=int, choices=range(first, last+1), action="append",
                           help="repeat to select multiple topics, overriding the default smoke topics")
    selection.add_argument("--case", metavar="NAME", action="append",
                           help="select a single exact case ID from the current catalog (full profile only)")
    parser.add_argument("--profile", choices=("smoke", "trace", "full"), default="full",
                        help="small subset, first case per topic, or all cases (default)")
    parser.add_argument("--timeout", type=timeout_seconds, metavar="SECONDS",
                        help="time limit per executed case (default: unlimited)")
    parser.add_argument("--strict-validation", action="store_true",
                        help="also fail on validation layer warnings (enable the layer separately)")
    parser.add_argument("--device", type=int)
    parser.add_argument("--run", action="store_true", help="execute instead of listing commands")
    parser.add_argument("--verify", action="store_true", help="check outputs where supported")
    parser.add_argument("--require-all", action="store_true", help="treat unsupported cases as failures")


def selected_cases(opts, cases):
    if opts.case is not None:
        if len(opts.case) != 1:
            raise SystemExit("specify --case only once")
        if opts.profile != "full":
            raise SystemExit("--case requires --profile full")
        name = opts.case[0]
        for case in cases:
            if case[0] == name:
                yield case
                return
        raise SystemExit(f"unknown --case {name!r} in the selected catalog")

    smoke = opts.profile == "smoke"
    topics = opts.id or (SMOKE if smoke else None)
    selected = set()
    for name, flags, can_verify in cases:
        topic = int(name[:2])
        if topics and topic not in topics:
            continue
        if smoke and name != SMOKE.get(topic, name):
            continue
        if opts.profile != "full" and topic in selected:
            continue
        selected.add(topic)
        yield name, flags, can_verify


def validation_failed(output, strict):
    for line in output.lower().splitlines():
        if any(tag in line for tag in ("validation error", "vuid-", "sync-hazard", "[error")):
            return True
        # The loader logs VK_INSTANCE_LAYERS activation as a warning.
        if strict and "warning" in line and "[loader message]" not in line:
            if "validation" in line or "[warning" in line or "performance warning" in line:
                return True
    return False


def execute(suite, opts, name, cmd, path, verify):
    try:
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, errors="replace", timeout=opts.timeout)
    except subprocess.TimeoutExpired:
        raise SystemExit(f"{name} timed out after {opts.timeout:g} seconds")
    except (OSError, OverflowError) as exc:
        raise SystemExit(f"{name} failed: {exc}")

    if validation_failed(proc.stdout, opts.strict_validation):
        raise SystemExit(f"{name} validation failed\n{proc.stdout}")
    if proc.returncode == 77:
        print(proc.stdout, file=sys.stderr)
        return False
    if proc.returncode:
        raise SystemExit(f"{name} failed (exit {proc.returncode})\n{proc.stdout}")
    try:
        record = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_keys)
        check_manifest(path, record)
    except (OSError, ValueError) as exc:
        raise SystemExit(f"{name} invalid manifest: {exc}")
    if not isinstance(record, dict) or record.get("case_id") != name:
        raise SystemExit(f"{name} invalid manifest: expected matching case_id")
    if verify and record.get("verified") is not True:
        raise SystemExit(f"{name} did not verify its output")
    test = cmd[cmd.index("--test") + 1]
    mode = cmd[cmd.index("--overlap-mode") + 1] if test == "overlap" else "trace"
    rows = record.get("results")
    if (record.get("test") != test or record.get("mode") != mode or "verified" not in record
            or record["verified"] is not (True if verify else None)
            or any(type(record.get(key)) is not int
                   for key in ("workload_submit", "workload_submits", "submit_count"))
            or (suite != "p0" and (record.get("op") != name or record.get("topic") != int(name[:2])))
            or (test != "pixel" and rows != [])
            or (test == "pixel" and (not rows or len(rows) != 1 or rows[0].get("test") != "pixel"))):
        raise SystemExit(f"{name} invalid manifest")
    return True


def run_cases(suite, opts, cases):
    selected = list(selected_cases(opts, cases))
    if opts.run:
        try:
            opts.out.mkdir(parents=True, exist_ok=True)
        except OSError as exc:
            raise SystemExit(f"cannot create output directory: {exc}")
    skipped = passed = 0
    for name, flags, can_verify in selected:
        topic = int(name[:2])
        path = opts.out / (name + ".json")
        cmd = [opts.bin, *flags, "--json", str(path)]
        if suite == "p3" and topic in (50, 51) and opts.offsets_dir is not None:
            cmd += ["--offsets", str(opts.offsets_dir / (name + ".txt"))]
        if topic in (14, 19):
            cmd += ["--wave-size", str(opts.wave_size)]
        if opts.device is not None:
            cmd += ["--device", str(opts.device)]
        verify = can_verify and opts.verify
        if verify:
            cmd.append("--verify")
        cmd += ["--case-id", name]
        print(shlex.join(cmd), flush=True)
        if not opts.run:
            continue
        if path.exists() or path.is_symlink():
            raise SystemExit(f"{path} already exists, use a fresh --out directory")
        success = False
        try:
            success = execute(suite, opts, name, cmd, path, verify)
        finally:
            if not success:
                try:
                    path.unlink(missing_ok=True)
                except OSError as exc:
                    print(f"cannot remove incomplete manifest: {exc}", file=sys.stderr)
        if success:
            passed += 1
        else:
            skipped += 1
    if opts.run:
        print(f"{suite.upper()} passed {passed}, skipped {skipped}", file=sys.stderr)
        if not passed or (skipped and opts.require_all):
            raise SystemExit(1)


def boundary_names(suite, opts):
    # Optional parameter sweeps stay outside the fixed --list-pN catalogs.
    if suite == "p1":
        for n in range(opts.wave_size + 1):
            yield f"14-prefix-{n}"
        for n in range(34):
            yield f"18-stride{n}"
        for memory in ("ssbo", "shared"):
            for n in range(1, 65):
                yield f"19-{memory}-fan-{n}"
    elif suite == "p2":
        for passes in (1, 4, 16, 64):
            for path in ("renderpass", "dynamic", "dynamic-khr"):
                yield f"39-{path}-{passes}"


def main(suite, first, last, description):
    parser = argparse.ArgumentParser(description=description)
    add_options(parser, suite, first, last)
    boundary_ids = {"p1": (14, 18, 19), "p2": (39,)}.get(suite)
    if boundary_ids:
        topics = ", ".join(map(str, boundary_ids))
        parser.add_argument("--boundaries", action="store_true",
                            help=f"sweep optional parameters for topics {topics} (full profile only)")
    if suite == "p3":
        parser.add_argument("--offsets-dir", type=Path,
                            help="read per-case byte offsets from NAME.txt for topics 50 and 51")
    if suite == "p1":
        parser.add_argument("--wave-size", type=int, choices=(4, 8, 16, 32, 64), default=32,
                            help="logical lane group for divergence and atomic presets")
    opts = parser.parse_args()
    if boundary_ids and opts.boundaries:
        if opts.profile != "full":
            parser.error("--boundaries requires --profile full")
        if opts.id and not set(opts.id).issubset(boundary_ids):
            parser.error(f"--boundaries accepts only these topic IDs: {topics}")
        names = list(boundary_names(suite, opts))
    else:
        try:
            names = subprocess.check_output([opts.bin, "--list-" + suite], text=True).splitlines()
        except (OSError, subprocess.CalledProcessError) as exc:
            parser.error(f"cannot list {suite} cases: {exc}")
    if (not names or len(names) != len(set(names)) or
            any(not name[:2].isdecimal() or not first <= int(name[:2]) <= last for name in names)):
        parser.error(f"missing, invalid or duplicate {suite} names")
    run_cases(suite, opts, ((name, ["--test", suite, "--op", name], True) for name in names))
