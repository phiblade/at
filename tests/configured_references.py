from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    for folder in ("app", "dep", "dep/math", "inner", "loose"):
        (root / folder).mkdir()
    entry = root / "app/main.at"
    (root / "dep/root.at").write_text(
        "enum Codes: First = 7; Answer = 42\n"
        "struct Entry: n: I64\n"
        "counter: ~I64 := $inner.seed\n"
        "alias get = $self.math.calc.get\n"
    )
    (root / "dep/math/calc.at").write_text("get := (n: I64): I64 => n + 1\n")
    (root / "inner/root.at").write_text("seed := 40\n")
    (root / "loose/tools.at").write_text("check := (): I64 => 1\n")
    (root / "app/dep.at").write_text("not At source at all\n")
    args = ["--package", "app", "app", "--dep", "app", "dep", "dep",
            "--package", "dep", "dep", "--as", "self", "--dep", "dep", "inner", "inner",
            "--package", "inner", "inner", "--package", "loose", "loose",
            "--dep", "app", "loose", "loose"]

    def check(source, *, error=None, extra=()):
        entry.write_text(source)
        result = subprocess.run([at, "app/main.at", *args, *extra], cwd=root,
                                text=True, capture_output=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
        else:
            assert result.returncode == 0, result.stderr
            assert "unused import" not in result.stderr, result.stderr
            assert subprocess.run([root / "main"]).returncode == 42

    check(
        "alias Item = $dep.Entry\n"
        "read := (v: $dep.Entry): I64 => v.n\n"
        "readKey := (k: $dep.Codes): I64 =>\n"
        "    match k:\n"
        "        $dep.First: 7\n"
        "        $dep.Answer: valueof($dep.Answer)\n"
        "$dep.counter = $dep.get($dep.counter)\n"
        "entry := $dep.Entry{$dep.counter}\n"
        "f := $dep.math.calc.get\n"
        "42 if f(read(entry)) == 42 and $loose.tools.check() == 1 and "
        "readKey($dep.Answer) == 42 and $dep.Codes[$dep.First] == 7 and "
        "$stdlib.abs(-1) == 1 and nameof(Item)[0] == 73 else 0\n"
    )
    check("$dep.get($dep.counter) + $loose.tools.check()\n")
    check("$dep.get($dep.counter) + $loose.tools.check()\n",
          extra=("--exclude-c-runtime",))
    check("$dep.root.get(41)\n", error="root.at and main.at are not directly addressable")
    check("$inner.seed\n", error="unknown configured module alias")
    check("get(41)\n", error="unknown function")
    check("$loose.check()\n", error="configured module has no matching file or root.at")
    check("$dep\n", error="expected '$alias.member'")
    check("$dep.\n", error="expected a name after '.'")
    check("$stdlib.abs(-42)\n", error="unknown configured module alias",
          extra=("--exclude-c-runtime",))

    calc = root / "dep/math/calc.at"
    calc.write_text("get := (n: I64): I64 => $self.counter\n")
    check("$dep.math.calc.get(41)\n", error="cannot reach above the current directory")
    calc.write_text("get := (n: I64): I64 => n + 1\n")

    (root / "dep/math/calc").mkdir()
    (root / "dep/math/calc/root.at").write_text("get := (n: I64): I64 => 0\n")
    check("$dep.math.calc.get(41)\n", error="ambiguous configured module path")
