"""Functional checks for trace/serial overlap readback on an executing device."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def run(cmd, path):
    result = subprocess.run(cmd, text=True, stderr=subprocess.STDOUT, stdout=subprocess.PIPE)
    assert result.returncode == 0, (cmd, result.stdout)
    for tag in ("Validation Error", "Validation Warning", "VUID-", "SYNC-HAZARD"):
        assert tag not in result.stdout, (cmd, result.stdout)
    data = json.loads(path.read_text())
    path.unlink()
    return data


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "overlap.json"
    base = [sys.argv[1], "--test", "overlap", "--json", str(path)]
    for mode in ("trace", "serial"):
        for order, frames, iterations in (("before", 2, 1), ("after", 8, 5)):
            cmd = base + ["--overlap-mode", mode, "--cs-order", order,
                          "--frames", str(frames), "--iterations", str(iterations)]
            capture = run(cmd, path)
            assert capture["mode"] == mode and capture["cs_order"] == order
            assert capture["verified"] is None and capture["results"] == []
            assert capture["workload_submit"] == 0 and capture["workload_submits"] == frames
            assert capture["submit_count"] == frames and capture["submits_per_frame"] == 1
            assert "image_checksum" not in capture and "compute_checksum" not in capture

            verified = run(cmd + ["--verify"], path)
            # One image read per frame and one batched CS read after all frame submits.
            for field in ("image_checksum", "compute_checksum"):
                value = verified.pop(field)
                assert type(value) is int and 0 <= value < 2**32
            assert verified == dict(capture, verified=True, submit_count=2 * frames + 1)

    invalid = subprocess.run(base + ["--overlap-mode", "clock", "--verify"],
                             text=True, stderr=subprocess.STDOUT, stdout=subprocess.PIPE)
    assert invalid.returncode == 1 and not path.exists(), invalid.stdout
