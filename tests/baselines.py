"""Vulkan integration checks. Requires an executing ICD, not a no-op mock."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def run(args, invalid=False):
    cmd = [exe, *args.split(), "--json", str(result)]
    result.unlink(missing_ok=True)
    p = subprocess.run(cmd, text=True, stderr=subprocess.STDOUT, stdout=subprocess.PIPE)
    if any(tag in p.stdout for tag in ("Validation Error", "VUID-", "SYNC-HAZARD")):
        raise AssertionError(p.stdout)
    if invalid:
        assert p.returncode == 1 and not result.exists(), (args, p.stdout)
        return
    assert p.returncode == 0, (args, p.stdout)
    data = json.loads(result.read_text())
    if "--verify" in cmd:
        assert data["verified"] is True, args
    return data


def check():
    for n in [1, 4, 16]:
        draw = run(f"--test command --op draw-split --commands {n}")
        assert draw["draws"] == n and draw["vertices_per_draw"]*n == 24576
        cs = run(f"--test command --op dispatch-split --commands {n} --verify")
        assert cs["dispatches"] == n and cs["groups_x"]*n == 64 and cs["invocations"] == 4096
    for op in ["draw-zero", "draw-min", "dispatch-zero", "dispatch-min", "empty"]:
        d = run(f"--test command --op {op} --commands 16")
        if op == "empty":
            assert d["empty_command_buffers"] == 16
        elif op.startswith("draw"):
            assert d["vertices"] == (0 if op == "draw-zero" else 48)
        else:
            assert d["invocations"] == (0 if op == "dispatch-zero" else 16)

    for op in ["vs", "ps"]:
        d = run(f"--test stage --op {op} --iterations 16")
        assert d["vertices"] == (3 if op == "ps" else 24576)
    for local in [32, 64, 128]:
        d = run(f"--test stage --op cs --groups {4096//local} --local-size {local} --verify")
        assert d["invocations"] == 4096
    for n in [1, 2, 4, 8]:
        fma = run(f"--test fma --chains {n} --iterations 64 --verify")
        assert fma["total_fma"] == 4096*64 and fma["chains"] == n
    for steps in (17, 1023, 1025):
        chase = run(f"--test memory --op chase --kib 4 --steps {steps} --verify")
        assert chase["invocations"] == 1 and chase["read_bytes"] == 4*steps
    for op in ["read", "write", "copy"]:
        for req in [1, 4, 16]:
            d = run(f"--test memory --op {op} --requests {req} --kib 64 --verify")
            assert d["read_bytes"] == (0 if op == "write" else 65536)
            assert d["write_bytes"] == (1024 if op == "read" else 65536)
            assert d["invocations"] == 256 and d["words_per_invocation"] == 64
    trace = run("--test all --fixed-passes 2 --width 64 --height 64 --triangles 128 --layers 3")
    assert len(trace["results"]) == 19
    assert [r["workload_submit"] for r in trace["results"]] == [
        *range(1, 20, 2), *range(20, 25), *range(26, 33, 2)]
    assert trace["submit_count"] == 33
    for row in trace["results"]:
        assert "ms_per_pass" not in row and "value" not in row
        assert row["draw_calls"] == (6 if row["test"] == "pixel" else 2)
    for variant in ("", "--depth on", "--blend on", "--msaa 4"):
        flags = "--test pixel --no-sweep --fixed-passes 2 --width 64 --height 32 --layers 3 " + variant
        checked = run(flags + " --verify --case-id test-pixel")
        clean = run(flags + " --case-id test-pixel")
        assert checked["case_id"] == clean["case_id"] == "test-pixel"
        assert checked["image_checksum"] >= 0 and "image_checksum" not in clean
        assert clean["submit_count"] == 1 and checked["submit_count"] == 2
        assert checked["workload_submit"] == clean["workload_submit"] == 0
        assert checked["spirv_hashes"] == clean["spirv_hashes"]
    for bad in ["texel --filter invalid --fixed-passes 1", "triangle --topology invalid --fixed-passes 1",
                "pixel --fixed-passes 1 --verify", "pixel --verify --no-sweep",
                "pixel --fixed-passes 1 --no-sweep --format rgba16f --verify", "fma --case-id a/b",
                "fma --case-id=", "command --op bad", "command --op draw-split --commands 3",
                "command --op dispatch-split --commands 3", "fma --chains 3",
                "fma --iterations 6 --chains 4", "stage --op vs --verify",
                "memory --op copy --requests 2", "memory --op chase --requests 4",
                "stage --op ps --local-size 32", "memory --op chase --kib 0",
                "memory --op read --requests 16 --local-size 128 --kib 4",
                "pixel --fixed-passes 0", "overlap --fixed-passes 1", "missing"]:
        run("--test " + bad, invalid=True)


if __name__ == "__main__":
    exe = sys.argv[1]
    with tempfile.TemporaryDirectory() as tmp:
        result = Path(tmp) / "record.json"
        check()
    print("Baseline checks passed")
