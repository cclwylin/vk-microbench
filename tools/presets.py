#!/usr/bin/env python3
"""Run a catalog of fixed simulator workloads and check the manifests."""

import argparse
import json
from pathlib import Path
import shlex
import subprocess
import sys


def main(suite, first, last, description):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--bin", default="./build/vk-microbench")
    parser.add_argument("--out", type=Path, default=Path("captures-" + suite))
    parser.add_argument("--id", type=int, choices=range(first, last+1), action="append",
                        help="repeat to select multiple topics")
    if suite == "p3":
        parser.add_argument("--offsets-dir", type=Path,
                            help="read per-case byte offsets from NAME.txt for topics 50 and 51")
    if suite == "p1":
        parser.add_argument("--wave-size", type=int, choices=(4, 8, 16, 32, 64), default=32,
                            help="logical lane group for divergence and atomic presets")
    parser.add_argument("--device", type=int)
    parser.add_argument("--run", action="store_true", help="execute instead of listing commands")
    parser.add_argument("--verify", action="store_true", help="check outputs after each workload")
    parser.add_argument("--require-all", action="store_true", help="treat unsupported cases as failures")
    opts = parser.parse_args()
    names = subprocess.check_output([opts.bin, "--list-" + suite], text=True).splitlines()
    if not names or len(names) != len(set(names)):
        parser.error(f"missing or duplicate {suite} names")
    if opts.run:
        opts.out.mkdir(parents=True, exist_ok=True)
    skipped = []
    passed = 0
    for name in names:
        topic = int(name[:2])
        if opts.id and topic not in opts.id:
            continue
        path = opts.out / (name + ".json")
        cmd = [opts.bin, "--test", suite, "--op", name, "--json", str(path)]
        if suite == "p3" and topic in (50, 51) and opts.offsets_dir is not None:
            cmd += ["--offsets", str(opts.offsets_dir / (name + ".txt"))]
        if topic in (14, 19):
            cmd += ["--wave-size", str(opts.wave_size)]
        if opts.device is not None:
            cmd += ["--device", str(opts.device)]
        if opts.verify:
            cmd.append("--verify")
        print(shlex.join(cmd), flush=True)
        if not opts.run:
            continue
        if path.exists():
            parser.error(f"{path} already exists, use a fresh --out directory")
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if any(tag in proc.stdout for tag in ("Validation Error", "VUID-", "SYNC-HAZARD")):
            raise SystemExit(f"{name} validation failed\n{proc.stdout}")
        if proc.returncode == 77:
            print(proc.stdout, file=sys.stderr)
            skipped.append(name)
            continue
        if proc.returncode != 0:
            raise SystemExit(f"{name} failed\n{proc.stdout}")
        record = json.loads(path.read_text(encoding="utf-8"))
        if (record["test"] != suite or record["results"] != [] or record["op"] != name
                or record["topic"] != topic or record["mode"] != "trace"
                or record["verified"] is not (True if opts.verify else None)):
            raise SystemExit(f"{name} invalid manifest")
        passed += 1
    if opts.run:
        print(f"{suite.upper()} passed {passed}, skipped {len(skipped)}", file=sys.stderr)
        if not passed or (skipped and opts.require_all):
            raise SystemExit(1)
