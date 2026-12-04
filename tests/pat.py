"""Exercise pat through its CLI, including At's indentation-sensitive constructs."""
from pathlib import Path
import subprocess
import sys
import tempfile


pat, at = (Path(arg).resolve() for arg in sys.argv[1:])
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)

    def run(*args, success=True):
        result = subprocess.run(args, cwd=root, capture_output=True, text=True)
        assert (result.returncode == 0) == success, (args, result.stderr)
        return result.stdout

    def emit():
        run(at, "main.at", "--emit-c", "-o", "game")
        return [line for line in (root / "game.c").read_bytes().splitlines()
                if not line.startswith(b"#line ")]

    main = root / "main.at"
    source = '''import stdio

add:=(a:I64,b:I64)=>a+b
value := add(
    4, -1)
if value==3: stdio.puts("works, including #: ( )")
0
'''
    main.write_bytes(source.replace('\n', '\r\n').encode())
    main.chmod(0o640)
    before = emit()
    dependency = root / ".ap-packages/pin/src/main.at"
    dependency.parent.mkdir(parents=True)
    dependency.write_text("untouched:=42\n")
    (root / "link.at").symlink_to(dependency)
    assert "main.at" in run(pat, "--check", success=False)
    assert main.read_bytes() == source.replace('\n', '\r\n').encode()
    run(pat)
    expected = '''import stdio

add := (a: I64, b: I64) => a + b
value := add(4, -1)
if value == 3:
    stdio.puts("works, including #: ( )")
0
'''
    assert main.read_bytes() == expected.replace('\n', '\r\n').encode()
    assert main.stat().st_mode & 0o777 == 0o640
    assert dependency.read_text() == "untouched:=42\n"
    run(pat, "--check")
    assert emit() == before
    assert run(root / "game") == "works, including #: ( )\n"

    def layout(source):
        main.write_text(source)
        run(pat, "main.at")
        run(pat, "--check", "main.at")
        return main.read_text()

    args = ["argument_" + n * 8 for n in "abcdef"]
    call = "    operate(" + ", ".join(args) + ")?\n"
    lines = layout(call).splitlines()
    assert lines[1].startswith(" " * len("    operate(") + "argument_")
    assert all(len(line) <= 100 for line in lines)
    parameters = ["argument_" + letter * 8 + ": I64" for letter in "abcdefghijkl"]
    declaration = "build := (" + ", ".join(parameters) + "): I64 =>\n"
    lines = layout(declaration).splitlines()
    assert lines[0] == "build := (" and lines[-1] == "): I64 =>"
    assert all(line.startswith("    ") and len(line) <= 100 for line in lines[1:-1])

    compact = "    bodyShapes.staticBody(world, actor, {kind = ShapeRectangle, density = 1, rectangle = {width, height}})?\n"
    vertical = '''    bodyShapes.staticBody(world, actor, {
        kind = ShapeRectangle,
        density = 1,
        rectangle = {width, height}
    })?
'''
    assert layout(compact) == vertical
    assert layout(compact.replace(" rectangle", "\n                                         rectangle")) == vertical

    field = "x" * 88
    exact = "    use({" + field + "})?\n"
    assert len(exact.rstrip()) == 100
    assert layout(exact) == exact
    assert layout(exact.replace("use(", "uses(")) == "    uses({\n        " + field + "\n    })?\n"
    nested = "shape := {rect = {" + ", ".join(args) + "}, point = {1, 2},}\n"
    assert layout(nested) == ("shape := {\n    rect = {\n        " +
                              ",\n        ".join(args) + "\n    },\n    point = {1, 2},\n}\n")
    table = "rows := [\n    {1, 2}, {3, 4},\n    shapes.Row{" + ", ".join(args) + "},\n]\n"
    assert layout(table) == ("rows := [\n    {1, 2}, {3, 4},\n    shapes.Row{\n        " +
                             ",\n        ".join(args) + "\n    },\n]\n")
    long_call = "operate(" + ", ".join(args) + ", {" + ", ".join(args) + "})\n"
    lines = layout(long_call).splitlines()
    assert "    {" in lines and lines[-2:] == ["    }", ")"]
    assert all(len(line) <= 100 for line in lines)

    grouped = "    value := (" + " + ".join(args) + ")\n"
    assert layout(grouped) == grouped
    preserved = '''invoke(
    a,  # first group
    b)
run() !: *:
    release()
    cleanup()
if ready: act(); finish()
use((x: I64) =>
        record(x)
        x)
shape := {
    x = 1,  # keep this field comment
    y = 2
}
'''
    assert layout(preserved) == preserved
    assert layout('if ready:\n    perform()\n') == 'if ready:\n    perform()\n'
    for bad in (b'call(1, 2]\n', b'unclosed(\n', b'x := "unterminated\n', b'code\0after'):
        main.write_bytes(bad)
        run(pat, "main.at", success=False)
        assert main.read_bytes() == bad
