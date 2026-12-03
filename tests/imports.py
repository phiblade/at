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
                     "import lib.left\nimport lib.right\n"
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
    entry.write_text("import a.reader as a\nimport b.reader as b\na.read() + b.read()\n")
    build()
    assert subprocess.run([native]).returncode == 42

    # A selected name always comes from the module, even beside a same-named file.
    (src / "geometry").mkdir()
    (src / "geometry" / "x.at").write_text("function value(): 2\n")
    geo.write_text("function x(): 10\nfunction y(): 20\n")
    entry.write_text("import geometry as g\nimport geometry.x as child\n"
                     "import geometry: x as ten, y as twenty,\n"
                     "ten() + twenty() + g.x() + child.value()\n")
    assert "unused import" not in build()
    assert subprocess.run([native]).returncode == 42
    entry.write_text("twenty() + ten() + ten() + 2\n"
                     "import geometry: # names from geometry.at\n"
                     "    x as ten, # first alias\n\n    y as twenty,")
    build()
    assert subprocess.run([native]).returncode == 42

    geo.write_text("function x(a: I64): a\n")
    for program, message in [
        ("import geometry, lib.left", "use one import per module"),
        ("import geometry,", "use one import per module"),
        ("import geometry as g: x", "a module alias cannot be combined with a name list"),
        ("import geometry:", "expected a name to import"),
        ("import geometry:\nimport lib.left", "expected an indented list of import names"),
        ("import geometry: x, x", "import name already in use"),
        ("import geometry: x, missing", "unknown name in import"),
        ("import geometry:\n  x\n  y", "expected ',' between import names"),
        ("import geometry:\n  x,\n   y", "inconsistent indentation in import list"),
        ("import geometry: x\ngeometry.x(2)", "unknown import namespace"),
        ("import lib.shared.ten", "use ':' to select a declaration"),
        ("import nowhere", "src/main.at:1:8: error: could not load imported file"),
        ("geometry.x(2)", "unknown import namespace"),
        ("import geometry as g\ngeometry.x(2)", "unknown import namespace"),
        ("import geometry\nx(2)", "unknown function"),
        ("import geometry\ngeometry.x()", "too few arguments"),
        ("import geometry\ngeometry.x(2, 3)", "too many arguments"),
        ("import geometry\nimport geometry", "import name already in use"),
        ("function geometry(): 1\nimport geometry", "import name already in use"),
        ("import geometry\nfunction geometry(): 1", "function name conflicts with an import"),
        ("import geometry\ngeometry := 5\ngeometry.x(2)", "field access requires a structure"),
        ("import geometry as g\nfunction f(g: I64): g.x(2)", "field access requires a structure"),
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
    build(error="src/geometry.at:1:1: error: expected a declaration or import in an imported file")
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

    tools = src / "tools"
    tools.mkdir()
    index = tools / "index.at"
    index.write_text("import shape as shapes\nimport shape: Point as P\nimport ops: answer as solve\n")
    (tools / "shape.at").write_text("structure Point: x: I64\ntype Byte = U8\n")
    (tools / "ops.at").write_text("import shape: Point\nfunction answer(p: Point): helper(p.x)\n"
                                  "function helper(x: I64): x + 1\n")
    entry.write_text("import tools as t\nimport tools: solve as answer\nimport tools.shapes: Byte as Byte\n"
                     "function inspect(p: t.shapes.Point | Bool):\n"
                     "  match p:\n    t.P: (v) => v.x\n    _: 0\n"
                     "p := t.shapes.Point{40}\nf := t.solve\n"
                     "42 if inspect(p) == 40 and f(p) == 41 and answer(t.P{41}) == 42 and Byte(257) == 1\n")
    assert "unused import" not in build("--emit-c")
    assert subprocess.run([native]).returncode == 42
    assert '"src/tools/index.at"' in saved.read_text()

    entry.write_text("import tools.ops: helper as increment\nincrement(41)\n")
    build()
    assert subprocess.run([native]).returncode == 42
    for program, error in [
        ("import tools: helper", "unknown name in import"),
        ("import tools\ntools.helper(41)", "unknown function in imported file"),
        ("import tools.ops: Point", "unknown name in import"),  # Private import in ops.at.
        ("import tools.solve: x", "use ':' to select a declaration"),
        ("import tools: P\nimport tools.shapes: Point as P", "import name already in use"),
        ("import tools: P as Rune", "imported type name conflicts with a built-in type"),
        ("import tools: solve\nsolve(1)", "expected type 'Point'"),
    ]:
        entry.write_text(program)
        build(error=error)

    # A real source file keeps its meaning beside a same-named directory module.
    (src / "tools.at").write_text("function solve(): 41\n")
    entry.write_text("import tools\nimport tools.index: solve as real\nimport tools.shape: Point\n"
                     "real(Point{tools.solve()})\n")
    build()
    assert subprocess.run([native]).returncode == 42
    (src / "tools.at").unlink()
    entry.write_text("import tools\n42\n")
    index.write_text("import index: y as x, x as y\n")
    build(error="cyclic import alias")
    index.write_text("import shape: absent as oops\n")
    build(error="src/tools/index.at:1:15: error: unknown name in import")
    index.write_text("import ops: answer as solve\n")
    build("-o", "src/tools/index.at", error="output would overwrite input")

    # Selecting a bundled declaration still uses the C header of its defining file.
    entry.write_text("import cstdlib: abs as absolute\nabsolute(-42)\n")
    build()
    assert subprocess.run([native]).returncode == 42

    # System modules win even when a lower root has a longer source path.
    (src / "cstdio.at").write_text("function projectOnly(): 1\n")
    (src / "cstdio").mkdir()
    (src / "cstdio" / "fopen.at").write_text("function decoy(): 1\n")
    (src / "cstdio" / "projectOnly.at").write_text("function decoy(): 1\n")
    entry.write_text('import cstdio as io\nimport cstdio: fopen as openFile\n'
                     'stream := openFile("src/main.at", "r")\n'
                     '42 if stream != 0 and io.fclose(stream) == 0\n')
    build()
    assert subprocess.run([native], cwd=root).returncode == 42
    entry.write_text("import cstdio: projectOnly\n")
    assert "/lib/cstdio.at" in build(error="unknown name in import")

    # The short and prefixed names share declarations, even across a re-export.
    (src / "streams").mkdir()
    (src / "streams/index.at").write_text("import cstdio: FILE as Stream\nimport stdio: tmpfile as openFile\n")
    (src / "stdio").mkdir()
    (src / "stdio/fclose.at").write_text("function decoy(): 1\n")
    entry.write_text("import stdio: fclose\nimport streams\nimport stdlib\nimport string\nimport ctype\nimport errno\nimport math as m\n"
                     "handle: ~streams.Stream@ := streams.openFile()\n"
                     "ok := handle != 0 and fclose(handle) == 0 and errno.ERANGE != 0\n"
                     'wordOK := string.strlen("abc") == 3 and ctype.isalpha(b"A") != 0\n'
                     "42 if ok and wordOK and stdlib.abs(-3) == 3 and m.hypot(3.0, 4.0) == 5.0\n")
    build()
    assert subprocess.run([native]).returncode == 42

    # A qualified file with a short libc basename still declares its own native symbols.
    (src / "app").mkdir()
    (src / "app/math.at").write_text("function appHook() => CInt\nfunction answer(): 42\n")
    entry.write_text("import app.math: answer\nanswer()\n")
    build()
    assert subprocess.run([native]).returncode == 42

    # An additional root can supply a directory module and its sibling imports.
    # Order roots before comparing prefix lengths, just as for the system root.
    first = root / "first root"
    second = root / "second"
    for directory in (first, second):
        (directory / "kit").mkdir(parents=True)
    (first / "kit" / "index.at").write_text("import helper: answer\n")
    (first / "kit" / "helper.at").write_text("function answer(): 42\n")
    (second / "kit" / "answer.at").write_text("function answer(): 99\n")
    entry.write_text("import kit: answer as get\nget()\n")
    build("-I", "first root/", "-Isecond")
    assert subprocess.run([native]).returncode == 42
    entry.write_text("import kit.answer as mod\nmod.answer()\n")
    build("-Isecond", "-I", first)
    assert subprocess.run([native]).returncode == 99
    (src / "kit.at").write_text("function answer(): 17\n")
    entry.write_text("import kit: answer as get\nget()\n")
    build("-Isecond", "-I", first)
    assert subprocess.run([native]).returncode == 17
    (src / "kit.at").write_bytes(b"bad\0source")
    build("-I", first, error="src/kit.at:1:4: error: unexpected NUL byte")
    build("-I", error="Usage:")

    # The barrel selects a value from left and still runs its own initializer.
    # Shared imports, repeated aliases and a side-effect-only import run once.
    pkg = src / "startup"
    pkg.mkdir()
    (pkg / "shared.at").write_text("import cstdio: putchar\nbase := putchar(65)\n")
    (pkg / "left.at").write_text("import shared\nimport cstdio: putchar\n"
                                 "b := putchar(shared.base + 1)\nc := putchar(b + 1)\n")
    (pkg / "right.at").write_text("import shared: base\nimport cstdio: putchar\ne := putchar(base + 4)\n")
    (pkg / "index.at").write_text("import left: c as value\nimport cstdio: putchar\nd := putchar(value + 1)\n")
    entry.write_text("import startup: value as c\nimport startup.right\nimport startup as again\nimport cstdio: putchar\n"
                     "putchar(70)\n42 if c == 67 and again.d == 68\n")
    assert "unused import" not in build("--emit-c")
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
                    saved, "-o", rebuilt], check=True)
    for executable in (native, rebuilt):
        run = subprocess.run([executable], capture_output=True)
        assert (run.stdout, run.returncode) == (b"ABCDEF", 42), run

    # An import cycle can call declarations on either side when just one side
    # owns storage. A function can return the module's persistent storage.
    (pkg / "shared.at").write_text("import left\nfunction initial(): left.seed()\n")
    (pkg / "left.at").write_text("import shared\ncount: ~I64 := shared.initial()\n"
                                 "values: ~I64[] := [count, 1]\np := &count\n"
                                 "function seed(): 40\nfunction address() => ~I64@: values\n"
                                 "increment := (n: I64): Void => count += n\n")
    entry.write_text("import startup.left as l\nimport startup.left: count as count\n"
                     "l.increment(1)\ncount += 1\n"
                     "42 if l.p@ == 42 and l.address()[0] == 40\n")
    build()
    assert subprocess.run([native]).returncode == 42
    (pkg / "shared.at").write_text("import left\nvalue := left.count\nfunction initial(): value\n")
    build(error="module initialization cycle")

    entry.write_text("import startup.left as state\nstate.value\n")
    for module in [
        "value := later\nlater := 1\n",
        "value: I64 := value\n",
        "value := outer()\nfunction outer(): inner()\nfunction inner(): later\nlater := 1\n",
        "type Read = () => I64\nfunction apply(f: Read): f()\n"
        "value := apply(() => later)\nlater := 1\n",
    ]:
        (pkg / "left.at").write_text(module)
        build(error="module binding used before initialization")
    (pkg / "left.at").write_text("reader := () => later\nlater := 42\nvalue := reader()\n")
    build()
    assert subprocess.run([native]).returncode == 42

    # Module storage keeps a callback's declared result, including when the
    # callback mentions a later variant. A literal borrowed in a constructor
    # has backing storage after its initializer's conditional arm exits.
    (pkg / "left.at").write_text(
        "type Number = I64 | Bool\nreader := () => item\nitem: Number := 40\n"
        "structure View: data: I64@\n"
        "view := View{[2]} if true else View{[3]}\n"
        "function add(n: Number):\n  match n:\n    I64: (v) => v + view.data[0]\n    _: 0\n"
        "value := add(reader())\n")
    build()
    assert subprocess.run([native]).returncode == 42
    (pkg / "left.at").write_text("slot: I64~@ := 0\nfunction escape(n: I64): slot = &n; 0\nvalue := 42\n")
    build(error="cannot store the address of a local or parameter in a module binding")
    (pkg / "left.at").write_text("structure View: data: I64@\nvalue := if true:\n"
                                 "  local := 42\n  View{&local}\nelse:\n  View{0}\n")
    entry.write_text("import startup.left as state\nstate.value.data@\n")
    build(error="cannot store the address of a local or parameter in a module binding")
