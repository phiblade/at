import ctypes
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent


compiler = Path(sys.argv[1]).resolve()
cc = os.environ.get('CC') or 'cc'
with TemporaryDirectory() as tmp:
    root = Path(tmp)

    def build(source, *options, error=None):
        (root / 'main.at').write_text(dedent(source).strip() + '\n')
        result = subprocess.run([compiler, *options], cwd=root, capture_output=True,
                                text=True, timeout=10)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
        else:
            assert result.returncode == 0, result.stderr
        return result.stderr

    def run(expected=42, stdin=b'', stdout=b'', stderr=b''):
        result = subprocess.run([root / 'main'], cwd=root, input=stdin, capture_output=True, timeout=5)
        assert (result.returncode, result.stdout, result.stderr) == (expected, stdout, stderr), result

    # Bind a native record whose first field is intentionally hidden.
    (root / 'sdk').mkdir()
    (root / 'sdk/device.h').write_text("""
        #include <stddef.h>
        typedef struct Device Device;
        typedef struct { double hidden; int reading; } Packet;
        typedef void (*Visit)(Packet *);
        static inline void dispatch(Visit visit, Packet *packet) { visit(packet); }
        static inline size_t packet_alignment(void) { return _Alignof(Packet); }
        static inline size_t packet_size(void) { return sizeof(Packet); }
        #define PACKET_BYTES (sizeof(Packet))
        #define DYNAMIC_BYTES (packet_size())
        static inline int cleared(const Packet *packet) { return packet->hidden == 0; }
    """)
    (root / 'device.at').write_text(dedent("""
        header "sdk/device.h"
        type Device
        type Packet:
            reading: ~CInt
        alias Visit = (~Packet@): Void
        dispatch := (visit: Visit, packet: ~Packet@): Void
        packet_alignment := (): CSize
        packet_size := (): CSize
        cleared := (packet: Packet@): CInt
    """).lstrip())
    old_include = os.environ.get('CPATH')
    os.environ['CPATH'] = str(root) + (os.pathsep + old_include if old_include else '')
    try:
        build("""
            import device
            increment := (p: ~device.Packet@): Void =>
                for i from 0 to 2: @p.reading += 1
            packet: ~device.Packet := {reading = 39}
            device.dispatch(increment, &packet)
            device.dispatch((p: ~device.Packet@): Void => @p.reading += 1, &packet)
            ok := device.packet_alignment() == CSize(alignof(device.Packet)) and device.packet_size() == CSize(sizeof(device.Packet))
            packet.reading if ok and device.cleared(&packet) else 0
        """)
        run()
        build('import device\np: device.Packet := {3}\n0', error='use field labels')
        build('import device\nalignof(device.Device)', error='complete object type')
        build('x := 3\nalignof(x)', error='alignof requires a type')
        build('header "broken>name.h"\n0', error='expected a native header name')
        # Native values may be macros. Validate even the arguments a pure At
        # helper discards when determining whether a module binding is data.
        (root / 'macros.at').write_text('header "sdk/device.h"\nPACKET_BYTES: CSize\nDYNAMIC_BYTES: CSize\n')
        for macro in ('PACKET_BYTES', 'DYNAMIC_BYTES'):
            (root / 'meta.at').write_text(f'import macros\nignore := (bytes: CSize) => 42\n'
                                          f'answer := ignore(macros.{macro})\n')
            build('import meta\nmeta.answer', error='constant' if macro == 'DYNAMIC_BYTES' else None)
        build('import macros\n42 if macros.DYNAMIC_BYTES == macros.PACKET_BYTES else 0')
        run()
        (root / 'wrong.at').write_text('header "sdk/device.h"\ntype Packet: reading: CFloat\n')
        build('import wrong\n0', error='incompatible native field reading')
        (root / 'wrong.at').write_text('header "sdk/device.h"\npacket_size := (): CDouble\n')
        build('import wrong\n0', error='incompatible C binding for packet_size')
    finally:
        if old_include is None:
            del os.environ['CPATH']
        else:
            os.environ['CPATH'] = old_include

    build("""
        import @cstdlib
        alias Unary = (Int): Int
        absolute: Unary := cstdlib.abs
        absolute(-42)
    """, '--emit-c')
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-O2', 'main.c', '-o', 'main'],
                   cwd=root, check=True)
    run()

    build("""
        import @cstdio as io
        first := io.getchar()
        echo := io.putchar
        echo(first)
        echo(b"!")
        last := io.getchar()
        42 if first == 255 and last < 0 else 0
    """)
    run(stdin=b'\xff', stdout=b'\xff!')

    (root / 'streams').mkdir()
    (root / 'streams/root.at').write_text('import @cstdio: stdin as input\n')
    build(r"""
        import @cstdio as io
        import streams: input as source
        errors := (): ~io.FILE@ => io.stderr
        out: ~io.FILE@ := io.stdout
        byte := io.fgetc(source)
        written := io.fputc(byte, out)
        reported := io.fputs("diagnostic\n", errors())
        42 if written == 255 and reported >= 0 and io.fflush(out) == 0 else 0
    """, '--emit-c')
    run(stdin=b'\xff', stdout=b'\xff', stderr=b'diagnostic\n')

    # C11 permits stdout to expand to an expression, including a function call.
    (root / 'streams.h').write_text('#include <stdio.h>\n'
                                    'static FILE *output(void) { return stderr; }\n'
                                    '#undef stdout\n#define stdout (output())\n')
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-include', 'streams.h',
                    'main.c', '-o', 'main'], cwd=root, check=True)
    run(stdin=b'\xff', stderr=b'\xffdiagnostic\n')

    build("""
        import @cstdlib
        pick := (v: CInt | I64): I64 => v if v is CInt else 0
        flag: Bool | CInt := 2
        42 if pick(cstdlib.abs(-42)) == 42 and pick(42) == 0 and flag is CInt else 0
    """)
    run()
    build("import @cstdlib\nn: I64 := 42\ncstdlib.abs(n)", error="expected type 'CInt'")

    # The host header supplies FILE. Exercise both the typed handle and C's
    # counted, untyped buffers, including NUL and a byte distinct from EOF.
    build(r"""
        import @cstdio as io
        alias Stream = io.FILE
        alias Close = (~Stream@): CInt

        save := (path: CChar@): Bool =>
            out := io.fopen(path, "wb")
            return if out == 0: false
            else:
                n := io.fwrite("A\0", 1, 2, out)
                byte := io.fputc(255, out)
                closed := io.fclose(out)
                n == 2 and byte == 255 and closed == 0

        load := (stream: ~Stream@): Bool =>
            data: ~U8[] := [0, 0, 0, 0]
            n := io.fread(data, 1, 4, stream)
            return n == 3 and data[0] == b"A" and data[1] == 0 and data[2] == 255 and io.feof(stream) != 0 and io.ferror(stream) == 0

        path: ~CChar[] := "猫.bin"
        saved := save(path)
        input := io.fopen(path, "rb")
        ok := if input == 0: false
        else:
            first := io.fgetc(input)
            close: Close := io.fclose
            closed := close(input)
            first == b"A" and closed == 0
        again := io.fopen(path, "rb")
        contents := if again == 0: false
        else:
            read := load(again)
            closed := io.fclose(again)
            read and closed == 0
        42 if saved and ok and contents and io.fopen("missing", "rb") == 0 else 0
    """, '--emit-c')
    run()
    assert (root / '猫.bin').read_bytes() == b'A\0\xff'
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-O2', 'main.c', '-o', 'main'], cwd=root, check=True)
    run()

    build("""
        import @cstdio as io
        matrix: U8[2][3] := [[1, 2, 3], [4, 5, 6]]
        stream := io.fopen("matrix.bin", "wb")
        if stream == 0: 1
        else:
            count := io.fwrite(matrix, 3, 2, stream)
            closed := io.fclose(stream)
            42 if count == 2 and closed == 0 else 0
    """)
    run()
    assert (root / 'matrix.bin').read_bytes() == bytes(range(1, 7))

    build("""
        import @cstdio
        erased := (p: Void@ | Bool) => p is Void@
        specific := (p: Void@ | I64@) => p is I64@
        stream := cstdio.tmpfile()
        x := 42
        tagOK := erased(&x) and specific(&x) and erased([1, 2]) and specific([1, 2])
        42 if stream != 0 and cstdio.fclose(stream) == 0 and tagOK else 0
    """)
    run()

    # Call C through a Void signature, then recover typed access to native buffers.
    (root / 'bridge.at').write_text('alias Bytes = ~U8@\nalias Read = I64@\n')
    build("""
        import bridge
        alias Step = (I64): I64
        invoke := (Step: Step@) => Step@(40)
        recover := (T: Type, raw: Void@) => T@(raw)@
        step: Step := (x: I64) => x + 2
        value: ~I64 := 0
        raw: ~Void@ := &value
        ~I64@(raw)@ = invoke(&step)
        ptr: I64@ := &value
        slot: ~I64~@ := &value
        nested := ~I64~@@(~Void@(&slot))
        indirect := bridge.Read@(Void@(&ptr))
        42 if recover(I64, raw) == 42 and nested@@ == 42 and indirect@@ == 42 and I64@(0) == 0 else 0
    """)
    run()

    build("""
        import bridge
        import @stdlib
        import @string
        import @stdio
        alias Seed = (CUInt): Void
        alias Clear = (~stdio.FILE@): Void
        alias Raw = ~Void@
        alias ReadOnly = Void@

        seedAgain := () => stdlib.srand
        changed := (raw: ~Void@): U8 => p := bridge.Bytes(raw); p[1] = 42; return p[1]
        reset: Seed := seedAgain()
        reset(7)
        first := stdlib.rand()
        stdlib.srand(7)
        repeat := stdlib.rand() == first
        bytes: ~U8[] := [0, 0]
        ptr := bridge.Bytes(string.memset(Raw(bytes), 1, 2))
        stored := changed(ptr)
        value := 42
        read := bridge.Read(ReadOnly(&value))
        clear: Clear := stdio.clearerr
        stream := stdio.tmpfile()
        if stream == 0: 1
        else:
            stdio.fputc(42, stream)
            stdio.rewind(stream)
            clear(stream)
            byte := stdio.fgetc(stream)
            closed := stdio.fclose(stream)
            42 if repeat and bytes[0] == 1 and bytes[1] == stored and read@ == 42 and ptr == &bytes[0] and bridge.Bytes(0) == 0 and byte == 42 and closed == 0 else 0
    """, '--emit-c')
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-O2', 'main.c', '-o', 'main'],
                   cwd=root, check=True)
    run()

    build("""
        import bridge
        alias Raw = Void@
        choose := (flag: Bool): I64 =>
            ptr := if flag: bridge.Read(Raw([42]))
            else: bridge.Read(Raw([1]))
            return ptr@
        choose(true)
    """, '--emit-c')
    run()

    # A linker-provided C function takes an At callable argument and returns
    # void. A second C call returns a void pointer and records its evaluations.
    (root / 'callbacks.c').write_text('void seedWith(void (*seed)(unsigned), unsigned n) { seed(n); }\n'
                                      'void *visit(void *data, int *calls) { ++*calls; return data; }\n')
    subprocess.run([cc, '-std=c11', '-c', 'callbacks.c', '-o', 'callbacks.o'], cwd=root, check=True)
    build("""
        import bridge
        import @stdlib
        alias Seed = (CUInt): Void
        seedWith := (seed: Seed, n: CUInt): Void
        visit := (data: ~Void@, calls: ~CInt@): ~Void@
        calls: ~CInt := 0
        byte: ~U8 := 0
        bridge.Bytes(visit(&byte, &calls))@ = 42
        seedWith(stdlib.srand, 11)
        first := stdlib.rand()
        seedWith(stdlib.srand, 11)
        42 if byte == 42 and calls == 1 and first == stdlib.rand() else 0
    """, '--link-object', 'callbacks.o')
    run()

    # C may call an At adapter which handles its failures before returning.
    seed_api = dedent("""
        struct E: seed: CUInt
        alias Seed = (CUInt): Void
        seedWith := (seed: Seed, n: CUInt): Void
        reject := (n: CUInt): Void throws E => throw E{n}
    """)
    build(seed_api + dedent("""
        import @stdio
        handled := (n: CUInt): Void =>
            reject(n) ?:
                E: (e: E) => stdio.putchar(CInt(e.seed))
        seedWith(handled, 42)
        0
    """), '--link-object', 'callbacks.o')
    run(0, stdout=b'*')
    build(seed_api + 'seedWith(reject, 0)\n0', error='throws contracts differ')

    fallible = 'struct E: x: I64\nalias Action = (): Void throws E\n'
    for declaration in [
        'call := (action: Action): Void',
        'getAction := (): Action',
        'alias Install = (Action): Void\nsetup := (f: Install): Void',
        'struct Entry: next: Entry@; action: Action\nwatch := (e: Entry@): Void',
    ]:
        build(fallible + declaration, error='C callbacks cannot propagate At exceptions')
    build(fallible + 'unchecked := (): Void throws E',
          error='requires a checked C header')
    (root / 'sdk/errors.h').write_text('''
        struct at_exception;
        typedef struct at_exception *(*Checked)(int, int *);
        static struct at_exception *pending;
        static inline int adapter(Checked action, int input) {
            int result = 0;
            pending = action(input, &result);
            return result;
        }
        static inline struct at_exception *take_failure(void) {
            struct at_exception *e = pending;
            pending = NULL;
            return e;
        }
    ''')
    (root / 'errors.at').write_text(dedent('''
        header "sdk/errors.h"
        struct E: input: Int
        alias Action = (Int): Int throws E
        adapter := (action: Action, input: Int): Int
        take_failure := (): Void throws E
    ''').lstrip())
    build('''
        import errors
        twice := (n: Int): Int throws errors.E =>
            if n < 0: throw errors.E{n}
            return n * 2
        errors.adapter(twice, -1)
        seen := (value: Int): Int throws errors.E =>
            errors.take_failure()?
            return value
        first := seen(0) ?: errors.E: (e: errors.E) => e.input
        ok := errors.adapter(twice, 21)
        errors.take_failure()?
        ok if first == -1 else 0
    ''', '--cc-arg', '-I.', '--exception-slots', '1')
    run()
    (root / 'bad.at').write_text('header "sdk/device.h"\n' + fallible +
                                 'type Packet: reading: Action\n')
    build('import bad\n0', '--cc-arg', '-I.', error='incompatible native field reading')
    (root / 'bad.at').write_text('header "sdk/device.h"\n' + fallible +
                                 'packet_size := (): CSize throws E\n')
    build('import bad\n0', '--cc-arg', '-I.', error='incompatible C binding for packet_size')

    for source, diagnostic in [
        ('import @stdlib\nn := stdlib.srand(3)\n42', 'does not produce a value'),
        ('import @stdlib\nvalue := () => stdlib.srand(3)\n42', 'does not produce a value'),
        ('import @stdlib\nseed := () => stdlib.srand\nx := seed()(7)\n42', 'does not produce a value'),
        ('bad := (x: Void) => 0', 'Void requires a pointer or a function result'),
        ('bad := (): Void | I64', 'Void requires a pointer or a function result'),
        ('import bridge\nbad := (p: Void@) => bridge.Bytes(p)', 'requires writable storage'),
        ('bad := (p: Void@) => ~I64@(p)', 'requires writable storage'),
        ('bad := (p: I64@) => U8@(p)', 'void pointer or a pointer to the same object type'),
        ('bad := (p: ~Void@): ~I64@ => v: ~I64@ := p; return v', "expected pointer of type '~I64@'"),
        ('I64@(0, 0)', 'pointer cast requires one positional operand'),
        ('alias Raw = ~Void@\nx := 3\nRaw(&x)', 'requires writable storage'),
        ('import bridge\nx := 1\nbridge.Bytes(&x)', 'void pointer or a pointer to the same object type'),
        ('import bridge\nbridge.Bytes(7)', 'void pointer or a pointer to the same object type'),
        ('import bridge\nimport @stdlib\nbridge.Bytes(stdlib.abs)', 'void pointer or a pointer to the same object type'),
        ('import bridge\nbridge.Bytes()', 'pointer cast requires one positional operand'),
        ('import bridge\nbad := (): ~U8@ => x: ~U8 := 1; raw: ~Void@ := &x; return bridge.Bytes(raw)', 'return the address of a local'),
        ('alias Raw = Void@\nbad := (): Raw => data := [1, 2]; return Raw(data)', 'return a pointer to local array storage'),
    ]:
        build(source, error=diagnostic)

    # Preserve embedded NULs and overlap when moving bytes in native storage.
    build(r"""
        import @cstring as s
        import @cctype as c
        import @cstdlib
        import @cstdio: EOF
        bytes: ~U8[] := [65, 0, 66, 255, 0]
        s.memmove(&bytes[1], bytes, 4)
        copy: ~U8[] := [0, 0, 0, 0, 0]
        s.memcpy(copy, bytes, 5)
        s.memset(copy, 33, 1)
        digit := c.isdigit
        buf: ~CChar[] := "......."
        s.strcpy(buf, "12")
        s.strcat(buf, "3")
        expected: U8[] := [65, 0, 66, 255]
        ok := s.strlen("猫") == 3 and s.strncmp(buf, "1234", 3) == 0 and cstdlib.atoi(buf) == 123
        42 if ok and digit(b"3") != 0 and digit(EOF) == 0 and c.toupper(b"a") == b"A" and copy[0] == 33 and s.memcmp(&copy[1], expected, 4) == 0 else 0
    """)
    run()

    build(r"""
        import @cstdio as io
        import @cstring as s
        import @cerrno
        initial := cerrno.errno
        missing := io.fopen("no-such-input", "rb")
        afterOpen := cerrno.errno
        file := io.fopen("seek.tmp", "w+b")
        if file == 0: 1
        else:
            written := io.fputs("one\ntwo\n", file)
            size := io.ftell(file)
            seek := io.fseek(file, 4, io.SEEK_SET)
            line: ~CChar[] := "......."
            read := io.fgets(line, 8, file) != 0 and s.strcmp(line, "two\n") == 0
            closed := io.fclose(file)
            moved := io.rename("seek.tmp", "seek.done")
            removed := io.remove("seek.done")
            42 if missing == 0 and initial != afterOpen and written >= 0 and size == 8 and seek == 0 and read and closed == 0 and moved == 0 and removed == 0 else 0
    """)
    run()

    # An indirect import must link libm even for a runtime-selected call.
    (root / 'geometry').mkdir()
    (root / 'geometry/root.at').write_text('import @cmath: hypotf, modf\n'
                                            'length := (x: CFloat, y: CFloat) => hypotf(x, y)\n')
    build("""
        import geometry
        split := geometry.modf
        whole: ~CDouble := 0.0
        part := split(42.5, &whole)
        42 if geometry.length(3.0, 4.0) == 5.0 and whole == 42.0 and part == 0.5 else 0
    """, '--emit-c')
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-O2', 'main.c', '-lm', '-o', 'main'],
                   cwd=root, check=True)
    run()

    for source, error in [
        ('import @cstring\ncstring.memset("literal", 0, 1)', 'requires writable storage'),
        ('import @cmath\nwhole: CDouble := 0.0\ncmath.modf(1.0, &whole)', 'requires writable storage'),
        ('import @cerrno\ncerrno.errno = 0\n42', 'assignment requires writable storage'),
        ('type Stream', 'requires a C header binding module'),
        ('import @cstdio\ncstdio.stdin = cstdio.stderr\n42', 'assignment requires writable storage'),
        ('import @cstdio: stdout as out\np := &out', 'address of a C header value'),
        ('import @cstdio\nbad := (s: cstdio.FILE) => 0', 'only be used through pointers'),
        ('import @cstdio\nalias S = cstdio.FILE\nstruct Box: s: S', 'only be used through pointers'),
        ('import @cstdio\nalias F = (): cstdio.FILE', 'only be used through pointers'),
        ('import @cstdio\nalias V = cstdio.FILE | Bool', 'only be used through pointers'),
        ('import @cstdio\ns := cstdio.tmpfile(); @s', 'cannot dereference or index'),
        ('import @cstdio\ns := cstdio.tmpfile(); s[0]', 'cannot dereference or index'),
        ('import @cstdio\ns := cstdio.tmpfile(); s - s', 'requires a known element size'),
        ('import @cstdio\ns: ~cstdio.FILE~@ := 0; s += 1; 0', 'requires a known element size'),
        ('import @cstdio\nn: ~I64 := 1; cstdio.fclose(&n)', "expected pointer of type '~FILE@'"),
        ('import @cstdio\nbad := (s: cstdio.FILE@) => cstdio.fgetc(s)', 'requires writable storage'),
        ('import @cstdio\nbad := (s: ~cstdio.FILE@) => cstdio.fread("no", 1, 2, s)', 'requires writable storage'),
        ('import @cstdio\nbad := (s: ~cstdio.FILE@): CSize => a := [1]; return cstdio.fread(a, 1, 1, s)', 'requires writable storage'),
        ('import @cstdio\nbad := (p: ~Void@) => cstdio.fclose(p)', "expected pointer of type '~FILE@'"),
        ('bad := (p: Void@) => @p', 'cannot dereference or index'),
    ]:
        build(source, error=error)

    (root / 'units.at').write_text('alias Byte = U8\n')
    build("""
        import units
        alias Count = CInt
        enum Codes from 300 to 301:
            Start
        bump := (p: ~I64@): I64 => p@ += 1; return p@
        choose := (v: U8 | I64) => v is U8
        n: ~I64 := 299
        byte := units.Byte(bump(&n))
        cells: I64[U8(258)] := [41, 42]
        42 if byte == 44 and n == 300 and cells[1] == 42 and choose(U8(Start)) and Count(byte) == 44 else 0
    """)
    run()
    build("""
        alias Unary = (I64): I64
        narrow := () => U8(later())
        later := () => -1
        use := (U8: Unary) => U8(300)
        identity := (x: I64) => x
        wide: CULongLong := 18446744073709551615
        42 if use(identity) == 300 and narrow() == 255 and U8(wide) == U8(18446744073709551615) else 0
    """)
    run()
    for source in ('U8()', 'U8(1, 2)', 'U8(..[1])'):
        build(source, error='numeric cast requires one positional operand')
    for operand in ('true', '"text"', '[1]', '(x: I64) => x'):
        build(f'U8({operand})', error='numeric cast requires an integer, ordinal, or floating-point operand')
    build('x: Bool | I64 := 1\nU8(x)', error='numeric cast requires an integer, ordinal, or floating-point operand')
    build('Bool(42)', error='cast destination must be an integer, floating-point, or object pointer type')
    build('x: U8 := 300\nx', error='outside U8 range')

    (root / 'units.at').write_text('alias Scale = F32\n')
    build("""
        import units
        enum Band from 3 to 4: Third
        next := (n: ~I64@): I64 => n@ += 1; return n@
        whole := (n: Double) => CInt(n)
        calls: ~I64 := 0
        scale := units.Scale(next(&calls))
        cells: I64[I64(2.9)] := [40, 2]
        precise := F64(F32(16777217))
        explicitLoss := F64(0xffffffffffffffff)
        result := cells[0] + cells[1] if calls == 1 and scale == 1.0 else 0
        truncates := whole(-42.75) == -42 and U8(-0.9) == 0 and I8(-128.75) == -128 and U8(255.9) == 255
        rounds := precise == 16777216.0 and explicitLoss == 18446744073709551616.0
        42 if result == 42 and truncates and rounds and F64(Third) == 3.0 else 0
    """, '--emit-c')
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-O2', 'main.c', '-o', 'strict'], cwd=root, check=True)
    assert subprocess.run([root / 'strict']).returncode == 42
    build('I64(F32(42))', '--emit-c')
    assert 'F32 requires a 32-bit float' in (root / 'main.c').read_text()
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-c', 'main.c'], cwd=root, check=True)
    build('x: F64 := 1.5\ny: I64 := x\ny', error="expected type 'I64'")
    build('side := () => 1\na: I64[I64(F64(if true: side(); 2\nelse: 0))] := [1, 2]\n42',
          error='array length must be a compile-time integer')
    for kind, value in [('I8', '128.0'), ('U8', '-1.0'), ('I64', '9223372036854775808.0'),
                        ('U64', '18446744073709551615.0'), ('CUInt', '-3.5'),
                        ('I64', '0.0 / 0.0'), ('CSize', '1.0 / 0.0'),
                        ('I8', 'F32(127.9999999)'), ('I8', '128.0 if true else 0.0')]:
        build(f'x := {value}\ny := {kind}(x)\n42', error='float-to-integer cast outside')
    build('lo := I64(-9223372036854775808.0)\nhi := U64(18446744073709549568.0)\n42 if lo == -9223372036854775808 and hi == 18446744073709549568 else 0')
    run()

    # The compiler running the generated program determines native int width.
    int_bits = ctypes.sizeof(ctypes.c_int) * 8
    build(f'x := CInt({1 << (int_bits - 1)}.0)\n42', error='float-to-integer cast outside CInt range')
    build(f"n: ~CInt := -1; n <<= {int_bits}; 42", error="shift count must be")
    build(f"CUInt(1) >> {int_bits}", error="shift count must be")
    build("n := CUInt(-1); x: ~U8 := 1; x <<= n", error="shift count must be")
    build("42 if (CInt(-3) << 1) == -6 and (CUInt(3) >> 1) == 1 else 0")
    run()
    if int_bits < 64:
        limit = (1 << (int_bits - 1)) - 1
        build(f"import @cstdlib\nn := cstdlib.abs({limit})\n42 if n + 1 == {limit + 1} else 0")
        run()
        for kind in ('CInt', 'CInt | Bool'):
            build(f'n: {kind} := {limit + 1}\n42', error='literal outside target CInt range')

    # Type-check the generated prototype against C at every pointer layer.
    prototype = 'int redirect(const int *const *r, int *const *w, const int **dst, int **out)'
    (root / 'slots.h').write_text(prototype + ';\n')
    (root / 'slots.c').write_text(prototype + ' { *dst = *r; *out = *w; **out = 21; return **dst; }\n')
    subprocess.run([cc, '-std=c11', '-c', 'slots.c', '-o', 'slots.o'], cwd=root, check=True)
    build("""
        redirect := (r: CInt@@, w: ~CInt@@, dst: CInt~@@, out: ~CInt~@@): CInt
        x: CInt := 21; y: ~CInt := 0
        r := &x; w := &y
        dst: CInt~@ := 0; out: ~CInt~@ := 0
        got := redirect(&r, &w, &dst, &out)
        got + y if dst == &x and out == &y else 0
    """, '--link-object', 'slots.o', '--emit-c')
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-include', 'slots.h',
                    'main.c', 'slots.o', '-o', 'main'], cwd=root, check=True)
    run()

    # Supply two native translation units. The caller uses read-only byte storage.
    (root / 'checksum.c').write_text(dedent("""
        #include <stdint.h>
        int64_t checksum(const uint8_t *data, int64_t count) {
            int64_t sum = 0;
            for (int64_t i = 0; i < count; ++i) sum += data[i];
            return sum;
        }
    """))
    (root / 'extra.c').write_text('int extra(void) { return 2; }\n')
    for source, obj in [('checksum.c', 'native checksum.o'), ('extra.c', '-extra.o')]:
        subprocess.run([cc, '-std=c11', '-c', source, '-o', obj], cwd=root, check=True)
    (root / 'native.at').write_text('checksum := (data: U8@, count: I64): I64\n')
    program = """
        import native
        extra := (): CInt
        unused := (): U8@
        bytes: U8[] := [19, 21]
        sum := native.checksum
        sum(bytes, 2) + extra()
    """
    link = ['--link-object', 'native checksum.o', '--link-object', '-extra.o']
    build(program, *link)
    run()
    build(program, '--link-object', '-extra.o', error='checksum')
    run()  # A failed link preserves the previous executable.
    os.link(root / 'native checksum.o', root / 'same-object')
    build(program, *link, '-o', 'same-object', error='would overwrite link input')

    build('value := ()', error="expected '=>' before function body")
    build('value := (): I64 =>', error='expected')

    # Each C prototype must agree with At's generated declaration, even when
    # distinct C types have the same width and calling convention.
    scalars = [
        ('Bool', 'CBool', '_Bool', 'true'),
        ('Char', 'CChar', 'char', '42'),
        ('SChar', 'CSChar', 'signed char', '-42'), ('UChar', 'CUChar', 'unsigned char', '255'),
        ('Short', 'CShort', 'short', '-42'), ('UShort', 'CUShort', 'unsigned short', '42'),
        ('Int', 'CInt', 'int', '-42'), ('UInt', 'CUInt', 'unsigned int', '42'),
        ('Long', 'CLong', 'long', '-42'), ('ULong', 'CULong', 'unsigned long', '42'),
        ('LongLong', 'CLongLong', 'long long', '-42'),
        ('ULongLong', 'CULongLong', 'unsigned long long', '18446744073709551615'),
        ('CSize', 'CSize', 'size_t', '42'), ('CPtrDiff', 'CPtrDiff', 'ptrdiff_t', '-42'),
        ('I8', 'I8', 'int8_t', '-128'), ('I16', 'I16', 'int16_t', '-32768'),
        ('I32', 'I32', 'int32_t', '-2147483648'), ('U16', 'U16', 'uint16_t', '65535'),
        ('U32', 'U32', 'uint32_t', '4294967295'), ('U64', 'U64', 'uint64_t', '18446744073709551615'),
        ('Float', 'CFloat', 'float', '1.25'), ('Double', 'CDouble', 'double', '-4.25'),
    ]
    header = ['#include <stddef.h>', '#include <stdint.h>']
    definitions = ['#include "scalars.h"']
    declarations, checks = [], []
    for at_name, abi, c_type, literal in scalars:
        name = 'echo' + at_name
        header.append(f'{c_type} {name}({c_type} x);')
        definitions.append(f'{c_type} {name}({c_type} x) {{ return x; }}')
        declarations.extend([f'{name} := (x: {abi}): {abi}',
                             f'alias Callback{at_name} = ({at_name}): {at_name}'])
        checks.extend([f'f{at_name}: Callback{at_name} := {name}',
                       f'x{at_name}: {at_name} := {literal}',
                       f'y{at_name}: {abi} := f{at_name}(x{at_name})'])
        if at_name not in ('Bool', 'Float', 'Double'):
            # Compare out-of-range signed casts and unsigned wrapping with this target's C.
            header.append(f'{c_type} cast{at_name}(unsigned long long x);')
            definitions.append(f'{c_type} cast{at_name}(unsigned long long x) {{ return ({c_type})x; }}')
            declarations.append(f'cast{at_name} := (x: CULongLong): {abi}')
    result = ' and '.join(f'x{t} == y{t}' for t, _, _, _ in scalars)
    result += ' and U8(yU64) == 255'
    checks.append('wide: CULongLong := 18446744073709551615')
    for at_name, abi, _, _ in scalars:
        if at_name not in ('Bool', 'Float', 'Double'):
            result += f' and {at_name}(wide) == cast{at_name}(wide) and {abi}(-1) == {at_name}(-1)'
    (root / 'scalars.h').write_text('\n'.join(header))
    (root / 'scalars.c').write_text('\n'.join(definitions))
    subprocess.run([cc, '-std=c11', '-c', 'scalars.c', '-o', 'scalars.o'], cwd=root, check=True)
    build('\n'.join(declarations + checks + ['42 if ' + result + ' else 0']), '--emit-c', '--link-object', 'scalars.o')
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-include', 'scalars.h', 'main.c',
                    'scalars.o', '-o', 'main'], cwd=root, check=True)
    run()

    build("""
        tag := (x: U32 | CUInt) =>
            match x:
                U32: 1
                CUInt: 2
        matchMax := () =>
            match maximum():
                18446744073709551615: (n) => n + 1 == 0
                _: false
        maximum := () => U64(-1)
        widen := (x: U16): I32 => x
        consume := (x: I32 | Bool): I32 => x + 1 if x is I32 else 0
        struct Frame: sequence: U32; delta: I16
        seq: ~U32 := 4294967295
        seq += 1
        frame := Frame{seq, -2}
        lengths: U16[] := [65535, 42]
        p: U16@ := lengths
        count := U16(65535) + 3
        data: I16[count] := [-32768, 32767]
        total: U64 := 18446744073709551615 + 1
        tags := tag(frame.sequence) == 1 and tag(CUInt(0)) == 2
        fields := seq == 0 and frame.delta == -2 and widen(p[0]) == 65535
        42 if tags and fields and consume(I16(41)) == 42 and data[1] == 32767 and total == 0 and matchMax() else 0
    """)
    run()
    for bits in (8, 16, 32):
        for value in (-(2 ** (bits - 1)) - 1, 2 ** (bits - 1)):
            build(f'n: I{bits} := {value}\n42', error=f'outside I{bits} range')
    for bits in (16, 32, 64):
        build(f'n: U{bits} := -1\n42', error=f'outside U{bits} range')
        if bits < 64:
            build(f'n: U{bits} := {2 ** bits}\n42', error=f'outside U{bits} range')
    build('x: U64 := 1\ny: I64 := x\ny', error="expected type 'I64'")
    build('x: I8 := 1\ny: U32 := x\ny', error="expected type 'U32'")
    build('x: U16 := 1\ny: U8 := x\ny', error="expected type 'U8'")
    labels = ', '.join(str(n) for n in range(-128, 127))
    build(f'covered := (x: I8) => match x: {labels}, 127: 42\ncovered(-128)')
    run()
    build(f'missing := (x: I8) => match x: {labels}, -128: 42', error='must cover all possible values')

    build("""
        sum := (x: Int, y: CInt): Int => x + y
        half := (x: Float): CFloat => x / 2
        add := (x: CDouble, y: Float): Double => x + y
        take := (v: CShort | Double): Bool =>
            match v:
                Short: (n) => n == -5
                CDouble: (n) => n == 42.5
        big: ULongLong := 18446744073709551615
        n: Short := -5
        f: Float := 1.5
        total := add(41.75, half(f))
        42 if sum(20, 22) == 42 and big + 1 == 0 and take(n) and take(total) else 0
    """)
    run()
    build("""
        asLong := (x: Short): CLong => x
        isMax := (v: Bool | ULongLong) => v == 18446744073709551615 if v is CULongLong else false
        n: F32 := 1.25
        d := 2.5
        42 if d is F64 and n * 2 == d and asLong(-5) == -5 and isMax(18446744073709551615) else 0
    """)
    run()
    build('x: LongLong := -1\ny: ULongLong := x\n42', error='does not fit CULongLong')
    build('n: UChar := -1\n42', error='outside target CUChar range')
    build('n: UShort := 18446744073709551615\n42', error='outside target CUShort range')
    if ctypes.sizeof(ctypes.c_float) == 4:
        build('n: Float := 16777217\n42', error='cannot be represented exactly')
    build('wrong := (n: Int | CInt) => 42', error='duplicate')
    build('x: c.Int := 42\nx', error='unknown import namespace')

    bindings = root / 'fixtures'
    bindings.mkdir()
    (bindings / 'cstring.at').write_text('header "string.h"\nstrlen := (s: ~CChar@): CSize\n')
    build('import fixtures.cstring\n42', error='incompatible C binding for strlen')
    # Even unused opaque declarations must name real typedefs in the header.
    (bindings / 'cstdio.at').write_text('header "stdio.h"\ntype MissingNativeType\n')
    err = build('import fixtures.cstdio\n42', error='MissingNativeType')
    assert 'cstdio.at:2' in err, err
    (bindings / 'cstdio.at').write_text('header "stdio.h"\ntype FILE\nfopen := (path: U8@, mode: CChar@): ~FILE@\n')
    build('import fixtures.cstdio\n42', error='incompatible C binding for fopen')
    (bindings / 'cstdio.at').write_text('header "stdio.h"\nstdout: CInt\n')
    err = build('import fixtures.cstdio\n42', error='incompatible C binding for stdout')
    assert 'cstdio.at:2' in err, err

    # Explicitly qualified binding files also get their native header checks.
    (bindings / 'cstdlib.at').write_text('header "stdlib.h"\nabs := (value: CInt): Bool\n')
    err = build('import fixtures.cstdlib\ncstdlib.abs(-42)', error='incompatible C binding for abs')
    assert 'cstdlib.at:2' in err, err
    if int_bits != 64:
        (bindings / 'cstdlib.at').write_text('header "stdlib.h"\nabs := (value: CInt): I64\n')
        build('import fixtures.cstdlib\ncstdlib.abs(-42)', error='incompatible C binding for abs')
    (bindings / 'cstdlib.at').write_text('header "stdlib.h"\nmissingFromStdlib := (): CInt\n')
    build('import fixtures.cstdlib\n42', error='missingFromStdlib')
