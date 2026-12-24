"""Verify the P4 catalog, workload metadata and trace mapping on a Vulkan device."""
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe = sys.argv[1]
runner = Path(__file__).resolve().parents[1] / "tools" / "p4.py"
names = subprocess.check_output([exe, "--list-p4"], text=True).splitlines()
counts = [8, 12, 6, 5, 8, 6, 8, 6, 9, 4, 9, 4, 4, 6, 4, 8]
assert Counter(int(name[:2]) for name in names) == dict(enumerate(counts, 57))
assert len(set(names)) == 107


def check_commands(row):
    frames, buffers = row["frames"], row["command_buffers"]
    first, submits = row["workload_submit"], row["workload_submits"]
    assert frames >= buffers >= submits >= 1
    commands = row["command_map"]
    assert len(commands) == row["draws"] + row["dispatches"]
    next_index = Counter()
    for i, c in enumerate(commands):
        if row["topic"] == 59:
            n = row["strips_per_batch"]
            frame = 0
            assert c["strip"] == (i // (2*n))*n + i % n
            kind = (i // n) % 2
        else:
            frame, kind = divmod(i, 2)
        cb = frame * buffers // frames
        assert c["kind"] == ("draw", "dispatch")[kind]
        assert c["frame_id"] == frame and c["submit_id"] == first + frame * submits // frames
        assert c["command_buffer_id"] == cb and c["command_index"] == next_index[cb]
        next_index[cb] += 1
    assert len(next_index) == buffers


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    subprocess.run([sys.executable, "-B", str(runner), "--bin", exe, "--run", "--verify",
                    "--out", tmp], check=True, stdout=subprocess.DEVNULL)
    data = {p.stem: json.loads(p.read_text()) for p in out.glob("*.json")}
    for name in set(names) - data.keys():
        assert name.startswith(("62-", "65-texel-", "69-", "72-")) or name.endswith("-ballot"), name
    checksums = {}
    for name, row in data.items():
        topic = row["topic"]
        assert row["verified"] is True and row["results"] == [] and row["mode"] == "trace"
        assert topic == int(name[:2])
        if topic <= 60:
            check_commands(row)
        if topic == 57:
            assert row["frames"] == row["workload_submits"] == 32
            assert row["serial"] == name.endswith("-serial")
            for stage in ("vs", "ps", "cs"):
                assert row[stage+"_iterations"] == (128 if stage in name else 32)
        if topic == 58:
            lag = row["frame_delta"]
            assert lag == row["workload_submit"] and row["dependencies"] == 16-lag
            assert row["events"] == (16-lag if name.endswith("-event") else 0)
        if topic == 59:
            assert row["draws"] == row["dispatches"] == 16
            assert row["height"] == 16*row["strip_height"]
            assert row["all_commands"] == name.endswith("-all")
        if topic == 60:
            assert row["frames"] == 16
            assert name == f'60-cb{row["command_buffers"]}-submit{row["workload_submits"]}'
        if 61 <= topic <= 68:
            assert row["invocations"] == row["groups_x"] * row["local_size"]
            assert row["output_words"] > 0
        if topic == 61:
            assert row["updates_per_lane"] == 64 and row["gap"] in (0, 4, 16, 64)
            assert row["working_set_kib"] in (64, 8192)
        if topic == 62:
            assert row["tail_lanes"] == 1 + (row["local_size"]-1) % row["subgroup_size"]
        if topic == 63:
            assert row["ballot"] == name.endswith("-ballot")
            if row["ballot"]:
                width = row["subgroup_size"]
                assert width > 0 and width & (width - 1) == 0
            else:
                assert "subgroup_size" not in row
            assert row["kept"] == {"eighth": 512, "half": 2048, "even": 2048, "all": 4096}[name.split("-")[1]]
        if topic == 64:
            assert row["atomic_adds"] == 131072 and row["use_old"] == name.endswith("-use")
        if topic == 65:
            assert row["table_bytes"] == 16384 and row["loads_per_lane"] == 16
        if topic == 66:
            assert row["write_bytes"] == 4194304 and row["words_per_line"] in (1, 4, 8, 16)
        if topic == 67:
            assert row["local_x"]*row["local_y"] == 64
            assert row["width"]*row["height"] == row["invocations"]
        if topic == 68:
            assert row["unique_lines"]*row["groups_per_line"] == row["active_lanes"] == 1024
        if topic == 69:
            assert row["expected_pass_pixels"] == 32768
        if topic == 70:
            assert row["draws"] == 256 and row["blend"] == name.endswith("-blend")
            assert checksums.setdefault(row["blend"], row["image_checksum"]) == row["image_checksum"]
        if topic == 71:
            assert row["gather"] == ("gather" in name) and row["random"] == name.endswith("-random")
            assert row["samples_per_pixel"] == 4
        if topic == 72:
            assert row["linear"] == name.endswith("-linear")
            assert row["texture_bytes"] == {"rgba8": 4194304, "bc1": 524288,
                                             "etc2": 524288, "astc": 1048576}[name.split("-")[1]]

    result = out / "trace.json"
    cmd = [exe, "--test", "p4", "--json", str(result), "--op"]
    subprocess.run(cmd + ["60-cb4-submit1"], check=True)
    capture = json.loads(result.read_text())
    end = capture["workload_submit"] + capture["workload_submits"]
    assert data["60-cb4-submit1"]["submit_count"] > end  # verification readback
    assert capture == dict(data["60-cb4-submit1"], verified=None, submit_count=end)
    result.unlink()
    for args in (["00-unknown"], ["57-balanced-free", "--frames", "2"]):
        assert subprocess.run(cmd + args).returncode == 1 and not result.exists()
