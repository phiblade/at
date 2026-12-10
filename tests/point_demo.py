from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

compiler, entry = sys.argv[1:]
with TemporaryDirectory() as temp:
    root = Path(temp)
    program = root / "point-demo"
    directory = Path(entry).resolve().parent
    subprocess.run([compiler, entry, "--package", "demo", directory, "--alias", "demo", "geometry", "demo", directory / "geometry", "-o", program], check=True)
    subprocess.run([program], check=True, timeout=5)

    # Drive the demo's line reader to EOF, reusing one buffer for every line.
    source = root / "main.at"
    source.write_text(dedent(r"""
        import cstdio
        file := cstdio.fopen("input", "rb")
        if file == 0: 1
        else:
            line: ~Line := {}
            failed: ~Bool := false
            do:
                status := readLine(file, &line)
                failed = status == ReadFailed
                if status == LineReady:
                    for i from 0 to line.length: cstdio.putchar(line.data[i])
                    cstdio.putchar(b"\n")
            while status == LineReady
            free(line.data)
            closed := cstdio.fclose(file)
            1 if failed or closed != 0
    """))
    shutil.copy(directory / "lines.at", root / "lines.at")
    subprocess.run([compiler, source, "-o", program], check=True)
    for data in [b"", b"\n\n", b"unterminated", b"123\n\nx", b"a" * 64 + b"\n",
                 bytes(range(256)) + b"\x00\xff" * 4096 + b"\n" + b"b" * 65 + b"\n"]:
        (root / "input").write_bytes(data)
        run = subprocess.run([program], cwd=root, capture_output=True, check=True, timeout=5)
        expected = data if not data or data.endswith(b"\n") else data + b"\n"
        assert run.stdout == expected, (len(data), run.stdout)
