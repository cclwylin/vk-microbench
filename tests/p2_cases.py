"""Verify P2 images and buffers on an executing Vulkan implementation."""
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import tempfile


exe = sys.argv[1]
runner = Path(__file__).resolve().parents[1] / "tools" / "p2.py"
names = subprocess.check_output([exe, "--list-p2"], text=True).splitlines()
counts = [9, 12, 6, 6, 4, 4, 3, 4, 18, 13, 3]
assert Counter(int(name[:2]) for name in names) == dict(enumerate(counts, 30))
assert len(set(names)) == 82
optional = {f"{prefix}-{mode}" for prefix in ("33-dual", "33-compute", "37-transfer")
            for mode in ("independent", "dependent")}

with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    subprocess.run([sys.executable, "-B", str(runner), "--bin", exe, "--run", "--verify",
                    "--out", tmp], check=True, stdout=subprocess.DEVNULL)
    data = {p.stem: json.loads(p.read_text()) for p in out.glob("*.json")}
    missing = set(names) - data.keys()
    assert missing <= optional, missing
    for name, row in data.items():
        assert row["verified"] is True and row["results"] == [], name
        assert row["workload_submit"] in (0, 1, 2), name
        topic = row["topic"]
        if topic == 30:
            assert row["frames"] == row["slots"] == row["workload_submits"] == 4
            _, stage, n = name.split("-")
            for key in ("vs", "ps", "cs"):
                assert row[key + "_iterations"] == (int(n) if stage in ("balanced", key) else 32)
        if topic == 31:
            assert row["frames"] == row["workload_submits"] == (2 if "-cross-" in name else 1)
            assert row["graphics_first"] == name.endswith("-ba")
            assert row["draws"] == row["dispatch_chunks"] == 1
        if topic in (33, 37):
            assert row["workload_submits"] == 2
            assert row["semaphore"] == name.endswith("-dependent")
            assert (row["producer_family"] != row["queue_family"]) == (
                "-compute-" in name or "-transfer-" in name)
            assert row["producer_queue_index"] == int("-dual-" in name)
            if topic == 37:
                assert row["copy_bytes"] == 4*1024*1024
        if topic == 34:
            assert row["frames"] == row["draws"] == row["workload_submits"] == 8
            assert row["reuse_waits"] == 8 - row["slots"] and row["slots"] == int(name[-1])
        if topic == 35:
            assert row["draws"] == 32
        if topic == 36:
            assert row["cs_invocations"] == 262144 and row["dispatch_chunks"] == int(name.split("-")[-1])
        if topic == 38:
            assert row["leg_px"] == int(name.split("-")[-1]) and row["triangles"] == 16
        if topic == 39:
            assert row["passes"] == (2 if "-split-" in name else 1)
            assert row["load"] == row["workload_submit"] == int("-load-" in name)
            assert row["discard_msaa"] == name.endswith(("discard", "transient"))
    # Execution-only barriers must preserve independent results. Real
    # dependencies must change them, with distinct vertex and fragment inputs.
    checks = {data["32-" + op]["color_checksum"] for op in ("none", "vs", "ps", "all")}
    assert len(checks) == 1
    checks.update(data["32-read-" + stage]["color_checksum"] for stage in ("vs", "ps"))
    assert len(checks) == 3

    path = out / "trace.json"
    cmd = [exe, "--test", "p2", "--json", str(path), "--op"]
    proc = subprocess.run(cmd + ["34-slots-3"], text=True, stderr=subprocess.STDOUT,
                          stdout=subprocess.PIPE, check=True)
    assert not any(s in proc.stdout for s in ("VUID-", "Validation Error", "SYNC-HAZARD")), proc.stdout
    trace = json.loads(path.read_text())
    assert trace["verified"] is None and trace["results"] == []
    path.unlink()
    for invalid in ["00-unknown", "31-alu-alu-same-ab --iterations 8", "34-slots-1 --frames 4",
                    "32-read-vs --wave-size 8", "40-solid --fixed-passes 1"]:
        proc = subprocess.run(cmd + invalid.split())
        assert proc.returncode == 1 and not path.exists(), invalid
