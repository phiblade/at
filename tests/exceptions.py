from pathlib import Path
from tempfile import TemporaryDirectory
from textwrap import dedent
import subprocess
import sys


compiler = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as temp:
    root = Path(temp)
    entry = root / "main.at"
    binary = root / "main"

    def build(source, slots=1, error=None):
        entry.write_text(dedent(source).strip() + "\n")
        result = subprocess.run([compiler, "--emit-c", "--exception-slots", str(slots)],
                                cwd=root, capture_output=True, text=True, timeout=10)
        if error:
            assert result.returncode == 1 and error in result.stderr, result
        else:
            assert result.returncode == 0, result.stderr

    def run(status=42, message=None):
        result = subprocess.run([binary], cwd=root, capture_output=True, text=True, timeout=5)
        assert result.returncode == status, result
        if message:
            assert message in result.stderr, result
        return result

    (root / "ports.at").write_text(dedent("""
        struct InvalidPort: value: I64
        read := (x: I64): I64 throws InvalidPort =>
            if x > 65535: throw InvalidPort{x}
            return x
        relay := (x: I64) throws InvalidPort => read(x)?
    """))
    build("""
        import ports
        readAgain := (x: I64) throws ports.InvalidPort => ports.relay(x)?
        recovered := (x: I64) =>
            readAgain(x) ?:
                ports.InvalidPort: (e) => e.value
        42 if recovered(70000) == 70000 and recovered(80000) == 80000 and recovered(41) == 41 else 0
    """)
    run()

    # A single handler on the call line may have an indented body of its own.
    build("""
        import ports
        recover := (n: I64): I64 =>
            return ports.read(
                n
            ) ?: ports.InvalidPort: (err: ports.InvalidPort): I64 =>
                value := err.value
                return value - 69964
        count: ~I64 := 0
        ports.read(1) !: *:
            count += 1
            count += 2
        fallback := ports.read(70000) ?: _:
            count += 1
            2
        recover(70000) + fallback + count
    """)
    run()
    build("import ports\nports.read(1) ?: *:\n0", error="expected a cleanup body")
    build("import ports\nports.read(1) ?: _: (e) =>\n0", error="expected a match arm body")

    # Checked exceptions and panics cross the same call boundary and reuse the only slot.
    mixed = dedent("""
        struct Issue: n: I64
        struct Broken: n: I64
        read := (n: I64): I64 throws Issue, Broken! =>
            if n < 0: panic Broken{n}
            if n == 0: throw Issue{n}
            return n
        relay := (n: I64): I64 throws Broken!, Issue => read(n)!
    """)
    build(mixed + dedent("""
        recover := (n: I64): I64 =>
            relay(n) !:
                Issue: (e) => 20 - e.n
                Broken: (e) => 20 - e.n
        recover(-1) + recover(0) + recover(1)
    """))
    run()
    build(mixed + "relay(-1)!")
    run(1, "main.at:4: uncaught panic Broken")
    build(mixed + "relay(0)!")
    run(1, "main.at:5: uncaught Issue")

    # The four single-arm spellings share the existing handler semantics.
    short = mixed + dedent("""
        checked := (x: I64): I64 throws Issue =>
            if x == 0: throw Issue{0}
            return x
        clean := (count: ~I64@, x: I64): I64 throws Issue =>
            checked(x) ?*: @count += 1
        finish := (count: ~I64@, x: I64): I64 throws Broken!, Issue =>
            return relay(x) !*:
                @count += 1
                @count += 2
        n: ~I64 := 0
        a := clean(&n, 0) ?_: 10
        b := finish(&n, -1) !_:
            10
        c := finish(&n, 0) !_: 10
        d := clean(&n, 4) ?_: 0
        a + b + c + d + n
    """)
    build(short)
    assert run().stderr == ""
    generated = (root / "main.c").read_bytes()
    expanded = short
    for suffix in "?!":
        for label in "_*":
            expanded = expanded.replace(suffix + label + ":", suffix + ": " + label + ":")
    build(expanded)
    assert (root / "main.c").read_bytes() == generated

    for label in "_*":
        build(mixed + f"relay(-1) ?{label}: 42", error="call that can panic requires '!'")
    build(mixed + "relay(-1) !*:\n", error="expected a cleanup body")
    build(mixed + "relay(-1) !_:\n", error="expected a match arm body")
    build(mixed + "relay(-1) !_: 42\n    *: 0", error="indent")
    build(mixed + "relay(21)!*2")
    run()

    # Each node reports only its own message. The unterminated buffer must
    # stop before the next field, and the pointer text is not a format string.
    messages = dedent("""
        struct Cause: message: CChar@
        struct Wrapper: seed: I64
        struct Cleanup: message: CChar[3]; secret: CChar[4]
        fail := (): I64 throws Cause! => panic Cause{"could not read 50% of %s"}
        wrap := (): I64 throws Wrapper => fail() !: Cause: Wrapper({42})
        close := (): Void throws Cleanup => throw Cleanup{[65, 66, 67], "xyz"}
    """)
    build(messages + "wrap() ?: *: close()?", slots=3)
    assert run(1).stderr.splitlines() == [
        "main.at:5: uncaught Wrapper",
        "main.at:4: caused by panic Cause: could not read 50% of %s",
        "main.at:6: cleanup also raised Cleanup: ABC",
    ]
    build(messages + "fail() !: Cause: 42")
    assert run().stderr == ""

    build(messages + dedent("""
        reset := (): Void throws Cleanup! => panic Cleanup{[88, 0, 89], "xyz"}
        fail() !: *: reset()!
    """), slots=2)
    assert run(1).stderr.splitlines() == [
        "main.at:4: uncaught panic Cause: could not read 50% of %s",
        "main.at:8: cleanup also panicked with Cleanup: X",
    ]

    # Reuse a single slot, including when the second failure has no message.
    for field, value in [("CChar@", "0"), ("CChar@", '""'), ("~CChar[4]", "[0, 65, 66, 67]"),
                         ("I64", "42"), ("U8@", '"private"')]:
        build(f"""
            struct First: message: CChar@
            first := (): I64 throws First => throw First{{"already handled"}}
            struct Fault: message: {field}
            stop := (): I64 throws Fault! => panic Fault{{{value}}}
            first() ?: First: 0
            stop()!
        """)
        assert run(1).stderr == "main.at:4: uncaught panic Fault\n"

    # Grouped labels share recovery or wrapping, while each cause keeps its tag and kind.
    grouped = mixed + dedent("""
        import ports
        struct ReadFault: code: I64
        fetch := (n: I64): I64 throws Issue, Broken!, ports.InvalidPort =>
            ports.read(relay(n)!)?
        wrap := (n: I64): I64 throws ReadFault, ports.InvalidPort =>
            fetch(n) !:
                Issue, Broken: ReadFault({code = 20})
        recover := (n: I64): I64 =>
            wrap(n) ?:
                ReadFault: (e) => e.code
                ports.InvalidPort: 2
    """)
    build(grouped + "recover(0) + recover(-1) + recover(70000)", slots=2)
    run()
    for argument, cause in [(0, "Issue"), (-1, "panic Broken")]:
        build(grouped + f"wrap({argument})?", slots=2)
        lines = run(1).stderr.splitlines()
        assert [line.split(": ", 1)[1] for line in lines] == [
            "uncaught ReadFault", "caused by " + cause], lines
    build(grouped + dedent("""
        code := (e: Broken | Issue): I64 =>
            match e:
                Broken: (b) => 20 - b.n
                Issue: (i) => 19 - i.n
        convert := (n: I64): I64 throws ReadFault =>
            relay(n) !: Broken, Issue: ReadFault((e) => {code(e)})
        value := (n: I64) => convert(n) ?: ReadFault: (e) => e.code
        value(-1) + value(0) + value(2)
    """), slots=2)
    run()
    build(grouped + dedent("""
        fallback := (n: I64, cleanup: ~I64@): I64 =>
            fetch(n) !:
                ports.InvalidPort,
                Issue: (e: Issue | ports.InvalidPort) => match e:
                    ports.InvalidPort: (p) => p.value - 69980
                    Issue: (i) => i.n + 10
                _: 8
                *: @cleanup += 1
        cleaned: ~I64 := 0
        total := fallback(70000, &cleaned) + fallback(0, &cleaned) + fallback(-1, &cleaned) + fallback(1, &cleaned)
        total + cleaned
    """))
    run(43)

    # A union in a contract is the set of concrete failures. A union in a handler
    # also works for a narrower callee, even if a member is never thrown anywhere.
    union_contract = dedent("""
        import ports
        alias Reader = (I64): I64 throws ReadFailure
        alias ReadFailure = ports.InvalidPort |
                           Empty
        struct Empty: index: I64
        struct SaveError: code: I64
        read := (n: I64): I64 throws ReadFailure =>
            if n == 0: throw Empty{3}
            return ports.read(n)?
        explicit := (n: I64) throws Empty, ports.InvalidPort => read(n)?
        alias InlineReader = (I64): I64 throws ports.InvalidPort | Empty
        report := (reader: Reader, n: I64): I64 throws SaveError =>
            reader(n) ?: ReadFailure: SaveError((e) => {explain(e)})
        explain := (e: ReadFailure): I64 =>
            match e:
                Empty: (x) => x.index
                ports.InvalidPort: (x) => x.value - 69961
        result := (n: I64): I64 =>
            callback: InlineReader := explicit
            return report(callback, n) ?: SaveError: (e) => e.code
    """)
    build(union_contract + "result(0) + result(70000)", slots=2)
    run()
    for n, cause in [(0, "Empty"), (70000, "InvalidPort")]:
        build(union_contract + f"report(explicit, {n})?", slots=2)
        lines = run(1).stderr.splitlines()
        assert [line.split(": ", 1)[1] for line in lines] == [
            "uncaught SaveError", "caused by " + cause], lines
    build("""
        import ports
        struct Absent: n: I64
        alias ReadFailure = Absent | ports.InvalidPort
        ports.read(70000) ?: ReadFailure: (e: ReadFailure) => match e:
            ports.InvalidPort: (p) => p.value - 69958
            Absent: 0
    """)
    run()
    build(grouped + dedent("""
        alias EngineFailure = Broken | Issue
        handle := (n: I64): I64 throws ports.InvalidPort =>
            fetch(n) !: EngineFailure: 20
        a := handle(0)?
        b := handle(-1)?
        c := handle(70000) ?: ports.InvalidPort: 2
        a + b + c
    """))
    run()
    build(mixed + dedent("""
        alias Both = Issue | Broken
        asPanic := (n: I64): I64 throws Both! => read(n) !: Issue: Issue
        alias Panics = (I64): I64 throws Broken!, Issue!
        p: Panics := asPanic
        a := p(-1) !: Issue | Broken: 20
        b := p(0) !: Both: 22
        a + b
    """), slots=2)
    run()

    # A callable contract is a set of (payload type, kind) pairs. The same
    # callback can cross a module boundary, be returned, and live in a field.
    build(mixed + dedent("""
        alias Reader = (I64): I64 throws Broken!, Issue
        struct Source: read: Reader
        select := (flag: Bool) => relay if flag else read
        use := (s: Source, n: I64) throws Broken!, Issue => s.read(n)!
        r: Reader := select(false)
        s := Source{r}
        a := use(s, 0) !:
            Issue: 20
        b := select(true)(-1) !:
            Broken: (e: Broken) => 20 - e.n
        a + b + r(1)!
    """))
    run()
    build("""
        import ports
        alias Failure = ports.InvalidPort
        alias Reader = (I64): I64 throws Failure
        readWith := (f: Reader, n: I64) throws ports.InvalidPort => f(n)?
        next: Reader := ports.relay
        n := readWith(next, 70000) ?:
            Failure: (e: Failure) => e.value - 69960
        n + readWith(ports.read, 2)?
    """)
    run()

    # A Void success carries no value. Direct, indirect and lambda calls
    # share the same failure channel and run cleanup on either exit.
    build("""
        struct Fault: code: I64
        alias Task = (~I64@, Bool): Void throws Fault
        step := (count: ~I64@, fail: Bool): Void throws Fault =>
            if fail: throw Fault{40}
            @count += 1
        relay := (f: Task, count: ~I64@, fail: Bool): Void throws Fault =>
            f(count, fail) ?:
                *: @count += 1
        perform := (): I64 throws Fault =>
            task: Task := (count: ~I64@, bad: Bool): Void throws Fault => step(count, bad)?
            n: ~I64 := 0
            relay(task, &n, false)?
            relay(step, &n, true) ?:
                Fault: n += 39
            return n
        perform()?
    """)
    run()
    void_panic = 'struct Fault: n: I64\nstop := (): Void throws Fault! => panic Fault{1}\n'
    build(void_panic + 'stop()!\n0')
    run(1, 'uncaught panic Fault')
    build(void_panic + 'stop()?\n0', error="call that can panic requires '!'")
    build(void_panic + 'v := stop()!\n0', error='does not produce a value')

    # Declared effects travel through indirect recursion and a forward-returned
    # lambda. The callee and its arguments are inside the cleanup boundary.
    build("""
        struct Fault: n: I64
        alias Reader = (I64): I64 throws Fault
        repeat := (n: I64): I64 throws Fault =>
            again := repeat
            return if n > 0: again(n - 1)?
            else: throw Fault{40}
        factory := () => (n: I64) throws Fault => repeat(n)?
        choose := (calls: ~I64@): Reader throws Fault! =>
            @calls += 1
            if @calls > 1: panic Fault{1}
            return factory()
        calls: ~I64 := 0
        a := choose(&calls)!(2) ?:
            Fault: (e: Fault) => e.n
            *: calls += 1
        tryAgain := (calls: ~I64@): I64 throws Fault! =>
            choose(calls)!(0) ?:
                _: 0
                *: @calls += 1
        b := tryAgain(&calls) !:
            Fault: 2
        a + b if calls == 4 else 0
    """)
    run()

    # Types that differ only in the failure set still have distinct variant tags.
    build("""
        import ports
        alias Reader = (I64): I64 throws ports.InvalidPort
        alias Plain = (I64): I64
        clean := (x: I64) => x
        choose := (flag: Bool) => ports.relay if flag else clean
        apply := (flag: Bool): I64 =>
            f := choose(flag)
            return if f is Reader:
                f(70000) ?:
                    _: 40
            else: f(2)
        apply(true) + apply(false)
    """)
    run()

    # The negative arm narrows a variant of functions with distinct contracts. Only the checked callback can contribute to run's contract.
    build("""
        struct Fault: n: I64
        alias Checked = (I64): I64 throws Fault
        alias Panics = (I64): I64 throws Fault!
        read := (n: I64): I64 throws Fault =>
            if n == 0: throw Fault{42}
            return n
        risky := (n: I64): I64 throws Fault! =>
            if n == 0: panic Fault{1}
            return n
        pick := (flag: Bool) => read if flag else risky
        run := (flag: Bool): I64 throws Fault =>
            f := pick(flag)
            return if f is Panics: 0
            else: f(0)?
        checked := (): Checked => read
        v := run(true) ?:
            Fault: (e: Fault) => e.n
        v if (read if true else checked()) == read else 0
    """)
    run()

    # A false type test can also select a callback with different parameters.
    build("""
        struct Fault: n: I64
        struct Broken: n: I64
        alias Reader = (I64): I64 throws Fault
        read := (n: I64): I64 throws Fault =>
            if n < 0: throw Fault{n}
            return n
        switchOn := (flag: Bool): I64 throws Broken! =>
            if flag: panic Broken{0}
            return 42
        choose := (flag: Bool) => read if flag else switchOn
        apply := (flag: Bool): I64 throws Fault, Broken! =>
            f := choose(flag)
            return if f is Reader: f(42)?
            else: f(false)!
        apply(false)!
    """)
    run()

    # A type test can select a recursive callback using its declared contract.
    cyclic_test = dedent("""
        struct Fault: n: I64
        alias Panics = (I64): I64 throws Fault!
        fixed := (n: I64): I64 throws Fault! => panic Fault{n}
        probe := (n: I64): I64{contract} =>
            f := probe if n > 1 else fixed
            return if f is Panics: 42
            else: f(0)!
        probe(1)?
    """)
    build(cyclic_test.replace("{contract}", ""), error="exception suffix requires a fallible function")
    build(cyclic_test.replace("{contract}", " throws Fault"))
    run()

    # A read-only module callback can initialize another binding through an
    # indirect call. The declared contract needs no pool slots.
    (root / "startup.at").write_text(dedent("""
        struct Error: n: I64
        alias Reader = (): I64 throws Error
        read := (): I64 throws Error => 42
        current: Reader := read
        answer := current()?
    """))
    build("import startup\nstartup.answer", slots=0)
    run()

    # A panic during argument evaluation skips even a matching checked handler.
    # Cleanup runs once, and the callee is never entered.
    for label in ["Issue", "_"]:
        build(mixed + dedent("""
            checked := (n: I64, count: ~I64@): I64 throws Issue =>
                @count += 100
                return n
            protected := (count: ~I64@): I64 throws Broken! =>
                checked(read(-1)!, count) ?:
                    LABEL: 0
                    *: @count += 1
            count: ~I64 := 0
            recovered := protected(&count) !:
                Broken: (err) => 40 - err.n
            recovered + count
        """).replace("LABEL", label))
        run()

    # A selective !: can handle a checked exception and leave a panic to its caller.
    build("""
        import ports
        struct Broken: n: I64
        read := (n: I64): I64 throws ports.InvalidPort, Broken! =>
            if n < 0: panic Broken{n}
            return ports.read(n)?
        choose := (n: I64): I64 throws Broken! =>
            read(n) !:
                ports.InvalidPort: 41
        first := choose(70000)!
        second := choose(-1) !:
            _: 1
        first + second
    """)
    run()

    # A failed argument skips the outer callee. Cleanup runs once after recovery.
    build("""
        import ports
        struct Missing: code: I64
        add := (x: I64, calls: ~I64@): I64 throws Missing => @calls += 1; return x
        calls: ~I64 := 0
        value := add(ports.read(70000)?, &calls) ?:
            ports.InvalidPort: (e) => e.value
            Missing: 0
            *: calls += 10
        42 if calls == 10 and value == 70000 else 0
    """)
    run()

    # Preserve the primary if cleanup also fails. Recovering releases both nodes.
    joined = dedent("""
        struct Primary: n: I64
        struct Secondary: n: I64
        first := (): I64 throws Primary => throw Primary{41}
        cleanup := (): I64 throws Secondary => throw Secondary{2}
        both := (): I64 throws Primary, Secondary =>
            first() ?:
                *: cleanup()?
    """)
    build(joined + dedent("""
        recover := () =>
            both() ?:
                Primary: (err) => err.n + 1
                Secondary: 0
        42 if recover() == 42 and recover() == 42 else 0
    """), slots=2)
    run()
    build(joined + "\nboth()?\n", slots=2)
    result = run(1, "uncaught Primary")
    assert result.stderr.splitlines()[1].endswith("cleanup also raised Secondary"), result
    build(joined + "\nboth()?\n")
    run(1, "exception pool exhausted raising Secondary")

    for primary_panic in [True, False]:
        primary = "panic" if primary_panic else "throw"
        secondary = "throw" if primary_panic else "panic"
        primary_type = "Primary!" if primary_panic else "Primary"
        secondary_type = "Secondary" if primary_panic else "Secondary!"
        build(f"""
            struct Primary: n: I64
            struct Secondary: n: I64
            first := (): I64 throws {primary_type} => {primary} Primary{{1}}
            cleanup := (): I64 throws {secondary_type} => {secondary} Secondary{{2}}
            first() !:
                *: cleanup()!
        """, slots=2)
        lines = run(1).stderr.splitlines()
        assert len(lines) == 2, lines
        assert lines[0].endswith("uncaught panic Primary" if primary_panic else "uncaught Primary"), lines
        assert lines[1].endswith("cleanup also raised Secondary" if primary_panic else
                                 "cleanup also panicked with Secondary"), lines

    build("""
        import ports
        recover := (): I64 throws ports.InvalidPort =>
            ports.read(70000) ?:
                ports.InvalidPort: (err) => ports.read(err.value + 1)?
        recover()?
    """, error="failure escapes an exception handler arm")

    # Distinct failures propagate through forward and mutually recursive calls.
    recursive = dedent("""
        struct Fault: n: I64
        struct Broken: n: I64
        recover := (n: I64) =>
            first(n) !:
                Fault: (e: Fault) => 20 - e.n
                Broken: (e: Broken) => 20 - e.n
        first := (n: I64): I64 throws Broken!, Fault =>
            if n == 0: throw Fault{0}
            return second(n - 1)!
        second := (n: I64): I64 throws Broken!, Fault =>
            if n < 0: panic Broken{n}
            return first(n)!
    """)
    build(recursive + "callback := recover\ncallback(3) + callback(-1)")
    run()
    build(recursive + "first(1)?", error="can panic requires '!'")
    build(recursive + "second(1)", error="can panic requires '!'")
    build(recursive + "callback := first\ncallback(1) !:\n  Fault: 42")
    run()
    build(recursive + "callback := first\ncallback(1)?", error="can panic requires '!'")
    build(recursive + "f := (): I64 throws Fault => first(1)!", error="panic 'Broken'")
    build(recursive + "f := (): I64 throws Broken! => first(1)!", error="checked exception 'Fault'")

    # A recursive cycle without a source of failures keeps the plain C convention.
    pure = dedent("""
        even := (n: I64): Bool => true if n == 0 else odd(n - 1)
        odd := (n: I64): Bool => false if n == 0 else even(n - 1)
    """)
    build(pure + "f := even\n42 if f(4) else 0", slots=0)
    run()
    assert "struct at_exception" not in (root / "main.c").read_text()
    build(pure + "even(4)?", error="requires a fallible function")

    # The successful return type supplies context to a forward call's recovery.
    build("""
        struct Bad: n: I64
        struct Count: n: I64
        count := (n: I64) =>
            fetch(n) ?:
                Bad: (e: Bad) => {e.n}
        fetch := (n: I64): Count throws Bad =>
            if n < 0: throw failure(n)
            return Count{n}
        failure := (n: I64) => Bad{-n}
        count(-41).n + count(1).n
    """)
    run()

    # A translated panic in a handler escapes in place of the checked exception.
    # An unevaluated call still has a type, but adds no failures to its caller.
    translated = dedent("""
        import ports
        port := (n: I64): I64 throws ports.InvalidPort! =>
            ports.relay(n) ?: ports.InvalidPort: ports.InvalidPort((e) => {value = e.value})
        size := () => sizeof(port(70000))
    """)
    build(translated + dedent("""
        n := port(70000) !:
            ports.InvalidPort: 34
        n + size()
    """), slots=2)
    run()
    build(translated + "port(0)?", error="can panic requires '!'")
    build(translated + "size()?", error="requires a fallible function")

    build("""
        struct Issue: n: I64
        tryRead := (n: I64): I64 throws Issue =>
            if n < 0: throw Issue{n}
            return n
        finalize := (n: I64, count: ~I64@): I64 throws Issue =>
            @count += 1
            return tryRead(n)?
        work := (n: I64, count: ~I64@): I64 throws Issue =>
            tryRead(40) ?:
                *: finalize(n, count)?
        count: ~I64 := 0
        ok := work(1, &count) ?:
            _: 0
        failed := work(-3, &count) ?:
            Issue: (e) => e.n
        ok + count if failed == -3 else 0
    """)
    run()

    # A match subject fails before any arm executes, but its existing cleanup still runs.
    build("""
        import ports
        matched := (count: ~I64@): I64 throws ports.InvalidPort =>
            match ports.read(70000)?:
                _: 0
                *: @count += 1
        count: ~I64 := 0
        n := matched(&count) ?:
            _: 41
        n + count
    """)
    run()

    build("""
        struct NeverRaised: code: I64
        fine := (): I64 throws NeverRaised => 42
        fine() ?:
            _: 0
    """, slots=0)
    run()
    assert "at_slots[" not in (root / "main.c").read_text()
    build("42", slots=0)
    run()
    assert "struct at_exception" not in (root / "main.c").read_text()

    build("""
        struct Fault: n: I64
        raised := (p: I64@): I64@ throws Fault => throw Fault{1}
        value := (): I64 =>
            n := 42
            p := raised(&n) ?:
                _: &n
            return @p
        value()
    """)
    run()
    build("""
        struct Failed: n: I64
        struct Result: n: I64
        read := (fail: Bool): Result throws Failed =>
            if fail: throw Failed{41}
            return Result{1}
        value := (fail: Bool) =>
            read(fail) ?:
                Failed: (e) => Result{e.n}
        value(false).n + value(true).n
    """)
    run()

    # Each boundary chooses its own kind and retains the caught node as the cause.
    wrappers = dedent("""
        import ports
        struct InvalidSave: code: I64
        struct LoadFault: code: I64
        struct CloseFault: code: I64
        load := (): I64 throws InvalidSave! =>
            ports.read(70000) ?: ports.InvalidPort: InvalidSave((err) => {code = err.value - 69960})
        start := (): I64 throws LoadFault =>
            load() !: InvalidSave: LoadFault({code = 42})
        blank := (): I64 throws LoadFault =>
            load() !: _: LoadFault
        close := (): Void throws CloseFault => throw CloseFault{3}
    """)
    build(wrappers + "start()?", slots=3)
    lines = run(1).stderr.splitlines()
    assert [line.split(": ", 1)[1] for line in lines] == [
        "uncaught LoadFault", "caused by panic InvalidSave", "caused by InvalidPort"], lines
    build(wrappers + dedent("""
        one := (): I64 => return start() ?: LoadFault: (error): I64 => return error.code
        two := () => load() !: InvalidSave: (error) => error.code
        three := () => blank() ?: LoadFault: (error) => error.code
        early := (): I64 =>
            return start() ?: LoadFault: return 42
        42 if one() == 42 and early() == 42 and two() == 40 and three() == 0 and one() == 42 else 0
    """), slots=3)
    run()
    build(wrappers + "start()?", slots=2)
    run(1, "exception pool exhausted raising LoadFault")

    mapped = dedent("""
        import ports
        struct InvalidSave: code: I64
        load := () throws InvalidSave =>
            ports.read(70000) ?: ports.InvalidPort: InvalidSave((err): InvalidSave =>
                code := err.value - 69958
                return {code}
            )
        load() ?: InvalidSave: (err) => err.code
    """)
    build(mapped, slots=2)
    run()
    build(mapped.replace("(err): InvalidSave =>", "(err) =>"), error="declare a result type")

    # A cleanup error attached to the original and one attached to the wrapper survive.
    wrapped_cleanup = wrappers + dedent("""
        damaged := (): I64 throws ports.InvalidPort, CloseFault =>
            ports.read(70000) ?: *: close()?
        report := (): I64 throws LoadFault, CloseFault =>
            damaged() ?:
                ports.InvalidPort: LoadFault
                *: close()?
    """)
    build(wrapped_cleanup + "report()?", slots=4)
    lines = run(1).stderr.splitlines()
    assert [line.split(": ", 1)[1] for line in lines] == [
        "uncaught LoadFault", "caused by InvalidPort",
        "cleanup also raised CloseFault", "cleanup also raised CloseFault"], lines
    build(wrapped_cleanup + dedent("""
        recover := () => report() ?: _: 21
        recover() + recover()
    """), slots=4)
    run()

    # A nested call may recover locally. The original node remains live until the arm exits.
    nested = wrappers + dedent("""
        recover := () =>
            ports.read(70000) ?: ports.InvalidPort:
                ports.read(70000) ?: ports.InvalidPort: 21
        recover() + recover()
    """)
    build(nested, slots=2)
    run()
    build(nested, slots=1)
    run(1, "exception pool exhausted raising InvalidPort")

    # An explicit failure contract and an inferred successful result work together
    # on forward calls, standalone lambdas, match bodies, and callback types.
    inferred = dedent("""
        struct Bad: code: I64
        alias Reader = (I64): I64 throws Bad
        forward := (n: I64) throws Bad => read(n)?
        read := (n: I64): I64 throws Bad =>
            if n < 0: throw Bad{-n}
            return n
        callback: Reader := (n: I64) throws Bad =>
            match n:
                0: 0
                _: forward(n)?
    """)
    build(inferred + "callback(-42) ?: Bad: (err) => err.code")
    run()
    build(inferred + "callback(42)", error="requires '?'")
    build(inferred + "wrong := () throws Bad => x := 42; x", error="declare a result type")
    build(inferred + "sink := (): Void => return\nread(-1) ?: Bad: () => sink()",
          error="Void")
    build(inferred + "broken := () throws Bad! => read(1)?", error="checked exception 'Bad'")
    build("struct Bad: code: I64\nmayPanic := () throws Bad! => 42\nmayPanic()!", slots=0)
    run()

    defs = "struct Bad: n: I64\nbad := (): I64 throws Bad => throw Bad{1}\n"
    for source, diagnostic in [
        (defs + "caller := () => bad()?", "checked exception 'Bad' must be handled or declared"),
        (defs + "caller := (): Void => panic Bad{1}", "panic 'Bad' must be handled or declared"),
        (defs + "make := () => () => bad()?", "checked exception 'Bad' must be handled or declared"),
        (defs + "loose := (): I64 => bad() ?:\n  _: 1\n  *: bad()?", "checked exception 'Bad'"),

        (defs + "f := (): I64 throws Bad, Bad! => 42", "both checked and panic"),
        (defs + "alias Alias = Bad\nalias Reader = (): I64 throws Bad!, Alias", "both checked and panic"),
        (defs + "f := (x: Bool): I64 throws Bad! =>\n    if x: panic Bad{2}\n    return bad()?", "checked exception 'Bad'"),
        (defs + "f := (): I64 throws Bad => bad() ?: Bad: throw Bad{1}", "wrapper outcome"),
        (defs + "f := (): I64 throws Bad! => bad() ?: _: (e) => panic e", "typed handler"),
        (defs + "f := (): I64 throws Bad! => bad() ?: Bad: (e) => panic e", "wrapper outcome"),
        (defs + "f := () => bad() ?: Bad: Bad", "enclosing callable's throws"),
        (defs + "f := (): I64 throws Bad => bad() ?: _: Bad((e) => {e.n})", "typed exception arm"),
        (defs + "f := (): I64 throws Bad => bad() ?: Bad: Bad({missing = 1})", "unknown structure field"),
        (mixed + "read(1)?", "can panic requires '!'"),
        (mixed + "read(1) ?:\n  _: 42", "can panic requires '!'"),
        (mixed + "read(1)", "can panic requires '!'"),
        (mixed + "f := (): I64 throws Issue => panic Issue{1}", "panic 'Issue'"),
        (mixed + "f := (): I64 throws Issue! => throw Issue{1}", "checked exception 'Issue'"),
        (mixed + "f := (): I64 throws Issue => read(1)!", "panic 'Broken'"),
        (mixed + "f := (): I64 throws Broken! => read(1)!", "checked exception 'Issue'"),
        (mixed + "f := (): I64 throws Issue!, Issue! => 42", "duplicate exception type"),
        (mixed + "f := (): I64 => panic 5", "structure payload"),
        ("f := (): I64 => 42\nf()!", "requires a fallible function"),
        (defs + "bad()", "requires '?'"),
        (defs + "forward := () throws Bad => bad()?\nforward()", "requires '?'"),
        (defs + "forward := () throws Bad => bad()?\nforward() ?:\n  Bad: Bad{2}", "expected type"),
        (defs + "forward := () throws Bad => throw Bad{2}", "declare a result type"),
        (defs + "n := bad() ?:\n  Bad: (e) => local := e.n", "declare a result type"),
        (defs + "alias Plain = (): I64\nf: Plain := bad", "incompatible function signature"),
        (defs + "alias Reader = (): I64 throws Bad!\nf: Reader := bad", "incompatible function signature"),
        (defs + "alias Reader = (): I64 throws Bad, Bad", "duplicate exception type"),
        (defs + "alias Reader = (): I64 throws I64", "structure type"),
        (defs + "alias Reader = (): I64 throws Bad\nf: Reader := bad\nf()", "requires '?'"),
        (defs + "alias Reader = (): I64 throws Bad\nfine := () => 42\nf: Reader := fine",
         "incompatible function signature"),
        (defs + "42 ?:", "unexpected text"),
        (defs + "bad() ?:\n  I64: 0", "structure type"),
        (defs + "bad() ?:\n  Bad: 0\n  Bad: 1", "duplicate exception handler"),
        (defs + "alias Alias = Bad\nbad() ?: Bad, Alias: 0", "duplicate exception handler"),
        (mixed + "read(1) !:\n  Issue, Broken: 0\n  Broken: 1", "duplicate exception handler"),
        (defs + "struct Other: n: I64\nbad() ?: Bad, Other: 0", "cannot match"),
        (defs + "bad() ?: Bad, 0: 0", "structure type"),
        (mixed + "read(1) !: Issue, Broken: (e: Issue) => 0", "must match"),
        (defs + "alias Family = Bad | I64\nbad() ?: Family: 0", "structure type"),
        (defs + "alias Family = Bad | I64\nf := (): I64 throws Family => 0", "structure type"),
        (mixed + "alias Family = Issue | Broken\nf := (): I64 throws Family, Issue! => 0", "both checked and panic"),
        (mixed + "alias Family = Issue | Broken\nread(1) !:\n  Issue: 0\n  Family: 1", "duplicate exception handler"),
        (defs + "struct B: n: I64\nstruct C: n: I64\nalias Unrelated = B | C\nbad() ?: Unrelated: 0", "cannot match"),
        (defs + "bad() ?:\n  Bad: (e: Bool) => 0", "must match"),
        (defs + "bad() ?:\n  Bad: true + Bad{2}", "expected type"),
        (defs + "struct Other: n: I64\nbad() ?:\n  Other: 0", "cannot match"),
        ("bad := (): I64 throws I64 => 0", "structure type"),
        ("bad := (): I64 => throw 5", "structure payload"),
        ("struct E: p: I64@\nf := (): I64 throws E => x := 1; throw E{&x}", "address of a local"),
        ("struct E: x: I64\nf := (): I64@ throws E => throw E{1}\np := f() ?:\n  E: (e) => &e.x",
         "address of a local"),
    ]:
        build(source, error=diagnostic)
    build(defs + "bad()?", slots=0, error="--exception-slots is zero")
    build(mixed + "read(-1)!", slots=0, error="--exception-slots is zero")
    for invalid in ["", "-1", "2x", "99999999999999999999999999999999"]:
        build("42", slots=invalid, error="nonnegative integer")
