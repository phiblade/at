from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    for name in ("game", "outer", "shared lib"):
        (root / name).mkdir()
    (root / "ap.yml").write_text("[deliberately invalid YAML")
    (root / "game/main.at").write_text("import dependency\n0 if dependency.answer() == 42 else 1\n")
    (root / "outer/index.at").write_text("import inner\nexport answer := () => inner.value()\n")
    (root / "shared lib/index.at").write_text("export value := () => 42\n")
    graph = ["--package", "app", "game", "--dep", "app", "dependency", "outer",
             "--package", "outer", "outer", "--dep", "outer", "inner", "lib",
             "--package", "lib", "shared lib"]
    subprocess.run([at, "game/main.at", *graph], cwd=root, check=True)
    subprocess.run([root / "main"], cwd=root, check=True)
    for extra, diagnostic in [
        (["--package", "lib", "game"], "duplicate package ID"),
        (["--dep", "app", "x", "missing"], "unknown package ID"),
        (["--dep", "app", "dependency", "lib"], "duplicate dependency namespace"),
        (["--dep", "app", "if", "lib"], "At identifier"),
        (["--dep", "app", "math", "lib"], "conflicts with"),
    ]:
        result = subprocess.run([at, "game/main.at", *graph, *extra], cwd=root, text=True, capture_output=True)
        assert result.returncode and diagnostic in result.stderr, result

    # Only an explicitly configured directory is imported. Its filename,
    # including main.at and index.at, has no bearing on visibility.
    api = root / "outer" / "nested"
    api.mkdir()
    (api / "main.at").write_text("export enum Direction: North = 42; South = 0\n")
    (api / "model.at").write_text("export struct Item: index: I64\nsecret := 19\n")
    (api / "index.at").write_text("companion := () => secret\n")
    entry = root / "game/main.at"
    extra = ["--alias", "app", "lib.nested", "outer", str(api)]
    def check(source, error=None, args=extra):
        entry.write_text(source + "\n")
        r = subprocess.run([at, "game/main.at", *graph, *args], cwd=root, text=True, capture_output=True)
        if error:
            assert r.returncode and error in r.stderr, (source, r.stderr)
        else:
            assert r.returncode == 0, (source, r.stderr)
            subprocess.run([root / "main"], cwd=root, check=True)

    (root / "game/helper.at").write_text("use := (n: I64) => n - 42\n")
    check("import lib.nested as n\nimport lib.nested: North as Key\n"
          "x: n.Direction := n.North\nitem := n.Item{$n.North}\n"
          "match x:\n    n.North: use(item.index)\n    n.South: 1")
    check("import lib.nested: Direction, North, South\nx: Direction := North\n"
          "match x:\n    North: use($North)\n    South: 1")
    for name in ("secret", "companion"):
        check(f"import lib.nested: {name}\n0", "not exported")
        check(f"import lib.nested as n\nn.{name}", "not exported")
    check("import dependency.nested\n0", "unknown import alias")
    for prefix in ("@", ".", ".."):
        check(f"import {prefix}dependency\n0", "configured alias")
    check("import lib.nested as use\n0", "conflicts with a package declaration")
    check("import lib.nested\n0", "duplicate dependency namespace", extra + extra)
    (root / "game/duplicate.at").write_text("use := 0\n")
    check("0", "already declared in this package")
    (root / "game/duplicate.at").unlink()
    (api / "main.at").write_text("42\n")
    check("import lib.nested\n0", "expected a declaration")
    (api / "main.at").write_text("export enum Mode:\n  export First\n")
    check("import lib.nested\n0", "expected an enum member")
    check("import stdio\n0", "unknown import alias", ["--exclude-c-runtime"])
    check("import dependency\n0", "expected a directory for alias", ["--alias", "app", "x", "outer", "absent"])
