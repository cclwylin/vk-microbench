"""Check capture indexing and comparison with synthetic manifests and simulator events."""
import csv
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
from overlap_cycles import COLUMNS, OUTPUT, analyze


class Captures(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.old, self.new = self.root / "old", self.root / "new"
        self.old.mkdir()
        self.new.mkdir()
        self.csv = self.root / "overlap.csv"

    def manifest(self, directory, name, **fields):
        path = directory / (name + ".json")
        path.write_text(json.dumps(dict(test="overlap", workload_submit=2, **fields)),
                        encoding="utf-8")

    def invoke(self, *args, error=None):
        result = subprocess.run([sys.executable, "-B", TOOLS / "captures.py", self.new, *args],
                                capture_output=True, text=True)
        if error:
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn(error, result.stderr)
            self.assertEqual(result.stdout, "")
            return
        self.assertEqual(result.returncode, 0, result.stderr)
        return list(csv.DictReader(io.StringIO(result.stdout)))

    def test_join_by_case_and_missing_metrics(self):
        self.manifest(self.new, "renamed", case_id="a", verified=False, queue_family=0,
                      profile="smoke", frames=3, iterations=2, groups_x=8, local_size=32,
                      submit_count=4, workload_submits=2, image_checksum=0, compute_checksum=123,
                      rendering_path="dynamic-khr", passes=4, subgroup_size=16, stride_words=31,
                      fan_in=7, tail_lanes=1,
                      spirv_hash_algorithm="fnv1a64-le", spirv_hashes=["ff"],
                      enabled_extensions=["ext1", "ext2"], enabled_instance_extensions=[])
        self.manifest(self.new, "b")
        (self.new / "c.json").write_text('{"results":[{"test":"pixel"}]}', encoding="utf-8")
        events = ",".join(COLUMNS) + """,batch_cycles
a,0,2,PS,0,10,20,30
a,1,2,VS,0,15,25,30
a,2,2,CS,1,20,30,30
b,0,2,PS,0,10,20,
b,1,2,VS,0,20,25,
"""
        with self.csv.open("w", newline="") as stream:
            writer = csv.writer(stream)
            writer.writerow(OUTPUT + ["frame_delta", "frame_to", "workload_submit"])
            for row in analyze(io.StringIO(events), deltas=[1, 2]):
                writer.writerow(row + [2])
        a, b, c = self.invoke("--overlap", self.csv)
        self.assertEqual((a["case_id"], a["manifest"]), ("a", "renamed.json"))
        self.assertEqual((a["verified"], a["queue_family"]), ("false", "0"))
        self.assertEqual([a[k] for k in ("profile", "frames", "iterations", "groups_x", "local_size")],
                         ["smoke", "3", "2", "8", "32"])
        self.assertEqual(b["profile"], "")
        self.assertEqual((a["image_checksum"], a["compute_checksum"]), ("0", "123"))
        self.assertEqual([a[k] for k in ("rendering_path", "passes", "subgroup_size",
                                         "stride_words", "fan_in", "tail_lanes")],
                         ["dynamic-khr", "4", "16", "31", "7", "1"])
        self.assertEqual(a["spirv_hash_algorithm"], "fnv1a64-le")
        self.assertEqual(json.loads(a["spirv_hashes"]), ["ff"])
        self.assertEqual(a["enabled_instance_extensions"], "[]")
        self.assertEqual(json.loads(a["enabled_extensions"]), ["ext1", "ext2"])
        keys = ["batch_cycles", "observed_pairs", "overlapping_pairs", "max_overlap_pct"]
        self.assertEqual([a[k] for k in keys], ["30", "3", "2", "50.0"])
        self.assertEqual([b[k] for k in keys], ["", "1", "0", "0.0"])
        self.assertEqual([c[k] for k in keys], ["", "", "", ""])
        self.assertEqual((c["case_id"], c["test"], c["workload_submit"]), ("c", "pixel", ""))

    def test_diff(self):
        for directory in (self.old, self.new):
            self.manifest(directory, "a", device_uuid=directory.name, params={"a": directory.name})
            self.manifest(directory, "b")
        self.manifest(self.old, "c")
        self.manifest(self.new, "d")
        base = self.root / "old.csv"
        for path, core in ((self.csv, 0), (base, 5)):
            path.write_text(",".join(OUTPUT) + f"\nb,0,1,CS,PS,10,10,5,50,{core},20\n")
        a, b, c, d = self.invoke("--baseline", self.old, "--overlap", self.csv)
        self.assertEqual([r["status"] for r in (a, b, c, d)], ["changed", "unchanged", "removed", "added"])
        self.assertEqual(a["changed_fields"], "device_uuid,params")
        b = self.invoke("--baseline", self.old, "--baseline-overlap", base, "--overlap", self.csv)[1]
        self.assertEqual((b["status"], b["changed_fields"]), ("changed", "overlap"))
        self.assertEqual((b["baseline_max_overlap_pct"], b["max_overlap_pct"]), ("50.0", "50.0"))

    def test_unobserved_and_legacy_submit(self):
        (self.new / "a.json").write_text('{"test":"overlap"}')
        row = "a,0,1,PS,CS,0,4,0,N/A,0,"
        self.csv.write_text(",".join(OUTPUT) + "\n" + row + "\n")
        a, = self.invoke("--overlap", self.csv)
        self.assertEqual((a["observed_pairs"], a["overlapping_pairs"], a["max_overlap_pct"]),
                         ("0", "", ""))
        self.csv.write_text(",".join(OUTPUT) + ",workload_submit\n" + row + ",0\n")
        self.invoke("--overlap", self.csv, error="workload_submit")

    def test_impossible_pair(self):
        self.manifest(self.new, "01-after-trace", frames=2)
        self.assertEqual(self.invoke()[0]["topic"], "1")
        for a, b, batch, error in ((5, 6, 20, "outside manifest"), (0, 1, 14, "exceed batch_cycles")):
            self.csv.write_text(",".join(OUTPUT) + f"\n01-after-trace,{a},{b},PS,VS,10,10,5,50,5,{batch}\n")
            self.invoke("--overlap", self.csv, error=error)

    def test_input_errors(self):
        self.invoke(error="no JSON")
        self.manifest(self.new, "a")
        self.manifest(self.new, "b", case_id="a")
        self.invoke(error="duplicate case_id")
        (self.new / "b.json").write_text('{"test":"p1","test":"p2"}')
        self.invoke(error="duplicate JSON key")
        self.manifest(self.new, "b", submit_count=3, workload_submits=2)
        self.invoke(error="submit_count")
        self.manifest(self.new, "b", submit_count=3, results=[{"workload_submit": 3}])
        self.invoke(error="submit_count")
        self.manifest(self.new, "b")
        self.invoke("--baseline-overlap", self.csv, error="requires")
        row = "a,0,1,PS,VS,10,10,5,50,5,20,2\n"
        for data, error in [(row * 2, "duplicate frame/stage"),
                            (row.replace("a,", "x,"), "unknown run_id"),
                            (row.replace(",2\n", ",3\n"), "workload_submit"),
                            (row + row.replace("PS", "VS").replace(",20,", ",10,"), "batch_cycles"),
                            (row.replace(",50,", ",N/A,"), "overlap_pct")]:
            with self.subTest(error=error):
                self.csv.write_text(",".join(OUTPUT) + ",workload_submit\n" + data)
                self.invoke("--overlap", self.csv, error=error)


if __name__ == "__main__":
    unittest.main()
