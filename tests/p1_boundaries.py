"""Verify optional P1 lane masks, shared strides and atomic fan-in."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


exe = sys.argv[1]
catalog = subprocess.check_output([exe, "--list-p1"], text=True).splitlines()
assert len(catalog) == 196
assert not any("-prefix-" in op or "-fan-" in op for op in catalog)
assert [op for op in catalog if op.startswith("18-")] == [
    f"18-stride{n}" for n in (0, 1, 2, 4, 8, 16, 32, 33)]


def run(path, op, wave=None, valid=True):
    cmd = [exe, "--test", "p1", "--op", op, "--verify", "--json", str(path)]
    if wave is not None:
        cmd += ["--wave-size", str(wave)]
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

    for n in (0, 1, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33):
        record = run(path, f"18-stride{n}")
        assert record["stride_words"] == n and record["stride_bytes"] == 4*n
        assert record["shared_bytes"] == 64 * 33 * 4 and record["loads_per_lane"] == 32
        assert record["workload_submit"] == 0
    for op in ("18-stride", "18-stride-1", "18-stride34", "18-stride3x"):
        run(path, op, valid=False)
    run(path, "18-stride31", 32, valid=False)

    for memory, scope in (("ssbo", 4096), ("shared", 64)):
        for n in (1, 2, 3, 4, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64):
            # Explicit fan-in remains fixed even when the logical wave differs.
            record = run(path, f"19-{memory}-fan-{n}", 8)
            assert record["fan_in"] == n and record["atomic_adds"] == 4096 * 32
            assert record["scope_lanes"] == scope
            assert (record["full_counters_per_scope"], record["tail_lanes"]) == divmod(scope, n)
            assert record["workload_submit"] == int(memory == "ssbo")
        assert run(path, f"19-{memory}-wave", 8)["fan_in"] == 8
    global_counter = run(path, "19-ssbo-global")
    assert global_counter["fan_in"] == 4096 and global_counter["full_counters_per_scope"] == 1
    assert global_counter["tail_lanes"] == 0

    for op in ("14-prefix-", "14-prefix--1", "14-prefix-1x", "19-ssbo-fan-0",
               "19-shared-fan-65", "19-ssbo-fan-128", "19-shared-fan-2x"):
        run(path, op, 32, valid=False)
