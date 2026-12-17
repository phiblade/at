from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "app/nested").mkdir(parents=True)
    (root / "app/helpers").mkdir()
    entry = root / "app/main.at"
    (root / "app/root.at").write_text("ambient := (): I64 => 0\n")
    (root / "app/geometry.at").write_text(
        "struct Point: x: I64\n"
        "enum Reading: Normal = 41; Special = 7\n"
        "count: ~I64 := helpers.seed.number\n"
        "answer := (p: Point): I64 => p.x + 1\n"
    )
    (root / "app/helpers/seed.at").write_text("number := 41\n")
    (root / "app/helpers/root.at").write_text("alias number = seed.number\n")
    nested = root / "app/nested/worker.at"
    nested.write_text("answer := (): I64 => sibling.one\n")
    (root / "app/nested/sibling.at").write_text("one := 1\n")
    # Neither a random source nor another directory's basename is scanned.
    (root / "app/unused.at").write_text("this should never be parsed !!!\n")
    (root / "app/nested/seed.at").write_text("number := 100\n")

    def check(source, *, error=None):
        entry.write_text(source)
        result = subprocess.run([at, "app/main.at"], cwd=root,
                                text=True, capture_output=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
        else:
            assert result.returncode == 0, result.stderr
            assert "unused import" not in result.stderr, result.stderr
            assert subprocess.run([root / "main"]).returncode == 42

    check(
        "alias P = geometry.Point\n"
        "f := (p: geometry.Point): I64 => geometry.answer(p)\n"
        "read := (v: geometry.Reading): I64 =>\n"
        "    match v:\n"
        "        geometry.Normal: valueof(geometry.Normal)\n"
        "        geometry.Special: 0\n"
        "p := geometry.Point{helpers.number}\n"
        "plain: P := p\n"
        "geometry.count = geometry.count + 1\n"
        "f(plain) if geometry.count == 42 and nested.worker.answer() == 1 and "
        "read(geometry.Normal) == 41 and geometry.Reading[geometry.Special] == 7 else 0\n"
    )
    check("nested.worker.answer() + helpers.number\n")
    check("import geometry\ngeometry.answer(geometry.Point{41})\n")
    check("# import isn't a declaration here\ngeometry.answer(geometry.Point{41})\n")
    check("ambient()\n", error="unknown function")
    check("root.ambient()\n", error="not directly addressable")
    check("struct P: x: I64\ngeometry := P{42}\ngeometry.x\n",
          error="ambiguous local path")
    check("struct P: x: I64\ngeometry := P{42}\n(geometry).x\n")
    check("struct P: x: I64\np := P{42}\np.x\n")

    nested.write_text("answer := (): I64 => geometry.count\n")
    check("nested.worker.answer()\n", error="unknown name")
    (root / "app/nested/escape.at").symlink_to("../geometry.at")
    nested.write_text("answer := (): I64 => escape.count\n")
    check("nested.worker.answer()\n", error="cannot escape the current directory")

    (root / "app/geometry").mkdir()
    (root / "app/geometry/root.at").write_text("answer := (): I64 => 0\n")
    check("geometry.answer()\n", error="ambiguous")
