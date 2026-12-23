"""Exercise overlap accounting with synthetic simulator events only."""
import csv
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from overlap_cycles import analyze, COLUMNS, COMMANDS, OUTPUT, TIMELINE, read_completions, read_runs


def run(text, serial=False):
    return list(analyze(io.StringIO(",".join(COLUMNS) + "\n" + text), serial))


class Overlap(unittest.TestCase):
    def test_gaps_and_multiple_cores(self):
        rows = run("""a,1,1,PS,0,30,40
a,1,1,PS,0,10,20
a,1,1,PS,1,12,20
a,2,2,VS,1,15,35
a,2,2,VS,0,16,18
""")
        self.assertEqual(len(rows), 9)
        self.assertEqual(rows[3], ["a", 1, 2, "PS", "VS", 20, 20, 10, 50, 5, ""])
        self.assertEqual(rows[0][8], "N/A")

    def test_order(self):
        data = "a,1,1,VS,0,10,20\na,2,2,CS,0,20,30\n"
        self.assertEqual(run(data, True)[2][7], 0)
        with self.assertRaises(ValueError):
            run(data.replace("20,30", "15,30"), True)

    def test_invalid(self):
        for events in ("", "a,0,0,VS,0,1,1", "a,0,0,VS,0,1,2\na,2,2,VS,0,4,5"):
            with self.assertRaises(ValueError):
                run(events)


TOOL = Path(__file__).resolve().parents[1] / "tools" / "overlap_cycles.py"
HEADER = ",".join(COLUMNS)
EXAMPLE = HEADER + """,batch_begin_cycle,batch_cycles
a,0,0,VS,0,1,5,0,12
a,0,0,PS,0,3,7,0,12
a,0,0,PS,1,3,5,0,12
a,1,1,CS,1,4,9,0,12
a,2,2,VS,1,6,8,0,12
"""


