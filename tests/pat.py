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
    source = '''import @stdio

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
    expected = '''import @stdio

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

    def layout(source, *options):
        main.write_text(source)
        run(pat, *options, "main.at")
        run(pat, "--check", *options, "main.at")
        return main.read_text()

    generic = ("identity:=< T > (value:T):T=>value\n"
               "check := (): I64 =>\n"
               "    answer:=identity < I64 > (42)\n"
               "    if answer<0 or answer>42: return 1\n"
               "    return answer - 42\n"
               "check()\n")
    assert layout(generic) == ("identity := <T>(value: T): T => value\n"
                               "check := (): I64 =>\n"
                               "    answer := identity<I64>(42)\n"
                               "    if answer < 0 or answer > 42:\n        return 1\n"
                               "    return answer - 42\n"
                               "check()\n")
    run(at, "main.at", "-o", "game")
    run(root / "game")

    # The callback and outer function own separate failure lists. A comma
    # before a named parameter ends the inner list, even when pat wraps it.
    callback = """struct Problem: code: I64
struct Fault: code: I64
struct Aborted: code: I64
apply:=<T,R>(visit:(T):R throws Problem,Fault!,Aborted, value:T):R throws Problem, Fault!,Aborted => visit(value)!
plusTwo:=(i:I64):I64 throws Aborted, Fault!, Problem=>i+2
result:=apply<I64,typeof(plusTwo(0))>(plusTwo,40)!
result - 42
"""
    assert layout(callback) == """struct Problem: code: I64
struct Fault: code: I64
struct Aborted: code: I64
apply := <T, R>(
    visit: (T): R throws Fault!, Aborted, Problem,
    value: T
): R throws Fault!, Aborted, Problem => visit(value)!
plusTwo := (i: I64): I64 throws Fault!, Aborted, Problem => i + 2
result := apply<I64, typeof(plusTwo(0))>(plusTwo, 40)!
result - 42
"""
    run(at, "main.at", "-o", "game")
    run(root / "game")
    assert layout("n:=size<typeof(id<I64>(1)>0)>()\n") == "n := size<typeof(id<I64>(1) > 0)>()\n"
    assert layout("n:=size<paramsof(id<I64>)>()\n") == "n := size<paramsof(id<I64>)>()\n"

    # Check the normal CLI path and execute a program before and after sorting.
    (root / "zebra.at").write_text("two := 2\nforty := 40\n")
    (root / "alpha.at").write_text("sum := (a: I64, b: I64) => a + b\n")
    imports = ("import zebra:\n    two as first,\n    forty as second,\n"
               "import alpha as z\nz.sum(first, second)\n")
    main.write_text(imports)
    run(at, "main.at", "-o", "game")
    assert subprocess.run([root / "game"]).returncode == 42
    assert run(pat, "--check", "main.at", success=False).strip() == "main.at"
    assert main.read_text() == imports
    assert layout(imports) == ("import alpha as z\nimport zebra: forty as second, two as first,\n"
                               "z.sum(first, second)\n")
    run(at, "main.at", "-o", "game")
    assert subprocess.run([root / "game"]).returncode == 42

    # Whole declarations move, including qualified paths, aliases and trailing
    # comments. Imports of one path retain their relative order.
    assert layout("import zoo as a  # native\nimport game.Types: Z as A, alpha as Z\n"
                  "import game as g\nimport game.Types as types") == (
        "import game as g\nimport game.Types: alpha as Z, Z as A\n"
        "import game.Types as types\nimport zoo as a  # native\n")
    origins = ("import .zebra\nimport @math\n\nimport ..arena  # parent\n"
               "import models\nimport @flecs: World, Entity\nimport game.actors")
    assert layout(origins) == ("import @flecs: Entity, World\nimport @math\n\n"
                               "import game.actors\nimport models\n\nimport ..arena  # parent\nimport .zebra\n")
    run(pat, "--check", "main.at")
    # Mixed inline/indented selections and CRLF, with a missing final newline.
    main.write_bytes(b"import z: Z,\r\n    a as alias, b,\r\nimport a")
    run(pat, "main.at")
    assert main.read_bytes() == b"import a\r\nimport z: a as alias, b, Z,\r\n"
    run(pat, "--check", "main.at")

    grouped = ("import y\nimport x\n\nimport w\nimport v\n"
               "# describes this particular module\nimport u\nimport t\nimport s\n"
               'label := "import z"\nimport r; print(label)\nimport q\nimport p\n')
    assert layout(grouped) == ("import v\nimport w\nimport x\nimport y\n"
                               "# describes this particular module\nimport u\nimport s\nimport t\n"
                               'label := "import z"\nimport r; print(label)\nimport p\nimport q\n')
    for separator in ("  # keep with Z\n", "\n\n"):
        annotated = "import z:\n    Z," + separator + "    A,\n"
        assert layout(annotated + "import a\n") == "import a\n" + annotated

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

    # Exercise both limits on the same declaration, including reruns with different flags.
    def signature(params, errors):
        return "build := (" + ", ".join(params) + "): I64 throws " + ", ".join(errors) + " =>\n    1\n"

    params = [f"argument{i:02}: I64" for i in range(17)]
    errors = [f"Failure{i:02}" for i in range(17)]
    def lists(result):
        lines = result.splitlines()
        arrow = lines.index("=>")
        header = lines[:arrow]
        close = header.index("): I64 throws")
        assert lines[arrow + 1:] == ["    1"]
        return header[1:close], header[close + 1:]

    for n in (16, 17):
        source = signature(params[:n], errors[:n])
        tall_p = ["    " + item + ("," if i + 1 < n else "") for i, item in enumerate(params[:n])]
        tall_e = ["    " + item + ("," if i + 1 < n else "") for i, item in enumerate(errors[:n])]
        default = layout(source)
        rows_p, rows_e = lists(default)
        assert (rows_p == tall_p) == (n == 16) and (rows_e == tall_e) == (n == 16)
        assert all(len(line) <= 100 for line in default.splitlines())
        mixed = layout(default, "--vertical-params", "0", "--vertical-exceptions", "17")
        rows_p, rows_e = lists(mixed)
        assert len(rows_p) < n and rows_e == tall_e
        rows_p, rows_e = lists(layout(mixed, "--vertical-params", "17", "--vertical-exceptions", "0"))
        assert rows_p == tall_p and len(rows_e) < n
        assert layout(mixed) == default

    short = signature(params[:2], errors[:2])
    assert layout(short, "--vertical-exceptions", "0", "--vertical-params", "0") == short
    single = layout(signature(params, ["Failure"]))
    assert "\n): I64 throws Failure =>" in single
    exact = "f := (v: I64): I64 throws " + "E" * 71 + " =>"
    assert len(exact) == 100 and layout(exact + "\n") == exact + "\n"
    assert layout(exact.replace("E", "Ex", 1) + "\n").startswith("f := (v: I64): I64 throws\n    Ex")

    exception_signature = (
        "struct World: id: I64\n"
        "struct Entity: id: I64\n"
        "struct CallbackPanic: code: I64\n"
        "struct CallbackFailed: code: I64\n"
        "struct ControlFocusError: code: I64\n"
        "pop := (world: ~World@, current: Entity): Entity throws "
        "CallbackPanic!, ControlFocusError, CallbackFailed =>\n"
        "    current\n"
        "0\n")
    formatted = layout(exception_signature)
    assert ("pop := (world: ~World@, current: Entity): Entity throws\n"
            "    CallbackPanic!,\n"
            "    CallbackFailed,\n"
            "    ControlFocusError\n"
            "=>\n"
            "    current\n") in formatted
    main.write_text(formatted)
    run(at, "main.at", "-o", "game")
    assert subprocess.run([root / "game"]).returncode == 0

    qualified_signature = (
        "pop := (world: ~$flecs.World@, current: $flecs.Entity): $flecs.Entity throws\n"
        "        $flecs.CallbackFailed,\n"
        "        $fault.ControlFocusError,\n"
        "        $flecs.CallbackPanic! =>\n"
        "    current\n")
    main.write_text(qualified_signature)
    run(pat, "--check", "main.at", success=False)
    assert layout(qualified_signature) == (
        "pop := (world: ~$flecs.World@, current: $flecs.Entity): $flecs.Entity throws\n"
        "    $flecs.CallbackPanic!,\n"
        "    $fault.ControlFocusError,\n"
        "    $flecs.CallbackFailed\n"
        "=>\n"
        "    current\n")

    assert layout("f := (n: I64): I64 =>\n    if n==1: return 1\n    elif n==2: return 2\n    else: return 3\n") == (
        "f := (n: I64): I64 =>\n"
        "    if n == 1:\n        return 1\n"
        "    elif n == 2:\n        return 2\n"
        "    else:\n        return 3\n")

    # Imports break after the colon. Union aliases keep their first member on
    # the header. Exactly 100 columns stays compact, regardless of item count.
    for prefix, sep, flag in [("import zoo: ", ", ", "--vertical-imports"),
                              ("alias Choice = ", " | ", "--vertical-alternatives")]:
        names = [f"Member{i:02}" for i in range(17)]
        short = prefix + sep.join(["A", "B"]) + "\n"
        assert layout(short.replace(sep, sep.rstrip() + "\n    "), flag, "0") == short
        exact = prefix + "A" + sep
        exact += "B" * (100 - len(exact))
        assert layout(exact + "\n") == exact + "\n"
        assert len(layout(exact + "B\n").splitlines()) > 1
        for n in (16, 17):
            text = prefix + sep.join(names[:n]) + "\n"
            lines = layout(text).splitlines()
            if prefix.startswith("import"):
                vertical = [prefix.rstrip(), *["    " + name for name in names[:n]]]
                for i in range(1, n):
                    vertical[i] += ","
            else:
                vertical = [prefix + names[0], *["    " + name for name in names[1:n]]]
                for i in range(n - 1):
                    vertical[i] += " |"
            assert layout(text, flag, str(n)).splitlines() == vertical
            if n == 16:
                assert lines == vertical
            else:
                assert len(lines) < len(vertical)
                assert all(len(line) <= 100 for line in lines)
                assert all(line.startswith("    ") for line in lines[1:])
                assert " ".join(line.strip() for line in lines) == text.strip()
                assert layout("\n".join(vertical) + "\n").splitlines() == lines

    # Compile and execute both wrapped layouts through the normal entry point.
    labels = [f"LongAlternative{i:02}" for i in range(8)]
    (root / "choices.at").write_text("".join(f"struct {label}: n: I64\n" for label in labels))
    sample = ("import choices: " + ", ".join(reversed(labels)) + "\n" +
              "alias Value = " + " | ".join(labels) + "\n" +
              "pick := (v: Value): I64 => match v:\n"
              f"    {labels[0]}: (part: {labels[0]}) => part.n\n    _: 0\n" +
              f"pick({labels[0]}{{42}})\n")
    for opts in [(), ("--vertical-alternatives", "0", "--vertical-imports", "0")]:
        formatted = layout(sample, *opts)
        assert formatted.startswith("import choices:\n    " + labels[0] + ",")
        assert "alias Value = " + labels[0] + " |" in formatted
        run(at, "main.at", "-o", "game")
        assert subprocess.run([root / "game"]).returncode == 42
    independent = layout(sample, "--vertical-imports", "0", "--vertical-alternatives", "16")
    assert "LongAlternative00, LongAlternative01," in independent
    assert "alias Value = LongAlternative00 |\n    LongAlternative01 |" in independent
    assert layout("alias Either = ~one.Position@ |\n    two.Velocity~@\n") == (
        "alias Either = ~one.Position@ | two.Velocity~@\n")
    annotated_union = "alias Foo = One | # explanation\n    Two |\n\n    Three\n"
    assert layout(annotated_union) == annotated_union
    assert layout("a := one | two\n") == "a := one | two\n"

    # Keep qualified names and union entries intact while sorting each severity.
    unordered = "Zoo, io.Zed!, files.Missing, Broken!, io.Aborted!, A | B"
    ordered = "Broken!, io.Aborted!, io.Zed!, A | B, files.Missing, Zoo"
    for template in [
        "read := (): I64 throws {} => 1",
        "alias Reader = (): I64 throws {}",
        "read := (): I64 throws {}",
        "consume((): I64 throws {} => 1)",
        "read := (): I64 throws {} => match value:\n    _: 1",
    ]:
        assert layout(template.format(unordered) + "\n") == template.format(ordered) + "\n"
    assert layout("read := (): I64 throws Z |\n    A, F!, B => 1\n") == (
        "read := (): I64 throws F!, B, Z | A => 1\n")
    mixed_errors = [name + ("!" if i % 2 else "") for i, name in enumerate(errors)]
    expected_errors = mixed_errors[1::2] + mixed_errors[::2]
    for limit in ("0", "16", "17"):
        expected = layout(signature(params, expected_errors), "--vertical-exceptions", limit)
        assert layout(signature(params, mixed_errors[::-1]), "--vertical-exceptions", limit) == expected
    annotated = "read := (): I64 throws\n    Zoo, # caller can retry\n    Broken! => 1\n"
    assert layout(annotated) == annotated
    handlers = "read() !:\n    Zoo, Missing: 1\n    Broken: 2\n"
    assert layout(handlers) == handlers
    for suffix in "?!":
        for label in "_*":
            compact = f"read() {suffix}{label}: fallback()\n"
            assert layout(f"read() {suffix}: {label}: fallback()\n") == compact
            assert layout(f"read(){suffix}:\n    {label}: fallback()\n") == compact
            assert layout(f"read(){suffix}{label}:fallback()\n") == compact
    nested = """read() !:
    *:
        close() ?:
            _:
                fallback()
                0
        finish()
next()
"""
    assert layout(nested) == """read() !*:
    close() ?_:
        fallback()
        0
    finish()
next()
"""
    unchanged = """read() ?:
    _:
        fallback()
        0
    *: close()
read() !:
    Broken: 0
    *: release()
match read()?:
    _: 1
match read()!: _: 2
read() ?: # keep this comment
    _: 42
value := ?_later
text := "read() !: *: cleanup()" # read() ?: _: 0
"""
    assert layout(unchanged) == unchanged
    assert layout("x := read()?*2\n") == "x := read()? * 2\n"
    assert layout("x := read() ?: _: other() !: _: 0 # fallback\n") == (
        "x := read() ?_: other() !_: 0 # fallback\n")

    # In a match header the colon belongs to match, even after propagation.
    main.write_text("""struct Fault: number: I64
load := (v: I64): I64 throws Fault =>
    if v < 0:
        throw Fault{v}
    return v
wrapped := (n: ~I64@): I64 throws Fault =>
    return load(-1) ?:
        *:
            @n += 1
            @n += 1
n: ~I64 := 0
a := wrapped(&n) ?:
    _: 20
b := match load(match 1: _: 2)?:
    _: 20
a + b + n
""")
    before = emit()
    run(pat, "main.at")
    run(pat, "--check", "main.at")
    assert "wrapped(&n) ?_: 20" in main.read_text()
    assert "return load(-1) ?*:\n        @n" in main.read_text()
    assert emit() == before
    literal = 'label := "throws Zoo, Broken!"  # throws Zoo, Broken!\n'
    assert layout(literal) == literal

    native = "draw := (" + ", ".join(params[:8]) + "): I64\n"
    assert layout(native).splitlines() == ["draw := (", *["    " + p + "," for p in params[:7]],
                                            "    " + params[7], "): I64"]
    alias = "alias Fn = (I64): I64 throws " + ", ".join(errors[:12]) + "\n"
    assert layout(alias).startswith("alias Fn = (I64): I64 throws\n    Failure00,\n")
    nested_decl = "    " + signature(params[:6], errors[:9]).replace("\n    1", "\n        1")
    assert "\n        argument00: I64,\n" in layout(nested_decl)
    assert "\n    ): I64 throws\n        Failure00," in layout(nested_decl)
    commented = "f := (): I64 throws\n    A, # first case\n    B =>\n    1\n"
    assert layout(commented) == commented

    callback = "consume((" + ", ".join(params[:8]) + "): I64 =>"
    for body in (" 1)\n", "\n    1)\n"):
        formatted = layout(callback + body)
        assert formatted.startswith("consume((\n    argument00: I64,\n")
        assert formatted.endswith("): I64 =>" + body)
    match_body = signature(params[:6], errors[:9]).replace("=>\n    1", "=> match value:\n    _: 1")
    assert layout(match_body) == match_body

    for opts in [("--vertical-params",), ("--vertical-exceptions", "-1"),
                 ("--vertical-params", "2x"), ("--vertical-exceptions", "9" * 50),
                 ("--vertical-imports",), ("--vertical-alternatives", "-1")]:
        run(pat, *opts, success=False)

    main.write_text("".join(f"struct {e}:\n    code: I64\n" for e in errors)
                    + signature(params, errors) + "0\n")
    before = emit()
    run(pat, "main.at")
    assert emit() == before
    run(pat, "--vertical-exceptions", "17", "--vertical-params", "17", "main.at")
    assert emit() == before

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
run() !*:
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
    assert layout('sum := ( xs:I64 ... ):I64=>add(1,.. xs )\nprintf := (format: CChar@ ,...):CInt\n') == (
        'sum := (xs: I64...): I64 => add(1, ..xs)\nprintf := (format: CChar@, ...): CInt\n')
    assert layout('struct A:\n    x:I64=1\n    y: ~I64[2]=[1,2]\n') == (
        'struct A:\n    x: I64 = 1\n    y: ~I64[2] = [1, 2]\n')
    for bad in (b'call(1, 2]\n', b'unclosed(\n', b'x := "unterminated\n', b'code\0after'):
        main.write_bytes(bad)
        run(pat, "main.at", success=False)
        assert main.read_bytes() == bad
