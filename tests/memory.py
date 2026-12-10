from package_fixtures import package_args, public_fixture
import ctypes
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent


at = Path(sys.argv[1]).resolve()
cc = os.environ.get("CC") or "cc"
with TemporaryDirectory() as temp:
    root = Path(temp)

    def check(source, expected=42, error=None):
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, *package_args(root), "--emit-c"], cwd=root, env=env, capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
        else:
            assert result.returncode == 0, result.stderr
            run = subprocess.run([root / "main"], cwd=root, timeout=5)
            assert run.returncode == expected, (source, run.returncode)

    public_fixture(root, "geometry", "struct Point: x: I64; y: ~I64\ntype Number = I64\n")
    check("""
        import geometry as g
        make := () => alloc(g.Point{x = 40, y = 1})
        p := make()
        @p.y += 1
        count: ~U64 := 1
        slots := alloc(g.Number, count += 1)
        slot := alloc(I64)
        @slot = @p.x
        slots[0] = @slot
        slots[1] = @p.y
        result := slots[0] + slots[1] if count == 2 else 0
        free(p)
        free(slots)
        free(slot)
        result
    """)
    check("""
        make := () => alloc(value())
        value := () => 41
        p := make()
        slot := alloc(~I64@)
        @slot = p
        slot@@ += 1
        v := @p
        free(slot)
        free(p)
        v
    """)
    check("""
        bump := (x: ~I64@): I64 => @x += 1; @x
        x: ~I64 := 40
        p := alloc(bump(&x))
        q := alloc(bump(&x))
        ok := @p == 41 and @q == 42 and x == 42
        free(p)
        free(q)
        42 if ok
    """)
    check("p := alloc(I64); free(p)", expected=0)
    check("free(0)", expected=0)
    check("""
        large := (n: U64) => alloc(I64, n)
        signed := (n: I64) => alloc(U8, n)
        wrapsToEight: U64 := 2305843009213693953
        42 if large(wrapsToEight) == 0 and large(U64(-1)) == 0 and signed(-1) == 0 and signed(0) == 0
    """)

    check("""
        struct Pair: marker: ~U8; value: ~I64
        grow := (p: ~Pair@) => realloc(p, 5)
        p: ~Pair@ := 0
        two := realloc(p, 2)
        two[0].marker = 3
        two[0].value = 11
        two[1].marker = 5
        two[1].value = 23
        five := grow(two)
        five[4].value = 42
        ok := five[4].value == 42
        smaller := realloc(five, 2)
        total := smaller[0].marker + smaller[0].value + smaller[1].marker + smaller[1].value
        free(smaller)
        total if ok
    """)
    check("""
        p: I64@ := alloc(42)
        same := realloc(p, 1)
        answer := @same
        free(same)
        answer
    """)
    check("""
        resize := () => realloc(make(), 2)
        make := () => alloc(40)
        data := resize()
        slots := alloc(data)
        more := realloc(slots, 3)
        more[0]@ += 2
        value := @data
        free(more)
        free(data)
        value
    """)
    check("""
        redirect := (slot: ~I64~@@, other: ~I64@, calls: ~I64@): I64 =>
            @slot = other
            @calls += 1
            2
        counted := (p: ~I64@, calls: ~I64@): ~I64@ => @calls += 1; p
        calls: ~I64 := 0
        first: ~I64~@ := alloc(40)
        other := alloc(2)
        resized := realloc(first, redirect(&first, other, &calls))
        again := realloc(counted(resized, &calls), calls *= 2)
        ok := calls == 4 and first == other
        answer := @again + @first
        free(again)
        free(other)
        answer if ok
    """)
    check("""
        missing := (): ~I64@
        n: ~I64 := 0
        bytes := sizeof(realloc(missing(), n += 1))
        42 if bytes == sizeof(I64@) and n == 0
    """)

    class Padded(ctypes.Structure):
        _fields_ = [("marker", ctypes.c_uint8), ("value", ctypes.c_int64)]

    check("""
        import geometry
        struct Padded: marker: U8; value: I64
        type Callback = (I64): Bool
        missing := (): U8
        x: ~I64 := 0
        p: I64@ := 0
        data := [[1, 2, 3], [4, 5, 6]]
        bytes: U8[sizeof(geometry.Number)] := "1234567"
        small := sizeof(missing()) + sizeof(x += 1) + sizeof(@p)
        same := sizeof(Callback) == sizeof((i: I64) => missing())
        ok := sizeof(data) == sizeof(I64[2][3]) and sizeof(data[0]) == 24 and sizeof(bytes) == 8
        42 if same and ok and x == 0 and small == 17 and sizeof(~I64@@) == POINTER and sizeof(Padded) == PADDED
    """.replace("POINTER", str(ctypes.sizeof(ctypes.c_void_p))).replace("PADDED", str(ctypes.sizeof(Padded))))

    public_fixture(root, "startup", "bytes := sizeof(read())\nread := () => later\nlater := 42\n")
    check("import startup\n42 if startup.bytes == 8")
    check("""
        type Number = I64
        sizeOfLocal := (Number: U8) => sizeof(Number)
        copyLocal := (Number: U8) => alloc(Number)
        p := copyLocal(41)
        result := @p + sizeOfLocal(0)
        free(p)
        result
    """)

    # Force allocator failure. An initializer still runs once, and its value is never stored through null.
    check("""
        bump := (p: ~I64@): I64 => @p += 1; @p
        n: ~I64 := 0
        p := alloc(bump(&n))
        live := p != 0
        free(p)
        if n != 1: 99
        else: 42 if live else 17
    """)
    (root / "failure.c").write_text("#include <stddef.h>\nvoid *fail_alloc(size_t n) { (void)n; return NULL; }\n")
    subprocess.run([cc, "-std=c11", "-pedantic-errors", "-Dmalloc=fail_alloc",
                    "main.c", "failure.c", "-o", "failure"], cwd=root, check=True)
    assert subprocess.run([root / "failure"], cwd=root, timeout=5).returncode == 17

    # Invalid counts must bypass libc (especially zero). A real resize failure keeps the old block live.
    check("""
        p := alloc(42)
        zero := realloc(p, 0) == 0
        negative := realloc(p, -1) == 0
        overflow := realloc(p, 2305843009213693953) == 0
        wide := realloc(p, 18446744073709551615) == 0
        resized := realloc(p, 4)
        answer: ~I64 := 0
        if resized == 0:
            answer = @p - 25
            free(p)
        else:
            answer = @resized
            free(resized)
        answer if zero and negative and overflow and wide
    """)
    (root / "failure.c").write_text(dedent("""
        #include <stdint.h>
        #include <stdlib.h>
        void *fail_resize(void *base, size_t size) {
            if (!base || size != 4 * sizeof(int64_t)) abort();
            return NULL;
        }
    """))
    subprocess.run([cc, "-std=c11", "-pedantic-errors", "-Drealloc=fail_resize",
                    "main.c", "failure.c", "-o", "failure"], cwd=root, check=True)
    assert subprocess.run([root / "failure"], cwd=root, timeout=5).returncode == 17

    for source, message in [
        ("alloc()", "expected an expression"),
        ("free(0, 0)", "expected ')'"),
        ("p := alloc(42, 3)", "counted allocation requires a type"),
        ("p := alloc(I64, 1.5)", "allocation count must be an integer"),
        ("p := alloc(Void)", "complete object type"),
        ("import cstdio\nsizeof(cstdio.FILE)", "complete object type"),
        ("sizeof(unknown)", "unknown name"),
        ("free(42)", "object pointer"),
        ("free([1, 2])", "object pointer"),
        ("x := free(0)", "does not produce a value"),
        ("p := alloc(1); realloc(p)", "element count"),
        ("p := alloc(1); realloc(p, 2, 3)", "expected ')'"),
        ("realloc(0, 2)", "pointer to a complete object type"),
        ("realloc([1, 2], 3)", "pointer to a complete object type"),
        ("f := (): I64 => 42\nrealloc(f, 3)", "pointer to a complete object type"),
        ("p: ~Void@ := 0; realloc(p, 2)", "pointer to a complete object type"),
        ("import cstdio\np := cstdio.tmpfile(); realloc(p, 2)", "pointer to a complete object type"),
        ("p := alloc(1); realloc(p, true)", "allocation count must be an integer"),
        ("p: I64@ := alloc(1); grown := realloc(p, 2); grown@ = 8", "requires writable storage"),
        ("f := (): I64@ => x := 1; p := alloc(&x); q := realloc(p, 2); @q", "return the address of a local"),
        ("f := (): I64@ => x := 1; p := alloc(&x); q := @p; free(p); q", "return the address of a local"),
        ("struct S: n: I64\np := alloc(S{1}); @p.n = 3", "requires writable storage"),
    ]:
        check(source, error=message)
