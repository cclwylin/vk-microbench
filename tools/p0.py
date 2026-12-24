#!/usr/bin/env python3
"""Print or execute the P0 capture matrix. One process and one JSON per case."""

import argparse
import itertools


def cases(max_kib=16384):
    """Yield stable names, CLI arguments and whether readback verification is supported."""
    def case(name, test, verify=False, **options):
        args = ["--test", test]
        for key, value in options.items():
            args.append("--" + key.replace("_", "-"))
            if value is not True:
                args.append(str(value))
        return name, args, verify

    for order, mode in itertools.product(("after", "before"), ("trace", "serial")):
        yield case(f"01-{order}-{mode}", "overlap", True, frames=4, iterations=32,
                   cs_order=order, overlap_mode=mode)
    # The 4-frame, 32-iteration center point is already in 01.
    for (frames, iters), mode in itertools.product(((2, 32), (8, 32), (4, 8), (4, 128)),
                                                    ("trace", "serial")):
        yield case(f"02-f{frames}-i{iters}-{mode}", "overlap", True, frames=frames,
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
            yield case(f"10-{variant}-{layers}", "pixel", True, no_sweep=True, fixed_passes=1,
                       width=256, height=256, layers=layers, **flags)


def main():
    if __package__:
        from .presets import add_options, run_cases
    else:
        from presets import add_options, run_cases

    parser = argparse.ArgumentParser(description=__doc__)
    add_options(parser, "p0", 1, 10)
    parser.add_argument("--max-kib", type=int,
                        help="08 ceiling and 09 size, power of two (default: 4 smoke, 16384 otherwise)")
    args = parser.parse_args()
    if args.max_kib is None:
        args.max_kib = 4 if args.profile == "smoke" else 16384
    if not 4 <= args.max_kib <= 131072 or args.max_kib & (args.max_kib - 1):
        parser.error("--max-kib must be a power of two from 4 to 131072")
    run_cases("p0", args, cases(args.max_kib))


if __name__ == "__main__":
    main()
