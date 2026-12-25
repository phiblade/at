"""Time At-to-C and compilation of the emitted C to debug and release objects."""
import argparse
import os
from pathlib import Path
import shlex
import statistics
import subprocess
import tempfile
import time


def timed(command, env=None):
    start = time.perf_counter_ns()
    subprocess.run(command, env=env, check=True)
    return (time.perf_counter_ns() - start) / 1_000_000


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("at", help="At compiler executable")
    parser.add_argument("entry", help="At entry file")
    parser.add_argument("at_args", nargs=argparse.REMAINDER, help="At import and package arguments")
    args = parser.parse_args()
    cc = os.environ.get("CC") or "cc"
    cppflags = shlex.split(os.environ.get("CPPFLAGS", ""))
    profiles = {"C to debug object": ["-O0", "-g"], "C to release object": ["-O2", "-g0"]}
    samples = {stage: [] for stage in ["At to C", *profiles]}

    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp).resolve()
        # --emit-c publishes its C file after the backend creates its -o output.
        # Satisfy that contract without running a native compiler in this stage.
        stub = root / "emit-only"
        stub.write_text("""#!/bin/sh
while [ "$#" -ge 2 ]; do
    if [ "$1" = -o ]; then
        : > "$2"
        exit $?
    fi
    shift
done
exit 1
""")
        stub.chmod(0o700)
        # Debug C includes bounds checks. Time that translation, and compile each object from its own C.
        sources = {}
        emit = {}
        for stage, flag in {"C to debug object": "--debug", "C to release object": "--release"}.items():
            name = root / flag.strip("-")
            sources[stage] = name.with_suffix(".c")
            emit[stage] = [args.at, args.entry, *args.at_args, flag, "--emit-c", "-o", name]
        env = {**os.environ, "CC": str(stub)}
        subprocess.run(emit["C to release object"], env=env, check=True)
        for run in range(12):  # One warm-up followed by eleven measured runs.
            front = timed(emit["C to debug object"], env=env)
            if run:
                samples["At to C"].append(front)
            for stage, flags in profiles.items():
                elapsed = timed([cc, "-std=c11", *cppflags, *flags,
                                 "-c", sources[stage], "-o", root / "program.o"])
                if run:
                    samples[stage].append(elapsed)
        for stage, source in sources.items():
            profile = stage.split()[2]
            print(f"Generated {profile} C: {len(source.read_bytes().splitlines())} lines")
    for stage, times in samples.items():
        print(f"{stage}: {statistics.median(times):.2f} ms median "
              f"({min(times):.2f}–{max(times):.2f} ms)")


if __name__ == "__main__":
    main()
