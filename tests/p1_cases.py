"""Exercise the fixed P1 catalog on an executing Vulkan device."""
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import tempfile


exe = sys.argv[1]
runner = Path(__file__).resolve().parents[1] / "tools" / "p1.py"
names = subprocess.check_output([exe, "--list-p1"], text=True).splitlines()
counts = [4, 8, 9, 4, 15, 3, 9, 8, 7, 8, 15, 20, 6, 12, 18, 24, 6, 2, 18]
assert Counter(int(name[:2]) for name in names) == dict(enumerate(counts, 11))
assert len(set(names)) == 196

with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    subprocess.run([sys.executable, "-B", str(runner), "--bin", exe, "--run", "--verify",
                    "--out", tmp], check=True, stdout=subprocess.DEVNULL)
    missing = set(names) - {p.stem for p in out.glob("*.json")}
    assert missing <= {"11-fp16"}, missing
    for name in set(names) - missing:
        record = json.loads((out / (name + ".json")).read_text())
        assert record["test"] == "p1" and record["results"] == [], name
        assert 0 <= record["workload_submit"] <= 2, name
        if record["topic"] == 21:
            size = int(name.split("-")[-1])
            assert record["triangles"] == 512 and record["covered_pixels"] == 256*size*size
        if record["topic"] == 26:
            assert record["mrt"] == int(name[6])

    path = out / "trace.json"
    cmd = [exe, "--test", "p1", "--json", str(path), "--op"]
    p = subprocess.run(cmd + ["19-ssbo-wave", "--wave-size", "8"], text=True,
                       stderr=subprocess.STDOUT, stdout=subprocess.PIPE, check=True)
    assert not any(tag in p.stdout for tag in ("Validation Error", "VUID-", "SYNC-HAZARD")), p.stdout
    trace = json.loads(path.read_text())
    assert trace["fan_in"] == 8 and trace["atomic_adds"] == 131072
    assert trace["verified"] is None and trace["results"] == []
    path.unlink()
    for invalid in ["00-invalid", "14-half --wave-size 7", "11-fp32 --wave-size 8",
                    "15-stride4-offset0 --iterations 100", "21-list-4 --width 512"]:
        p = subprocess.run(cmd + invalid.split())
        assert p.returncode == 1 and not path.exists(), invalid
