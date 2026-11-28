import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent


compiler = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as tmp:
    root = Path(tmp)

    def check(source, error=None):
        (root / 'main.at').write_text(dedent(source).strip() + '\n')
        result = subprocess.run([compiler, '--emit-c'], cwd=root, capture_output=True,
                                text=True, timeout=10)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
            return
        assert result.returncode == 0, (source, result.stderr)
        subprocess.run([os.environ.get('CC') or 'cc', '-std=c11', '-pedantic-errors',
                        '-O2', 'main.c', '-o', 'run'], cwd=root, check=True)
        assert subprocess.run([root / 'run'], timeout=5).returncode == 42, source

    (root / 'ops.at').write_text(dedent("""
        type Step = (I64) => I64
        function increment(x: I64): x + 1
        function twice(f: Step, x: I64): f(f(x))
    """))
    check("""
        import ops
        type AlsoStep = (I64) => I64
        function pick(useLocal: Bool): local if useLocal else ops.increment
        function local(x: ~I64): x += 2
        first: AlsoStep := pick(false)
        second := pick(true)
        42 if ops.twice(first, 40) == 42 and second(40) == 42
    """)

    # A forward-inferred callee supplies the type of a bare struct literal.
    check("""
        type Factory = () => Reader
        type Reader = (Point) => I64
        struct Point: x: I64
        function use():
            f := choose()
            f({40})
        function choose(): read
        function read(p: Point): p.x + 2
        make: Factory := choose
        42 if use() == 42 and make()({8}) == 10
    """)

    # Save the target before evaluating arguments that mutate it.
    check("""
        type Step = (I64) => I64
        function add(x: I64): x + 1
        function double(x: I64): x * 2
        function replace(slot: @~Step):
            slot @= double
            41
        f: ~Step := add
        first := f(replace(&f))
        42 if first == 42 and f(21) == 42
    """)

    # A computed callee runs once, before either argument. Its forwarded
    # callback accepts an unnamed struct initializer and a scalar in order.
    check("""
        struct Box: n: I64
        function bump(p: @~I64): p[0] += 1
        function select(p: @~I64):
            bump(p)
            combine
        function evaluate(p: @~I64): select(p)({bump(p)}, bump(p))
        function combine(box: Box, n: I64): box.n * 10 + n
        log: ~I64 := 0
        42 if evaluate(&log) == 23 and log == 3
    """)

    # A callback signature can mention the struct that stores it by value.
    check("""
        type Visit = (Item) => I64
        struct Item: n: I64; visitor: Visit
        function read(item: Item): item.n
        item := Item{42, read}
        item.visitor(item)
    """)

    check("""
        type Fold = (Result, I64) => Result
        type Result = I64 | Bool
        type Higher = (Fold) => Fold
        struct Args: result: Result; extra: I64
        function identity(op: Fold): op
        function add(v: Result, n: I64) => Result: v + n if v is I64 else false
        select: Higher := identity
        args := Args{40, 2}
        result := select(add)(..args)
        result if result is I64 else 1
    """)

    check("""
        type Step = (I64) => I64
        function inc(x: I64): x + 1
        function run(v: Step | I64): v(41) if v is Step else v
        off: Step := 0
        42 if off == 0 and inc != off and run(inc) == 42 and run(42) == 42
    """)

    for source, message in [
        ('type F = (I64): I64', "expected '=>' before callable result type"),
        ('type F = (I64) => Bool\nfunction n(x: I64): x\nf: F := n', 'incompatible function signature'),
        ('type F = (I64) => I64\nfunction n(x: Bool): 42\nf: F := n', 'incompatible function signature'),
        ('type F = () => I64\nfunction n(x: I64): 42\nf: F := n', 'incompatible function signature'),
        ('type F = (@I64) => I64\nfunction n(p: @~I64): p[0] += 1\nf: F := n', 'incompatible function signature'),
        ('type F = (I64) => I64\nfunction bad(f: F): f()', 'too few arguments'),
        ('type F = () => I64\nfunction bad(f: F): f(1)', 'too many arguments'),
        ('type F = (Bool) => I64\nfunction bad(f: F): f(42)', "expected type 'Bool'"),
        ('type Factory = (F) => I64\ntype F = () => Factory', 'cyclic type alias'),
        ('type F = () => I64\nfunction bad(f: F): f + 1', "expected type 'I64'"),
        ('type F = () => I64\nfunction bad(f: F): f = 0', 'assignment requires writable storage'),
        ('function bad(): op := later(); op()\nfunction later(): ops.increment\nimport ops', 'too few arguments'),
        ('function self(): self', 'cannot infer recursive type'),
    ]:
        check(source, message)
