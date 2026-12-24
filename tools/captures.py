#!/usr/bin/env python3
"""Index a directory of manifest JSON files or compare it to a baseline by case ID."""
import argparse
import csv
from dataclasses import dataclass, field
import json
from pathlib import Path
import sys

if __package__:
    from .overlap_cycles import OUTPUT, STAGES
else:
    from overlap_cycles import OUTPUT, STAGES


FIELDS = ("test topic op mode profile verified device device_uuid driver_version queue_family "
          "workload_submit workload_submits submit_count spirv_hash_algorithm spirv_hashes "
          "enabled_features enabled_extensions enabled_instance_extensions working_set_bytes "
          "vertices width height groups_x groups_y local_size invocations frames iterations "
          "fma_per_invocation dependent_loads fixed_passes "
          "rendering_path passes draws_per_pass inter_pass_barriers subgroup_size logical_wave "
          "first_branch_lanes stride_words loads_per_lane fan_in scope_lanes full_counters_per_scope "
          "tail_lanes atomic_adds image_checksum compute_checksum color_checksum").split()
METRICS = "batch_cycles observed_pairs overlapping_pairs max_overlap_pct".split()


def unique_keys(items):
    obj = {}
    for key, value in items:
        if key in obj:
            raise ValueError(f"duplicate JSON key {key}")
        obj[key] = value
    return obj


def cell(value):
    if isinstance(value, str):
        return value
    return json.dumps(value, sort_keys=True, ensure_ascii=False, separators=(",", ":"))


@dataclass
class Capture:
    filename: str
    manifest: dict
    pairs: dict = field(default_factory=dict)
    batch: int = None

    def add_pair(self, row):
        # A submit number is local to a single capture. Always join by case first.
        if row.get("case_id", row["run_id"]) != row["run_id"]:
            raise ValueError("case_id differs from run_id")
        submit = self.manifest.get("workload_submit")
        if "workload_submit" in row and int(row["workload_submit"]) != submit:
            raise ValueError("workload_submit differs from manifest or is unavailable")
        a, b = int(row["frame_n"]), int(row["frame_next"])
        src, dst = row["stage_n"], row["stage_next"]
        if a < 0 or b <= a or src not in STAGES or dst not in STAGES:
            raise ValueError("invalid frame or stage")
        frames = self.manifest.get("frames")
        if frames is not None and (type(frames) is not int or b >= frames):
            raise ValueError("frame pair outside manifest frames")
        if int(row.get("frame_delta", b-a)) != b-a or int(row.get("frame_to", b)) != b:
            raise ValueError("inconsistent frame pair")
        key = (a, b, src, dst)
        if key in self.pairs:
            raise ValueError(f"duplicate frame/stage pair {key}")
        batch = int(row["batch_cycles"]) if row["batch_cycles"] else None
        if (batch is not None and batch <= 0) or (self.pairs and batch != self.batch):
            raise ValueError("invalid or inconsistent batch_cycles")
        x, y, shared, same = (int(row[k]) for k in ("issue_n_cycles", "issue_next_cycles",
                                                    "overlap_cycles", "same_core_overlap_cycles"))
        if not 0 <= same <= shared <= min(x, y):
            raise ValueError("invalid overlap cycles")
        if batch is not None and x + y - shared > batch:
            raise ValueError("issue cycles exceed batch_cycles")
        pct = None if row["overlap_pct"] == "N/A" else float(row["overlap_pct"])
        if pct != (round(100*shared/min(x, y), 6) if x and y else None):
            raise ValueError("inconsistent overlap_pct")
        self.batch = batch
        self.pairs[key] = (x, y, shared, same, pct)

    def metrics(self):
        if not self.pairs:
            return {}
        # Frame/stage pairs can cover the same cycles, so never sum their durations.
        valid = [pair for pair in self.pairs.values() if pair[4] is not None]
        return dict(batch_cycles=self.batch, observed_pairs=len(valid),
                    overlapping_pairs=sum(p[2] > 0 for p in valid) if valid else None,
                    max_overlap_pct=max((p[4] for p in valid), default=None))


