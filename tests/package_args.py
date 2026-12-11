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
    (root / "game/main.at").write_text("import @dependency\n0 if dependency.answer() == 42 else 1\n")
    (root / "outer/root.at").write_text("import @inner\nanswer := () => inner.value()\n")
    (root / "shared lib/root.at").write_text("value := () => 42\n")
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

    # Each alias belongs to its own package. A dependency can use a different name
    # for itself, and unrelated source files can share a dependency's name.
    graph = ["--package", "app", "game", "--as", "game",
             "--dep", "app", "scores", "outer", "--package", "outer", "outer", "--as", "stats"]
    (root / "game/nested").mkdir()
    (root / "game/scores.at").write_text("baseline := 1\n")
    (root / "game/nested/scores.at").write_text("bonus := 2\n")
    nested = root / "game/nested/round.at"
    nested.write_text("import scores: baseline\nimport .scores: bonus\n"
                      "import @scores: score\nresult := () => baseline + bonus + score()\n")
    (root / "game/root.at").write_text("import nested.round: result\n")
    (root / "game/main.at").write_text("import @game: result\n0 if result() == 42 else 1\n")
    (root / "outer/root.at").write_text("import @stats.values: score\n")
    (root / "outer/values.at").write_text("score := () => 39\n")
    subprocess.run([at, "game/main.at", *graph], cwd=root, check=True)
    subprocess.run([root / "main"], cwd=root, check=True)
    for alias, diagnostic in [("scores", "conflicts with package alias"),
                              ("bad-name", "At identifier"), ("math", "conflicts with")]:
        invalid = graph.copy()
        invalid[4] = alias
        result = subprocess.run([at, "game/main.at", *invalid], cwd=root, text=True, capture_output=True)
        assert result.returncode and diagnostic in result.stderr, result
    (root / "game/nested/helper.at").write_text("bonus := 2\n")
    nested.write_text("import helper: bonus\nresult := () => bonus\n")
    result = subprocess.run([at, "game/main.at", *graph, "-I", "game/nested"],
                            cwd=root, text=True, capture_output=True)
    assert result.returncode and "could not load imported file" in result.stderr, result

    # All three origins can supply the same basename. Relative paths stay in
    # the current package even when its parent directory contains a match.
    nested.write_text("import @scores\nimport scores as projectScores\nimport .scores as nearby\n"
                      "import ..scores: baseline\n"
                      "result := () => projectScores.baseline + nearby.bonus + scores.score() + baseline - 1\n")
    subprocess.run([at, "game/main.at", *graph], cwd=root, check=True)
    subprocess.run([root / "main"], cwd=root, check=True)
    (root / "game/nested/deeper").mkdir()
    (root / "game/nested/deeper/test.at").write_text("import ...scores: baseline\nvalue := baseline\n")
    nested.write_text("import .deeper.test: value\nresult := () => value + 41\n")
    subprocess.run([at, "game/main.at", *graph], cwd=root, check=True)
    subprocess.run([root / "main"], cwd=root, check=True)
    for bad, diagnostic in [("...scores", "above the source root"), (".missing", "could not load"),
                            ("@missing", "unknown import alias"), ("@.scores", "expected a module name")]:
        nested.write_text(f"import {bad}\nresult := () => 42\n")
        result = subprocess.run([at, "game/main.at", *graph], cwd=root, text=True, capture_output=True)
        assert result.returncode == 1 and diagnostic in result.stderr, result
    # A configured but unused dependency neither loads its package root nor binds
    # its name. The local file is accessible with that name.
    (root / "outer/root.at").write_text("invalid module!\n")
    (root / "game/main.at").write_text("import scores\n0 if scores.baseline == 1 else 1\n")
    subprocess.run([at, "game/main.at", *graph], cwd=root, check=True)
    subprocess.run([root / "main"], cwd=root, check=True)
    # Excluding the default aliases frees @stdio for a declared dependency.
    (root / "outer/root.at").write_text("answer := 42\n")
    (root / "game/stdio.at").write_text("answer := 7\n")
    (root / "game/main.at").write_text("import @stdio\nimport stdio as local\n"
                                       "0 if stdio.answer == 42 and local.answer == 7 else 1\n")
    no_runtime = [*graph, "--exclude-c-runtime"]
    result = subprocess.run([at, "game/main.at", *no_runtime], cwd=root, text=True, capture_output=True)
    assert result.returncode == 1 and "unknown import alias" in result.stderr, result
    subprocess.run([at, "game/main.at", *no_runtime, "--dep", "app", "stdio", "outer"], cwd=root, check=True)
    subprocess.run([root / "main"], cwd=root, check=True)
