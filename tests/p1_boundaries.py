"""Verify optional P1 lane masks and atomic fan-in without expanding --list-p1."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


exe = sys.argv[1]
catalog = subprocess.check_output([exe, "--list-p1"], text=True).splitlines()
assert len(catalog) == 196
assert not any("-prefix-" in op or "-fan-" in op for op in catalog)


def run(path, op, wave, valid=True):
    cmd = [exe, "--test", "p1", "--op", op, "--wave-size", str(wave),
           "--verify", "--json", str(path)]
    result = subprocess.run(cmd, text=True, stderr=subprocess.STDOUT, stdout=subprocess.PIPE)
    if not valid:
        assert result.returncode == 1 and not path.exists(), (cmd, result.stdout)
        return
    assert result.returncode == 0, (cmd, result.stdout)
    for tag in ("Validation Error", "Validation Warning", "VUID-", "SYNC-HAZARD"):
        assert tag not in result.stdout, (cmd, result.stdout)
    record = json.loads(path.read_text())
    path.unlink()
    assert record["op"] == op and record["verified"] is True and record["results"] == []
    assert record["invocations"] == 4096 and record["local_size"] == 64
    assert record["workload_submits"] == 1
    return record


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "case.json"
    for wave in (4, 8, 16, 32, 64):
        for n in (0, 1, wave // 2, wave - 1, wave):
            record = run(path, f"14-prefix-{n}", wave)
            assert record["logical_wave"] == wave and record["first_branch_lanes"] == n
            assert record["workload_submit"] == 0
        run(path, f"14-prefix-{wave + 1}", wave, valid=False)

    for memory in ("ssbo", "shared"):
        for n in (1, 2, 4, 8, 16, 32, 64):
            # Explicit fan-in remains fixed even when the logical wave differs.
            record = run(path, f"19-{memory}-fan-{n}", 8)
            assert record["fan_in"] == n and record["atomic_adds"] == 4096 * 32
            assert record["workload_submit"] == int(memory == "ssbo")
        assert run(path, f"19-{memory}-wave", 8)["fan_in"] == 8

    for op in ("14-prefix-", "14-prefix--1", "14-prefix-1x", "19-ssbo-fan-0",
               "19-shared-fan-3", "19-ssbo-fan-128", "19-shared-fan-2x"):
        run(path, op, 32, valid=False)
