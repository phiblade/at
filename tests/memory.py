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
        result = subprocess.run([at, "--emit-c"], cwd=root, env=env, capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
        else:
            assert result.returncode == 0, result.stderr
            run = subprocess.run([root / "main"], cwd=root, timeout=5)
            assert run.returncode == expected, (source, run.returncode)

    (root / "geometry.at").write_text("struct Point: x: I64; y: ~I64\nalias Number = I64\n")
    # Former built-in names now have ordinary name resolution.
    check("""
        alloc := (count: I64): I64 => count + 1
        free := (value: I64): I64 => value * 2
        free(alloc(20))
    """)

    check("""
        import * as stdlib from "stdlib"
        struct Pair: marker: ~U8; value: ~I64
        run := (): I64 =>
            calls: ~I64 := 0
            data := stdlib.alloc<Pair>(calls += 2)
            if data == 0:
                return 1
            data[0].marker = 17
            data[1].value = 25
            result := I64(data[0].marker) + data[1].value
            stdlib.free(data)
            return result if calls == 2 else 0
        run()
    """)
    check("""
        import * as cstdlib from "cstdlib"
        run := (): I64 =>
            zero := cstdlib.alloc<U8>(0)
            negative := cstdlib.alloc<I64>(-1)
            overflow := cstdlib.alloc<I64>(2305843009213693953)
            if zero != 0 or negative != 0 or overflow != 0:
                return 1
            p := cstdlib.alloc<I64>(1)
            if p == 0:
                return 2
            @p = 42
            q := realloc(p, 2)
            if q == 0:
                cstdlib.free(p)
                return 3
            value := q[0]
            cstdlib.free(q)
            return value
        run()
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
        $stdlib.free(smaller)
        total if ok else 0
    """)
    check("""
        redirect := (slot: ~I64~@@, other: ~I64@, calls: ~I64@): I64 =>
            @slot = other
            @calls += 1
            return 2
        counted := (p: ~I64@, calls: ~I64@): ~I64@ => @calls += 1; return p
        calls: ~I64 := 0
        first: ~I64~@ := ~I64@($stdlib.malloc(CSize(sizeof(I64))))
        other := ~I64@($stdlib.malloc(CSize(sizeof(I64))))
        @first = 40
        @other = 2
        resized := realloc(first, redirect(&first, other, &calls))
        again := realloc(counted(resized, &calls), calls *= 2)
        ok := calls == 4 and first == other
        answer := @again + @first
        $stdlib.free(again)
        $stdlib.free(other)
        answer if ok else 0
    """)
    check("""
        missing := (): ~I64@
        n: ~I64 := 0
        bytes := sizeof(realloc(missing(), n += 1))
        42 if bytes == sizeof(I64@) and n == 0 else 0
    """)

    class Padded(ctypes.Structure):
        _fields_ = [("marker", ctypes.c_uint8), ("value", ctypes.c_int64)]

    check("""
        import geometry
        struct Padded: marker: U8; value: I64
        alias Callback = (I64): Bool
        missing := (): U8
        x: ~I64 := 0
        p: I64@ := 0
        data := [[1, 2, 3], [4, 5, 6]]
        bytes: U8[sizeof(geometry.Number)] := "1234567"
        small := sizeof(missing()) + sizeof(x += 1) + sizeof(@p)
        same := sizeof(Callback) == sizeof((i: I64) => missing())
        ok := sizeof(data) == sizeof(I64[2][3]) and sizeof(data[0]) == 24 and sizeof(bytes) == 8
        42 if same and ok and x == 0 and small == 17 and sizeof(~I64@@) == POINTER and sizeof(Padded) == PADDED else 0
    """.replace("POINTER", str(ctypes.sizeof(ctypes.c_void_p))).replace("PADDED", str(ctypes.sizeof(Padded))))

    (root / "startup.at").write_text("bytes := sizeof(read())\nread := () => later\nlater := 42\n")
    check("import startup\n42 if startup.bytes == 8 else 0")
    check("""
        alias Number = I64
        sizeOfLocal := (Number: U8) => sizeof(Number)
        41 + sizeOfLocal(0)
    """)

    # Invalid counts must bypass libc (especially zero). A real resize failure keeps the old block live.
    check("""
        p := ~I64@($stdlib.malloc(CSize(sizeof(I64))))
        @p = 42
        zero := realloc(p, 0) == 0
        negative := realloc(p, -1) == 0
        overflow := realloc(p, 2305843009213693953) == 0
        wide := realloc(p, 18446744073709551615) == 0
        resized := realloc(p, 4)
        answer: ~I64 := 0
        if resized == 0:
            answer = @p - 25
            $stdlib.free(p)
        else:
            answer = @resized
            $stdlib.free(resized)
        answer if zero and negative and overflow and wide else 0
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
        ("alloc(I64)", "unknown function"),
        ("free(0)", "unknown function"),
        ("sizeof($cstdio.FILE)", "complete object type"),
        ("sizeof(unknown)", "unknown name"),
        ("p: ~I64@ := 0; realloc(p)", "element count"),
        ("p: ~I64@ := 0; realloc(p, 2, 3)", "expected ')'"),
        ("realloc(0, 2)", "pointer to a complete object type"),
        ("realloc([1, 2], 3)", "pointer to a complete object type"),
        ("f := (): I64 => 42\nrealloc(f, 3)", "pointer to a complete object type"),
        ("p: ~Void@ := 0; realloc(p, 2)", "pointer to a complete object type"),
        ("p := $cstdio.tmpfile(); realloc(p, 2)", "pointer to a complete object type"),
        ("p: ~I64@ := 0; realloc(p, true)", "allocation count must be an integer"),
        ("p: I64@ := 0; grown := realloc(p, 2); grown@ = 8", "requires writable storage"),
    ]:
        check(source, error=message)
