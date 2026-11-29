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
        function read(x: I64) => I64 throws InvalidPort:
            if x > 65535: throw InvalidPort{x}
            x
        function relay(x: I64) => I64 throws InvalidPort: read(x)?
    """))
    build("""
        import ports
        function readAgain(x: I64) => I64 throws ports.InvalidPort: ports.relay(x)?
        function recovered(x: I64):
            readAgain(x) ?:
                ports.InvalidPort: (e) => e.value
        42 if recovered(70000) == 70000 and recovered(80000) == 80000 and recovered(41) == 41
    """)
    run()

    # A failed argument skips the outer callee. Cleanup runs once after recovery.
    build("""
        import ports
        struct Missing: code: I64
        function add(x: I64, calls: ~I64@) => I64 throws Missing: @calls += 1; x
        calls: ~I64 := 0
        value := add(ports.read(70000)?, &calls) ?:
            ports.InvalidPort: (e) => e.value
            Missing: 0
            *: calls += 10
        42 if calls == 10 and value == 70000
    """)
    run()

    # Preserve the primary if cleanup also fails. Recovering releases both nodes.
    joined = dedent("""
        struct Primary: n: I64
        struct Secondary: n: I64
        function first() => I64 throws Primary: throw Primary{41}
        function cleanup() => I64 throws Secondary: throw Secondary{2}
        function both() => I64 throws Primary, Secondary:
            first() ?:
                *: cleanup()?
    """)
    build(joined + dedent("""
        function recover():
            both() ?:
                Primary: (err) => err.n + 1
                Secondary: 0
        42 if recover() == 42 and recover() == 42
    """), slots=2)
    run()
    build(joined + "\nboth()?\n", slots=2)
    result = run(1, "uncaught Primary")
    assert result.stderr.splitlines()[1].endswith("cleanup also raised Secondary"), result
    build(joined + "\nboth()?\n")
    run(1, "exception pool exhausted raising Secondary")

    build("""
        import ports
        function recover() => I64 throws ports.InvalidPort:
            ports.read(70000) ?:
                ports.InvalidPort: (err) => ports.read(err.value + 1)?
        recover() ?:
            ports.InvalidPort: (err) => err.value - 69959
    """)
    run()

    build("""
        struct Issue: n: I64
        function tryRead(n: I64) => I64 throws Issue:
            if n < 0: throw Issue{n}
            n
        function finalize(n: I64, count: ~I64@) => I64 throws Issue:
            @count += 1
            tryRead(n)?
        function work(n: I64, count: ~I64@) => I64 throws Issue:
            tryRead(40) ?:
                *: finalize(n, count)?
        count: ~I64 := 0
        ok := work(1, &count) ?:
            _: 0
        failed := work(-3, &count) ?:
            Issue: (e) => e.n
        ok + count if failed == -3
    """)
    run()

    # A match subject fails before any arm executes, but its existing cleanup still runs.
    build("""
        import ports
        function matched(count: ~I64@) => I64 throws ports.InvalidPort:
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
        function fine() => I64 throws NeverRaised: 42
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
        function raised(p: I64@) => I64@ throws Fault: throw Fault{1}
        function value() => I64:
            n := 42
            p := raised(&n) ?:
                _: &n
            @p
        value()
    """)
    run()
    build("""
        struct Failed: n: I64
        struct Result: n: I64
        function read(fail: Bool) => Result throws Failed:
            if fail: throw Failed{41}
            Result{1}
        function value(fail: Bool):
            read(fail) ?:
                Failed: (e) => Result{e.n}
        value(false).n + value(true).n
    """)
    run()

    defs = "struct Bad: n: I64\nfunction bad() => I64 throws Bad: throw Bad{1}\n"
    for source, diagnostic in [
        (defs + "bad()", "requires '?'"),
        (defs + "function forward(): bad()?", "declared in throws"),
        (defs + "function forward(): throw Bad{2}", "declared in throws"),
        (defs + "n := bad() ?:\n  Bad: (e) => local := e.n", "recovery value"),
        (defs + "f := bad", "function pointer"),
        (defs + "42 ?:", "unexpected text"),
        (defs + "bad() ?:\n  I64: 0", "struct type"),
        (defs + "bad() ?:\n  Bad: 0\n  Bad: 1", "duplicate exception handler"),
        (defs + "bad() ?:\n  Bad: (e: Bool) => 0", "must match"),
        (defs + "bad() ?:\n  Bad: true + Bad{2}", "expected type"),
        (defs + "struct Other: n: I64\nbad() ?:\n  Other: 0", "cannot match"),
        ("function bad() => I64 throws I64: 0", "struct type"),
        ("function bad() => I64: throw 5", "struct payload"),
        ("struct E: p: I64@\nfunction f() => I64 throws E: x := 1; throw E{&x}", "address of a local"),
        ("struct E: x: I64\nfunction f() => I64@ throws E: throw E{1}\np := f() ?:\n  E: (e) => &e.x",
         "address of a local"),
    ]:
        build(source, error=diagnostic)
    build(defs + "bad()?", slots=0, error="--exception-slots is zero")
    for invalid in ["", "-1", "2x", "99999999999999999999999999999999"]:
        build("42", slots=invalid, error="nonnegative integer")
