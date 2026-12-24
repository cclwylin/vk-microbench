"""Check all P5 fixed workloads and their trace metadata on a Vulkan device."""
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe = sys.argv[1]
runner = Path(__file__).resolve().parents[1] / "tools" / "p5.py"
names = subprocess.check_output([exe, "--list-p5"], text=True).splitlines()
counts = [8, 8, 6, 8, 4, 6, 6, 9, 9, 4, 6, 10, 4, 6, 6, 6]
assert Counter(int(name[:2]) for name in names) == dict(enumerate(counts, 73))
assert len(set(names)) == 106


def check_map(row):
    commands = row["command_map"]
    assert len(commands) == row.get("draws", 0) + row["dispatches"]
    assert row["frames"] == row["workload_submits"] == row["command_buffers"]
    for i, c in enumerate(commands):
        frame, index = divmod(i, len(commands) // row["frames"])
        assert c["frame_id"] == c["command_buffer_id"] == frame
        assert c["submit_id"] == row["workload_submit"] + frame
        assert c["command_index"] == index
        if row["topic"] <= 76:
            assert c["role"] and c["kind"] in ("draw", "dispatch")
            for source in c["inputs"]:
                producer = source["producer"]
                if producer is not None:
                    assert 0 <= producer < i
                    assert commands[producer]["kind"] != c["kind"]


def schedule(name, row):
    check_map(row)
    topic, commands = row["topic"], row["command_map"]
    assert row["vertices_per_draw"] == 24576 and row["invocations_per_dispatch"] == 65536
    assert row["workload_submit"] == {73: 0, 74: 32, 75: 1, 76: 0}[topic]
    if topic == 73:
        assert row["frames"] == 32 and row["spike_frame"] == 8
        assert row["serial"] == name.endswith("-serial")
        assert row["spike_stage"] == ["uniform", "vs", "ps", "cs"].index(name.split("-")[1])
        for stage in ("vs", "ps", "cs"):
            steps = [c[stage+"_iterations"] for c in commands[stage == "cs"::2]]
            assert steps == ([36]*8 + [128] + [32]*23 if stage in name else [36]*32)
            assert sum(steps) == row["steps_per_stage"] == 1152
        for c in commands:
            f = c["frame_id"]
            assert c.get("execution_after_frame") == (f-1 if f and row["serial"] else None)
    if topic == 74:
        assert row["frames"] == 16
        assert row["image_dependencies"] == (16 if "-image-" in name else 0)
        assert row["history_dependencies"] == (15 if name.endswith("-history") else 0)
        for i in range(16):
            draw, cs = commands[2*i:2*i+2]
            hist, color = draw["inputs"][0], cs["inputs"][0]
            assert hist["stage"] == ("PS" if "-ps-" in name else "VS")
            assert hist["producer"] == (2*i-1 if i and row["real_history"] else None)
            assert color["stage"] == "CS"
            assert color["producer"] == (2*i if row["real_image"] else None)
    if topic in (75, 76):
        assert row["frames"] == 1 and row["late_barrier"] == name.endswith("-late")
    if topic == 75:
        n = row["consumer_draw"]
        assert row["barrier_before_draw"] == (n if row["late_barrier"] else 1)
        assert [i for i, c in enumerate(commands) if c["role"] == "consumer"] == [n]
        assert [c["inputs"][0]["producer"] for c in commands[1:]] == [
            0 if i == n else None for i in range(1, 9)]
    if topic == 76:
        assert [c["cs_iterations"] for c in commands[:2]] == ([8, 128] if "-skew-" in name else [68, 68])
        vs = int("ps-first" in name)
        assert {s["stage"]: s["producer"] for s in commands[2]["inputs"]} == {"VS": vs, "PS": 1-vs}


def compute(name, row):
    topic = row["topic"]
    assert row["workload_submits"] == 1
    assert row["invocations_per_dispatch"] == row["groups_x"] * row["groups_y"] * row["local_size"]
    assert row["invocations"] == row["invocations_per_dispatch"] * row["dispatches"]
    if topic == 77:
        steps = row["lane_steps"]
        assert len(steps) == 64 and sum(steps) == row["updates_per_group"] == 4096
        assert row["total_updates"] == 1048576
        assert sorted(steps) == ([64]*64 if "uniform" in name else [16]*32 + [112]*32)
    if topic == 78:
        assert row["subgroup"] == name.endswith("subgroup")
        if row["subgroup"]:
            width = row["subgroup_size"]
            assert width > 0 and width & (width - 1) == 0
        else:
            assert "subgroup_size" not in row
        assert row["inputs_per_group"] == int(name.split("-")[1])
    if topic == 79:
        assert row["lookahead"] == int(name.split("-")[-1])
        assert row["loads_per_lane"] * row["invocations"] == 1048576
    if topic == 80:
        tile = row["tile"]
        assert tile*row["groups_x"] == tile*row["groups_y"] == 1024
        assert row["shared_pitch"] == (0 if "direct" in name else tile + ("padded" in name))
        assert row["read_bytes"] == row["write_bytes"] == 4194304
    if topic in (81, 83, 84):
        check_map(row)
        phases = [c["phase"] for c in row["command_map"]]
        if topic == 81:
            assert phases == {"aab": ["A1", "A2", "B"], "aba": ["A1", "B", "A2"],
                              "baa": ["B", "A1", "A2"]}[name.split("-")[-1]]
            assert row["loads_per_phase"] * row["line_bytes"] == row["working_set_kib"]*1024
        if topic == 83:
            assert phases == ["produce", "consume"] and row["read_produced"] == ("written" in name)
            assert row["invocations_per_dispatch"]*4 == row["working_set_kib"]*1024
        if topic == 84:
            assert phases == ["first", "second"] and row["blocks"] == row["groups_x"]
            assert row["block_bytes"] == 128 and row["probe_offset_bytes"] == int(name.split("offset")[1])
    if topic == 82:
        assert row["atomic_adds"] == row["counters"] * 32 == 131072
        assert row["stride_words"] == int(name.split("-")[-1])


def graphics(name, row):
    topic = row["topic"]
    assert row["width"] == row["height"] == 256 and row["draws"] == row["workload_submits"] == 1
    if topic == 85:
        assert row["instances"] * row["vertices_per_instance"] == 1536
        assert row["input_bytes"] == row["attribute_bytes"] * (1536 if name.endswith("vertex") else 256)
    if topic == 86:
        assert row["changed_pixels"] == 16384
        assert row["render_width"] == row["render_height"] == (128 if name.endswith("tight") else 256)
    if topic == 87:
        assert row["samples"] == 4 and row["shader_mask"] == name.endswith("-ps")
        assert row["written_samples"] == bin(row["sample_mask"]).count("1")*65536
    if topic == 88:
        assert row["texture_layers"] == (1 if name.endswith("atlas") else 16)
        assert row["texture_layers"]*row["texture_side"]**2 == row["texel_fetches"] == 65536


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    subprocess.run([sys.executable, "-B", str(runner), "--bin", exe, "--run", "--verify",
                    "--out", tmp], check=True, stdout=subprocess.DEVNULL)
    for name in names:
        path = out / (name + ".json")
        if not path.exists():
            assert name.endswith("-subgroup") or name.startswith("87-"), name
            continue
        row = json.loads(path.read_text())
        assert row["verified"] is True and row["mode"] == "trace" and row["results"] == []
        check = schedule if row["topic"] <= 76 else compute if row["topic"] <= 84 else graphics
        check(name, row)

    result = out / "trace.json"
    cmd = [exe, "--test", "p5", "--json", str(result), "--op"]
    for name in ("75-draw5-late", "84-256-offset16", "86-offset1-tight"):
        subprocess.run(cmd + [name], check=True, stdout=subprocess.DEVNULL)
        reference = json.loads((out / (name+".json")).read_text())
        capture = json.loads(result.read_text())
        end = capture["workload_submit"] + capture["workload_submits"]
        assert reference["submit_count"] > end  # verification readback
        assert capture == dict(reference, verified=None, submit_count=end)
        result.unlink()
    for args in (["00-unknown"], ["73-ps-free", "--frames", "2"], ["77-uniform", "--wave-size", "8"]):
        assert subprocess.run(cmd + args).returncode == 1 and not result.exists()
