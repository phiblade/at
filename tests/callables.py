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
        struct Offset: dx: I64; dy: I64
        type Step = (I64): I64
        increment := (x: I64) => x + 1
        twice := (f: Step, x: I64) => f(f(x))
        step := () => (x: I64) => increment(x)
    """))
    check("""
        import ops
        type AlsoStep = (I64): I64
        pick := (useLocal: Bool) => local if useLocal else ops.increment
        local := (x: ~I64): I64 => x += 2; x
        first: AlsoStep := pick(false)
        second := pick(true)
        42 if ops.twice(first, 40) == 42 and second(40) == 42
    """)

    # The declared result supplies context for braces and is part of the
    # function pointer signature, including when the lambda is returned.
    check("""
        import ops
        type Make = (I64, I64): ops.Offset
        factory := () => (x: I64, y: I64): ops.Offset => {x, y}
        offset: Make := factory()
        delta := offset(40, 2)
        delta.dx + delta.dy
    """)

    check("""
        choose := (n: I64): Bool | I64 =>
            positive := n > 0
            if (positive): n
            else: false
        borrow := (p: ~I64@): I64@ => p
        n: ~I64 := 42
        v := choose(borrow(&n)@)
        v if v is I64 else 0
    """)

    # An arm converts to its declared result before the match joins the arms.
    # The Bool value true widens to I64 here, then enters the enclosing variant.
    check("""
        choose := (flag: Bool): I64 | Bool =>
            match (flag):
                true: (v): I64 => v
                false: (): Bool =>
                    false
        a := choose(true)
        b := choose(false)
        42 if a is I64 and a == 1 and b is Bool and not b
    """)

    # Return a lambda from another module and pass a second one inline.
    check("""
        import ops
        first: ops.Step := ops.step()
        result := ops.twice((x: I64) => ops.increment(x), 39)
        first(result)
    """)

    # Each literal is a distinct function, even on the same line. The identity
    # of one literal is stable across calls to its enclosing function.
    check("""
        factory := () => () => (x: I64) => x + 1
        inc := factory()()
        a := (() => 20); b := (() => 21)
        inc(a() + b()) if inc == factory()() and a != b
    """)

    # Creating the callback does not run its assignment. Its parameter can
    # shadow an outer name, and its address argument can be writable.
    check("""
        n: ~I64 := 40
        bump := (n: ~I64@): I64 =>
            n[0] += 2
            n[0]
        42 if n == 40 and bump(&n) == 42 and n == 42
    """)

    # Grouped expressions and immediately invoked lambdas share parentheses.
    check("""
        answer := ((x: I64, y: I64) => x * (y + 1))(6, 6)
        answer
    """)

    # The loop and final if are part of the callback. Forming it leaves n alone.
    check("""
        n: ~I64 := 40
        bump := (p: ~I64@): I64 =>
            for i from 0 to 2:
                p[0] += 1
            if p[0] == 42:
                p[0]
            else: 0
        42 if n == 40 and bump(&n) == 42 and n == 42
    """)

    # A dedented comma resumes the argument list. A closing parenthesis can
    # also end a grouped lambda and immediately call the resulting function.
    check("""
        import ops
        start := ((
            n: I64,
        ): I64 =>
            base := n * 2
            base
        )(20)
        ops.twice(
            (n: I64): I64 =>
                next := n + 1
                next
            , start)
    """)

    # A lambda returned by a function gets its own locals, with nested scopes
    # free to shadow a parameter.
    check("""
        make := () => (x: ~I64): I64 =>
            step := if x > 0:
                x := 2
                x
            x += step
            x
        make()(40)
    """)

    # A forward-inferred callee supplies the type of a bare structure literal.
    check("""
        type Factory = (): Reader
        type Reader = (Point): I64
        struct Point: x: I64
        use := (): I64 =>
            f := choose()
            f({40})
        choose := () => read
        read := (p: Point) => p.x + 2
        make: Factory := choose
        42 if use() == 42 and make()({8}) == 10
    """)

    # Save the target before evaluating arguments that mutate it.
    check("""
        type Step = (I64): I64
        add := (x: I64) => x + 1
        double := (x: I64) => x * 2
        replace := (slot: ~Step@): I64 =>
            slot@ = double
            41
        f: ~Step := add
        first := f(replace(&f))
        42 if first == 42 and f(21) == 42
    """)

    check("""
        type Step = (I64): I64
        step := (x: I64) => x + 1
        f: Step := step
        p := &f
        42 if @p(41) == 42 and p@(41) == 42
    """)

    # A computed callee runs once, before either argument. Its forwarded
    # callback accepts an unnamed structure initializer and a scalar in order.
    check("""
        struct Box: n: I64
        bump := (p: ~I64@): I64 => p[0] += 1; p[0]
        type Combine = (Box, I64): I64
        select := (p: ~I64@): Combine =>
            bump(p)
            combine
        evaluate := (p: ~I64@) => select(p)({bump(p)}, bump(p))
        combine := (box: Box, n: I64) => box.n * 10 + n
        log: ~I64 := 0
        42 if evaluate(&log) == 23 and log == 3
    """)

    # The indirect exception ABI adds the result pointer after all spread
    # fields. A handler supplies the same structure result on failure.
    check("""
        type Combine = (I64, I64): Pair throws Empty
        struct Empty: count: I64
        struct Pair: x: I64; y: I64
        combine := (x: I64, y: I64): Pair throws Empty =>
            if x == 0: throw Empty{y}
            {x, y}
        apply := (f: Combine, pair: Pair) =>
            f(..pair) ?:
                Empty: (e: Empty) => {0, e.count}
        a := apply(combine, {40, 1})
        b := apply(combine, {0, 2})
        a.x + b.y
    """)

    # A callback signature can mention the structure that stores it by value.
    check("""
        type Visit = (Item): I64
        struct Item: n: I64; visitor: Visit
        read := (item: Item) => item.n
        item := Item{42, read}
        item.visitor(item)
    """)

    check("""
        type Fold = (Result, I64): Result
        type Result = I64 | Bool
        type Higher = (Fold): Fold
        struct Args: result: Result; extra: I64
        identity := (op: Fold) => op
        add := (v: Result, n: I64): Result => v + n if v is I64 else false
        select: Higher := identity
        args := Args{40, 2}
        result := select(add)(..args)
        result if result is I64 else 1
    """)

    check("""
        type Step = (I64): I64
        inc := (x: I64) => x + 1
        run := (v: Step | I64) => v(41) if v is Step else v
        off: Step := 0
        42 if off == 0 and inc != off and run(inc) == 42 and run(42) == 42
    """)

    # A file-level name, an inline argument, and a local callback use one signature.
    # Both kinds of function can promise the same checked exception.
    check("""
        struct Fault: value: I64
        type Read = (I64): I64 throws Fault
        apply := (read: Read, value: I64): I64 =>
            read(value) ?:
                Fault: (e: Fault) => e.value
        run := (): I64 =>
            local := (n: I64): I64 throws Fault => throw Fault{n}
            subtotal := apply(local, 12) + apply(named, 10)
            subtotal + apply((n: I64): I64 throws Fault => n, 20)
        named := (n: I64): I64 throws Fault => throw Fault{n}
        run()
    """)

    # Previous declaration words are available as ordinary identifiers.
    check("""
        function := (structure: I64, range: I64) => structure + range
        function(40, 2)
    """)

    for source, message in [
        ('f := (): I64 => 42\nf := (x: I64) => x', 'duplicate function name'),
        ('f := (x: I64) => x\nf := (x: Bool) => x', 'duplicate function name'),
        ('function f() => I64: 42', 'unexpected text after expression'),
        ('range Old: Answer = 42', 'unexpected text after expression'),
        ('f := (): Missing => 1', 'unknown type'),
        ('f := (): Bool => 42', "expected type 'Bool'"),
        ('f := (): Bool =>\n  n := 42\n  n', "expected type 'Bool'"),
        ('type F = (): Bool\nf: F := (): I64 => true', 'incompatible function signature'),
        ('f := (p: I64@): ~I64@ => p', 'writable pointer requires writable storage'),
        ('f := (): I64@ =>\n  n := 42\n  &n', 'cannot return the address of a local'),
        ('f := (): I64[2] => [40, 2]', 'array return types are not supported'),
        ('f := ((x: I64): I64 x)', "expected '=>' before lambda body"),
        ('match 1: _: (): Bool => 42', "expected type 'Bool'"),
        ('p := match 1: _: (): I64@ => [42]', 'cannot return a pointer to local array storage'),
        ('f := (x) => x', "expected ':' after parameter name"),
        ('f := (x: I64, x: I64) => x', 'duplicate parameter name'),
        ('type F = (): I64\nf: F := () =>\n42', 'expected an indented lambda body'),
        ('type F = (): I64\nf: F := () =>\n  # empty', 'expected an indented lambda body'),
        ('f := (): I64 =>\n  x := 42', 'function must end with an expression'),
        ('f := (): I64 =>\n  while false: 42', 'function must end with an expression'),
        ('f := (x: I64): I64 =>\n  x := 1\n  x', 'duplicate local name'),
        ('f := (): I64@ =>\n  n := 42\n  &n', 'cannot return the address of a local'),
        ('type Getter = (): I64\nf := (): Getter =>\n  x := 42\n  () =>\n    x', 'lambda cannot capture'),
        ('f := (): I64 =>\n  n := 42\n  n\nn', 'unknown name'),
        ('type F = (): I64\nn := 42\nf: F := () => n', 'lambda cannot capture'),
        ('outer := (n: I64) => () => n', 'lambda cannot capture'),
        ('f := () => 0\nouter := (f: I64) => () => f()', 'lambda cannot capture'),
        ('outer := (x: I64) => () => x', 'lambda cannot capture'),
        ('f := () => missing', 'unknown name'),
        ('f := (x: I64) => &x', 'cannot return the address of a value parameter'),
        ('type Number = (I64): I64\nf: Number := (x: I64) => x == 42', 'incompatible function signature'),
        ('type F = (I64) => I64', "expected ':' before callable result type"),
        ('type F = (I64): Bool\nn := (x: I64) => x\nf: F := n', 'incompatible function signature'),
        ('type F = (I64): I64\nn := (x: Bool) => 42\nf: F := n', 'incompatible function signature'),
        ('type F = (): I64\nn := (x: I64) => 42\nf: F := n', 'incompatible function signature'),
        ('type F = (I64@): I64\nn := (p: ~I64@) => p[0] += 1\nf: F := n', 'incompatible function signature'),
        ('type F = (I64): I64\nbad := (f: F) => f()', 'too few arguments'),
        ('type F = (): I64\nbad := (f: F) => f(1)', 'too many arguments'),
        ('type F = (Bool): I64\nbad := (f: F) => f(42)', "expected type 'Bool'"),
        ('type Factory = (F): I64\ntype F = (): Factory', 'cyclic type alias'),
        ('type F = (): I64\nbad := (f: F) => f + 1', "expected type 'I64'"),
        ('type F = (): I64\nbad := (f: F) => f = 0', 'assignment requires writable storage'),
        ('bad := (): I64 => op := later(); op()\nlater := () => ops.increment\nimport ops', 'too few arguments'),
        ('self := () => self', 'cannot infer recursive type'),
    ]:
        check(source, message)
