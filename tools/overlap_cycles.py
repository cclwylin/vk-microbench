#!/usr/bin/env python3
"""Analyze simulator issue intervals from plan.md. Input is half-open [begin,end)."""
import argparse
import csv
from collections import defaultdict
import itertools
import sys

STAGES = ("VS", "PS", "CS")
COLUMNS = "run_id frame_id submit_id stage core_id begin_cycle end_cycle".split()
OUTPUT = ("run_id frame_n frame_next stage_n stage_next issue_n_cycles issue_next_cycles "
          "overlap_cycles overlap_pct same_core_overlap_cycles batch_cycles").split()


def merge(intervals):
    result = []
    for start, end in sorted(intervals):
        if result and start <= result[-1][1]:
            result[-1] = (result[-1][0], max(end, result[-1][1]))
        else:
            result.append((start, end))
    return result


def intersection(a, b):
    i = j = 0
    while i < len(a) and j < len(b):
        start, end = max(a[i][0], b[j][0]), min(a[i][1], b[j][1])
        if start < end:
            yield start, end
        if a[i][1] <= b[j][1]:
            i += 1
        else:
            j += 1


def duration(intervals):
    return sum(end-start for start, end in intervals)


def analyze(stream, serial=False):
    reader = csv.DictReader(stream)
    if not reader.fieldnames or not set(COLUMNS).issubset(reader.fieldnames):
        raise ValueError("expected columns " + ",".join(COLUMNS))
    runs = defaultdict(lambda: defaultdict(lambda: defaultdict(list)))
    lengths = {}
    for line, row in enumerate(reader, 2):
        if any(not row.get(key) for key in COLUMNS):
            raise ValueError(f"line {line}: missing fields")
        run, stage = row["run_id"], row["stage"]
        frame, start, end = (int(row[key]) for key in ("frame_id", "begin_cycle", "end_cycle"))
        if frame < 0 or start < 0 or end <= start or stage not in STAGES:
            raise ValueError(f"line {line}: invalid frame, stage or cycle range")
        runs[run][frame, stage][row["core_id"]].append((start, end))
        if row.get("batch_cycles"):
            n = int(row["batch_cycles"])
            if n <= 0 or n != lengths.setdefault(run, n):
                raise ValueError(f"line {line}: invalid or inconsistent batch_cycles")
    if not runs:
        raise ValueError("no issue intervals")
    for run, events in runs.items():
        frames = sorted({f for f, _ in events})
        if len(frames) < 2 or frames[-1]-frames[0]+1 != len(frames):
            raise ValueError(f"{run}: need at least two consecutive frames without gaps")
        union = {}
        for key, cores in events.items():
            for core in cores:
                cores[core] = merge(cores[core])
            union[key] = merge(itertools.chain.from_iterable(cores.values()))
        for frame in frames[:-1]:
            for prev, nxt in itertools.product(STAGES, repeat=2):
                a, b = (frame, prev), (frame+1, nxt)
                left, right = union.get(a, []), union.get(b, [])
                if serial and left and right and left[-1][1] > right[0][0]:
                    raise ValueError(f"{run}: serialized order violated at {frame} {prev} -> {nxt}")
                x, y = duration(left), duration(right)
                shared = duration(intersection(left, right))
                same = merge(span for core in events[a].keys() & events[b].keys()
                             for span in intersection(events[a][core], events[b][core]))
                pct = round(100*shared/min(x, y), 6) if x and y else "N/A"
                yield [run, frame, frame+1, prev, nxt, x, y, shared, pct,
                       duration(same), lengths.get(run, "")]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv_file", type=argparse.FileType("r", encoding="utf-8-sig"))
    parser.add_argument("--serial", action="store_true", help="check ordering in a serial control")
    args = parser.parse_args()
    try:
        rows = list(analyze(args.csv_file, args.serial))
    except (ValueError, csv.Error) as err:
        parser.error(str(err))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(OUTPUT)
    writer.writerows(rows)
