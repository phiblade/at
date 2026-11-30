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
    (root / "outer/index.at").write_text("function answer(): inner.value()\n")
    (root / "shared lib/index.at").write_text("function value(): 42\n")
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
