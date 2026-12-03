"""Resolve overloads by argument count and static parameter types."""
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
        function sum(a: Bool): 30 if a else 31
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
        function abs(x: Bool) => CInt: 7 if x else 3
        function abs(x: CInt, y: CInt) => CInt: abs(x) + abs(y)
        structure Offset: x: I64
        structure Point: x: I64
        type Unary = (I64) => I64
        type Predicate = (Bool) => I64
        function byCallback(f: Unary) => I64: f(5)
        function byCallback(f: Predicate) => I64: f(false)
        function truth(x: Bool) => I64: add(x)
        function shape(x: Point): 1
        function shape(x: Structure): 2
        function shape(T: Type): sizeof(T)
        function event(a: Bool, b: I64) => I64: b if a else 0
        function event(a: I64, b: Bool) => I64: a if b else 0
        function eventArgs(n: ~I64@): @n += 1; {true, 17}
        function address(x: I64@): 1
        function address(x: ~I64@): 2
        function address(x: Void@): 3
        function choose(x: I64) => I64: x
        function choose(x: Bool) => I64: throw Fault{8}
        function useByte(x: U8): I64(x)
        function useByte(x: Point): x.x
        function addPart(total: ~I64@, value: Point) => Void:
            @total += value.x
        function addPart(total: ~I64@, value: Offset) => Void:
            @total -= value.x
        function addPart(total: ~I64@, batch: Structure) => Void:
            for part in fieldsof(batch):
                addPart(total, part)
        function late(): true
        function numeric(x: I64): 1
        function numeric(x: U8): 2
        function numeric(x: I16): 3
        function wide(x: U64): 1
        function wide(x: Point): 2
        function tagged(x: I64 | Bool): 1
        function tagged(x: I64): 2
        function tagged(x: Offset): 3
        function viaShared(x: I64, p: Point): p.x + x
        function viaShared(x: Bool, p: Point): p.x if x else 0
        function inferredCallbackCase() => I64: byCallback(laterCallback)
        function laterCallback(x: Bool): 7 if x else 8
        function typesWork() => Bool:
            i: Unary := api.total
            b: Predicate := api.total
            unless i(3) == 6 and b(false) == 31 and add(late()) == 30:
                return false
            unless byCallback(truth) == 31 and byCallback((n: I64) => n + 1) == 6:
                return false
            unless shape(Point{1}) == 1 and shape(Offset{1}) == 2 and shape(Point) == sizeof(Point):
                return false
            unless numeric(1) == 1 and numeric(b"x") == 2 and numeric(I16(1)) == 3:
                return false
            unless wide(18446744073709551615) == 1 and viaShared(true, {19}) == 19:
                return false
            unless inferredCallbackCase() == 8 and shape({foo = 2}) == 2:
                return false
            selected := tagged(1 if truth(false) == 0 else true)
            unless selected == 1 and tagged(1) == 2 and tagged(false) == 2:
                return false
            samples: ~I64[] := [3]
            unless address(samples) == 2 and address([3]) == 1:
                return false
            n: ~I64 := 0
            unless event(..eventArgs(&n)) == 17 and n == 1:
                return false
            addPart(&n, {start = Point{19}, step = Offset{4}})
            unless n == 16:
                return false
            k := n
            unless address(&n) == 2 and address(&k) == 1 and useByte(42) == 42:
                return false
            value := choose(false) ?:
                Fault: (err: Fault) => err.value
            choose(7) == 7 and value == 8
        function check() => I64:
            unless typesWork() and abs(true) == 7: return 7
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
        ('type Alias = I64\nfunction f(x: I64): x\nfunction f(y: ~Alias): y', 'identical parameter types'),
        ('function f(x: U8): x\nfunction f(x: I8): x\nf(1)', 'ambiguous overload'),
        ('function f(x: I64, y: Bool): x\nfunction f(x: Bool, y: I64): y\nf(true,true)', 'ambiguous overload'),
        ('function f(x: I64): x\nfunction f(x: Bool): x\nf("hi")', 'no overload matches'),
        ('function f(x: U8): x\nfunction f(x: I8): x\nf(300)', 'no overload matches'),
        ('structure P: x: I64\nstructure Q: x: I64\nfunction f(x: P): 1\nfunction f(x: Q): 2\nf({1})', 'ambiguous overload'),
        ('structure Err: value: I64\nfunction f(x: I64) => I64: x\nfunction f(x: I64) => I64 throws Err: x', 'identical parameter types'),
        ('function f(x: I64): x\nfunction f(x: Bool): x\ntype R = (U8) => I64\nr: R := f', 'callable parameter types'),
        ('function f(x: Type): 1\nfunction f(y: Type): 2', 'identical parameter types'),
        ('function f() => I64: 1\nfunction f() => Bool: true', 'duplicate function name'),
        ('function f(T: Structure): 1\nfunction f(x: Structure): 2', 'identical parameter types'),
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
