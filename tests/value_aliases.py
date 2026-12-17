import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as temp:
    root = Path(temp)
    entry = root / "main.at"
    (root / "engine.at").write_text(
        "counter: ~I64 := 1\n"
        "increment := (amount: I64): I64 => counter = counter + amount; return counter\n"
    )
    (root / "api.at").write_text(
        "import engine\n"
        "alias run = later\n"
        "alias count = engine.counter\n"
        "alias later = engine.increment\n"
        "alias Number = I64\n"
    )

    def check(source, *, error=None):
        entry.write_text(source)
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        compiled = subprocess.run([at, entry.name], cwd=root, env=env,
                                  capture_output=True, text=True)
        if error:
            assert compiled.returncode == 1 and error in compiled.stderr, compiled.stderr
            assert "cannot start" not in compiled.stderr
            return
        assert compiled.returncode == 0, compiled.stderr
        assert subprocess.run([root / "main"]).returncode == 42

    check(
        "import api\nimport api: run as advance\n"
        "alias local = api.run\nalias LocalNumber = api.Number\n"
        "api.count = 39\n"
        "callback := api.run\n"
        "a: LocalNumber := callback(1)\n"
        "b := advance(1)\n"
        "c := local(1)\n"
        "c if a == 40 and b == 41 and api.count == 42 else 0\n"
    )
    check("alias run = f\nf := (): I64 => 42\nrun()\n")
    check("alias a = b\nalias b = a\n", error="cyclic type alias")
    check("import api\nf := (n: api.run) => n\n", error="value alias cannot be used as a type")
    check("alias bad = missing\n", error="unknown type")
