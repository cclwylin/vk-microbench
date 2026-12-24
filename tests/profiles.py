"""Check runner selections against the real CLI, then execute a fake ICD-free binary."""

import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


tools = Path(__file__).resolve().parents[1] / "tools"


def runner(suite, exe, *flags, failure=None, mode="pass"):
    cmd = [sys.executable, "-B", str(tools / f"p{suite}.py"), "--bin", str(exe), *flags]
    proc = subprocess.run(cmd, text=True, capture_output=True, timeout=15,
                          env=dict(os.environ, FAKE_MODE=mode))
    assert "Traceback" not in proc.stderr, proc.stderr
    if failure is None:
        assert proc.returncode == 0, (cmd, proc.stderr)
    else:
        assert proc.returncode and failure in proc.stderr, (cmd, proc.stderr)
    return [shlex.split(line) for line in proc.stdout.splitlines()]


def value(cmd, flag):
    return cmd[cmd.index(flag) + 1]


def check_catalog(exe):
    topics = set()
    for suite, count in enumerate((95, 196, 82, 90, 107, 106, 31)):
        full = runner(suite, exe)
        assert full == runner(suite, exe, "--profile", "full")
        names = [value(cmd, "--case-id") for cmd in full]
        assert len(set(names)) == len(full) == count
        assert names == [Path(value(cmd, "--json")).stem for cmd in full]
        assert runner(suite, exe, "--case", names[-1]) == [full[-1]]
        first = {}
        for name, cmd in zip(names, full):
            first.setdefault(name[:2], cmd)
        assert runner(suite, exe, "--profile", "trace") == list(first.values())
        topics.update(int(topic) for topic in first)
        smoke = runner(suite, exe, "--profile", "smoke")
        assert len(smoke) == (5 if suite == 0 else 2)
        assert all(value(cmd, "--case-id") in names for cmd in smoke)
        if suite == 0:
            assert [value(cmd, "--test") for cmd in smoke] == ["overlap", "fma", "memory", "memory", "pixel"]
            assert [value(cmd, "--kib") for cmd in smoke[2:4]] == ["4", "4"]
            assert value(smoke[4], "--fixed-passes") == "1"
    assert topics == set(range(1, 97))
    selected = runner(0, exe, "--profile", "smoke", "--id", "3", "--id", "9", "--max-kib", "64")
    assert len(selected) == 2 and value(selected[1], "--kib") == "64"
    assert len(runner(0, exe, "--id", "8", "--max-kib", "64")) == 5
    assert not runner(0, exe, "--case", "08-chase-128k", "--max-kib", "64", failure="unknown --case")
    assert not runner(0, exe, "--case", "05-cs", failure="unknown --case")
    assert not runner(0, exe, "--case", "05-cs-8", "--id", "5", failure="--case")
    assert not runner(0, exe, "--case", "05-cs-8", "--case", "05-ps-8", failure="only once")
    for profile in ("smoke", "trace"):
        assert not runner(0, exe, "--case", "05-cs-8", "--profile", profile, failure="--profile full")
    for limit in ("0", "-1", "inf", "nan"):
        runner(0, exe, "--timeout", limit, failure="positive finite")


def check_boundaries(exe):
    p1 = runner(1, exe, "--boundaries")
    p2 = runner(2, exe, "--boundaries", "--id", "39", "--profile", "full")
    for cmd in p1 + p2:
        name = value(cmd, "--op")
        assert name == value(cmd, "--case-id") == Path(value(cmd, "--json")).stem
        assert ("--wave-size" in cmd) == name.startswith(("14-", "19-"))
    assert [value(cmd, "--op") for cmd in p1] == (
        [f"14-prefix-{n}" for n in range(33)] + [f"18-stride{n}" for n in range(34)] +
        [f"19-{memory}-fan-{n}" for memory in ("ssbo", "shared") for n in range(1, 65)])
    assert [value(cmd, "--op") for cmd in p2] == [
        f"39-{mode}-{n}" for n in (1, 4, 16, 64) for mode in ("renderpass", "dynamic", "dynamic-khr")]
    assert runner(1, exe, "--boundaries", "--case", "14-prefix-32") == [p1[32]]
    assert not runner(1, exe, "--boundaries", "--case", "14-prefix-32", "--wave-size", "16",
                      failure="unknown --case")
    assert runner(2, exe, "--boundaries", "--case", "39-dynamic-khr-64") == [p2[-1]]
    assert not runner(2, exe, "--case", "39-dynamic-khr-64", failure="unknown --case")
    for wave in (4, 8, 16, 32, 64):
        prefix = runner(1, exe, "--boundaries", "--id", "14", "--wave-size", str(wave))
        assert len(prefix) == wave + 1 and value(prefix[-1], "--op") == f"14-prefix-{wave}"
        assert all(value(cmd, "--wave-size") == str(wave) for cmd in prefix)
    assert runner(1, exe, "--boundaries", "--id", "19", "--id", "18") == p1[33:]
    for suite, invalid in ((1, "15"), (2, "38")):
        runner(suite, exe, "--boundaries", "--id", invalid, failure="--boundaries accepts only")
        for profile in ("smoke", "trace"):
            runner(suite, exe, "--boundaries", "--profile", profile, failure="--profile full")
    runner(3, exe, "--boundaries", failure="unrecognized arguments")


