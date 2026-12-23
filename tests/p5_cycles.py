"""Synthetic simulator intervals for in-order delivery and within-frame overlap."""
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
from overlap_cycles import COLUMNS, COMMANDS, compare_spike, read_completions, read_runs
from command_cycles import OUTPUT, analyze_commands

HEADER = ",".join(COLUMNS)
ISSUE = HEADER + ",command_buffer_id,command_index\n"


def summary(ends):
    events = HEADER + "\n" + "".join(f"r,{i},{i},CS,0,{i},{i+1}\n" for i in range(len(ends)))
    run = read_runs(io.StringIO(events))["r"]
    return run.summary(list(run.timeline()), dict(enumerate(ends)))


class Timing(unittest.TestCase):
    def test_in_order(self):
        result = summary([10, 40, 25, 33, 50])
        self.assertEqual([r["frame_id"] for r in result["completions"]], [0, 2, 3, 1, 4])
        rows = result["in_order"]
        self.assertEqual([r["in_order_cycle"] for r in rows], [10, 40, 40, 40, 50])
        self.assertEqual([r["in_order_wait_cycles"] for r in rows], [0, 0, 15, 7, 0])
        self.assertEqual([r["in_order_gap_cycles"] for r in rows], [None, 30, 0, 0, 10])

    def test_bad_reference(self):
        runs = {"a": summary([10, 20]), "b": summary([20, 22])}
        for ref in ("a", "absent"):
            with self.assertRaises(ValueError):
                compare_spike(runs, ref)

    def test_incomplete_spike(self):
        text = ",".join(COMMANDS) + "\nr,8,8,8,0,85\n"
        with self.assertRaisesRegex(ValueError, "both topic 73 commands"):
            read_completions(io.StringIO(text), require_frame_pair=True)

    def test_spike_cli(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            events, commands = [HEADER], [",".join(COMMANDS)]
            for name, base in [("uniform", 10), ("ps", 4000), ("cs", 100)]:
                for i in range(32):
                    start = base + i*10
                    done = start + 5
                    if name == "ps" and i == 8:
                        done += 25
                    if name == "cs" and i >= 8:
                        done += 1
                    events.append(f"{name},{i},{i},PS,0,{start},{start+1}")
                    commands.append(f"{name},{i},{i},{i},0,{done}")
                    commands.append(f"{name},{i},{i},{i},1,{start+2}")
            (out/"issues.csv").write_text("\n".join(events))
            (out/"cmd.csv").write_text("\n".join(commands))
            subprocess.run([sys.executable, "-B", str(TOOLS/"overlap_cycles.py"), "issues.csv",
                            "--reference", "uniform", "--completions", "cmd.csv",
                            "--summary", "summary.json"], check=True, cwd=temp, stdout=subprocess.DEVNULL)
            data = json.loads((out/"summary.json").read_text())
            self.assertEqual([r["delay_vs_reference_cycles"] for r in data["ps"]["in_order"][7:12]],
                             [0, 25, 15, 5, 0])
            self.assertEqual(data["ps"]["last_delayed_frame"], 10)
            self.assertFalse(data["ps"]["still_behind"])
            self.assertEqual(data["cs"]["last_delayed_frame"], 31)
            self.assertTrue(data["cs"]["still_behind"])


def manifest(topic):
    count = 1 if topic == 75 else 2
    commands = []
    for i in range(9 if topic == 75 else 3):
        dispatch = i < count
        inputs = []
        if topic == 75 and i == 5:
            inputs = [dict(stage="PS", producer=0)]
        if topic == 76 and i == 2:
            inputs = [dict(stage="VS", producer=0), dict(stage="PS", producer=1)]
        role = "producer" if dispatch else "consumer" if inputs else "independent"
        commands.append(dict(frame_id=0, submit_id=1, command_buffer_id=0, command_index=i,
                             kind="dispatch" if dispatch else "draw", role=role, inputs=inputs))
    return dict(test="p5", topic=topic, command_map=commands, consumer_draw=5)


class CommandPairs(unittest.TestCase):
    def test_union_and_consumer(self):
        text = ISSUE + """r,0,1,CS,1,0,12,0,0
r,0,1,CS,0,1,4,0,0
r,0,1,PS,1,2,7,0,1
r,0,1,PS,0,3,8,0,2
r,0,1,PS,1,7,10,0,3
r,0,1,PS,1,11,16,0,4
r,0,1,PS,0,14,17,0,5
"""
        rows = [dict(zip(OUTPUT, row)) for row in analyze_commands(manifest(75), io.StringIO(text))]
        self.assertEqual(len(rows), 17)
        self.assertEqual(rows[-1]["draw_role"], "before_consumer")
        self.assertEqual(rows[-1]["stage_issue_cycles"], 13)
        self.assertEqual(rows[-1]["overlap_cycles"], 9)
        self.assertEqual(rows[-1]["same_core_overlap_cycles"], 9)
        self.assertEqual(rows[9]["reads_dispatch"], 1)
        self.assertEqual(rows[9]["overlap_cycles"], 0)
        self.assertEqual(rows[9]["first_stage_issue"], 14)
        self.assertEqual(rows[0]["overlap_cycles"], "N/A")

    def test_two_producers_cli(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            (out/"manifest.json").write_text(json.dumps(manifest(76)))
            (out/"issue.csv").write_text(ISSUE + """a,0,1,VS,1,4,8,0,2
a,0,1,CS,0,0,4,0,0
a,0,1,CS,0,3,10,0,1
a,0,1,PS,0,10,15,0,2
""")
            csv_text = subprocess.check_output([sys.executable, "-B", str(TOOLS/"command_cycles.py"),
                                                "manifest.json", "issue.csv"], cwd=temp, text=True)
            rows = list(csv.DictReader(io.StringIO(csv_text)))
            self.assertEqual([r["reads_dispatch"] for r in rows], ["1", "0", "0", "1"])
            self.assertEqual([r["overlap_cycles"] for r in rows], ["0", "0", "4", "0"])
            self.assertEqual(rows[2]["same_core_overlap_cycles"], "0")

    def test_missing_or_inconsistent_ids(self):
        no_ids = HEADER + "\na,0,1,CS,1,0,12\na,0,1,VS,1,3,5\n"
        rows = list(analyze_commands(manifest(76), io.StringIO(no_ids)))
        self.assertTrue(all(row[OUTPUT.index("overlap_cycles")] == "N/A" for row in rows))
        for record in ("a,0,1,VS,1,3,5,0,0", "a,0,2,CS,1,3,5,0,0", "a,0,1,CS,1,5,4,0,0"):
            with self.assertRaises(ValueError):
                list(analyze_commands(manifest(76), io.StringIO(ISSUE + record)))


if __name__ == "__main__":
    unittest.main()
