from package_fixtures import public_fixture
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
    graph = ["--package", "app", "src"]
    native = root / "main"

    def build(*args, error=None):
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, "src/main.at", *graph, *args], cwd=root, env=env,
                                capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
            assert "cannot start" not in result.stderr
        else:
            assert result.returncode == 0, result.stderr
        return result.stderr

    geo.write_text("base := 40\nadd := (n: I64) => n + base\n")
    entry.write_text("add(2)\n")
    build("--emit-c")
    assert subprocess.run([native]).returncode == 42
    saved = root / "main.c"
    rebuilt = root / "from-c"
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors", saved, "-o", rebuilt], check=True)
    assert subprocess.run([rebuilt]).returncode == 42
    geo.write_text("base := 40\nadd := (n: I64) => n + typo\n")
    build(error="unknown name")
    assert subprocess.run([native]).returncode == 42
    geo.unlink()

    # Same-directory and cross-directory forward references are independent
    # of discovery order. Only a cycle in the values themselves is invalid.
    public_fixture(src, "startup.left", "import right\ncount: ~I64 := right.initial()\nset := (): Void => count += 2\n")
    public_fixture(src, "right", "import startup.left as left\ninitial := () => 40\nread := () => left.count\n")
    graph.extend(["--alias", "app", "startup.left", "app", str(src / "packages/startup.left"),
                  "--alias", "app", "right", "app", str(src / "packages/right")])
    for imports in ("import startup.left as l\nimport right", "import right\nimport startup.left as l"):
        entry.write_text(imports + "\nl.set()\nright.read()\n")
        build()
        assert subprocess.run([native]).returncode == 42
    public_fixture(src, "right", "import startup.left as l\ninitial := () => l.count\n")
    entry.write_text("import startup.left as l\nl.count\n")
    build(error="cyclic module initializer")

    entry.write_text("import startup.left as state\nstate.value\n")
    for module in [
        "value := later\nlater := 42\n",
        "value := outer()\nouter := () => inner()\ninner := () => later\nlater := 42\n",
        "type Read = (): I64\napply := (f: Read) => f()\n"
        "value := apply(() => later)\nlater := 42\n",
    ]:
        public_fixture(src, "startup.left", module)
        build()
        assert subprocess.run([native]).returncode == 42
    entry.write_text("import startup.left as state\n0\n")
    for module in [
        "import cstdio: putchar\nvalue := putchar(65)\n",
        "import cstdio: putchar\nvalue := outer()\nouter := (): I64 => putchar(65); 42\n",
        "import cstdio: putchar\nignore := (n: CInt) => 42\nvalue := ignore(putchar(65))\n",
        "counter: ~I64 := 0\nbump := (): I64 => counter += 1; counter\nvalue := bump()\n",
        "value := alloc(I64)\n",
    ]:
        public_fixture(src, "startup.left", module)
        build(error="module initializer requires runtime execution")
    public_fixture(src, "startup.left", "value: I64 := value\n")
    build(error="cyclic module initializer")

    public_fixture(src, "startup.left",
        "import cstdio: putchar\nvalue := 42 if true else I64(putchar(65))\n")
    entry.write_text("import startup.left as state\nstate.value\n")
    build()
    result = subprocess.run([native], capture_output=True)
    assert result.returncode == 42 and not result.stdout

    public_fixture(src, "startup.left",
        "struct Info: bytes: I64; alignment: I64\n"
        "info := (T: Type): Info => {sizeof(T), alignof(T)}\n"
        "enum Code from 4 to 8 by 2:\n  Answer = 42\n  Unknown = 0\n"
        "table := Code\nlayout := info(I64)\nvalue := table[Answer]\n")
    entry.write_text("import startup.left as state\n"
                     "state.value if state.layout.bytes == 8 and state.layout.alignment == alignof(I64)\n")
    build("--emit-c")
    generated = saved.read_text()
    assert "_Alignof(" in generated.split("int main(void)\n{")[0]
    assert "fn_info(" not in generated.split("int main(void)\n{")[1]
    assert subprocess.run([native]).returncode == 42

    # Borrow a named array through a helper and through a record. Both pointers
    # must still refer to the original array when main changes an element.
    public_fixture(src, "startup.left",
        "values: ~I64[] := [1, 2]\nidentity := (p: I64@) => p\n"
        "struct View: data: I64@\nview := View{identity(values)}\n"
        "value := view.data[0]\n")
    entry.write_text("import startup.left as state\nstate.values[0] = 41\n"
                     "state.view.data[0] + state.value\n")
    build()
    assert subprocess.run([native]).returncode == 42
    entry.write_text("import startup.left as state\nstate.value\n")

    # Module storage keeps a callback's declared result, including when the
    # callback mentions a later variant. A literal borrowed in a constructor
    # has backing storage after its initializer's conditional arm exits.
    public_fixture(src, "startup.left",
        "type Number = I64 | Bool\nreader := () => item\nitem: Number := 40\n"
        "struct View: data: I64@\n"
        "view := View{[2]} if true else View{[3]}\n"
        "add := (n: Number) =>\n  match n:\n    I64: (v) => v + view.data[0]\n    _: 0\n"
        "value := add(reader())\n")
    build()
    assert subprocess.run([native]).returncode == 42
    public_fixture(src, "startup.left", "slot: I64~@ := 0\nescape := (n: I64): I64 => slot = &n; 0\nvalue := 42\n")
    build(error="cannot store the address of a local or parameter in a module binding")
    public_fixture(src, "startup.left", "struct View: data: I64@\nvalue := if true:\n"
                                 "  local := 42\n  View{&local}\nelse:\n  View{0}\n")
    entry.write_text("import startup.left as state\nstate.value.data@\n")
    build(error="cannot store the address of a local or parameter in a module binding")
