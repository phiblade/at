"""Exercise ordinary generic functions, inference, and concrete references."""
from pathlib import Path
import os
import re
import subprocess
import sys
import textwrap
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as directory:
    root = Path(directory)
    entry = root / "main.at"
    entry.write_text(textwrap.dedent("""
        struct Pair:
          left: I64
          right: I64

        identity := <T>(value: T): T => value
        sizeOf := <T>() => sizeof(T)
        bothSizes := <A, B>(first: A, second: B) => sizeof(A) + sizeof(B)
        recursive := <T>(count: I64, value: T): T =>
          if count > 0: recursive(count - 1, value)
          else: value

        alias Callback = (I64): I64

        run := (): I64 =>
          callback: Callback := identity<I64>
          pair := Pair{left = 20, right = 22}
          number := identity(42)
          copy := identity(pair)
          bytes := sizeOf<Pair>()
          mixedBytes := bothSizes(1, pair)
          recursiveCopy := recursive(2, pair)
          if callback(3) != 3: return 1
          if number + copy.left + copy.right != 84: return 2
          if recursiveCopy.left + recursiveCopy.right != 42: return 3
          if bytes != sizeof(Pair) or mixedBytes != sizeof(I64) + sizeof(Pair): return 4
          return 0
        run()
    """) + "\n")

    for profile in ("--debug", "--release"):
        subprocess.run([at, profile, "--emit-c"], cwd=root, check=True, timeout=15)
        subprocess.run([root / "main"], cwd=root, check=True, timeout=5)
        c = (root / "main.c").read_text()
        assert re.search(r"static int64_t at_inst_\d+_at_fn_identity\(int64_t at_var_value\)", c)
        assert re.search(r"static struct at_s\d+_Pair at_inst_\d+_at_fn_identity\(struct at_s\d+_Pair at_var_value\)", c)
        assert "at_callable_1 const at_local_1_callback = at_inst_" in c
        assert not re.search(r"\bat_var_[ABT]\b", c)
        assert c.count("_at_fn_identity(") == 6  # Prototypes, calls, and definitions.

    failures = [
        ("make := <T>() => sizeof(T)\nmake()", "cannot infer generic type parameter 'T'"),
        ("same := <T>(left: T, right: T): T => left\nsame(1, U8(2))", "conflicting inferred types"),
        ("pair := <A, B>(left: A, right: B): A => left\npair<I64>(1, U8(2))", "too few generic type arguments"),
        ("id := <T>(value: T): T => value\nid<I64, U8>(1)", "too many generic type arguments"),
        ("plain := (value: I64): I64 => value\nplain<I64>(1)", "type arguments require a generic function"),
        ("id := <T>(value: T): T => value\ncallback := id", "generic function reference requires explicit type arguments"),
        ("mixed := <T>(kind: Type, value: T): T => value", "cannot be mixed with Type or Structure parameters"),
        ("external := <T>(value: T): T", "a generic function requires an At body"),
    ]
    for source, message in failures:
        entry.write_text(source + "\n")
        result = subprocess.run([at], cwd=root, env={**os.environ, "CC": str(root / "missing-cc")},
                                text=True, capture_output=True)
        assert result.returncode == 1 and message in result.stderr, (source, result.stderr)