def check_manifest(path, data):
    if not isinstance(data, dict) or not (data.get("test") or data.get("results")):
        raise ValueError(f"{path}: expected a capture manifest")
    results = data.get("results", [])
    if not isinstance(results, list) or not all(isinstance(r, dict) for r in results):
        raise ValueError(f"{path}: expected a list of results")
    count = data.get("submit_count")
    if count is not None and (type(count) is not int or count < 0):
        raise ValueError(f"{path}: invalid submit_count")
    for record in [data, *results]:
        start, size = record.get("workload_submit"), record.get("workload_submits", 1)
        if start is not None and (type(start) is not int or start < 0):
            raise ValueError(f"{path}: invalid workload_submit")
        if type(size) is not int or size < 1:
            raise ValueError(f"{path}: invalid workload_submits")
        if start is not None and count is not None and start + size > count:
            raise ValueError(f"{path}: workload exceeds submit_count")


def load(directory, overlap):
    captures = {}
    for path in sorted(directory.glob("*.json")):
        try:
            data = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique_keys)
        except ValueError as err:
            raise ValueError(f"{path}: {err}") from err
        check_manifest(path, data)
        case = data.setdefault("case_id", path.stem)
        if not isinstance(case, str) or not case.strip():
            raise ValueError(f"{path}: invalid case_id")
        if case in captures:
            raise ValueError(f"{path}: duplicate case_id {case} in {captures[case].filename}")
        captures[case] = Capture(path.name, data)
    if not captures:
        raise ValueError(f"{directory}: no JSON manifests")
    if overlap:
        with overlap.open(encoding="utf-8-sig", newline="") as stream:
            reader = csv.DictReader(stream, strict=True)
            names = reader.fieldnames or []
            if len(names) != len(set(names)) or not set(OUTPUT).issubset(names):
                raise ValueError(f"{overlap}: expected unique overlap_cycles.py columns")
            for row in reader:
                try:
                    if None in row or None in row.values():
                        raise ValueError("wrong column count")
                    if row["run_id"] not in captures:
                        raise ValueError(f"unknown run_id {row['run_id']}")
                    captures[row["run_id"]].add_pair(row)
                except ValueError as err:
                    raise ValueError(f"{overlap}:{reader.line_num}: {err}") from err
    return captures


def diff(old, new, compare_pairs):
    if old is None or new is None:
        return dict(status="added" if new else "removed")
    a, b = old.manifest, new.manifest
    changes = [k for k in a.keys() | b.keys() if k not in a or k not in b or a[k] != b[k]]
    if compare_pairs and (old.batch != new.batch or old.pairs != new.pairs):
        changes.append("overlap")
    return dict(status="changed" if changes else "unchanged", changed_fields=",".join(sorted(changes)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="one manifest per *.json, non-recursive")
    parser.add_argument("--overlap", type=Path, help="overlap_cycles.py CSV with run_id = case_id")
    parser.add_argument("--baseline", type=Path, help="include removed cases and flag manifest changes")
    parser.add_argument("--baseline-overlap", type=Path, help="compare both batches' frame/stage pairs")
    args = parser.parse_args()
    if args.baseline_overlap and not (args.baseline and args.overlap):
        parser.error("--baseline-overlap requires --baseline and --overlap")
    try:
        current = load(args.directory, args.overlap)
        previous = load(args.baseline, args.baseline_overlap) if args.baseline else {}
    except (OSError, ValueError, csv.Error, OverflowError) as err:
        parser.error(str(err))

    columns = ["case_id", "manifest"] + FIELDS + METRICS
    if args.baseline:
        columns += ["status", "changed_fields"] + ["baseline_" + k for k in METRICS]
    writer = csv.DictWriter(sys.stdout, fieldnames=columns, lineterminator="\n")
    writer.writeheader()
    for case in sorted(current.keys() | previous.keys()):
        new, old = current.get(case), previous.get(case)
        capture = new or old
        data = capture.manifest
        row = dict(case_id=case, manifest=capture.filename)
        row.update({k: cell(data[k]) for k in FIELDS if data.get(k) is not None})
        # P0 uses runner IDs instead of --op for topic numbering.
        if "topic" not in row and case[2:3] == "-" and case[:2].isdigit() and 1 <= int(case[:2]) <= 10:
            row["topic"] = int(case[:2])
        if "test" not in row:
            tests = {r["test"] for r in data["results"] if isinstance(r.get("test"), str)}
            row["test"] = next(iter(tests)) if len(tests) == 1 else "all"
        if new:
            row.update(new.metrics())
        if args.baseline:
            row.update(diff(old, new, args.baseline_overlap))
            if old:
                row.update({"baseline_" + k: v for k, v in old.metrics().items()})
        writer.writerow(row)


if __name__ == "__main__":
    main()
