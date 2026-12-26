"""Keep linked point-demo excerpts and runnable guide examples in sync."""
from pathlib import Path
from tempfile import TemporaryDirectory
import re
import subprocess
import sys
import textwrap

root = Path(__file__).resolve().parents[1]
atc = Path(sys.argv[1]).resolve()
readme = (root / "README.md").read_text()
manual = (root / "manual.md").read_text()


def unquote(text):
    return re.sub(r"^> ?", "", text, flags=re.M)


def snippet(doc, first_line):
    blocks = re.findall(r"^```(?:at|julia|text)\n(.*?)^```", unquote(doc), re.M | re.S)
    matches = [code for code in blocks if code.startswith(first_line)]
    assert len(matches) == 1, f"Expected one example starting with {first_line!r}"
    return matches[0]


tour = unquote(readme.split("## more at\n")[1].split("## compiler\n")[0])
excerpts = re.findall(
    r"\((examples/point-demo/src/[\w/]+\.at)#L(\d+)-L(\d+)\)\n\n```julia\n(.*?)\n```",
    tour, re.S)
assert excerpts and len(excerpts) == tour.count("```julia"), "Missing source link in 'more at'"
for path, first, last, excerpt in excerpts:
    lines = (root / path).read_text().expandtabs(4).splitlines()
    assert 1 <= int(first) <= int(last) <= len(lines), path
    source = textwrap.dedent("\n".join(lines[int(first) - 1:int(last)]))
    assert source == excerpt, f"README excerpt differs from {path}:{first}-{last}"


with TemporaryDirectory() as tmp:
    work = Path(tmp)
    entry = work / "main.at"

    def run(*args, status=0):
        result = subprocess.run(args, cwd=work, capture_output=True, text=True)
        assert result.returncode == status, (args, result.returncode, result.stderr)
        return result

    def example(code, status):
        entry.write_text(code)
        run(atc, "main.at")
        return run(work / "main", status=status)

    glance = readme.split("## at, at a glance\n")[1].split("## more at\n")[0]
    example(snippet(glance, "identity :="), 42)
    slices = snippet(glance, "sum := (values: I64[]@")
    example(slices, 33)
    miles = "miles := [3, 9, 12, 21]\n"
    longest = snippet(glance, "longest := (values: I64...")
    example(longest.replace("\nlongest(9", "\n" + miles + "assertSame := longest(9").replace(
        "\nlongest(..miles)", "\n(assertSame + longest(..miles))"), 63)
    example(snippet(glance, "firstStop :="), 2)

    # Both guides show the same test and the message it prints when it fails.
    def failing_test(doc, code):
        (work / "math.at").write_text(code)
        run(atc, "--test", "math.at")
        error = run(work / "math-test", status=1).stderr
        assert snippet(doc, "math.at:4:") == error, error

    checked = snippet(glance, "add := (a: I64, b: I64)")
    failing_test(glance, checked)
    passing = snippet(manual, "add := (a: I64, b: I64)")
    failing_test(manual, passing.replace("== 5", "== 6"))
    (work / "math.at").write_text(passing)
    run(atc, "--test", "math.at")
    assert run(work / "math-test").stdout == "ok adds two numbers\n"
    example(snippet(manual, "callWith := <F>"), 42)
    example(snippet(manual, "apply := <T, R>"), 42)
    example(snippet(manual, "sum := (values: I64[]@"), 42)
    example(snippet(manual, "double := (values: ~I64[]@"), 42)
    variadic = snippet(manual, "sum := (values: I64...")
    example(variadic, 42)
    example(variadic.replace("\nsum(10", "\nfirst := sum(10") + snippet(manual, "total := (label: U8@") +
            "\nfirst\n", 42)
    example(snippet(manual, "alias Arg = U8@ | I64\n"), 42)
    printed = snippet(manual, 'import * as stdio from "stdio"\n\npoints :=')
    assert example(printed + "0\n", 0).stdout == "score: 1200, 99.5%\n"
    example(snippet(manual, "values := [10, 20, 12]\nrest:"), 42)
    example(snippet(manual, "struct Missing: id:"), 42)
    example(snippet(manual, "struct Window:"), 42)
    window = snippet(glance, "struct Window:")
    example(window.replace("\narea({}) ", "\nstandard := area({}) ").replace(
        "\narea({width", "\n0 if standard == 307200 and 384000 == area({width"
    ).replace("800})  ", "800}) else 1  "), 0)
    example(snippet(manual, "grade := (score"), 42)
    example(snippet(manual, "evens: ~I64"), 42)
    example(snippet(manual, "square :=") + "\ndistanceSquared(3, 4)\n", 25)
    log = snippet(manual, 'import * as stdio from "stdio"\n\nlog :=')
    assert example(log + '\nlog("logged")\n0\n', 0).stdout == "logged\n"
    example(snippet(manual, "struct MissingFile: code:"), 42)
    report = example(snippet(manual, "struct Error:"), 1).stderr.strip()
    assert report and f"`{report}`" in manual, report

    failures = readme.split("### Make a C failure visible to every caller\n")[1].split("\n### ")[0]
    write = snippet(failures, 'import * as stdio from "stdio"')
    assert example(write, 0).stdout == "A"
    entry.write_text(write.replace('writeByte(b"A")?', 'writeByte(b"A")'))
    error = run(atc, "main.at", status=1).stderr
    assert snippet(failures, "main.at:").strip() in error, error

    # Build the client from the interface alone, as described in the manual.
    program = snippet(manual, "distanceSquared :=")
    example(program, 25)
    library = work / "geometry.at"
    library.write_text(program.split("\nanswer :=")[0])
    run(atc, "-c", "geometry.at")
    library.unlink()
    entry.write_text(snippet(manual, 'import distanceSquared from "./geometry"'))
    run(atc, "-c", "main.at")
    run(atc, "geometry.o", "main.o", "-o", "distance")
    run(work / "distance", status=25)
