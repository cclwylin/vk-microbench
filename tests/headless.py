"""Exercise the executable with no display server, WSI extensions or timing queries."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from captures import check_manifest, unique_keys
from presets import validation_failed


exe = sys.argv[1]
env = os.environ.copy()
for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"):
    env.pop(key, None)


def run(args, error=None):
    path = root / "result.json"
    cmd = [exe, *args.split(), "--json", path]
    proc = subprocess.run(cmd, env=env, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=90)
    assert not validation_failed(proc.stdout, True), (args, proc.stdout)
    if error:
        assert proc.returncode == 1 and error in proc.stdout and not path.exists(), (args, proc.stdout)
        return
    assert proc.returncode == 0, (args, proc.stdout)
    row = json.loads(path.read_text(), object_pairs_hook=unique_keys)
    path.unlink()
    check_manifest(path, row)
    assert row["mode"] in ("trace", "serial") and row["submit_count"] > 0
    assert row["verified"] is (True if "--verify" in cmd else None)
    for ext in row["enabled_extensions"] + row["enabled_instance_extensions"]:
        assert "surface" not in ext and "swapchain" not in ext, ext
    for item in row["results"]:
        assert not {"ms_per_pass", "value", "unit"}.intersection(item)
    return row


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    batch = run("--profile smoke")
    assert batch["profile"] == "smoke" and batch["test"] == "all"
    assert batch["fixed_passes"] == 1 and batch["submit_count"] == 5
    assert [(r["test"], r["workload_submit"], r["draw_calls"], r["work_per_pass"])
            for r in batch["results"]] == [
                ("triangle", 1, 1, 64), ("pixel", 2, 1, 1024), ("texel", 4, 1, 1024)]
    pixel = run("--width 17 --layers=2 --profile smoke --test pixel --height=9 --fixed-passes 3 --verify")
    assert pixel["image_checksum"] >= 0 and pixel["submit_count"] == 2
    assert len(pixel["results"]) == 1
    assert pixel["results"][0]["draw_calls"] == 6 and pixel["results"][0]["work_per_pass"] == 306
    tri = run("--triangles 11 --profile=smoke --test triangle")
    assert tri["results"][0]["work_per_pass"] == 11
    tex = run("--test texel --samples 3 --profile smoke --tex-size 16")
    assert tex["results"][0]["work_per_pass"] == 3072 and "tex=16x16" in tex["results"][0]["config"]

    vs = run("--test stage --op vs --profile smoke")
    assert vs["vertices"] == 384 and vs["iterations"] == vs["draws"] == 1
    small = run("--test stage --vertices=6 --op vs --profile smoke --iterations 5")
    assert small["vertices"] == 6 and small["iterations"] == 5
    ps = run("--profile smoke --test stage --op ps")
    assert ps["width"] == ps["height"] == 32 and ps["iterations"] == 1
    ps = run("--test stage --op ps --width 37 --profile smoke --height 13")
    assert (ps["width"], ps["height"]) == (37, 13)
    cs = run("--test stage --op cs --profile smoke --verify")
    assert cs["groups_x"] == cs["fma_per_invocation"] == cs["workload_submits"] == 1
    assert cs["local_size"] == cs["invocations"] == 64
    assert cs["submit_count"] == 2 and cs["workload_submit"] == 0
    custom = "--test stage --op cs --groups 3 --iterations 17 --local-size 8 --verify"
    scaled = run(custom + " --profile smoke")
    assert scaled["total_fma"] == 3 * 8 * 17
    assert scaled == run("--profile smoke " + custom)
    for op in ("ps", "cs"):
        flags = "--test stage --op " + op
        full = run("--profile full " + flags)
        assert full == dict(run(flags), profile="full")
        if op == "ps":
            assert full["width"] == full["height"] == 256 and full["iterations"] == 128
        else:
            assert full["total_fma"] == 64 * 64 * 128

    split = run("--test command --op dispatch-split --commands 3 --profile smoke --verify")
    assert split["dispatches"] == 3 and split["groups_x"] == 1
    fma = run("--test fma --profile smoke --chains 8 --verify")
    assert fma["total_fma"] == 8 * 64
    chase = run("--profile smoke --test memory --op chase --verify")
    assert chase["working_set_bytes"] == 4096 and chase["dependent_loads"] == 64
    copy = run("--kib 8 --test memory --op copy --profile smoke --verify")
    assert copy["read_bytes"] == copy["write_bytes"] == 8192
    overlap = run("--profile smoke --test overlap --verify")
    assert overlap["frames"] == overlap["workload_submits"] == 2 and overlap["iterations"] == 1
    serial = run("--frames 3 --test overlap --overlap-mode serial --profile smoke --iterations=2")
    assert serial["mode"] == "serial" and serial["submit_count"] == 3 and serial["iterations"] == 2

    for flags, error in [
        ("--profile trace", "--profile"), ("--profile smoke --profile full", "--profile"),
        ("--profile smoke --test p1 --op 14-half", "fixed"),
        ("--profile smoke --test overlap --overlap-mode clock", "timing"),
        ("--profile smoke --target-ms 1", "timing"), ("--profile smoke --repeats 2", "timing"),
        ("--test stage --op vs --vertices 4", "multiple of 3"),
        ("--test stage --op vs --vertices 24579", "--vertices"),
        ("--test stage --op ps --vertices 6", "--vertices"),
        ("--test memory --op copy --iterations 3", "--iterations"),
        ("--test stage --op cs --width 1", "--width"), ("--test fma --frames 3", "--frames"),
        ("--device=", "--device"), ("--device xyz", "--device"), ("--json=", "--json"),
        ("--width 8oops", "--width"), ("--samples 0", "--samples"), ("--triangles -1", "--triangles"),
        ("--height 4294967296", "--height"), ("--depth foo", "--depth"),
        ("--aniso nan", "--aniso"), ("--target-ms inf", "--target-ms"),
    ]:
        run(flags, error)

    # The exact runner selection must launch one unscaled case, including its real readback.
    out = root / "one"
    subprocess.run([sys.executable, "-B", tools / "p0.py", "--bin", exe, "--case", "05-cs-32",
                    "--run", "--verify", "--strict-validation", "--timeout", "90", "--out", out],
                   env=env, check=True)
    assert list(out.iterdir()) == [out / "05-cs-32.json"]
    selected = json.loads((out / "05-cs-32.json").read_text())
    assert selected["verified"] is True and selected["total_fma"] == 4096 * 32
    print("Headless CLI and exact case selection passed")
