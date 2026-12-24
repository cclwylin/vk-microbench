"""Run one small validated batch and check the capture contract across all suites."""
import csv
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
exe = sys.argv[1]


def module_hash(header, symbol):
    # Calculate independently from the embedded words, without a shader compiler.
    text = (root / header).read_text().split(symbol + "[] = {", 1)[1].split("}", 1)[0]
    h = 14695981039346656037
    for word in re.findall(r"\d+", text):
        for byte in int(word).to_bytes(4, "little"):
            h = ((h ^ byte) * 1099511628211) % (1 << 64)
    return f"{h:016x}"


def run(out, suite):
    cmd = [sys.executable, "-B", root / "tools" / f"p{suite}.py", "--bin", exe, "--out", out,
           "--run", "--verify", "--profile", "smoke", "--strict-validation", "--timeout", "90"]
    proc = subprocess.run(cmd, text=True, capture_output=True)
    print(proc.stderr, end="")
    if suite == 6 and proc.returncode == 1 and "P6 passed 0, skipped 2" in proc.stderr:
        return  # RT is optional on software ICDs.
    assert proc.returncode == 0, proc.stdout + proc.stderr


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    for suite in range(7):
        run(out, suite)
    index = subprocess.check_output([sys.executable, "-B", root / "tools/captures.py", out], text=True)
    rows = list(csv.DictReader(io.StringIO(index)))
    cases = {}
    for row in rows:
        name = row["case_id"]
        data = cases[name] = json.loads((out / row["manifest"]).read_text())
        assert data["case_id"] == name and data["verified"] is True, name
        assert data["device"] and data["driver_version"] >= 0 and data["queue_family"] >= 0
        assert data["device_uuid"] is None or re.fullmatch("[0-9a-f]{32}", data["device_uuid"])
        assert data["submit_count"] > data["workload_submit"] + data["workload_submits"], name
        assert data["spirv_hash_algorithm"] == "fnv1a64-le"
        assert data["spirv_hashes"] and all(re.fullmatch("[0-9a-f]{16}", h) for h in data["spirv_hashes"])
        for key in ("enabled_features", "enabled_extensions", "enabled_instance_extensions", "spirv_hashes"):
            assert isinstance(data[key], list) and len(set(data[key])) == len(data[key])
        assert "ms_per_pass" not in json.dumps(data)
    expected = {"01-after-trace", "06-fma-16-c1", "08-chase-4k", "09-copy-r1", "10-base-1",
                "14-half", "19-ssbo-group", "32-read-vs", "39-clear-single-1x-store",
                "44-draw-generated", "58-vs-d1-event", "64-lane-discard", "78-64-halve", "85-16-instance"}
    assert expected <= cases.keys() <= expected | {"46-shuffle-1", "89-512tris", "95-query"}
    assert cases["08-chase-4k"]["spirv_hashes"] == [module_hash("baseline_spv.h", "kChaseComp")]
    assert cases["10-base-1"]["spirv_hashes"] == sorted(module_hash("shaders_spv.h", symbol)
                                                      for symbol in ("kQuadVert", "kConstFrag"))
    assert cases["10-base-1"]["image_checksum"] >= 0
    assert cases["01-after-trace"]["workload_submits"] == 4
    if "46-shuffle-1" in cases:
        assert cases["46-shuffle-1"]["enabled_features"] == ["computeFullSubgroups"]
    for name in ("89-512tris", "95-query"):
        if name in cases:
            assert cases[name]["enabled_features"] == ["accelerationStructure", "bufferDeviceAddress", "rayQuery"]
            assert "VK_KHR_ray_query" in cases[name]["enabled_extensions"]
    print(f"Verified {len(cases)} smoke manifests")
