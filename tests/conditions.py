import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)

    def check(source, expected=42, error=None):
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, "--emit-c"], cwd=root, env=env,
                                capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
        else:
            assert result.returncode == 0, result.stderr
            run = subprocess.run([root / "main"], capture_output=True, timeout=5)
            assert run.returncode == expected, (run.returncode, run.stderr, source)
            return result.stderr

    # A conditional needs a fallback wherever its result is consumed, even
    # for constant conditions and the final exit status of main.at.
    for source in [
        "if false: 42",
        "42 unless true",
        "x := 42 if true\n0",
        "x: ~I64 := 0\nx = unless false: 42\n0",
        "f := (n: I64) => n\nf(42 if true)\n0",
        "f := (ok: Bool) => 42 if ok",
        "f := (ok: Bool): I64 =>\n    return 1 if ok\n    return 42",
        "x := 40 + (2 unless false)",
        "if (true if false): 42\n0",
        "if true:\n    42 if true\nelse: 0",
        "match 1: _: unless false: 42",
        "match 1: _: (n) => n if n",
        "struct E: n: I64\nf := (): I64 throws E => throw E{42}\nf() ?: E: 42 if true",
    ]:
        check(source, error="requires an explicit else")

    # Guarded calls can discard a value, including at the end of a Void
    # function. An early return inside a guard still falls through when false.
    check("""
        tick := (n: ~I64@): I64 => @n += 1; return @n
        step := (n: ~I64@): Void =>
            if @n < 0: return
            tick(n) unless @n == 42
        n: ~I64 := 40
        if true:
            tick(&n) if n == 40
        step(&n)
        step(&n)
        n
    """)

    # Test the bound value once. The initializer sees the outer name, both
    # arms see the new one, and the outer binding survives the conditional.
    diagnostics = check("""
        probe := (value: U8, calls: ~I64@): U8 =>
            @calls += 1
            return value
        pick := (id: U8, calls: ~I64@): I64 =>
            if id := probe(id, calls):
                40 if id is U8 and id == 7 else 0
            else:
                2 if id is U8 and id == 0 else 0
        id := 100
        calls: ~I64 := 0
        a := pick(7, &calls)
        b := unless id := probe(0, &calls): pick(id, &calls)
        else: 0
        a + b if calls == 3 and id == 100 else 0
    """)
    assert 'unused local' not in diagnostics
    check("""
        struct Missing: n: I64
        lookup := (): I64 throws Missing => throw Missing{42}
        use := (): I64 throws Missing =>
            if item := lookup()?: item
            else: 1
        use() ?: Missing: (e: Missing) => e.n
    """)
    check("""
        count := (n: ~I64): I64 =>
            if active := (n += 1):
                n += active
            return n
        count(20)
    """)
    check("""
        struct Failed: n: I64
        lookup := (p: I64@, calls: ~I64@): I64@ throws Failed =>
            @calls += 1
            if @calls < 0: throw Failed{1}
            return p
        pick := (p: I64@, calls: ~I64@): I64 throws Failed =>
            if binding := lookup(p, calls)?:
                return @binding
            return 0
        calls: ~I64 := 0
        n := 42
        a := pick(&n, &calls)?
        b := pick(0, &calls)?
        zero := 0
        if p := lookup(&zero, &calls)?:
            a if calls == 3 and not b and @p == 0 else 0
        else: 1
    """)
    check("""
        alias Callback = (): I64
        answer := (): I64 => 42
        apply := (f: Callback, fallback: Callback): I64 =>
            cb := f or fallback
            return match 1:
                _ if cb: cb()
                _: 0
        apply(0, answer) if not apply(0, 0) else 0
    """)
    check("""
        work := (p: I64@, empty: I64@): I64 =>
            cursor: I64~@ := p
            n: ~I64 := 0
            while cursor and 0.25:
                n += @cursor
                cursor = empty
            unless empty or -0.0:
                do: n += 1
                while cursor
            return n
        n := 41
        work(&n, 0)
    """)
    check("""
        sample := (value: F64, p: I64@): I64 =>
            if (p if value else 0): return @p
            return 1 if value else 0
        n := 41
        fraction := 0.25
        negative := -1.0
        z := -0.0
        total := sample(fraction, &n) + sample(negative, 0) + sample(z, &n)
        total if not z and U64(9223372036854775808) and (fraction or z) else 0
    """)
    check("""
        size := 2 if 0.125 else 1
        values: I64[size] := [1, 42]
        values[1]
    """)
    check("a := [42]; if a: 42\nelse: 0", error="condition requires")
    check("use := (p: I64@): I64 => p", error="unexpected pointer value")
    for source, error in [
        ('if id := 4: id\nid', 'unknown name'),
        ('if id := 1: id = 2\n0', 'assignment requires writable storage'),
        ('if id := 0: 1\nelse: id := 2\n0', 'duplicate local name'),
        ('side := (): Void => 1\nif id := side(): 42\nelse: 0', 'does not produce a value'),
        ('v := a := 42', "cannot be used in an expression"),
        ('f := (x: ~I64) => (x = 2)', 'assignment cannot supply a function result'),
        ('f := (x: ~I64): I64 => if x: x += 1\nelse: 0', 'assignment cannot supply a function result'),
        ('f := (x: ~I64) => match x: _: x -= 1', 'assignment cannot supply a function result'),
        ('f := (x: I64): I64 => return match x: _: (): I64 => n: ~I64 := 1; return n += 1',
         'assignment cannot supply a function result'),
        ('f := (x: ~I64) => x += 1\nf(1)', 'assignment cannot supply a function result'),
        ('struct E: n: I64\nfail := (): I64 throws E => throw E{}\nf := (x: ~I64) => fail() ?: E: x = 3',
         'assignment cannot supply a function result'),
    ]:
        check(source, error=error)

    check("""
        hasAll := (flags: U32, mask: U32): Bool => (flags & mask) == mask
        clearFlags := (flags: U32, mask: U32): U32 => flags & !mask
        forward := () => !byteValue()
        byteValue := (): U8 => 0
        size := !U8(253)
        bytes: U8[size] := [5, 10]
        combined := bytes[0] | bytes[1]
        flipped := combined ^ 1
        restored := 1 ^ flipped
        chosen := !(combined if true else restored)
        mixed := U16(256) | bytes[0]
        high := U64(9223372036854775808)
        top := (high | 3) ^ 1
        types := combined is U8 and flipped is U8 and restored is U8 and chosen is U8 and mixed is U16
        masks := restored == 15 and mixed == 261 and top == 9223372036854775810
        widths := chosen == 240 and forward() == 255 and !I8(0) == -1 and !U64(0) == 18446744073709551615
        precedence := (1 | 2 ^ 3 & 1) == 3 and (2 & 1 + 1) == 2 and not 2 & 1
        42 if types and masks and widths and precedence and hasAll(clearFlags(15, 3), 12) else 0
    """)
    check("""
        struct Device: flags: ~U8
        slot := (calls: ~I64@): I64 => calls@ += 1; return calls@ - 1
        mask := (devices: ~Device@): U8 => devices[0].flags = 99; return 5
        toggle := (p: ~U8@): U8 => p@ ^= 1; return p@
        devices: ~Device[] := [{3}]
        calls: ~I64 := 0
        saved := devices[slot(&calls)].flags ^= mask(devices)
        flags := &devices[0].flags
        setBits := flags@ |= 9
        clearBits := @flags &= !1
        once := toggle(flags)
        twice := toggle(flags)
        42 if calls == 1 and saved == 6 and setBits == 15 and clearBits == 14 and once == 15 and twice == 14 else 0
    """)
    for source in ('!true', '!(true if true else false)', '!3.5', '1 ^ false', '1 | 3.5', 'a := 1; &a & 1',
                   'n: ~I64 := 0; n ^= true', 'n: ~Double := 0.0; n &= 2.0',
                   'n: I64 | Bool := 0; !n', 'flags := 5; flags & 1 == 1'):
        check(source, error="bitwise operator requires integer operands")
    check('flags: U8 := 42; flags |= 1', error="assignment requires writable storage")
    check('n: I64 := 1; flags: ~U8 := 0; flags &= n', error="expected type 'U8'")

    check("""
        scale := (x: I64, count: U64) => x << count
        top := (x: U64, count: I8) => x >> count
        byteBit := (n: I64): U8 => 1 << n
        narrow := () => later() << U64(1)
        later := (): U8 => 128
        enum Bit:
            Low
            High
        size := (-3 << 1) + (16 >> 1)
        bytes: U8[size] := [1, 2]
        byte := bytes[1] << 7
        high := U64(1) << 63
        mask := high | 1
        single: I64[I64(mask >> 63)] := [42]
        signedOK := scale(-3, 1) == -6 and scale(-1, 63) == -9223372036854775808
        zeroOK := scale(-9223372036854775808, 0) == -9223372036854775808 and scale(0, 63) == 0
        widths := byte is U8 and byte == 0 and narrow() == 0 and byteBit(7) == 128
        keys := (High << High) is I64 and High << High == 2
        precedence := 1 << 1 + 2 >> 1 == 4 and (15 & 3 << 2) == 12
        single[0] if signedOK and zeroOK and widths and keys and precedence and top(high, 63) == 1 else 0
    """)
    check("""
        struct Flags: bits: ~U8
        slot := (calls: ~I64@): I64 => calls@ += 1; return calls@ - 1
        count := (items: ~Flags@): U64 => items[0].bits = 255; return U64(2)
        flags: ~Flags[] := [{3}]
        calls: ~I64 := 0
        shifted := flags[slot(&calls)].bits <<= count(flags)
        p := &flags[0].bits
        back := @p >>= I64(1)
        n: ~I64 := -3
        n <<= 1
        42 if calls == 1 and shifted == 12 and back == 6 and flags[0].bits == 6 and n == -6 else 0
    """)
    check("(-3 << 1) + 48")
    check("(-1 << 63) == -9223372036854775808", expected=1)
    for source in ("1 << -1", "n := 2 - 3; 1 >> n", "n: ~U8 := 0; n <<= I8(-1)",
                   "n: Long := -1; 1 << n"):
        check(source, error="shift count must be nonnegative")
    for source in ("U8(1) << 8", "I16(-1) >> 16", "1 << (1 << 6)", "n: ~U32 := 0; n >>= 32",
                   "high := U64(1) << 63; n := high | 1; 1 << n", "U8(1) >> U64(-1)"):
        check(source, error="shift count must be less than the left operand's width")
    for source in ("1 << true", "false >> 1", "1.0 << 2", "a := 2; &a >> 1", "n: ~U8 := 0; n >>= 1.0"):
        check(source, error="bitwise operator requires integer operands")
    check("n := U8(1); n <<= 1", error="assignment requires writable storage")

    check("""
        portOrDefault := (port: I64): I64 =>
            if port < 1:
                8080
            else:
                port
        portOrDefault(0) - 8080 + portOrDefault(42)
    """)
    check("""
        tick := (count: ~I64@): I64 => count@ += 1; return count@
        calls: ~I64 := 0
        unless tick(&calls) == 1 or tick(&calls) > 0:
            calls += 100
        else:
            calls += 10
        taken := tick(&calls) unless false else 0
        skipped := tick(&calls) unless true else 0
        nested := 1 unless calls == 12 else 42 if taken == 12 else 3
        42 if calls == 12 and skipped == 0 and nested == 42 else 0
    """)
    check("""
        number := (value: U8@ | I64): I64 =>
            unless value is I64: value[0]
            else: value + 1
        select := (value: I64, locked: Bool) =>
            match value:
                0 unless locked: 1
                _ unless locked: value
                _: 42
        42 if number("*") == 42 and number(41) == 42 and select(0, false) == 1 and select(7, false) == 7 and select(7, true) == 42 else 0
    """)
    check("unless 1: 42\nelse: 0", expected=0)
    check("unless false\n  42", error="expected ':' after unless condition")
    check("unless false:\n42", error="expected an indented unless body")
    check("struct S: x: I64\n42 unless S{1} else 0", error="condition requires a boolean, number, or pointer")
    check(r'''
        classify := (value: U8 | I64) =>
            match value:
                b"\n", b"\r": (byte) => byte == 10
                10: false
                _: false
        b := [b"A", b"\n", b"\xFF", b"\x0a"]
        lines: ~I64 := 0
        for byte in b:
            if classify(byte): lines += 1
        escapes := b"\0" == 0 and b"\t" == 9 and b"\\" == 92 and b"\"" == 34
        42 if lines == 2 and b[0] == 65 and b[2] == 255 and escapes and not classify(10) else 0
    ''')
    labels = [f'b"\\x{n:02x}"' for n in range(256)]
    check('match b"*": ' + ', '.join(labels) + ': (byte) => byte')
    check('match b"*": ' + ', '.join(labels[1:] + labels[-1:]) + ': 42',
          error="cover all possible values")
    check('match b"*":\n  ' + ', '.join(labels[1:]) + ': 42\n  b"\\0" if true: 0',
          error="cover all possible values")
    check('match 65: b"A": 42', error="match pattern must have the subject's type")

    # The condition runs once. Skipped operands include both a call and a mutation.
    check("""
        divide := (x: I64) => 1 / x
        n: ~I64 := 40
        answer := if (n = n + 1) >= 41:
            n + 1
        else:
            n = 3
            divide(0)
        answer + n - 41
    """)
    check("""
        sum := (n: I64) =>
            if n <= 0: 0
            else: n + sum(n - 1)
        sum(9) - 3
    """)
    check("""
        choose := (value: I64): I64 =>
            return if value:
                value := value + 2
                if value == 42:
                    value
                else:
                    0
            else:
                5
        choose(40)
    """)
    check("""
        x: ~I64 := 40
        if true: x = x + 1; x = x + 1
        if false:
            x = 0
        x
    """)
    check("""
        struct Port: number: I64
        port := (n: I64): Port =>
            if n != 0: {n}
            else: {}
        fallback := (n: I64): Port =>
            {42} if n == 0 else {n}
        port(0).number + fallback(0).number
    """)
    check("""
        choose := (x: Bool, y: Bool) =>
            1 if x else 42 if y else 0
        cmp: Bool := 2 + 3 * 4 == 14
        choose(3 > 4, cmp)
    """)
    check("""
        struct Flags: active: ~Bool
        flags: ~Flags := {false}
        flags.active = 6 * 7 <= 42
        42 if flags.active else 0
    """)
    check("""
        combine := (a: I64, b: I64) => a * 10 + b
        n: ~I64 := 4
        combine(n, (n = 2) if true else (n = 0))
    """)
    check("""
        n: ~I64 := 4
        before := n == (n = 2)
        0 if before else 40 + n
    """)
    check("10 if 0 else 0", 0)
    check("if -2: 42\nelse: 0")
    check("(1 + 3 * 2 >= 7) == true", 1)
    check("42 if (42 if true else false) == (false or 42) else 0")
    check("1 + 2 < 3", 0)
    check("""
        choose := (x: I64) => x if x else 42
        choose(0)
    """)
    check("""
        struct Answer: value: I64
        find := (n: I64) =>
            if n > 0: find(n - 1)
            else: Answer{42}
        find(2).value
    """)
    check("""
        divides := (n: I64, d: I64): Bool =>
            d != 0 and n % d == 0
        42 if not divides(42, 0) and divides(42, 7) else 0
    """)
    check("0 or 42")
    check("-7 and 42")
    check("(4294967296 or 0) - 4294967254")
    check("42 or 3 and 4")
    check("40 + (not 2 == 1) + (not not 42)")
    check("1 or 5 if false else 42")
    check("42 if true or false and false else 0")
    check("""
        n: ~I64 := 1
        skipped := (n = n + 1) or (n = 99)
        0 and (n = 98)
        taken := (n = n - 2) or (n = n + 40)
        taken + skipped
    """)
    check("""
        either := (a: Bool, b: Bool) => a or b
        struct Flag: value: Bool
        flag := Flag{either(false, not 0)}
        42 if flag.value else 0
    """)
    check("x: I64 := false or 42; x")
    check("""
        gcd := (a: ~I64, b: ~I64): I64 =>
            while b != 0:
                remainder := a % b
                a = b
                b = remainder
            return a
        42 if gcd(126, 84) == 42 and gcd(42, 0) == 42 else 0
    """)
    # Include the final failed test in the count. Its RHS would divide by zero.
    check("""
        underThree := (n: I64): Bool => n < 3
        checks: ~I64 := 0
        hits: ~I64 := 0
        while underThree((checks = checks + 1)) and 42 / (3 - checks):
            hits = hits + 1
        10 * checks + hits + 10
    """)
    check("""
        outer: ~I64 := 2
        total: ~I64 := 0
        while outer:
            inner: ~I64 := 2
            while inner:
                outer := 10
                total = total + outer
                inner = inner - 1
            outer = outer - 1
        total + 2
    """)
    # Read the left operand before a loop in the right operand mutates it.
    check("""
        n: ~I64 := 40
        n + if true:
            while n < 42: n = n + 1
            2
        else: 0
    """)
    check("n: ~I64 := 1\nwhile n: n = 0", 0)
    check("""
        digits := (n: ~I64): I64 =>
            count: ~I64 := 0
            do:
                count = count + 1
                n = n / 10
            while n != 0
            return count
        42 if digits(0) == 1 and digits(420) == 3 else 0
    """)
    # The test sees the current iteration's binding, even when it shadows an outer one.
    warnings = check("""
        more := 0
        trips: ~I64 := 0
        do:
            remaining: ~I64 := 2
            do: trips = trips + 1; remaining = remaining - 1
            while remaining
            more := trips < 4
        # Repeat with a fresh remaining.
        while more
        trips * 10 + more + 2
    """)
    assert "unused local" not in warnings, warnings
    check("""
        bodies: ~I64 := 0
        checks: ~I64 := 0
        do:
            bodies = bodies + 1
            divisor := 3 - bodies
        while (checks = checks + 1) and divisor and 42 / divisor
        10 * bodies + checks + 9
    """)
    check("do: 42\nwhile false", 0)
    # The subject, eligible guards, selected arm, and cleanup each run once, in order.
    check("""
        mark := (trail: ~I64@, n: I64): I64 => trail[0] = trail[0] * 10 + n; return trail[0]
        trail: ~I64 := 0
        value := match mark(&trail, 1):
            2 if mark(&trail, 9): 0
            1 if mark(&trail, 2) == 0: 0
            -1,
            +1 if mark(&trail, 3):
                mark(&trail, 4)
                trail
            _ if mark(&trail, 9): 0
            _: 0
            *: mark(&trail, 5)
        42 if trail == 12345 and value == 1234 else 0
    """)
    # A guard may mutate the original variable. Later patterns and the lambda see the snapshot.
    check("""
        x: ~I64 := 40
        answer := match x:
            40 if (x = 2) == 0: 0
            40:
                (x: I64) => x
            _: () => 0
        answer + x
    """)
    check("""
        choose := (flag: Bool): I64 =>
            match flag:
                false: true
                true: (flag) => 41 if flag else 0
        choose(false) + choose(true)
    """)
    check("""
        struct Pair: x: I64; y: I64
        pair := (n: I64): Pair =>
            match n:
                0: {1, 2}
                _: (v) => {v, 2}
        choose := (p: ~I64@, flag: Bool): I64@ =>
            match flag:
                true: p
                false: 0
        n: ~I64 := 40
        pair(choose(&n, true)@).x + pair(0).y
    """)
    check("""
        recursive := (n: I64) =>
            match n:
                0: () => 0
                _: (v) => 1 + recursive(v - 1)
        choose := (n: I64) =>
            match n:
                -9223372036854775808, 0: (2)
                _: match true:
                    true: recursive(40)
                    false: 0
        choose(-9223372036854775808) + choose(5)
    """)
    check("""
        n: ~I64 := 1
        match n:
            0: unused := 1
            _: n *= 40
            *:
                delta := 2
                n += delta
        n
    """)
    check("""
        bump := (p: ~I64@): I64 => p[0] += 2; return p[0]
        add := (a: I64, b: I64) => a + b
        n: ~I64 := 40
        sum := add(n, match bump(&n): _: 2)
        42 if sum == 42 and n == 42 else 0
    """)
    for source, error in [
        ("match 1: *: 42", "ordinary arm before cleanup"),
        ("match 1:\n  0: 0\n  *: 1", "cover all possible values"),
        ("match false:\n  true: 0\n  false if true: 1", "cover all possible values"),
        ("match 1:\n  _: 0\n  1: 1", "follows an unconditional wildcard"),
        ("match 1:\n  _: 0\n  *: 1\n  *: 2", "cleanup must be the final arm"),
        ("match 1:\n  1: 0\n  *: 1\n  _: 2", "cleanup must be the final arm"),
        ("match 1:\n  true: 1\n  _: 0", "pattern must have the subject's type"),
        ("match true:\n  1: 1\n  _: 0", "pattern must have the subject's type"),
        ("struct S: n: I64\nmatch S{42}: _: 0", "match requires a scalar or variant subject"),
        ("match 1: _: (a, b) => 0", "zero or one parameter"),
        ("match 1: _: (b: Bool) => b", "expected type 'Bool'"),
        ("x := 10\nmatch 1: _: () => x", "unknown name"),
        ("match true: _: (a) => a = false", "requires writable storage"),
        ("match false: _: x := 2", "match arm must end with a value"),
        ("match 1:\n  _: v := 2; v\n  *: v", "unknown name"),
        ("p := match 2: _: (v) => &v\n@p", "address of a local"),
        ("x := match true:\n  true: 42\n  false: false\nx + 1", "expected type 'I64', got 'variant'"),
        ("f := (): I64@ =>\n  x := 2\n  return match false:\n    true: 0\n    false: &x", "address of a local"),
    ]:
        check(source, error=error)
    # Nest a loop in a branch and rebuild the generated code as strict C11.
    (root / "lib.at").write_text("enabled := (n: I64): Bool => n != 0\n")
    check("""
        import lib
        n := 40
        if not n < 0 and lib.enabled(n):
            n: ~I64 := n
            while n < 42:
                do: n = n + 1; again := n < 42
                while again
            n
        else: 1
    """)
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
                    root / "main.c", "-o", root / "strict"], check=True)
    assert subprocess.run([root / "strict"]).returncode == 42

    for source, error in [
        ("else: 4", "unexpected else"),
        ("3 < 2 < 1", "chained comparisons"),
        ("1 == not 0", "expected an expression"),
        ("struct S: x: I64\nnot S{0}", "condition requires a boolean, number, or pointer"),
        ("struct S: x: I64\na := S{0} or S{1}", "condition requires a boolean, number, or pointer"),
        ("0 and unknownName", "unknown name"),
        ("x := 0 or false\nx", "expected type 'I64', got 'variant'"),
        ("if 1\n  2", "expected ':' after if"),
        ("if 1:\n42", "expected an indented if body"),
        ("if 1: 3\nelse:\n42", "expected an indented else body"),
        ("while 1\n  2", "expected ':' after while condition"),
        ("while 1:\n42", "expected an indented while body"),
        ("while 0: inner := 42\ninner", "unknown name"),
        ("n := 1\nwhile n: n = 0", "assignment requires writable storage"),
        ("struct S: n: I64\nwhile S{1}: 42", "condition requires a boolean, number, or pointer"),
        ("x := while false: 42", "expected an expression"),
        ("f := (): I64 =>\n  while false: 42", "use an explicit return"),
        ("v := if true: while false: 42\nelse: 0", "conditional branch must end with a value"),
        ("do 1\nwhile false", "expected ':' after do"),
        ("do:\nwhile false", "expected an indented do body"),
        ("do: 1", "expected trailing 'while' aligned with 'do'"),
        ("do:\n    1\n  while false", "expected trailing 'while' aligned with 'do'"),
        ("do: 1\nwhile", "expected an expression"),
        ("do: 1\nwhile false:", "unexpected ':' after trailing while condition"),
        ("do: local := 0\nwhile local\nlocal", "unknown name"),
        ("do: if true: local := 0\nwhile local", "unknown name"),
        ("struct S: n: I64\ndo: s := S{0}\nwhile s", "condition requires a boolean, number, or pointer"),
        ("f := (): I64 =>\n  do: 42\n  while false", "use an explicit return"),
        ("if 1:\n  2\n   3", "unexpected indentation"),
        ("if 1:\n  x := 3\n  x\nx", "unknown name"),
        ("if 1: x := 3\nelse: x\n0", "unknown name"),
        ("if 1: x := 2; x := 3\n0", "duplicate local name"),
        ("f := (): I64 =>\n  return if 1: x := 1\n  else: 2", "conditional branch must end with a value"),
        ("struct S: a: I64\nif S{1}: 42\nelse: 0", "condition requires a boolean, number, or pointer"),
        ("struct S: a: I64\nS{1} < 4", "expected type 'I64', got 'S'"),
        ("struct S: a: I64\nx := 1 if 1 else S{2}\nx", "expected type 'I64', got 'variant'"),
        ("b: Bool := 42", "expected type 'Bool', got 'I64'"),
        ("struct Bool: b: I64", "structure name already in use"),
        ("pick := (): Bool => b := 1; return b", "expected type 'Bool', got 'I64'"),
    ]:
        check(source, error=error)