FAKE = '''#!/usr/bin/env python3
import json, os, sys, time
from pathlib import Path

args = sys.argv
if "--list-p1" in args:
    print("14-half")
    print("19-ssbo-group")
    sys.exit(0)

name = args[args.index("--case-id") + 1]
path = Path(args[args.index("--json") + 1])
assert name == path.stem
mode = os.environ["FAKE_MODE"]
path.write_text("{")
if mode == "sleep":
    time.sleep(5)
if mode == "skip" and name.startswith("14"):
    sys.exit(77)
if mode == "broken":
    sys.exit(0)
print('WARNING: [Loader Message] env var VK_INSTANCE_LAYERS adding VK_LAYER_KHRONOS_validation')
print(mode, file=sys.stderr)
test = args[args.index("--test")+1]
record = dict(
    case_id="wrong" if mode == "wrong" else name, test=test,
    results=[dict(test=test)] if test == "pixel" else [], op=name, topic=int(name[:2]),
    mode=args[args.index("--overlap-mode")+1] if test == "overlap" else "trace",
    workload_submit=0, workload_submits=1, submit_count=2 if "--verify" in args else 1,
    verified=True if "--verify" in args and mode != "unverified" else None)
if mode == "partial":
    del record["submit_count"]
path.write_text(json.dumps(record))
'''


def check_execution(tmp):
    exe = tmp / "fake"
    exe.write_text(FAKE)
    exe.chmod(0o700)
    one = tmp / "one"
    flags = ["--run", "--verify", "--out", str(one)]
    assert not runner(1, exe, *flags, "--case", "14-missing", failure="unknown --case")
    assert not one.exists()
    checked = runner(0, exe, *flags, "--case", "05-cs-32")
    assert len(checked) == 1 and "--verify" in checked[0] and value(checked[0], "--op") == "cs"
    assert list(one.iterdir()) == [one / "05-cs-32.json"]
    run = ["--run", "--out", str(tmp), "--profile", "smoke", "--verify"]
    single = [*run, "--id", "6"]
    runner(0, exe, *single, "--timeout", "0.2", failure="06-fma-16-c1 timed out", mode="sleep")
    for warning in ("Validation Warning", "Validation Performance Warning", "[Warning Example]"):
        runner(0, exe, *single, "--strict-validation", failure="validation failed", mode=warning)
    for mode, failure in (("SYNC-HAZARD", "validation failed"), ("broken", "invalid manifest"),
                          ("wrong", "case_id"), ("unverified", "did not verify")):
        runner(0, exe, *single, failure=failure, mode=mode)
    runner(0, exe, "--run", "--out", str(tmp), "--id", "6", "--profile", "smoke",
           failure="invalid manifest", mode="partial")
    assert not list(tmp.glob("*.json"))
    runner(0, exe, *single, "--out", str(tmp / "lenient"), mode="Validation Warning")
    smoke = runner(0, exe, *run, "--strict-validation")
    assert [value(cmd, "--test") for cmd in smoke if "--verify" in cmd] == ["overlap", "fma", "memory", "memory", "pixel"]
    runner(0, exe, *single, failure="already exists")
    assert len(list(tmp.glob("*.json"))) == 5
    runner(1, exe, *run, "--id", "14", mode="skip", failure="passed 0, skipped 1")
    runner(1, exe, *run, "--require-all", mode="skip", failure="passed 1, skipped 1")
    assert not (tmp / "14-half.json").exists()
    runner(1, exe, *run, "--out", str(tmp / "mixed"), mode="skip")
    checked = runner(2, exe, "--run", "--boundaries", "--verify", "--out", str(tmp / "p2"))
    assert len(checked) == 12 and all("--verify" in cmd for cmd in checked)
    assert len(list((tmp / "p2").glob("*.json"))) == 12


if __name__ == "__main__":
    check_catalog(sys.argv[1])
    check_boundaries(sys.argv[1])
    with tempfile.TemporaryDirectory() as directory:
        check_execution(Path(directory))
