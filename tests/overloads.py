"""Select named declarations by source argument count through all call paths."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    api = root / 'api'
    api.mkdir()
    (api / 'index.at').write_text('import ops: sum as total\n')
    (api / 'ops.at').write_text(dedent("""
        function sum(a: I64, b: I64): a + b
        function sum(): sum(8)
        function sum(a: I64): sum(a, a)
    """))
    entry = root / 'main.at'
    entry.write_text(dedent("""
        import api
        import api: total as add
        type Binary = (I64, I64) => I64
        function use(f: Binary) => I64: f(4, 5)
        function provide() => Binary: api.total
        function outer(n: ~I64@): add(..count(n))
        function count(n: ~I64@): @n += 1; {4, 5}
        function masked() => I64:
            add := () => 7
            add()
        structure Fault: value: I64
        function checked() => I64: throw Fault{7}
        function checked(x: I64) => I64: x
        function width(x: Structure) => I64: sizeof(x)
        function width(T: Type, n: I64) => I64: sizeof(T) + n
        function width() => I64: 0
        function abs(x: CInt) => CInt
        function abs(x: CInt, y: CInt) => CInt: abs(x) + abs(y)
        function check() => I64:
            calls: ~I64 := 0
            if outer(&calls) != 9 or calls != 1:
                return 1
            op: Binary := add
            actual := provide()
            unless api.total() == 16 and add(7) == 14:
                return 2
            unless use(api.total) == 9 and op(3, 2) == 5 and actual(3, 4) == 7:
                return 3
            recovered := checked() ?:
                Fault: (f: Fault) => f.value
            unless masked() == 7 and checked(11) == 11 and recovered == 7:
                return 4
            box := {v = I64(22)}
            wrapped := {box}
            unless width() == 0 and width(..wrapped) == 8 and width(U8, 4) == 5:
                return 5
            0 if abs(-8, -2) == 10 else 6
        check()
    """))
    for profile in ('--debug', '--release'):
        subprocess.run([at, profile], cwd=root, check=True)
        subprocess.run([root / 'main'], cwd=root, check=True, timeout=5)

    for source, diagnostic in [
        ('function f(x: I64): x\nfunction f(x: Bool): x', 'duplicate function name'),
        ('function f() => I64: 1\nfunction f() => Bool: true', 'duplicate function name'),
        ('function f(T: Type): sizeof(T)\nfunction f(x: U8): x', 'duplicate function name'),
        ('function f() => CInt\nfunction f(x: CInt) => CInt', 'external C symbol'),
        ('import api\napi.total(1, 2, 3)', "no overload of 'sum' accepts 3 arguments"),
        ('import api\napi.total(..{1, 2, 3})', 'accepts 3 arguments'),
        ('import api\napi.total(..42)', 'spread requires a structure'),
        ('import api\nf := api.total', 'expected callable type'),
        ('import api\ntype F = (I64, I64, I64) => I64\nf: F := api.total', 'accepts 3 arguments'),
        ('function f(x: I64): x\nfunction f(): 0\nf("hello")', 'unexpected pointer value'),
        ('structure E: n: I64\nfunction f() => I64: throw E{1}\nfunction f(n: I64): n\nf()', 'checked call requires'),
        ('function f() => I64: 0\nfunction f(n: I64): n\nf(1)?', 'exception suffix requires'),
    ]:
        entry.write_text(source + '\n')
        run = subprocess.run([at], cwd=root, capture_output=True, text=True)
        assert run.returncode == 1 and diagnostic in run.stderr, (source, run.stderr)
