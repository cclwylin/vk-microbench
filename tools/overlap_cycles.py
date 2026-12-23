#!/usr/bin/env python3
"""Analyze simulator issue intervals from plan.md. Input is half-open [begin,end)."""
import argparse
from collections import Counter, defaultdict
import csv
import itertools
import json
from pathlib import Path
import statistics
import sys

STAGES = ("VS", "PS", "CS")
COLUMNS = "run_id frame_id submit_id stage core_id begin_cycle end_cycle".split()
OUTPUT = ("run_id frame_n frame_next stage_n stage_next issue_n_cycles issue_next_cycles "
          "overlap_cycles overlap_pct same_core_overlap_cycles batch_cycles").split()
TIMELINE = "run_id begin_cycle end_cycle active_frames cycles".split()
COMMANDS = "run_id frame_id submit_id command_buffer_id command_index completion_cycle".split()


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


def read_rows(stream, columns):
    reader = csv.DictReader(stream)
    if not reader.fieldnames or not set(columns).issubset(reader.fieldnames):
        raise ValueError("expected columns " + ",".join(columns))
    for line, row in enumerate(reader, 2):
        if any(not row.get(key) for key in columns):
            raise ValueError(f"line {line}: missing fields")
        yield line, row


class Run:
    def __init__(self, name, events, length, begin, serial):
        self.name = name
        self.events = events
        self.length = length
        frames = self.frames = sorted({f for f, _ in events})
        if len(frames) < 2 or frames[-1]-frames[0]+1 != len(frames):
            raise ValueError(f"{name}: need at least two consecutive frames without gaps")
        self.union = {}
        for key, cores in events.items():
            for core in cores:
                cores[core] = merge(cores[core])
            self.union[key] = merge(itertools.chain.from_iterable(cores.values()))
        # A frame issuing in multiple stages or on multiple cores counts once.
        self.active = {f: merge(span for stage in STAGES
                                for span in self.union.get((f, stage), ())) for f in frames}
        if serial:
            # Check adjacent frames even if only longer deltas were requested.
            for a, b in zip(frames, frames[1:]):
                if self.active[a][-1][1] > self.active[b][0][0]:
                    raise ValueError(f"{name}: serialized order violated at {a} -> {b}")
        self.first = min(spans[0][0] for spans in self.active.values())
        self.last = max(spans[-1][1] for spans in self.active.values())
        self.batch_begin = begin
        if begin is not None and (length is None or begin > self.first or begin+length < self.last):
            raise ValueError(f"{name}: batch_begin_cycle and batch_cycles must enclose all issue intervals")

    def overlap(self, deltas=None):
        if deltas is not None:
            if not deltas or min(deltas) <= 0 or len(set(deltas)) != len(deltas):
                raise ValueError("frame deltas must be distinct positive integers")
            if min(deltas) >= len(self.frames):
                raise ValueError(f"{self.name}: no frame pairs at requested deltas")
        for delta in (1,) if deltas is None else deltas:
            for frame in self.frames[:-delta]:
                for prev, nxt in itertools.product(STAGES, repeat=2):
                    a, b = (frame, prev), (frame+delta, nxt)
                    left, right = self.union.get(a, []), self.union.get(b, [])
                    x, y = duration(left), duration(right)
                    shared = duration(intersection(left, right))
                    cores_a, cores_b = self.events.get(a, {}), self.events.get(b, {})
                    same = merge(span for core in cores_a.keys() & cores_b.keys()
                                 for span in intersection(cores_a[core], cores_b[core]))
                    pct = round(100*shared/min(x, y), 6) if x and y else "N/A"
                    row = [self.name, frame, frame+delta, prev, nxt, x, y, shared, pct,
                           duration(same), self.length or ""]
                    if deltas is not None:
                        row.extend([delta, frame+delta])
                    yield row

    def timeline(self):
        """Sweep only interval boundaries. Simultaneous ends and starts cancel."""
        changes = Counter()
        for spans in self.active.values():
            for start, end in spans:
                changes[start] += 1
                changes[end] -= 1
        if self.batch_begin is None:
            cursor, stop = self.first, self.last
        else:
            cursor, stop = self.batch_begin, self.batch_begin+self.length
        count = 0
        for cycle, change in sorted(changes.items()):
            if not change:
                continue
            if cursor < cycle:
                yield [self.name, cursor, cycle, count, cycle-cursor]
            count += change
            cursor = cycle
        if cursor < stop:
            yield [self.name, cursor, stop, 0, stop-cursor]

    def summary(self, timeline, completions=None):
        bins = dict.fromkeys(("0", "1", "2", "3+"), 0)
        for _, _, _, k, cycles in timeline:
            bins[str(k) if k < 3 else "3+"] += cycles
        begin, end = timeline[0][1], timeline[-1][2]
        result = dict(frames=len(self.frames), last_issue_end_cycle=self.last,
                      window_basis="batch" if self.batch_begin is not None else "issue",
                      begin_cycle=begin, end_cycle=end, window_cycles=end-begin,
                      peak_active_frames=max(row[3] for row in timeline),
                      active_cycles=bins,
                      active_fraction={k: n/(end-begin) for k, n in bins.items()})
        if completions is None:
            return result
        if set(completions) != set(self.frames):
            raise ValueError(f"{self.name}: completion frame IDs differ from issue trace")
        for f, cycle in completions.items():
            if cycle < self.active[f][-1][1] or (self.batch_begin is not None and cycle > end):
                raise ValueError(f"{self.name}: invalid completion boundary for frame {f}")
        ordered = sorted((cycle, f) for f, cycle in completions.items())
        if self.length is not None and ordered[-1][0]-self.first > self.length:
            raise ValueError(f"{self.name}: batch_cycles shorter than issue-to-completion span")
        result["completions"] = [dict(frame_id=f, completion_cycle=c) for c, f in ordered]
        result["last_issue_to_completion_cycles"] = ordered[-1][0]-self.last
        if self.length is not None:
            result["frames_per_batch_cycle"] = len(ordered)/self.length
        if self.batch_begin is not None:
            result["first_completion_offset_cycles"] = ordered[0][0]-begin
        if len(ordered) == 32:
            # Completion ranks 5..28 (inclusive) give 23 consecutive gaps.
            gaps = [ordered[i][0]-ordered[i-1][0] for i in range(5, 28)]
            result["middle_gap_cycles"] = gaps
            result["middle_gap_mean"] = statistics.mean(gaps)
            result["middle_gap_median"] = statistics.median(gaps)
        return result


