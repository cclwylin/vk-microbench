"""Check all P6 ray tracing workloads and their trace metadata on a device.

Devices without ray tracing extensions skip every case (exit 77); that is
reported and accepted here, since CI machines rarely have RT hardware.
"""
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe = sys.argv[1]
runner = Path(__file__).resolve().parents[1] / "tools" / "p6.py"
names = subprocess.check_output([exe, "--list-p6"], text=True).splitlines()
counts = [4, 4, 4, 4, 4, 4, 3, 4]
assert Counter(int(name[:2]) for name in names) == dict(enumerate(counts, 89))
assert len(set(names)) == 31


def check(name, row):
    topic = row["topic"]
    assert row["rays"] == row["rays_x"] * row["rays_y"] == 65536
    assert row["workload_submit"] == (1 if name == "94-build" else 2)
    assert row["workload_submits"] == 1
    updates = {"94-update": 1, "94-animated": 8}.get(name, 0)
    assert row["updates_in_window"] == row["tlas_updates_in_window"] == updates
    assert row["animation_dispatches"] == (8 if name == "94-animated" else 0)
    assert row["triangles"] == row["blas_triangles"] * row["instances"]
    assert 0 <= row["expected_hits"] <= row["rays"]
    if topic == 89:
        assert row["triangles"] == int(name.split("-")[1][:-4])
        assert row["expected_hits"] == row["rays"]
    if topic == 90:
        assert row["coherence_mode"] == ["coherent", "jitter", "random", "bounce"].index(
            name.split("-")[1])
        if row["coherence_mode"] <= 1:
            assert row["expected_hits"] == row["rays"]
    if topic == 91:
        assert row["terminate_first_hit"] == name.startswith("91-any")
        if name.endswith("-full"):
            assert row["expected_hits"] == row["rays"]
        else:
            assert row["rays"] // 5 < row["expected_hits"] < row["rays"] // 3
    if topic == 92:
        assert row["opaque"] == (name == "92-opaque")
        assert row["density"] == (100 if row["opaque"] else int(name.split("alpha")[1]))
    if topic in (92, 95):
        # Exact grid coordinates in 1/640 of a cell are 20480 + 72*(2*i-255)
        # on both axes, plus 5 on X. The two remainders sum to >640 for
        # the second triangle and never equal 640 on the shifted grid.
        hits = {25: 16185, 50: 32891, 75: 49626, 100: 65536}
        assert row["expected_hits"] == hits[row["density"]], name
        assert row["hit_tolerance"] == (16 if row["density"] < 100 else 0)
    if topic == 93:
        assert row["instances"] == int(name.split("-")[1][:-4])
        assert row["triangles"] == 8192 and row["expected_hits"] == row["rays"]
    if topic == 94:
        assert row["builds_in_window"] == (2 if name in ("94-build", "94-rebuild") else 0)
        assert row["dispatches"] == (8 if name == "94-animated" else 1)
        assert row["expected_hits"] == row["rays"]
    if topic == 95:
        assert row["pipeline"] == (name != "95-query")
        assert row["trace_rays"] == row["pipeline"]
        assert row["dispatches"] == (0 if row["pipeline"] else 1)
        assert row["density"] == (50 if name.endswith("anyhit") else 100)
    if topic == 96:
        assert row["triangles"] == 8192
        if name in ("96-grid", "96-longthin"):
            assert row["expected_hits"] == row["rays"]
        if name == "96-clustered":
            assert row["rays"] // 5 < row["expected_hits"] < row["rays"] // 3


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    proc = subprocess.run([sys.executable, "-B", str(runner), "--bin", exe, "--run",
                           "--verify", "--out", tmp],
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    present = [name for name in names if (out / (name + ".json")).exists()]
    if not present:
        assert "skipped 31" in proc.stderr, proc.stderr
        print("P6 skipped: no ray tracing support on this device")
        sys.exit(0)
    assert proc.returncode == 0, proc.stderr
    for name in names:
        path = out / (name + ".json")
        if not path.exists():
            # Only the ray pipeline cases may skip on a ray-query device.
            assert name.startswith("95-pipeline"), name
            continue
        row = json.loads(path.read_text())
        assert row["verified"] is True and row["mode"] == "trace" and row["results"] == []
        check(name, row)

    result = out / "trace.json"
    cmd = [exe, "--test", "p6", "--json", str(result), "--op"]
    for name in ("89-8192tris", "92-alpha25", "94-animated", "95-pipeline-anyhit", "96-clustered"):
        if name not in present:
            continue
        trace = subprocess.run(cmd + [name], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True)
        assert trace.returncode == 0, trace.stdout
        assert not any(tag in trace.stdout for tag in ("Validation Error", "VUID-", "SYNC-HAZARD")), (
            name, trace.stdout)
        reference = json.loads((out / (name + ".json")).read_text())
        capture = json.loads(result.read_text())
        end = capture["workload_submit"] + capture["workload_submits"]
        assert reference["submit_count"] > end  # verification readback
        assert capture == dict(reference, verified=None, submit_count=end)
        result.unlink()
    for args in (["00-unknown"], ["89-8192tris", "--frames", "2"]):
        assert subprocess.run(cmd + args).returncode == 1 and not result.exists()
