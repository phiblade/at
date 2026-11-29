from pathlib import Path
import os
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

builder, demo = (Path(arg).resolve() for arg in sys.argv[1:])


def build(project, error=None, args=(), env=None):
    run = subprocess.run([builder, *args], cwd=project, env=env, capture_output=True, text=True, timeout=20)
    if error is None:
        assert run.returncode == 0, run.stderr
        assert "unused import" not in run.stderr, run.stderr
    else:
        assert run.returncode == 1 and error in run.stderr, run.stderr


with TemporaryDirectory() as tmp:
    root = Path(tmp)
    demo_copy = root / "point demo"
    shutil.copytree(demo, demo_copy, ignore=shutil.ignore_patterns("bin", "build"))
    build(demo_copy, error="--exception-slots is zero", args=["--exception-slots", "0"])
    build(demo_copy, args=["--exception-slots", "1"])
    subprocess.run([demo_copy / "bin/main"], cwd=demo_copy, check=True, timeout=5)

    def package(directory, manifest, sources):
        project = root / directory
        project.mkdir()
        (project / "at.yml").write_text(manifest)
        for path, text in sources.items():
            file = project / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(text)
        return project

    # Two libraries use the same private names and reach one shared dependency.
    shared = package("shared lib", "name: shared\n", {
        "src/index.at": "import cstdio.putchar\nstarted := putchar(65)\nfunction one(): 1\n",
        "src/extra.at": "function two(): 2\n",
    })
    for name, value in (("left", 10), ("right", 27)):
        package(name, f"name: {name}\nsource: code\ndependencies:\n  shared: {{path: '../shared lib', as: s}}\n", {
            "code/index.at": "import helper.value as amount\n",
            "code/helper.at": f"range Mode:\n  First = {value}\nfunction value(): s.one() + $First\n",
        })
    manifest = ("name: total\nsource: 'source tree'\ndependencies:\n"
                "  left: {path: ../left, as: l}\n  right: {path: ../right}\n"
                "  shared: {path: '../shared lib'}\n")
    app = package("app", manifest, {
        "source tree/main.at": "import calc, shared.extra.two\ncalc.sum() + shared.one() + two()\n",
        "source tree/calc.at": "import right.amount as r\nfunction sum(): l.amount() + r()\n",
    })
    binary = app / "bin/main"

    def run_app(status):
        run = subprocess.run([binary], cwd=app, capture_output=True, timeout=5)
        assert (run.returncode, run.stdout) == (status, b"A"), run

    # Plain At packages build even when the configured pkg-config is unavailable.
    no_tool = {**os.environ, "PKG_CONFIG": str(root / "missing-pkg-config")}
    build(app, env=no_tool)
    run_app(42)
    (shared / "src/extra.at").write_text("function two(): 3\n")
    build(app)
    run_app(43)

    # An implicit dependency inside a barrel is private until explicitly published.
    entry = app / "source tree/main.at"
    entry.write_text("l.s.one()\n")
    build(app, error="unknown import namespace")
    run_app(43)
    index = root / "left/code/index.at"
    index.write_text("import s\n")
    build(app)
    run_app(1)

    # A package without an index still supports direct file imports.
    (shared / "src/index.at").unlink()
    (app / "at.yml").write_text("name: total\nsource: source tree\ndependencies:\n  common: {path: '../shared lib'}\n")
    entry.write_text("import common.extra\nextra.two()\n")
    build(app)
    assert subprocess.run([binary], cwd=app).returncode == 3

    # A nested package directory can sit beside the application's entry file.
    nested = package("nested", "name: nested\nsource: .\ndependencies:\n  math: {path: math, as: arith}\n", {
        "main.at": "import group.value\nvalue()\n",
        "group/index.at": "import arith.answer, math.sqrt\nfunction value(): I64(sqrt(4.0)) + answer()\n",
        "math/at.yml": "name: math\n",
        "math/src/index.at": "function answer(): 40\n",
    })
    build(nested)
    assert subprocess.run([nested / "bin/main"], cwd=nested).returncode == 42
    (nested / "group/arith.at").write_text("function answer(): 1\n")
    build(nested, error="conflicts with package dependency")

    for text, diagnostic in [
        ("name: [", "at.yml:"),
        ("name: total\nname: twice", "duplicate field"),
        ("name: bad/name", "single filename"),
        ("name: total\n---\nname: other", "one YAML document"),
        ("name: total\nsource: missing", "missing"),
        ("name: total\nsource: source tree\nnative: {}", "unsupported manifest field 'native'"),
        ("name: total\nsource: source tree\ndependencies: []", "dependencies must be a mapping"),
        (manifest + "pkg-config: sdl3", "pkg-config must be a sequence"),
        (manifest + "pkg-config: [--libs]", "expected a pkg-config module name"),
        (manifest + "pkg-config: ['sdl3 >= 3']", "expected a pkg-config module name"),
        (manifest + "pkg-config: [{}]", "expected a nonempty string"),
        (manifest.replace("path: ../right", "path: ../missing"), "missing"),
        (manifest.replace("as: l", "as: if"), "At identifier"),
        (manifest.replace("as: l", "as: right"), "duplicate dependency namespace"),
        (manifest.replace("as: l", "as: math"), "dependency namespace 'math' conflicts"),
        (manifest.replace("as: l", "as: text"), "conflicts with"),
        (manifest.replace("as: l", "as: calc"), "conflicts with"),
    ]:
        (app / "at.yml").write_text(text)
        build(app, error=diagnostic)
    assert subprocess.run([binary], cwd=app).returncode == 3

    # The game imports an At facade. Two archives and a forced header come
    # from the binding package's .pc file, with the SDK in a path with spaces.
    sdk = root / "native SDK"
    sdk.mkdir()
    (sdk / "fixture.h").write_text("#ifndef AT_FIXTURE\n#error missing Cflags\n#endif\n"
                                   "#define fixtureScore fixture_native_score\n")
    for module, code, metadata in [
        ("score", "int fixture_base(void); int fixture_native_score(void) { return fixture_base() + 2; }",
         'Requires: at-fixture-base\nCflags: -I"${prefix}" -include fixture.h -DAT_FIXTURE'),
        ("base", "int fixture_base(void) { return 40; }", ""),
    ]:
        (sdk / f"{module}.c").write_text(code)
        subprocess.run([os.environ.get("CC") or "cc", "-c", f"{module}.c", "-o", f"{module}.o"],
                       cwd=sdk, check=True)
        subprocess.run(["ar", "rcs", f"libfixture_{module}.a", f"{module}.o"], cwd=sdk, check=True)
        (sdk / f"at-fixture-{module}.pc").write_text(
            f"prefix={sdk}\nName: {module}\nDescription: At build fixture\nVersion: 1\n{metadata}\n"
            f'Libs: -L"${{prefix}}" -lfixture_{module}\n')

    binding = package("binding", "name: binding\npkg-config: [at-fixture-score, at-fixture-base]\n", {
        "src/index.at": "function fixtureScore() => CInt\n",
    })
    package("facade", "name: facade\ndependencies:\n  binding: {path: ../binding}\n", {
        "src/index.at": "import binding.fixtureScore as score\n",
    })
    game = package("game", "name: game\npkg-config: [at-fixture-base]\n"
                   "dependencies:\n  facade: {path: ../facade}\n", {"src/main.at": "facade.score()\n"})
    query = root / "record pkg-config"
    log = root / "queries"
    query.write_text('#!/bin/sh\nprintf "%s\\n" "$@" >> "$QUERY_LOG"\nexec pkg-config "$@"\n')
    query.chmod(0o755)
    env = {**os.environ, "PKG_CONFIG": str(query), "PKG_CONFIG_PATH": str(sdk), "QUERY_LOG": str(log)}
    build(game, env=env)
    assert subprocess.run([game / "bin/main"]).returncode == 42
    modules = ["at-fixture-base", "at-fixture-score"]
    assert log.read_text().splitlines() == ["--cflags", *modules, "--libs", *modules]

    build(game, env=no_tool, error="cannot start")
    query.write_text("#!/bin/sh\nprintf '%s\\n' \"'-Iunfinished\"\n")
    build(game, env=env, error="unclosed quote")
    (binding / "at.yml").write_text("name: binding\npkg-config: [at-fixture-missing]\n")
    build(game, env={**env, "PKG_CONFIG": "pkg-config"}, error="at-fixture-missing")
    assert subprocess.run([game / "bin/main"]).returncode == 42
