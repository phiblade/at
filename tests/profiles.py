from pathlib import Path
import os
import subprocess
import sys
from tempfile import TemporaryDirectory

driver = Path(sys.argv[1]).resolve()
output = Path(sys.argv[2])

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "main.at").write_text("structure Fault: value: I64\n"
                                  "function fail() => I64 throws Fault: throw Fault{42}\n"
                                  "fail() ?:\n    Fault: (err: Fault) => err.value\n")
    (root / "at.yml").write_text("name: profiles\nsource: .\npkg-config: [at-profile-fixture]\n")
    (root / "at-profile-fixture.pc").write_text("Name: at-profile-fixture\nDescription: Profile test\n"
                                               "Version: 1\nCflags: -O1 -g1\n")
    recorder = root / "record cc"
    log = root / "cc-arguments"
    recorder.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > "$CC_LOG"\nexec "$REAL_CC" "$@"\n')
    recorder.chmod(0o755)
    env = {**os.environ, "CC": str(recorder), "CC_LOG": str(log),
           "REAL_CC": os.environ.get("CC") or "cc", "PKG_CONFIG_PATH": str(root)}

    for args, expected in [
        ([], ["-O0", "-g"]),
        (["--release", "--exception-slots", "1"], ["-O2", "-g0"]),
        (["--exception-slots", "1", "--debug"], ["-O0", "-g"]),
    ]:
        subprocess.run([driver, *args], cwd=root, env=env, check=True)
        flags = log.read_text().splitlines()
        if output == Path("bin/main"):
            # A package keeps its existing dependency flags unless a profile is explicit.
            dependency_flags = ["-O1", "-g1"]
            expected = dependency_flags + expected if args else expected + dependency_flags
        assert [arg for arg in flags if arg.startswith(("-O", "-g"))] == expected, flags
        assert subprocess.run([root / output], cwd=root).returncode == 42

    log.unlink()
    for args in (["--debug", "--release"], ["--release", "--debug"]):
        bad = subprocess.run([driver, *args], cwd=root, env=env, capture_output=True, text=True)
        assert bad.returncode != 0 and "cannot be used together" in bad.stderr, bad
        assert not log.exists()
    assert subprocess.run([root / output], cwd=root).returncode == 42
