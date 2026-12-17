from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    for directory in ("app/setup", "app/systems", "app/other", "outside"):
        (root / directory).mkdir(parents=True)
    (root / "app/main.at").write_text("setup.world.answer()\n")
    (root / "app/read.at").write_text("value := (): I64 => systems.ops.value\n")
    world = root / "app/setup/world.at"
    (root / "app/systems/ops.at").write_text("value: ~I64 := 41\n")
    (root / "app/systems/root.at").write_text("alias value = ops.value\n")
    (root / "app/other/root.at").write_text("one := 1\n")
    (root / "outside/escape.at").write_text("value := 42\n")
    (root / "app/systems/escape.at").symlink_to("../../outside/escape.at")
    (root / "app/setup/unused.at").write_text("this should never be parsed !!!\n")
    args = [at, "app/main.at", "--package", "app", "app", "--as", "self",
            "--module-dir", "app", "systems", "app/systems",
            "--module-dir", "app", "other", "app/other"]

    def check(source, *, error=None, extra=()):
        world.write_text(source)
        result = subprocess.run([*args, *extra], cwd=root, text=True, capture_output=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
        else:
            assert result.returncode == 0, result.stderr
            assert subprocess.run([root / "main"]).returncode == 42

    # Facade and direct file share one storage location and owning package.
    check("answer := (): I64 =>\n"
          "    $systems.ops.value = $systems.ops.value + $other.one\n"
          "    return $systems.value\n")
    (root / "app/main.at").write_text("setup.world.answer()\nread.value()\n")
    check("answer := (): I64 =>\n    $systems.ops.value = 42\n    return 0\n")
    (root / "app/main.at").write_text("setup.world.answer()\n")
    check("answer := (): I64 => $self.systems.ops.value\n", error="cannot reach above")
    check("answer := (): I64 => $systems.escape.value\n", error="cannot escape")
    check("answer := (): I64 => $systems.ops.value\n", error="inside its package source root",
          extra=("--module-dir", "app", "outside", "outside"))
    check("answer := (): I64 => $systems.ops.value\n", error="duplicate dependency namespace",
          extra=("--dep", "app", "systems", "app"))
    check("import @systems\nanswer := (): I64 => 42\n", error="unknown import alias")

    (root / "app/systems/root.at").unlink()
    check("answer := (): I64 => $systems.ops.value + 1\n")
    check("answer := (): I64 => $systems.value\n", error="no matching file or root.at")
    (root / "app/systems/root.at").symlink_to("../../outside/escape.at")
    check("answer := (): I64 => $systems.value\n", error="cannot escape")

    # An external directory alias targets the same package and source as the
    # complete dependency, rather than registering a second owner.
    (root / "library/sub").mkdir(parents=True)
    (root / "library/sub/root.at").write_text("alias value = ops.value\n")
    (root / "library/sub/ops.at").write_text("value: ~I64 := 41\n")
    external = ("--package", "lib", "library", "--dep", "app", "lib", "lib",
                "--dep-dir", "app", "short", "lib", "library/sub")
    check("answer := (): I64 =>\n"
          "    $short.ops.value = 42\n"
          "    return $lib.sub.value\n", extra=external)
    check("answer := (): I64 => 42\n", error="inside its package source root",
          extra=(*external, "--dep-dir", "app", "bad", "lib", "app/systems"))

    # Exact file aliases from either owner still use canonical module identity.
    files = (*external, "--module-file", "app", "Counter", "app/systems/ops.at",
             "--dep-file", "app", "Remote", "lib", "library/sub/ops.at")
    check("answer := (): I64 =>\n"
          "    $Counter.value = 20\n"
          "    $Remote.value = 22\n"
          "    return $systems.ops.value + $short.ops.value\n", extra=files)
    check("import @Counter\nanswer := (): I64 => 42\n", error="unknown import alias", extra=files)
    check("answer := (): I64 => 42\n", error="non-entry .at file",
          extra=("--module-file", "app", "Entry", "app/main.at"))
    check("answer := (): I64 => 42\n", error="inside its package source root",
          extra=("--module-file", "app", "Escape", "app/systems/escape.at"))
    check("answer := (): I64 => 42\n", error="inside its package source root",
          extra=(*external, "--dep-file", "app", "Escape", "lib", "app/systems/ops.at"))
