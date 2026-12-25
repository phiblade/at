"""Time the pinned Warlock workload with the package arguments supplied by ap."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

REVISION = "007823077d0a19c712db55bfe18d5e89052c7f4e"


def git(checkout, *args):
    return subprocess.run(["git", "-C", checkout, *args], check=True, text=True, capture_output=True).stdout.strip()


def compile_command(args):
    """Stand in for atc: ap calls this with the entry file and resolved package arguments."""
    entry, *rest = args
    at_args, cppflags = [], []
    rest = iter(rest)
    for arg in rest:
        if arg == "--cc-arg":
            cppflags.append(next(rest))
        elif arg in ("-o", "--link-arg", "--link-object"):
            next(rest)
        else:
            at_args.append(arg)
    env = {**os.environ, "CPPFLAGS": shlex.join(cppflags)}
    timer = Path(__file__).resolve().with_name("time-compile.py")
    subprocess.run([sys.executable, timer, os.environ["AT_TIMED_COMPILER"], entry, *at_args], env=env, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("at", type=Path, help="At compiler executable")
    parser.add_argument("checkout", type=Path, help=f"clean Warlock checkout at {REVISION[:7]}, after ap install")
    args = parser.parse_args()
    if not shutil.which("ap"):
        parser.error("ap must be on PATH")
    if git(args.checkout, "rev-parse", "HEAD") != REVISION:
        parser.error(f"check out Warlock {REVISION} first")
    if git(args.checkout, "status", "--porcelain"):
        parser.error("the Warlock checkout has local changes")
    with tempfile.TemporaryDirectory() as temp:
        shim = Path(temp) / "atc"
        shim.write_text(f'#!/bin/sh\nexec {shlex.quote(sys.executable)} '
                        f'{shlex.quote(str(Path(__file__).resolve()))} --from-ap "$@"\n')
        shim.chmod(0o700)
        env = {**os.environ, "AT": str(shim), "AT_TIMED_COMPILER": str(args.at.resolve())}
        subprocess.run(["ap", "build"], cwd=args.checkout, env=env, check=True)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--from-ap"]:
        compile_command(sys.argv[2:])
    else:
        main()
