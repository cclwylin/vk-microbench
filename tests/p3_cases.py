"""Check P3 output, trace metadata and custom address sequences on a Vulkan device."""
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe = sys.argv[1]
runner = Path(__file__).resolve().parents[1] / "tools" / "p3.py"
names = subprocess.check_output([exe, "--list-p3"], text=True).splitlines()
counts = [8, 7, 4, 6, 4, 6, 9, 5, 8, 8, 3, 3, 8, 4, 3, 4]
assert Counter(int(name[:2]) for name in names) == dict(enumerate(counts, 41))
assert len(set(names)) == 90


def run(path, args, valid=True):
    path.unlink(missing_ok=True)
    p = subprocess.run([exe, "--test", "p3", "--json", str(path), "--op", *args],
                       text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    assert not any(msg in p.stdout for msg in ("VUID-", "Validation Error", "SYNC-HAZARD")), p.stdout
    if valid:
        assert p.returncode == 0, p.stdout
        return json.loads(path.read_text())
    assert p.returncode == 1 and not path.exists(), (args, p.stdout)


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    subprocess.run([sys.executable, "-B", str(runner), "--bin", exe, "--run", "--verify",
                    "--out", tmp], check=True, stdout=subprocess.DEVNULL)
    data = {p.stem: json.loads(p.read_text()) for p in out.glob("*.json")}
    assert all(name[:2] in {"46", "48", "55", "56"} for name in set(names) - data.keys())
    for name, row in data.items():
        topic = row["topic"]
        assert row["verified"] is True and row["results"] == [], name
        assert row["workload_submits"] == (4 if topic == 41 else 1)
        if topic == 41:
            assert row["workload_submit"] == row["frames"] == 4
            assert row["previous_frame_read"] == name.endswith(("precise", "all"))
        if topic == 42:
            assert row["serial"] == name.endswith("serial")
            assert row["ps_read_bytes"] == row["draws"]*4194304
            assert row["cs_read_bytes"] == (4194304 if "stream" in name else 0)
        if topic == 43:
            assert row["total_updates"] == 1048576
        if topic == 44:
            assert row["commands"] == 64
            assert row["generator_dispatches"] == name.endswith("generated")
            assert row["indirect_bytes"] == (0 if name.endswith("direct") else 768 if "dispatch" in name else 1024)
        if topic == 46:
            assert row["subgroup_size"] >= 8 and row["xor_mask"] < row["subgroup_size"]
        if topic == 49:
            assert row["dependent_loads"] == 32760 and row["output_words"] == row["chains"]
        if topic in (50, 51):
            offsets = row["offsets_bytes"]
            assert len(offsets) == len(set(offsets))
            assert not row["custom_offsets"] and all(x % 64 == 0 for x in offsets)
            if topic == 50:
                sets = {x // 64 % 64 for x in offsets}
                assert len(sets) == (1 if "same" in name else len(offsets))
            else:
                assert len(offsets) == 1024
                assert len({x // 8192 % 8 for x in offsets}) == (8 if name.endswith("banks") else 1)
                assert (offsets[0] // 65536 != offsets[1] // 65536) == name.endswith("alternate")
        if topic == 52:
            assert row["read_bytes"] == row["payload_write_bytes"] == 1048576
        if topic == 53:
            assert row["general"] == ("general" in name)
            assert row["all_commands"] == name.endswith("all")
        if topic == 54:
            assert row["passes"] == (1 if "subpass" in name else 2)
        if topic == 56:
            assert row["expected_pass_pixels"] == {"pass": 65536, "reject": 0,
                                                   "half": 32768, "checker": 32768}[name[3:]]

    result = out / "trace.json"
    trace = run(result, ["41-ps-precise"])
    assert trace["verified"] is None and trace["results"] == [] and trace["workload_submits"] == 4
    src = out / "addresses.txt"
    for case, n in (("50-same-4", 4), ("51-banks", 1024)):
        offsets = [65536+i*128 for i in reversed(range(n))]
        src.write_text("\n".join(map(str, offsets)))
        record = run(result, [case, "--offsets", str(src), "--verify"])
        assert record["custom_offsets"] and record["offsets_bytes"] == offsets and record["verified"]
    for invalid in ("65536 65600", "65536 65600 65664 65728 65792", "0 65600 65664 65728",
                    "65536 65536 65664 65728", "65537 65600 65664 65728", "65536 65600 65664 67108864"):
        src.write_text(invalid)
        run(result, ["50-spread-4", "--offsets", str(src)], False)
    for args in (["00-unknown"], ["41-ps-all", "--frames", "2"], ["49-64k-c1", "--offsets", str(src)]):
        run(result, args, False)