class FrameActivity(unittest.TestCase):
    def test_observation_window_and_multiple_stages(self):
        record = read_runs(io.StringIO(EXAMPLE))["a"]
        spans = list(record.timeline())
        self.assertEqual([s[1:] for s in spans],
                         [[0, 1, 0, 1], [1, 4, 1, 3], [4, 6, 2, 2], [6, 7, 3, 1],
                          [7, 8, 2, 1], [8, 9, 1, 1], [9, 12, 0, 3]])
        summary = record.summary(spans)
        self.assertEqual(summary["active_cycles"], {"0": 4, "1": 4, "2": 3, "3+": 1})
        self.assertAlmostEqual(sum(summary["active_fraction"].values()), 1)
        self.assertEqual(summary["peak_active_frames"], 3)
        self.assertEqual(summary["window_basis"], "batch")
        self.assertEqual(summary["last_issue_end_cycle"], 9)
        self.assertNotIn("completions", summary)
        self.assertNotIn("frames_per_batch_cycle", summary)

    def test_arbitrary_origin_no_explicit_bounds(self):
        # A batch length alone does not locate the trace in absolute cycles.
        n = 2**60
        text = HEADER + ",batch_cycles\n" + (
            f"a,0,1,VS,0,{n},{n+2},30\na,1,1,CS,1,{n+2},{n+3},30\n"
            f"a,1,1,CS,1,{n+7},{n+9},30\n")
        record = read_runs(io.StringIO(text), serial=True)["a"]
        spans = list(record.timeline())
        self.assertEqual(spans, [["a", n, n+3, 1, 3], ["a", n+3, n+7, 0, 4],
                                 ["a", n+7, n+9, 1, 2]])
        summary = record.summary(spans)
        self.assertEqual(summary["window_basis"], "issue")
        self.assertEqual(summary["window_cycles"], 9)
        self.assertEqual(summary["active_cycles"]["0"], 4)

    def test_deltas(self):
        data = HEADER + "\n" + "".join(
            f"a,{i},0,VS,{i%2},{i},{i+6}\n" for i in range(32))
        adjacent = list(analyze(io.StringIO(data)))
        rows = list(analyze(io.StringIO(data), deltas=[1, 2, 4]))
        self.assertEqual(len(rows), 801)
        self.assertEqual([r[:-2] for r in rows if r[-2] == 1], adjacent)
        for d in (1, 2, 4):
            pairs = [r for r in rows if r[-2] == d]
            self.assertEqual(len(pairs), 9*(32-d))
            self.assertTrue(all(r[1]+d == r[2] == r[-1] for r in pairs))
            self.assertEqual(pairs[0][7], 6-d)
            self.assertEqual(pairs[0][9], 6-d if d % 2 == 0 else 0)
        run = read_runs(io.StringIO(data))["a"]
        summary = run.summary(list(run.timeline()))
        self.assertEqual(summary["peak_active_frames"], 6)
        self.assertEqual(summary["active_cycles"]["3+"], 33)

    def test_serial_checks_unreported_pairs(self):
        text = HEADER+"\na,0,0,VS,0,0,3\na,1,0,VS,0,1,4\na,2,0,VS,0,5,7\n"
        with self.assertRaisesRegex(ValueError, "serialized order"):
            list(analyze(io.StringIO(text), serial=True, deltas=[2]))
        for d in ([], [0], [1, -2], [1, 1], [3]):
            with self.assertRaises(ValueError):
                list(analyze(io.StringIO(text), deltas=d))

    def test_invalid_bounds_and_completions(self):
        for bounds in ("0,8", "2,12", "-1,12", "0,", "0,0"):
            with self.assertRaises(ValueError):
                read_runs(io.StringIO(EXAMPLE.replace(",0,12", ","+bounds)))
        record = read_runs(io.StringIO(EXAMPLE))["a"]
        for ends in ({0: 8, 1: 10}, {0: 6, 1: 10, 2: 9}, {0: 8, 1: 10, 2: 13}):
            with self.assertRaises(ValueError):
                record.summary(list(record.timeline()), ends)

    def test_completion_keys(self):
        data = ",".join(COMMANDS)+"\nr,0,0,cb,5,30\nr,1,1,cb,5,35\n"
        self.assertEqual(read_completions(io.StringIO(data)), {"r": {0: 30, 1: 35}})
        with self.assertRaises(ValueError):
            read_completions(io.StringIO(data+"r,2,1,cb,5,42\n"))
        with self.assertRaises(ValueError):
            read_completions(io.StringIO(data+"r,2,1,cb,-1,42\n"))

    def test_cli(self):
        # Many frames share one submit. A frame finishes only after the
        # last of its commands. Completion order can differ from frame IDs.
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            issues = root / "issue.csv"
            commands = root / "commands.csv"
            timeline = root / "timeline.csv"
            summary = root / "summary.json"
            times = [1000+10*i for i in range(32)]
            times[5] += 5
            times[28] += 7
            times[3], times[7] = times[7], times[3]
            issues.write_text(HEADER + ",batch_begin_cycle,batch_cycles\n" + "".join(
                f"r,{i},0,CS,0,{i*2+8},{i*2+9},8,1500\n" for i in range(32)))
            commands.write_text(",".join(COMMANDS)+"\n" + "".join(
                f"r,{i},0,0,{i*2},{t}\nr,{i},0,0,{i*2+1},{t-200}\n" for i, t in enumerate(times)))
            cmd = [sys.executable, "-B", str(TOOL), str(issues)]
            old = subprocess.check_output(cmd, text=True)
            self.assertEqual(old.splitlines()[0], ",".join(OUTPUT))
            new = subprocess.check_output(cmd + ["--serial", "--deltas", "1,2,4",
                                                "--completions", str(commands),
                                                "--timeline", str(timeline),
                                                "--summary", str(summary)], text=True)
            matrix = list(csv.DictReader(io.StringIO(new)))
            self.assertEqual(len(matrix), 801)
            self.assertEqual(matrix[-1]["frame_delta"], "4")
            self.assertEqual(matrix[-1]["frame_to"], "31")
            self.assertEqual(timeline.read_text().splitlines()[0], ",".join(TIMELINE))
            result = json.loads(summary.read_text())["r"]
            self.assertEqual(result["completions"][3], {"frame_id": 7, "completion_cycle": 1030})
            self.assertEqual(result["middle_gap_cycles"], [15, 5]+[10]*21)
            self.assertEqual(result["middle_gap_mean"], 10)
            self.assertEqual(result["middle_gap_median"], 10)
            self.assertEqual(result["first_completion_offset_cycles"], 992)
            self.assertEqual(result["last_issue_to_completion_cycles"], 1310-71)
            self.assertEqual(result["frames_per_batch_cycle"], 32/1500)


if __name__ == "__main__":
    unittest.main()