def read_runs(stream, serial=False):
    runs = defaultdict(lambda: defaultdict(lambda: defaultdict(list)))
    lengths, starts = {}, {}
    for line, row in read_rows(stream, COLUMNS):
        run, stage = row["run_id"], row["stage"]
        frame, start, end = (int(row[key]) for key in ("frame_id", "begin_cycle", "end_cycle"))
        if frame < 0 or start < 0 or end <= start or stage not in STAGES:
            raise ValueError(f"line {line}: invalid frame, stage or cycle range")
        runs[run][frame, stage][row["core_id"]].append((start, end))
        for key, values, minimum in (("batch_cycles", lengths, 1), ("batch_begin_cycle", starts, 0)):
            if row.get(key):
                n = int(row[key])
                if n < minimum or n != values.setdefault(run, n):
                    raise ValueError(f"line {line}: invalid or inconsistent {key}")
    if not runs:
        raise ValueError("no issue intervals")
    return {run: Run(run, events, lengths.get(run), starts.get(run), serial)
            for run, events in runs.items()}


def read_completions(stream):
    """Each command ends at an exclusive boundary. Use the last one per frame."""
    runs = defaultdict(dict)
    seen = set()
    for line, row in read_rows(stream, COMMANDS):
        frame, index, cycle = (int(row[key]) for key in ("frame_id", "command_index", "completion_cycle"))
        if frame < 0 or index < 0 or cycle < 0:
            raise ValueError(f"line {line}: invalid completion record")
        key = (row["run_id"], row["submit_id"], row["command_buffer_id"], index)
        if key in seen:
            raise ValueError(f"line {line}: duplicate command completion")
        seen.add(key)
        completed = runs[row["run_id"]]
        completed[frame] = max(completed.get(frame, 0), cycle)
    return runs


def analyze(stream, serial=False, deltas=None):
    """Preserve the adjacent-frame row format unless deltas are explicit."""
    for run in read_runs(stream, serial).values():
        yield from run.overlap(deltas)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv_file", type=argparse.FileType("r", encoding="utf-8-sig"))
    parser.add_argument("--serial", action="store_true", help="check ordering in a serial control")
    parser.add_argument("--deltas", help="comma-separated positive frame distances, e.g. 1,2,4")
    parser.add_argument("--timeline", type=Path, help="write active frame counts per interval to CSV")
    parser.add_argument("--summary", type=Path, help="write per-run activity statistics to JSON")
    parser.add_argument("--completions", type=Path, help="add command completion CSV data to --summary")
    args = parser.parse_args()
    if args.completions and not args.summary:
        parser.error("--completions requires --summary")
    paths = [Path(args.csv_file.name), args.timeline, args.summary, args.completions]
    paths = [p.resolve() for p in paths if p]
    if len(set(paths)) != len(paths):
        parser.error("use distinct input and output paths")
    try:
        deltas = None if args.deltas is None else [int(d) for d in args.deltas.split(",")]
        runs = read_runs(args.csv_file, args.serial)
        rows = [row for run in runs.values() for row in run.overlap(deltas)]
        completions = {}
        if args.completions:
            with args.completions.open(encoding="utf-8-sig") as stream:
                completions = read_completions(stream)
            if runs.keys() != completions.keys():
                raise ValueError("completion run IDs differ from issue trace")
        if args.timeline or args.summary:
            intervals = {name: list(run.timeline()) for name, run in runs.items()}
        if args.summary:
            summaries = {name: run.summary(intervals[name], completions.get(name))
                         for name, run in runs.items()}
            args.summary.write_text(json.dumps(summaries, indent=2)+"\n", encoding="utf-8")
        if args.timeline:
            with args.timeline.open("w", encoding="utf-8", newline="") as stream:
                writer = csv.writer(stream, lineterminator="\n")
                writer.writerow(TIMELINE)
                for spans in intervals.values():
                    writer.writerows(spans)
    except (ValueError, csv.Error, OSError) as err:
        parser.error(str(err))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(OUTPUT + (["frame_delta", "frame_to"] if deltas is not None else []))
    writer.writerows(rows)


if __name__ == "__main__":
    main()
