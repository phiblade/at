import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()


with TemporaryDirectory() as temp:
    root = Path(temp)
    src = root / "src"
    src.mkdir()
    entry = src / "main.at"
    geo = src / "geometry.at"
    native = root / "main"

    def build(*args, error=None):
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, "src/main.at", *args], cwd=root, env=env,
                                capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
            assert "cannot start" not in result.stderr
        else:
            assert result.returncode == 0, result.stderr
        return result.stderr

    entry.write_text("import geometry\ngeometry.distanceSquared(3, 4)\n")
    geo.write_text("function distanceSquared(x: I64, y: I64) => I64:\n  x*x + y*y\n")
    (root / "geometry.at").write_text("invalid working-directory decoy\n")
    build("--emit-c")
    assert subprocess.run([native]).returncode == 25
    saved = root / "main.c"
    c = saved.read_text()
    assert '"src/geometry.at"' in c and '"src/main.at"' in c
    rebuilt = root / "from-c"
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
                    saved, "-o", rebuilt], check=True)
    assert subprocess.run([rebuilt]).returncode == 25

    entry.write_text("import geometry\ngeometry.distanceSquare(3, 4)\n")
    build(error="src/main.at:2:10: error: unknown function in imported file")
    entry.write_text("import geometry\ngeometry.distanceSquared(3, 4)\n")
    geo.write_text("function distanceSquared(x: I64, y: I64) => I64:\n  typo + y\n")
    build(error="src/geometry.at:2:3: error: unknown name")
    assert subprocess.run([native]).returncode == 25

    # A diamond with a declaration-only cycle at its bottom. The original entry
    # and both imported files have a function named helper.
    lib = src / "lib"
    lib.mkdir()
    entry.write_text("left.run() + right.run() + helper()\n"
                     "import lib.left,\n  lib.right,\n"
                     "function helper(): 1\n")
    (lib / "left.at").write_text("import shared as s\nfunction run(): s.ten() + helper()\n"
                                 "function helper(): 1\n")
    (lib / "right.at").write_text("import shared\nfunction run(): shared.ten() + helper()\n"
                                  "function helper(): 20\n")
    (lib / "shared.at").write_text("import left\nfunction ten(): 10\n"
                                   "function unused(): left.helper()\n")
    build()
    assert subprocess.run([native]).returncode == 42

    # The same source linked into different directories has different sibling imports.
    for directory, value in (("a", 40), ("b", 2)):
        (src / directory).mkdir()
        (src / directory / "value.at").write_text(f"function get(): {value}\n")
    (src / "a" / "reader.at").write_text("import value\nfunction read(): value.get()\n")
    os.link(src / "a" / "reader.at", src / "b" / "reader.at")
    entry.write_text("import a.reader as a, b.reader as b\na.read() + b.read()\n")
    build()
    assert subprocess.run([native]).returncode == 42

    geo.write_text("function x(a: I64): a\n")
    for program, message in [
        ("import nowhere", "src/main.at:1:8: error: could not load imported file"),
        ("geometry.x(2)", "unknown import namespace"),
        ("import geometry as g\ngeometry.x(2)", "unknown import namespace"),
        ("import geometry\nx(2)", "unknown function"),
        ("import geometry\ngeometry.x()", "too few arguments"),
        ("import geometry\ngeometry.x(2, 3)", "too many arguments"),
        ("import geometry, geometry", "import name already in use"),
        ("function geometry(): 1\nimport geometry", "import name already in use"),
        ("import geometry\nfunction geometry(): 1", "function name conflicts with an import"),
        ("import geometry\ngeometry := 5\ngeometry.x(2)", "local has no callable members"),
        ("import geometry as g\nfunction f(g: I64): g.x(2)", "parameter has no callable members"),
        ("import lib.left\nleft.ten()", "unknown function in imported file"),
        ("import main as m", "cannot import the entry file"),
    ]:
        entry.write_text(program)
        build(error=message)
    entry.write_text("import geometry\n42")
    assert "warning: unused import" in build()

    geo.write_text("import missing\n")
    build(error="src/geometry.at:1:8: error: could not load imported file")
    geo.write_text("4 + 1\n")
    build(error="src/geometry.at:1:1: error: imported files currently support functions, structs and imports only")
    geo.write_bytes(b"function x():\n  1\0\n")
    build(error="src/geometry.at:2:4: error: unexpected NUL byte")

    geo.write_bytes(b"function x(): 1\n")
    entry.write_text("import geometry\ngeometry.x()")
    build("-o", "src/geometry.at", error="output would overwrite input")
    os.link(geo, root / "alias.c")
    build("--emit-c", "-o", "alias", error="output would overwrite input")
    assert geo.read_bytes() == b"function x(): 1\n"
    (src / "disguised.at").symlink_to(entry)
    entry.write_text("import disguised")
    build(error="cannot import the entry file")
