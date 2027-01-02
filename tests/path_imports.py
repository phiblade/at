"""Path imports, scope, package boundaries and Pat round trips."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
import sys

atc, pat = (Path(arg).resolve() for arg in sys.argv[1:])
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    src = root / "src"
    sub = src / "nested"
    sub.mkdir(parents=True)
    entry = sub / "main.at"
    dep = root / "stats"
    dep.mkdir()
    (dep / "root.at").write_text("count := 21\n")
    (dep / "raw.at").write_text("read := () => 21\n")
    (src / "geometry.at").write_text(
        "struct Point: x: I64\nenum Colour:\n    Blue = 42\n    Red = 11\n"
        "double := (x: I64) => x * 2\n")
    (sub / "stats.at").write_text("other := 21\n")
    (sub / "a.at").write_text('import count from "stats"\nanswer := () => count * 2\n')
    (sub / "b.at").write_text("double := 2\n")
    args = ["--package", "app", src, "--package", "stats", dep, "--dep", "app", "stats", "stats"]

    def check(source, message=None, options=args):
        entry.write_text(source + "\n")
        result = subprocess.run([atc, entry, *options], cwd=root, text=True, capture_output=True)
        if message:
            assert result.returncode == 1 and message in result.stderr, result.stderr
        else:
            assert result.returncode == 0, result.stderr
            assert subprocess.run([root / "main"]).returncode == 42
        return result.stderr

    check('import * from "../geometry"\ndouble(Point{21}.x)', options=[])
    check('import * as geo, Point, double as twice, Blue as sky, Colour from "../geometry.at"\n'
          'c: Colour := sky\ntwice(Point{21}.x) if c == geo.Blue else 0')
    check('import * as geo from "../geometry"\nvalueof(geo.Blue)')
    check('import count from "stats"\nimport other from "./stats"\ncount + other')
    check('import * as x from "stats/raw"\nimport * as y from "../geometry"\ny.double(x.read())')
    check('import\n    Point,\n    double\nfrom "../geometry"\ndouble(Point{21}.x)')
    check('import * as s, abs from "stdlib"\nabs(-42)')
    check('import * from "./a"\nanswer()')
    check('import count from "./a"\ncount', "unknown name in import")
    check('import a from "./a"\na.answer()', "atc: to import the whole module, use 'import * as a from \"./a\"'")
    check('import * as a from "./a"\na.answer()')
    for selection in ("answer, a", "a as b"):
        stderr = check(f'import {selection} from "./a"\n0', "unknown name in import")
        assert "whole module" not in stderr, stderr
    for selection in ("{answer}", "{\n    answer,\n}", "{answer as a}", "* as a, {answer}"):
        check(f'import {selection} from "./a"\n0', "main.at:1:%d: error: list imported names without braces"
              % (16 if selection[0] == "*" else 8))
    check('import * as geo from "../geometry"\nBlue', "unknown name")
    check('import *, double from "../geometry"\n0', "must stand alone")
    check('import double, * as geo from "../geometry"\n0', "must come first")
    check('import * from "../geometry"\nimport * from "./b"\n0', "already in use")
    check('import Point from "../geometry"\nPoint := 1\nPoint', "conflicts with an import")
    check('import * from "../../stats"\n0', "escapes its package")
    check('import * from "stdio"\n0', "unknown import alias", ["--exclude-c-runtime"])
    (sub / "stats").mkdir()
    (sub / "stats/root.at").write_text("n := 42\n")
    check('import * from "./stats"\n0', "ambiguous import")
    check('import * from "./stats.at"\nother * 2')

    entry.write_text('import other from "./stats.at"\n'
                     'import * as g, Point, double as multiplyByTwo, Colour as TypeOfColour, '
                     'Blue as BrightBlue, Red as BrightRed from "../geometry"\n'
                     'import * as s from "stats"\nimport * as io from "stdio"\n'
                     'multiplyByTwo(other)\n')
    for extra in ([], ["--vertical-imports", "3"]):
        subprocess.run([pat, *extra, entry], check=True)
        subprocess.run([pat, *extra, "--check", entry], check=True)
        formatted = entry.read_text()
        assert formatted.startswith('import * as io from "stdio"\n\nimport * as s from "stats"\n\nimport\n'), formatted
        assert '\nfrom "../geometry"\n\nimport other from "./stats.at"' in formatted
        assert ('    * as g, Blue' if extra else '    * as g,\n    Blue') in formatted
        check(formatted)
