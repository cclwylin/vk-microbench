#!/usr/bin/env python3
"""List or execute fixed P1 workloads without querying GPU timestamps."""

import argparse
import json
from pathlib import Path
import shlex
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", default="./build/vk-microbench")
    parser.add_argument("--out", type=Path, default=Path("captures-p1"))
    parser.add_argument("--id", type=int, choices=range(11, 30), action="append",
                        help="repeat to select multiple topics")
    parser.add_argument("--wave-size", type=int, choices=(4, 8, 16, 32, 64), default=32,
                        help="logical lane group for divergence and atomic presets")
    parser.add_argument("--device", type=int)
    parser.add_argument("--run", action="store_true", help="execute instead of listing commands")
    parser.add_argument("--verify", action="store_true", help="check outputs after each workload")
    parser.add_argument("--require-all", action="store_true", help="treat unsupported cases as failures")
    opts = parser.parse_args()
    names = subprocess.check_output([opts.bin, "--list-p1"], text=True).splitlines()
    if not names or len(names) != len(set(names)):
        parser.error("missing or duplicate P1 names")
    if opts.run:
        opts.out.mkdir(parents=True, exist_ok=True)
    skipped = []
    passed = 0
    for name in names:
        topic = int(name[:2])
        if opts.id and topic not in opts.id:
            continue
        path = opts.out / (name + ".json")
        cmd = [opts.bin, "--test", "p1", "--op", name, "--json", str(path)]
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
        if (record["op"] != name or record["topic"] != topic or record["mode"] != "trace"
                or record["verified"] is not (True if opts.verify else None)):
            raise SystemExit(f"{name} invalid manifest")
        passed += 1
    if opts.run:
        print(f"P1 passed {passed}, skipped {len(skipped)}", file=sys.stderr)
        if not passed or (skipped and opts.require_all):
            raise SystemExit(1)


if __name__ == "__main__":
    main()
