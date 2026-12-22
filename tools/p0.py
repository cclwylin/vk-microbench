#!/usr/bin/env python3
"""Print or execute the P0 capture matrix. One process and one JSON per case."""

import argparse
import itertools
import json
from pathlib import Path
import shlex
import subprocess


def cases(max_kib=16384):
    """Yield stable names, CLI arguments and whether CPU verification is supported."""
    def case(name, test, verify=False, **options):
        args = ["--test", test]
        for key, value in options.items():
            args.append("--" + key.replace("_", "-"))
            if value is not True:
                args.append(str(value))
        return name, args, verify

    for order, mode in itertools.product(("after", "before"), ("trace", "serial")):
        yield case(f"01-{order}-{mode}", "overlap", frames=4, iterations=32,
                   cs_order=order, overlap_mode=mode)
    # The 4-frame, 32-iteration center point is already in 01.
    for (frames, iters), mode in itertools.product(((2, 32), (8, 32), (4, 8), (4, 128)),
                                                    ("trace", "serial")):
        yield case(f"02-f{frames}-i{iters}-{mode}", "overlap", frames=frames,
                   iterations=iters, cs_order="after", overlap_mode=mode)

    for op in ("empty", "draw-zero", "draw-min", "dispatch-zero", "dispatch-min"):
        for n in (1, 16, 256):
            yield case(f"03-{op}-{n}", "command", op == "dispatch-min", op=op, commands=n)
    for op, n in itertools.product(("draw-split", "dispatch-split"), (1, 4, 16)):
        yield case(f"04-{op}-{n}", "command", op == "dispatch-split", op=op, commands=n)

    for stage, iters in itertools.product(("vs", "ps", "cs"), (8, 32, 128)):
        yield case(f"05-{stage}-{iters}", "stage", stage == "cs", op=stage, iterations=iters)
    for iters, chains in itertools.product((16, 64, 256), (1, 2, 4, 8)):
        yield case(f"06-fma-{iters}-c{chains}", "fma", True, iterations=iters, chains=chains)
    for local in (32, 64, 128, 256):
        yield case(f"07-local-{local}", "stage", True, op="cs",
                   groups=4096 // local, local_size=local, iterations=32)
    for groups in (1, 16, 256):
        yield case(f"07-groups-{groups}", "stage", True, op="cs",
                   groups=groups, local_size=64, iterations=32)

    kib = 4
    while kib <= max_kib:
        yield case(f"08-chase-{kib}k", "memory", True, op="chase", kib=kib)
        kib *= 2
    for op, requests in itertools.product(("read", "write", "copy"), (1, 4, 16)):
        yield case(f"09-{op}-r{requests}", "memory", True, op=op,
                   kib=max_kib, requests=requests, local_size=64)
    for layers in (1, 4, 16):
        for variant, flags in (("base", {}), ("depth", {"depth": "on"}),
                               ("blend", {"blend": "on"}), ("msaa", {"msaa": 4})):
            yield case(f"10-{variant}-{layers}", "pixel", no_sweep=True, fixed_passes=1,
                       width=256, height=256, layers=layers, **flags)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", default="./build/vk-microbench")
    parser.add_argument("--out", type=Path, default=Path("captures"))
    parser.add_argument("--id", type=int, choices=range(1, 11), action="append",
                        help="plan ID 1 to 10, repeat to select several")
    parser.add_argument("--max-kib", type=int, default=16384,
                        help="08 upper working set and 09 buffer size, power of two")
    parser.add_argument("--run", action="store_true", help="execute instead of printing")
    parser.add_argument("--verify", action="store_true", help="add compute readback where applicable")
    args = parser.parse_args()
    if not 4 <= args.max_kib <= 131072 or args.max_kib & (args.max_kib - 1):
        parser.error("--max-kib must be a power of two from 4 to 131072")
    if args.run:
        args.out.mkdir(parents=True, exist_ok=True)
    for name, flags, can_verify in cases(args.max_kib):
        if args.id and int(name[:2]) not in args.id:
            continue
        path = args.out / (name + ".json")
        cmd = [args.bin, *flags, "--json", str(path)]
        if can_verify and args.verify:
            cmd.append("--verify")
        print(shlex.join(cmd), flush=True)
        if args.run:
            proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if proc.returncode or any(tag in proc.stdout for tag in ("Validation Error", "VUID-", "SYNC-HAZARD")):
                raise SystemExit(f"{name} failed\n{proc.stdout}")
            record = json.loads(path.read_text(encoding="utf-8"))
            if can_verify and args.verify and record.get("verified") is not True:
                raise SystemExit(f"{name} did not verify its output")


if __name__ == "__main__":
    main()
