"""Builds leave no staging files and macOS debuggers can resolve At source lines."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()
macos = sys.platform == "darwin"
lldb = shutil.which("lldb") if macos else None

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    entry = root / "main.at"
    entry.write_text("f := (i: I64): I64 => i + 1\nf(41)\n")
    program = root / "main"
    symbols = root / "main.dSYM"

    def build(*args, status=0, env=None):
        result = subprocess.run([at, *args], cwd=root, env=env, text=True, capture_output=True)
        assert result.returncode == status, result.stderr
        assert not list(root.glob(".at-*")), list(root.rglob("*"))
        return result.stderr

    def check(path, has_symbols, value=42):
        assert subprocess.run([path]).returncode == value
        assert Path(f"{path}.dSYM").is_dir() == (macos and has_symbols)

    def check_line(path):
        if lldb:
            result = subprocess.run([lldb, "--no-lldbinit", "--batch", "-o", "breakpoint set -f main.at -l 1", path],
                                    text=True, capture_output=True, check=True)
            assert "at main.at:1" in result.stdout, result.stdout + result.stderr

    build()
    check(program, True)
    check_line(program)

    # A rebuild replaces the whole bundle.
    if macos:
        (symbols / "stale").write_text("old build")
    entry.write_text("f := (i: I64): I64 => i + 2\nf(41)\n")
    build("--debug")
    check(program, True, 43)
    assert not (symbols / "stale").exists()
    check_line(program)

    # Neither an At error nor a native failure disturbs the last good build.
    failing_cc = root / "failing-cc"
    failing_cc.write_text('#!/bin/sh\nwhile [ "$1" != -o ]; do shift; done\n'
                          'mkdir -p "$2.dSYM/Contents"\n: > "$2.dSYM/Contents/partial"\nexit 1\n')
    failing_cc.chmod(0o755)
    if macos:
        build(status=1, env={**os.environ, "CC": str(failing_cc)})
    entry.write_text("40 +\n")
    build(status=1)
    check(program, True, 43)
    check_line(program)

    entry.write_text("f := (i: I64): I64 => i + 1\nf(41)\n")
    build("--release")
    check(program, False)

    # Linked objects keep their own line information. Retire a bundle from a one-step build.
    build("-o", "linked")
    check(root / "linked", True)
    build("-c", "main.at")
    build("main.o", "-o", "linked")
    check(root / "linked", False)
    check_line(root / "linked")

    if macos:
        symbols.write_text("not a bundle")
        assert "expected a debug symbol directory" in build(status=1)
        assert symbols.read_text() == "not a bundle"
        assert subprocess.run([program]).returncode == 42
