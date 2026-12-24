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
        result = subprocess.run([compiler, '--emit-c', '--cc-arg', '-I.'], cwd=root, capture_output=True,
                                text=True, timeout=10)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
            return
        assert result.returncode == 0, (source, result.stderr)
        subprocess.run([os.environ.get('CC') or 'cc', '-std=c11', '-pedantic-errors',
                        '-O2', '-I.', 'main.c', '-o', 'run'], cwd=root, check=True)
        assert subprocess.run([root / 'run'], timeout=5).returncode == 42, source

    (root / 'ops.at').write_text(dedent("""
        struct Offset: dx: I64; dy: I64
        alias Step = (I64): I64
        increment := (x: I64) => x + 1
        twice := (f: Step, x: I64) => f(f(x))
        step := () => (x: I64) => increment(x)
    """))
    check("""
        import ops
        alias AlsoStep = (I64): I64
        pick := (useLocal: Bool) => local if useLocal else ops.increment
        local := (x: ~I64): I64 => x += 2; return x
        first: AlsoStep := pick(false)
        second := pick(true)
        42 if ops.twice(first, 40) == 42 and second(40) == 42 else 0
    """)

    # The declared result supplies context for braces and is part of the
    # function pointer signature, including when the lambda is returned.
    check("""
        import ops
        alias Make = (I64, I64): ops.Offset
        factory := () => (x: I64, y: I64): ops.Offset => {x, y}
        offset: Make := factory()
        delta := offset(40, 2)
        delta.dx + delta.dy
    """)

    check("""
        choose := (n: I64): Bool | I64 =>
            positive := n > 0
            return if (positive): n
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
        42 if a is I64 and a == 1 and b is Bool and not b else 0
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
        inc(a() + b()) if inc == factory()() and a != b else 0
    """)

    # Creating the callback does not run its assignment. Its parameter can
    # shadow an outer name, and its address argument can be writable.
    check("""
        n: ~I64 := 40
        bump := (n: ~I64@): I64 =>
            n[0] += 2
            return n[0]
        42 if n == 40 and bump(&n) == 42 and n == 42 else 0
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
            return if p[0] == 42:
                p[0]
            else: 0
        42 if n == 40 and bump(&n) == 42 and n == 42 else 0
    """)

    # A dedented comma resumes the argument list. A closing parenthesis can
    # also end a grouped lambda and immediately call the resulting function.
    check("""
        import ops
        start := ((
            n: I64,
        ): I64 =>
            base := n * 2
            return base
        )(20)
        ops.twice(
            (n: I64): I64 =>
                next := n + 1
                return next
            , start)
    """)

    # A lambda returned by a function gets its own locals, with nested scopes
    # free to shadow a parameter.
    check("""
        make := () => (x: ~I64): I64 =>
            step := if x > 0:
                x := 2
                x
            else: 0
            x += step
            return x
        make()(40)
    """)

    # A forward-inferred callee supplies the type of a bare structure literal.
    check("""
        alias Factory = (): Reader
        alias Reader = (Point): I64
        struct Point: x: I64
        use := (): I64 =>
            f := choose()
            return f({40})
        choose := () => read
        read := (p: Point) => p.x + 2
        make: Factory := choose
        42 if use() == 42 and make()({8}) == 10 else 0
    """)

    # Save the target before evaluating arguments that mutate it.
    check("""
        alias Step = (I64): I64
        add := (x: I64) => x + 1
        double := (x: I64) => x * 2
        replace := (slot: ~Step@): I64 =>
            slot@ = double
            return 41
        f: ~Step := add
        first := f(replace(&f))
        42 if first == 42 and f(21) == 42 else 0
    """)

    check("""
        alias Step = (I64): I64
        step := (x: I64) => x + 1
        f: Step := step
        p := &f
        42 if @p(41) == 42 and p@(41) == 42 else 0
    """)

    # A computed callee runs once, before either argument. Its forwarded
    # callback accepts an unnamed structure initializer and a scalar in order.
    check("""
        struct Box: n: I64
        bump := (p: ~I64@): I64 => p[0] += 1; return p[0]
        alias Combine = (Box, I64): I64
        select := (p: ~I64@): Combine =>
            bump(p)
            return combine
        evaluate := (p: ~I64@) => select(p)({bump(p)}, bump(p))
        combine := (box: Box, n: I64) => box.n * 10 + n
        log: ~I64 := 0
        42 if evaluate(&log) == 23 and log == 3 else 0
    """)

    # The indirect exception ABI adds the result pointer after all spread
    # fields. A handler supplies the same structure result on failure.
    check("""
        alias Combine = (I64, I64): Pair throws Empty
        struct Empty: count: I64
        struct Pair: x: I64; y: I64
        combine := (x: I64, y: I64): Pair throws Empty =>
            if x == 0: throw Empty{y}
            return {x, y}
        apply := (f: Combine, pair: Pair) =>
            f(..pair) ?:
                Empty: (e: Empty) => {0, e.count}
        a := apply(combine, {40, 1})
        b := apply(combine, {0, 2})
        a.x + b.y
    """)

    # A callback signature can mention the structure that stores it by value.
    check("""
        alias Visit = (Item): I64
        struct Item: n: I64; visitor: Visit
        read := (item: Item) => item.n
        item := Item{42, read}
        item.visitor(item)
    """)

    check("""
        alias Fold = (Result, I64): Result
        alias Result = I64 | Bool
        alias Higher = (Fold): Fold
        struct Args: result: Result; extra: I64
        identity := (op: Fold) => op
        add := (v: Result, n: I64): Result => v + n if v is I64 else false
        select: Higher := identity
        args := Args{40, 2}
        result := select(add)(..args)
        result if result is I64 else 1
    """)

    check("""
        alias Step = (I64): I64
        inc := (x: I64) => x + 1
        run := (v: Step | I64) => v(41) if v is Step else v
        off: Step := 0
        42 if off == 0 and inc != off and run(inc) == 42 and run(42) == 42 else 0
    """)

    # A file-level name, an inline argument, and a local callback use one signature.
    # Both kinds of function can promise the same checked exception.
    check("""
        struct Fault: value: I64
        alias Read = (I64): I64 throws Fault
        apply := (read: Read, value: I64): I64 =>
            read(value) ?:
                Fault: (e: Fault) => e.value
        run := (): I64 =>
            local := (n: I64): I64 throws Fault => throw Fault{n}
            subtotal := apply(local, 12) + apply(named, 10)
            return subtotal + apply((n: I64): I64 throws Fault => n, 20)
        named := (n: I64): I64 throws Fault => throw Fault{n}
        run()
    """)

    # Each trip through the factory produces independent inline storage.
    # Copies survive a return, array indexing and a cross-module callback.
    check("""
        import ops
        makeAdder := (n: I64): ops.Step => (x: I64) => x + n
        slots := [makeAdder(5), makeAdder(10)]
        first: ops.Step := slots[0]
        42 if ops.twice(first, 3) == 13 and ops.twice(slots[1], 3) == 23 else 0
    """)

    check("""
        struct Hit: fraction: ~I64
        test := (): I64 =>
            hit: ~Hit := {40}
            before := () => hit.fraction
            out := &hit
            record := (n: I64): Void => @out.fraction = n
            record(2)
            return before() + hit.fraction
        test()
    """)

    # The intermediate closure forwards captures to a nested literal.
    check("""
        bind := (n: I64) => (m: I64) => (x: I64) => n + m + x
        step := bind(30)(5)
        step(7)
    """)

    # Captures are taken before evaluating a later argument with side effects.
    check("""
        alias Get = (): I64
        get := (f: Get, ignored: I64) => f()
        set := (p: ~I64@): I64 => p[0] = 0; return p[0]
        n: ~I64 := 42
        get(() => n, set(&n))
    """)

    check("""
        struct Fault: value: I64
        alias Get = (): I64 throws Fault
        recover := (f: Get) => f() ?: Fault: (err: Fault) => err.value
        make := (n: I64) => (): I64 throws Fault => throw Fault{n}
        recover(make(42))
    """)

    check("""
        f := (x: ~I64): I64 =>
            change := (): Void => x = 4
            change()
            return x
        f(42)
    """, "writable storage")

    check("""
        bad := (x: I64) => (f: I64) => f()
    """, "parameter cannot be called")

    check("""
        alias Get = (): I64
        save := (): Get =>
            local := 42
            pointer := &local
            return () => @pointer
    """, "cannot return the address of a local")

    # Returned snapshots also work when the result follows an early return
    # and a callable parameter is forwarded by a local helper.
    check("""
        alias Step = (I64): I64
        select := (n: I64): Step =>
            add := (x: I64) => x + n
            if n > 0: return add
            return add
        runner := (base: I64) => (step: Step) => step(base) if step != 0 else 0
        run := runner(12)
        run(select(30))
    """)

    # When both branches return, the if itself contributes no additional
    # function pointer to the concrete capture layout.
    check("""
        alias Step = (I64): I64
        select := (n: I64): Step =>
            add := (x: I64) => x + n
            if n > 0: return add
            else: return add
        select(2)(40)
    """)

    # A compile-time Type can name the concrete environment of a literal.
    # The creation and replacement inside the loop use one known element type.
    check("""
        make := (n: I64) => () => n
        Slot := typeof(make(0))
        slots: ~Slot[3] := [make(0), make(0), make(0)]
        for i from 0 to 3:
            slots[i] = make(i + 13)
        slots[0]() + slots[1]() + slots[2]()
    """)

    # A generic receiver and a spread both carry the concrete parameter.
    check("""
        alias Get = (): I64
        call := (f: Get) => f()
        extra := (T: Type, f: Get): I64 => f() + sizeof(T)
        make := (value: I64) => () => value
        args := {make(19)}
        call(..args) + extra(U8, make(22))
    """)

    # Forward resolution must discover a capture referenced only as an
    # argument to an indirectly called, initially unresolved function.
    check("""
        make := (n: I64) => (): I64 => getOp()(n)
        getOp := () => identity
        identity := (x: I64) => x
        make(42)()
    """)

    (root / 'config.at').write_text(dedent("""
        make := (n: I64) => (x: I64) => x + n
        plusSeven := make(7)
        answer := plusSeven(35)
    """))
    check("import config\n42 if config.answer == 42 and config.plusSeven(1) == 8 else 0")

    (root / 'foreign.at').write_text(dedent("""
        header "callbacks.h"
        alias Step = (I64): I64
        install := (f: Step): I64
        invoke := (index: I64, n: I64): I64
        alias Action = (): Void
        saveAction := (action: Action): Void
        runAction := (): Void
        store := (n: I64): Void
        load := (): I64
    """))
    (root / 'callbacks.h').write_text(dedent("""
        #include <stdint.h>
        typedef int64_t (*step)(int64_t);
        static step saved[64];
        static int64_t used, stored;
        static void (*action)(void);
        static void saveAction(void (*f)(void)) { action = f; }
        static void runAction(void) { action(); }
        static void store(int64_t n) { stored = n; }
        static int64_t load(void) { return stored; }
        static int64_t install(step f) { saved[used++] = f; return used; }
        static int64_t invoke(int64_t i, int64_t n) { return saved[i](n); }
    """))

    check("""
        import foreign
        bind := (item: I64): Void => foreign.saveAction((): Void => foreign.store(item))
        bind(42)
        foreign.runAction()
        foreign.load()
    """)

    check("""
        import foreign
        configure := (base: I64): I64 =>
            bind := (n: I64) => foreign.install((x: I64) => x + n + base)
            bind(10)
            return bind(12)
        configure(10)
        foreign.invoke(0, 0) + foreign.invoke(1, 0)
    """)

    check("""
        import foreign
        configure := (base: I64): I64 =>
            registerMore := (n: I64) => foreign.install((x: I64) => x + n + base)
            return foreign.install(registerMore)
        configure(10)
    """, "cannot bound registrations")

    # C retains callbacks after both the registration loop and the At helper
    # return. Repeating the helper gets a separate set of captured values.
    check("""
        import foreign
        bind := (base: I64): I64 =>
            items := [base, base + 1, base + 2]
            for item in items:
                foreign.install((n: I64) => n + item)
            return 0
        bind(10)
        bind(20)
        42 if foreign.invoke(5, 1) == 23 and foreign.invoke(0, 4) == 14 and foreign.invoke(2, 0) == 12 else 0
    """)

    check("""
        import foreign
        make := (n: I64) => (x: I64) => x + n
        for j from 4 to 0 by -2:
            for i from 1 to 4 by 2:
                args := {make(i * j)}
                foreign.install(..args)
        42 if foreign.invoke(1, 0) == 12 and foreign.invoke(3, 0) == 6 else 0
    """)

    check("""
        import foreign
        bind := (n: I64) => foreign.install((x: I64) => x + n)
        i: ~I64 := 0
        while i < 3:
            bind(i)
            i += 1
        42
    """, "cannot bound registrations")

    check("""
        import foreign
        bind := (n: I64): I64 =>
            foreign.install((x: I64) => n + x)
            return bind(n - 1) if n > 0 else 42
        bind(2)
    """, "cannot bound registrations")

    check("""
        import foreign
        bind := (n: I64): I64 =>
            ptr := &n
            return foreign.install((x: I64) => @ptr + x)
        bind(42)
    """, "retained C callback captures the address")

    check("""
        import foreign
        register := (n: I64) => foreign.install((x: I64) => n + x)
        dispatch := (n: I64) => match n: _: (value: I64) => register(value)
        i: ~I64 := 0
        while i < 3:
            dispatch(i)
            i += 1
        42
    """, "cannot bound registrations")

    # An unbounded loop registers nothing if its function is never called,
    # whether the function belongs to the entry file or an imported module.
    (root / 'hooks.at').write_text(dedent("""
        import foreign
        bind := (n: I64) => foreign.install((x: I64) => x + n)
        bindAll := (n: I64): Void =>
            for i from 0 to n:
                bind(i)
    """))
    check("""
        import foreign
        import hooks
        unused := (n: I64): Void =>
            for i from 0 to n:
                hooks.bind(i)
        hooks.bind(2)
        foreign.invoke(0, 40)
    """)
    check("""
        import hooks
        hooks.bindAll(2)
        42
    """, "cannot bound registrations")

    # The single registration inside a callback gives no bound on how often C
    # can invoke that callback, including a reentrant invocation.
    check("""
        import foreign
        registerMore := (n: I64): I64 =>
            foreign.install((x: I64) => x + n)
        foreign.install(registerMore)
    """, "cannot bound registrations")

    # A plain function has no environment. No registration bound is needed.
    check("""
        import foreign
        inc := (n: I64) => n + 1
        i: ~I64 := 0
        while i < 3:
            foreign.install(inc)
            i += 1
        foreign.invoke(2, 41)
    """)

    check("""
        import foreign
        bind := (n: I64) => foreign.install((x: Bool) => n)
        bind(42)
    """, "incompatible function signature")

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
        ('f := (): Bool =>\n  n := 42\n  return n', "expected type 'Bool'"),
        ('alias F = (): Bool\nf: F := (): I64 => true', 'incompatible function signature'),
        ('f := (p: I64@): ~I64@ => p', 'writable pointer requires writable storage'),
        ('f := (): I64@ =>\n  n := 42\n  return &n', 'cannot return the address of a local'),
        ('f := (): I64[2] => [40, 2]', 'array return types are not supported'),
        ('f := ((x: I64): I64 x)', "expected '=>' before lambda body"),
        ('match 1: _: (): Bool => 42', "expected type 'Bool'"),
        ('p := match 1: _: (): I64@ => [42]', 'cannot return a pointer to local array storage'),
        ('f := (x) => x', "expected ':' after parameter name"),
        ('f := (x: I64, x: I64) => x', 'duplicate parameter name'),
        ('alias F = (): I64\nf: F := () =>\n42', 'expected an indented lambda body'),
        ('alias F = (): I64\nf: F := () =>\n  # empty', 'expected an indented lambda body'),
        ('f := (): I64 =>\n  x := 42', 'use an explicit return'),
        ('f := (): I64 =>\n  while false: 42', 'use an explicit return'),
        ('f := (x: I64): I64 =>\n  x := 1\n  return x', 'duplicate local name'),
        ('f := (): I64@ =>\n  n := 42\n  return &n', 'cannot return the address of a local'),
        ('f := (): I64 =>\n  n := 42\n  return n\nn', 'unknown name'),
        ('f := () => missing', 'unknown name'),
        ('f := (x: I64) => &x', 'cannot return the address of a value parameter'),
        ('alias Number = (I64): I64\nf: Number := (x: I64) => x == 42', 'incompatible function signature'),
        ('alias F = (I64) => I64', "expected ':' before callable result type"),
        ('alias F = (I64): Bool\nn := (x: I64) => x\nf: F := n', 'incompatible function signature'),
        ('alias F = (I64): I64\nn := (x: Bool) => 42\nf: F := n', 'incompatible function signature'),
        ('alias F = (): I64\nn := (x: I64) => 42\nf: F := n', 'incompatible function signature'),
        ('alias F = (I64@): I64\nn := (p: ~I64@) => p[0] += 1\nf: F := n', 'incompatible function signature'),
        ('alias F = (I64): I64\nbad := (f: F) => f()', 'too few arguments'),
        ('alias F = (): I64\nbad := (f: F) => f(1)', 'too many arguments'),
        ('alias F = (Bool): I64\nbad := (f: F) => f(42)', "expected type 'Bool'"),
        ('alias Factory = (F): I64\nalias F = (): Factory', 'cyclic type alias'),
        ('alias F = (): I64\nbad := (f: F) => f + 1', "expected type 'I64'"),
        ('alias F = (): I64\nbad := (f: F) => f = 0', 'assignment requires writable storage'),
        ('bad := (): I64 => op := later(); return op()\nlater := () => ops.increment\nimport ops', 'too few arguments'),
        ('self := () => self', 'cannot infer recursive type'),
    ]:
        check(source, message)
