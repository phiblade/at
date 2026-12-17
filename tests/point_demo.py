from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

compiler, entry = sys.argv[1:]
with TemporaryDirectory() as temp:
    root = Path(temp)
    program = root / "point-demo"
    subprocess.run([compiler, entry, "-o", program], check=True)
    subprocess.run([program], check=True, timeout=5)

    # Use a clean tree, then remove each module source as soon as it builds.
    # Later units must get their types and declarations from the interfaces.
    src = Path(entry).resolve().parent
    separate = root / "separate"
    objects = []
    for module in ("geometry/point", "geometry/distance", "geometry/root", "lines", "trace", "main"):
        source = separate / (module + ".at")
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_bytes((src / (module + ".at")).read_bytes())
        subprocess.run([compiler, "-c", source, "--release"], check=True)
        objects.append(source.with_suffix(".o"))
        source.unlink()
    subprocess.run([compiler, *objects, "-o", separate / "demo"], check=True)
    subprocess.run([separate / "demo"], cwd=separate, check=True, timeout=5)

    # Drive the demo's line reader to EOF, reusing one buffer for every line.
    (root / "lines.at").write_bytes(Path(entry).with_name("lines.at").read_bytes())
    source = root / "main.at"
    source.write_text(dedent(r"""
        import * as stdio from "stdio"
        import * as stdlib from "stdlib"

        import * as lines, LineReady, ReadFailed from "./lines"

        file := stdio.fopen("input", "rb")
        if file == 0: 1
        else:
            line: ~lines.Line := {}
            failed: ~Bool := false
            do:
                status := lines.readLine(file, &line)
                failed = status == ReadFailed
                if status == LineReady:
                    for i from 0 to line.length: stdio.putchar(line.data[i])
                    stdio.putchar(b"\n")
            while status == LineReady
            stdlib.free(line.data)
            closed := stdio.fclose(file)
            1 if failed or closed != 0 else 0
    """))
    subprocess.run([compiler, source, "-o", program], check=True)
    for data in [b"", b"\n\n", b"unterminated", b"123\n\nx", b"a" * 64 + b"\n",
                 bytes(range(256)) + b"\x00\xff" * 4096 + b"\n" + b"b" * 65 + b"\n"]:
        (root / "input").write_bytes(data)
        run = subprocess.run([program], cwd=root, capture_output=True, check=True, timeout=5)
        expected = data if not data or data.endswith(b"\n") else data + b"\n"
        assert run.stdout == expected, (len(data), run.stdout)
