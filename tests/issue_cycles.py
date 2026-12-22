"""Exercise overlap accounting with synthetic simulator events only."""
import io
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from overlap_cycles import analyze, COLUMNS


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


if __name__ == "__main__":
    unittest.main()
