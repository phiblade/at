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

    # Both component types must come from the callback. The body uses
    # untyped storage, just as a native iterator would. Each callback must
    # retain its own concrete ABI, even when their signatures are identical.
    library = root / "batch.at"
    library.write_text(textwrap.dedent("""
        eachShared := <T, S>(data: ~Void@, source: Void@, visit: (~T@, S@): Void): Void =>
            row := ~T@(data)
            shared := S@(source)
            visit(row, shared)
    """))
    entry.write_text(textwrap.dedent("""
        import eachShared from "./batch"

        struct Star: light: ~I64
        struct Screen: seconds: I64

        plain := (star: ~Star@, screen: Screen@): Void =>
            @star.light += @screen.seconds

        run := (speed: I64): I64 =>
            star: ~Star := {}
            screen := Screen{2}
            update := (star: ~Star@, screen: Screen@): Void =>
                @star.light += speed * @screen.seconds
            extra := speed + 1
            another := (star: ~Star@, screen: Screen@): Void =>
                @star.light += (extra - speed) * @screen.seconds
            eachShared(&star, &screen, plain)
            eachShared(&star, &screen, update)
            eachShared<Star>(&star, &screen, update)
            eachShared<Star, Screen>(&star, &screen, another)
            eachShared(&star, &star, (a: ~Star@, b: Star@): Void => @a.light += @b.light)
            return star.light

        0 if run(2) == 24 and run(3) == 32 else 1
    """))
    for profile in ("--debug", "--release"):
        subprocess.run([at, profile, "--emit-c"], cwd=root, check=True, timeout=15)
        subprocess.run([root / "main"], cwd=root, check=True, timeout=5)
        c = (root / "main.c").read_text()
        declarations = re.findall(r"static void (at_inst_\d+_at_file1_fn_eachShared\(.*?\));", c)
        assert len(declarations) == 4, declarations
        assert sum("struct at_closure_" in d for d in declarations) == 2, declarations
    subprocess.run([at, "-c", library], cwd=root, check=True, timeout=15)
    library.unlink()
    subprocess.run([at, "-c", entry], cwd=root, check=True, timeout=15)
    subprocess.run([at, "main.o", "batch.o", "-o", "client"], cwd=root, check=True, timeout=15)
    subprocess.run([root / "client"], cwd=root, check=True, timeout=5)

    # Infer input, result and pointee types. Positional type arguments can
    # constrain a prefix. Ordinary pointer calls can drop write permission.
    entry.write_text(textwrap.dedent("""
        struct Problem: code: I64
        struct Fault: code: I64
        read := <T>(p: T@): T => @p
        readAgain := <T>(p: T@@): T => @@p
        apply := <T, R>(f: (T): R, x: T): R => f(x)
        invoke := <T>(f: (): T): T => f()
        pair := <A, B>(a: A, b: B): B => b
        attempt := <T>(f: (T): T throws Problem, Fault!, x: T): T throws Fault!, Problem =>
            f(x)!
        fail := (x: I64): I64 throws Fault!, Problem => throw Problem{x}
        recovered := attempt(fail, 42) !: Problem: (e: Problem) => e.code
        n: ~I64 := 42
        p: I64@ := &n
        data := [42]
        valid := apply((i: I64) => i == 42, read(&n))
        callback := apply<I64, I64>
        add := (i: I64) => i + 1
        ok := invoke(() => 42) == 42 and callback(add, 41) == 42 and read(data) == 42
        mixed := pair<I64>(1, U8(2))
        typeOK := typeof(mixed) == U8 and typeof(valid) == Bool
        0 if typeOK and valid and ok and readAgain(&p) == 42 and recovered == 42 else 1
    """))
    subprocess.run([at], cwd=root, check=True, timeout=15)
    subprocess.run([root / "main"], cwd=root, check=True, timeout=5)

    # A type query can name a specific closure without calling it. Angle
    # brackets in its operand may also be comparisons or specializations.
    entry.write_text(textwrap.dedent("""
        identity := <T>(value: T): T => value
        size := <T>() => sizeof(T)
        invoke := (apply: (I64): I64, n: I64) => apply(n)
        forward := <T, F>(apply: F, n: T): T => invoke(apply, n)
        run := (base: I64): I64 =>
            count: ~I64 := 0
            calls := &count
            add := (i: I64): I64 =>
                @calls += 1
                return i + base
            passthrough := identity<typeof(add)>
            action := passthrough(add)
            bytes := size<typeof(identity<I64>(add(1)) > 0)>()
            if count != 0 or bytes != sizeof(Bool):
                return 1
            result := forward<I64>(action, 40)
            return 0 if result == 42 and count == 1 else 2
        run(2)
    """))
    subprocess.run([at], cwd=root, check=True, timeout=15)
    subprocess.run([root / "main"], cwd=root, check=True, timeout=5)

    # A nested lambda captures the generic parameter, as in a system adapter.
    # The same source forwards ordinary results, checked failures and panics.
    entry.write_text(textwrap.dedent("""
        struct Bad: n: I64
        struct Broken: n: I64
        apply := <F>(visit: F): I64 throws Bad, Broken! =>
            run := (): I64 throws Bad, Broken! => visit(20)!
            return run()!
        plain := (n: I64) => n + 1
        fail := (n: I64): I64 throws Bad => throw Bad{n + 2}
        crash := (n: I64): I64 throws Broken! => panic Broken{n + 3}
        a := apply(plain)!
        b := apply(fail) !: Bad: (e: Bad) => e.n
        c := apply(crash) !: Broken: (e: Broken) => e.n
        0 if a == 21 and b == 22 and c == 23 else 1
    """))
    subprocess.run([at], cwd=root, check=True, timeout=15)
    subprocess.run([root / "main"], cwd=root, check=True, timeout=5)

    signature = "each := <T, S>(visit: (~T@, S@): Void): I64 => sizeof(T) + sizeof(S)\n"
    for declaration, message in [
        ("(a: ~I64@, b: ~U8@): Void => return", "parameter 2 expects 'U8@', got '~U8@'"),
        ("(a: I64@, b: U8@): Void => return", "parameter 1 expects '~I64@', got 'I64@'"),
        ("(a: ~I64@): Void => return", "too few callback parameters"),
        ("(a: ~I64@, b: U8@, c: I64): Void => return", "too many callback parameters"),
        ("(a: ~I64@, b: U8@): I64 => 1", "result types differ"),
        ("(a: ~I64@, b: U8@): Void throws E => throw E{1}", "throws contracts differ"),
        ("(a: ~I64@, b: U8@): Void throws E! => panic E{1}", "throws contracts differ"),
    ]:
        entry.write_text(signature + "struct E: n: I64\nvisit := " + declaration + "\neach(visit)\n")
        result = subprocess.run([at], cwd=root, env={**os.environ, "CC": str(root / "missing-cc")},
                                text=True, capture_output=True)
        assert result.returncode == 1 and message in result.stderr, result.stderr
        assert "main.at:4:6:" in result.stderr, result.stderr

    infallible = "exception suffix requires a fallible function"
    failures = [
        ("apply := <F>(f: F) => f()?\napply(() => 1)", infallible),
        ("apply := <F>(f: F) => f() !_: 0\napply(() => 1)", infallible),
        ("apply := <T>(f: (): T) => f()!\napply(() => 1)", infallible),
        ("apply := (f: (): I64) => f()!\napply(() => 1)", infallible),
        ("plain := () => 1\napply := <F>(f: F) => plain()!\napply(plain)", infallible),
        ("struct E: x: I64\nfail := (): I64 throws E => throw E{1}\n"
         "apply := <F>(f: F) => f()!\napply(fail)", "must be handled or declared"),
        ("size := <T>() => sizeof(T)\nsize<typeof(I64)>()", "Type has no runtime layout"),
        ("size := <T>() => sizeof(T)\nsize<U8, typeof(0)>()", "too many generic type arguments"),
        (signature + "run := (speed: I64): I64 =>\n"
         "    update := (x: ~I64@, y: ~U8@): Void => @x += speed\n"
         "    return each(update)\nrun(1)", "parameter 2 expects 'U8@', got '~U8@'"),
        ("read := <T>(p: T@): T => @p\nread(42)", "expected a pointer"),
        ("same := <T>(p: T@, f: (T): T): I64 => 0\nx := 1\nsame(&x, (i: U8) => i)", "conflicting inferred types"),
        ("take := <T>(f: (T): I64): I64 => 0\ntake<U8>((i: I64) => i)", "parameter 1 expects 'U8', got 'I64'"),
        ("read := <T>(p: ~T@): T => @p\nn := 42\nread(&n)", "writable pointer requires writable storage"),
        ("same := <T>(f: (T, T): I64): I64 => 0\nsame((i: I64, b: Bool) => 1)", "conflicting inferred types"),
        ("size := <T>(f: (T): T): I64 => sizeof(T)\nsize((i: I64) => true)", "conflicting inferred types"),
        ("identity := <T>(f: (T): T): I64 => 1\nidentity(42)", "expected a callback"),
        ("need := <A, B>(value: A): I64 => sizeof(B)\nneed<I64>(42)", "cannot infer generic type parameter 'B'"),
        ("make := <T>() => sizeof(T)\nmake()", "cannot infer generic type parameter 'T'"),
        ("same := <T>(left: T, right: T): T => left\nsame(1, U8(2))", "conflicting inferred types"),
        ("pair := <A, B>(left: A, right: B): A => left\ncallback := pair<I64>", "too few generic type arguments"),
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
