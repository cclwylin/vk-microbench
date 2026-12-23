#!/usr/bin/env python3
"""Compare a dispatch against draw stages within one frame for P5 topics 75 and 76."""
import argparse
from collections import defaultdict
import csv
import json
import sys

from overlap_cycles import COLUMNS, issue_metrics, merge, read_rows

KEY = ("frame_id", "submit_id", "command_buffer_id", "command_index")
OUTPUT = ("run_id dispatch_index dispatch_role draw_index draw_role stage reads_dispatch "
          "cs_issue_cycles stage_issue_cycles overlap_cycles overlap_pct same_core_overlap_cycles "
          "first_cs_issue first_stage_issue").split()


def read_events(stream, commands):
    # Only the manifest can distinguish a prefilled input from a real producer.
    indices = {tuple(c[k] for k in KEY): i for i, c in enumerate(commands)}
    if len(indices) != len(commands):
        raise ValueError("duplicate command identifiers in command_map")
    events = defaultdict(lambda: defaultdict(lambda: defaultdict(list)))
    incomplete = set()
    for line, row in read_rows(stream, COLUMNS):
        name, stage = row["run_id"], row["stage"]
        start, end = int(row["begin_cycle"]), int(row["end_cycle"])
        if start < 0 or end <= start or stage not in ("CS", "VS", "PS"):
            raise ValueError(f"line {line}: invalid interval or stage")
        run = events[name]
        if not row.get("command_buffer_id") or not row.get("command_index"):
            incomplete.add(name)
            continue
        key = tuple(int(row[k]) for k in KEY)
        index = indices.get(key)
        if index is None or (stage == "CS") != (commands[index]["kind"] == "dispatch"):
            raise ValueError(f"line {line}: command or stage inconsistent with command_map")
        run[index, stage][row["core_id"]].append((start, end))
    if not events:
        raise ValueError("no issue intervals")
    for name in incomplete:
        # An untagged interval might belong to any pair. Never infer a zero.
        events[name].clear()
    return events


def activity(events, indices, stage):
    cores = defaultdict(list)
    for index in indices:
        if (index, stage) not in events:
            return [], {}
        for core, spans in events[index, stage].items():
            cores[core].extend(spans)
    by_core = {core: merge(spans) for core, spans in cores.items()}
    return merge(span for spans in by_core.values() for span in spans), by_core


def analyze_commands(manifest, stream):
    if manifest.get("test") != "p5" or manifest.get("topic") not in (75, 76):
        raise ValueError("expected a P5 topic 75 or 76 manifest")
    commands = manifest["command_map"]
    producers = [i for i, c in enumerate(commands) if c["kind"] == "dispatch"]
    draws = [i for i, c in enumerate(commands) if c["kind"] == "draw"]
    expected = (1, 8) if manifest["topic"] == 75 else (2, 1)
    if (len(producers), len(draws)) != expected:
        raise ValueError("incomplete command_map")
    for name, run in read_events(stream, commands).items():
        for producer in producers:
            cs, cs_cores = activity(run, [producer], "CS")
            pairs = [([i], commands[i]["role"], stage) for i in draws for stage in ("VS", "PS")]
            if manifest["topic"] == 75:
                # Earlier PS intervals can overlap one another. Count their union.
                prefix = draws[:manifest["consumer_draw"]-1]
                pairs.append((prefix, "before_consumer", "PS"))
            for indices, role, stage in pairs:
                other, cores = activity(run, indices, stage)
                reads = any(src["producer"] == producer and src["stage"] == stage
                            for i in indices for src in commands[i]["inputs"])
                metrics = issue_metrics(cs, other, cs_cores, cores) if cs and other else ["N/A"]*5
                yield [name, producer, commands[producer]["role"],
                       "prefix" if role == "before_consumer" else indices[0], role, stage,
                       int(reads), *metrics, cs[0][0] if cs else "N/A", other[0][0] if other else "N/A"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=argparse.FileType("r", encoding="utf-8-sig"))
    parser.add_argument("issues", type=argparse.FileType("r", encoding="utf-8-sig"))
    args = parser.parse_args()
    try:
        rows = list(analyze_commands(json.load(args.manifest), args.issues))
    except (ValueError, KeyError, TypeError, AttributeError, csv.Error, OSError) as err:
        parser.error(str(err))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(OUTPUT)
    writer.writerows(rows)


if __name__ == "__main__":
    main()
