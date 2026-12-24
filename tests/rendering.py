"""Check render-pass and dynamic rendering parity at fixed draw and pixel counts."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from presets import validation_failed

exe = sys.argv[1]
paths = ("renderpass", "dynamic", "dynamic-khr")
counts = (1, 4, 16, 64)


def run(directory, verify):
    cmd = [sys.executable, "-B", tools / "p2.py", "--bin", exe, "--boundaries", "--run",
           "--strict-validation", "--out", directory, "--timeout", "90"]
    if os.environ.get("VK_MICROBENCH_REQUIRE_RENDERING") == "1":
        cmd.append("--require-all")
    if verify:
        cmd.append("--verify")
    proc = subprocess.run(cmd, capture_output=True, text=True)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    return {p.stem: json.loads(p.read_text()) for p in directory.glob("*.json")}


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    checked = run(root / "verified", True)
    trace = run(root / "trace", False)
    assert trace.keys() == checked.keys()
    images, shaders = set(), set()
    for mode in paths:
        names = [f"39-{mode}-{n}" for n in counts]
        if mode != "renderpass" and not any(name in checked for name in names):
            print("Device does not support", mode)
            continue
        for name, n in zip(names, counts):
            row = trace[name]
            verified = checked[name]
            images.add(verified.pop("image_checksum"))
            shaders.add(tuple(row["spirv_hashes"]))
            assert row["verified"] is None and "image_checksum" not in row
            assert verified == dict(row, verified=True, submit_count=2), name
            assert row["workload_submit"] == 0 and row["workload_submits"] == row["submit_count"] == 1
            assert row["mode"] == "trace" and row["results"] == [] and row["rendering_path"] == mode
            assert row["width"] == row["height"] == 256 and row["msaa"] == 1
            assert row["draws"] == n * row["draws_per_pass"] == 64
            assert row["covered_pixels"] == 256 * 256
            assert row["passes"] == row["store_passes"] == n and row["clear_passes"] == 1
            assert row["load_passes"] == row["inter_pass_barriers"] == n - 1
            assert ("dynamicRendering" in row["enabled_features"]) == (mode != "renderpass")
            assert ("VK_KHR_dynamic_rendering" in row["enabled_extensions"]) == (mode == "dynamic-khr")
    # Reconstruct the expected RGBA8 gradient independently of both Vulkan paths.
    expected = 2166136261
    for y in range(256):
        for x in range(256):
            for byte in (x, y, 64, 255):
                expected = ((expected ^ byte) * 16777619) & 0xffffffff
    assert images == {expected}
    assert len(shaders) == 1 and len(next(iter(shaders))) == 2

    for op in ("39-dynamic-0", "39-dynamic-2", "39-renderpass-65", "39-dynamic-khr-4x"):
        file = root / "bad.json"
        proc = subprocess.run([exe, "--test", "p2", "--op", op, "--json", file],
                              text=True, capture_output=True)
        assert proc.returncode == 1 and not file.exists() and not validation_failed(proc.stdout + proc.stderr, True)
