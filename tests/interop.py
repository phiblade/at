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

    def run(expected=42, stdin=b'', stdout=b''):
        result = subprocess.run([root / 'main'], input=stdin, capture_output=True, timeout=5)
        assert (result.returncode, result.stdout) == (expected, stdout), result

    build("""
        import cstdlib
        type Unary = (Int) => Int
        absolute: Unary := cstdlib.abs
        absolute(-42)
    """, '--emit-c')
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-O2', 'main.c', '-o', 'main'],
                   cwd=root, check=True)
    run()

    build("""
        import cstdio as io
        first := io.getchar()
        echo := io.putchar
        echo(first)
        echo(b"!")
        last := io.getchar()
        42 if first == 255 and last < 0
    """)
    run(stdin=b'\xff', stdout=b'\xff!')

    build("""
        import cstdlib
        function pick(v: CInt | I64) => I64: v if v is CInt else 0
        flag: Bool | CInt := 2
        42 if pick(cstdlib.abs(-42)) == 42 and pick(42) == 0 and flag is CInt
    """)
    run()
    build("import cstdlib\nn: I64 := 42\ncstdlib.abs(n)", error="expected type 'CInt'")

    (root / 'units.at').write_text('type Byte = U8\n')
    build("""
        import units
        type Count = CInt
        range Codes from 300 to 301:
            Start
        function bump(p: ~I64@): p@ += 1
        function choose(v: U8 | I64): v is U8
        n: ~I64 := 299
        byte := units.Byte(bump(&n))
        cells: I64[U8(258)] := [41, 42]
        42 if byte == 44 and n == 300 and cells[1] == 42 and choose(U8(Start)) and Count(byte) == 44
    """)
    run()
    build("""
        type Unary = (I64) => I64
        function narrow(): U8(later())
        function later(): -1
        function use(U8: Unary): U8(300)
        identity := (x: I64) => x
        wide: CULongLong := 18446744073709551615
        42 if use(identity) == 300 and narrow() == 255 and U8(wide) == U8(18446744073709551615)
    """)
    run()
    for source in ('U8()', 'U8(1, 2)', 'U8(..[1])'):
        build(source, error='integer cast requires one positional operand')
    for operand in ('1.5', 'true', '"text"', '[1]', '(x: I64) => x'):
        build(f'U8({operand})', error='integer cast requires an integer operand')
    build('x: Bool | I64 := 1\nU8(x)', error='integer cast requires an integer operand')
    build('F64(42)', error='cast destination must be an integer type')
    build('x: U8 := 300\nx', error='outside U8 range')

    # The compiler running the generated program determines native int width.
    int_bits = ctypes.sizeof(ctypes.c_int) * 8
    build(f"n: ~CInt := -1; n <<= {int_bits}; 42", error="shift count must be")
    build(f"CUInt(1) >> {int_bits}", error="shift count must be")
    build("n := CUInt(-1); x: ~U8 := 1; x <<= n", error="shift count must be")
    build("42 if (CInt(-3) << 1) == -6 and (CUInt(3) >> 1) == 1")
    run()
    if int_bits < 64:
        limit = (1 << (int_bits - 1)) - 1
        build(f"import cstdlib\nn := cstdlib.abs({limit})\n42 if n + 1 == {limit + 1}")
        run()
        for kind in ('CInt', 'CInt | Bool'):
            build(f'n: {kind} := {limit + 1}\n42', error='literal outside target CInt range')

    # Type-check the generated prototype against C at every pointer layer.
    prototype = 'int redirect(const int *const *r, int *const *w, const int **dst, int **out)'
    (root / 'slots.h').write_text(prototype + ';\n')
    (root / 'slots.c').write_text(prototype + ' { *dst = *r; *out = *w; **out = 21; return **dst; }\n')
    subprocess.run([cc, '-std=c11', '-c', 'slots.c', '-o', 'slots.o'], cwd=root, check=True)
    build("""
        function redirect(r: CInt@@, w: ~CInt@@, dst: CInt~@@, out: ~CInt~@@) => CInt
        x: CInt := 21; y: ~CInt := 0
        r := &x; w := &y
        dst: CInt~@ := 0; out: ~CInt~@ := 0
        got := redirect(&r, &w, &dst, &out)
        got + y if dst == &x and out == &y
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
    (root / 'native.at').write_text('function checksum(data: U8@, count: I64) => I64\n')
    program = """
        import native
        function extra() => CInt
        function unused() => U8@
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

    build('function value()', error="expected ':' or '=>'")
    build('function value() => I64:', error='expected')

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
        declarations.extend([f'function {name}(x: {abi}) => {abi}',
                             f'type Callback{at_name} = ({at_name}) => {at_name}'])
        checks.extend([f'f{at_name}: Callback{at_name} := {name}',
                       f'x{at_name}: {at_name} := {literal}',
                       f'y{at_name}: {abi} := f{at_name}(x{at_name})'])
        if at_name not in ('Bool', 'Float', 'Double'):
            # Compare out-of-range signed casts and unsigned wrapping with this target's C.
            header.append(f'{c_type} cast{at_name}(unsigned long long x);')
            definitions.append(f'{c_type} cast{at_name}(unsigned long long x) {{ return ({c_type})x; }}')
            declarations.append(f'function cast{at_name}(x: CULongLong) => {abi}')
    result = ' and '.join(f'x{t} == y{t}' for t, _, _, _ in scalars)
    result += ' and U8(yU64) == 255'
    checks.append('wide: CULongLong := 18446744073709551615')
    for at_name, abi, _, _ in scalars:
        if at_name not in ('Bool', 'Float', 'Double'):
            result += f' and {at_name}(wide) == cast{at_name}(wide) and {abi}(-1) == {at_name}(-1)'
    (root / 'scalars.h').write_text('\n'.join(header))
    (root / 'scalars.c').write_text('\n'.join(definitions))
    subprocess.run([cc, '-std=c11', '-c', 'scalars.c', '-o', 'scalars.o'], cwd=root, check=True)
    build('\n'.join(declarations + checks + ['42 if ' + result]), '--emit-c', '--link-object', 'scalars.o')
    run()
    subprocess.run([cc, '-std=c11', '-pedantic-errors', '-include', 'scalars.h', 'main.c',
                    'scalars.o', '-o', 'main'], cwd=root, check=True)
    run()

    build("""
        function tag(x: U32 | CUInt):
            match x:
                U32: 1
                CUInt: 2
        function matchMax():
            match maximum():
                18446744073709551615: (n) => n + 1 == 0
                _: false
        function maximum(): U64(-1)
        function widen(x: U16) => I32: x
        function consume(x: I32 | Bool) => I32: x + 1 if x is I32 else 0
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
        42 if tags and fields and consume(I16(41)) == 42 and data[1] == 32767 and total == 0 and matchMax()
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
    build(f'function covered(x: I8): match x: {labels}, 127: 42\ncovered(-128)')
    run()
    build(f'function missing(x: I8): match x: {labels}, -128: 42', error='must cover all possible values')

    build("""
        function sum(x: Int, y: CInt) => Int: x + y
        function half(x: Float) => CFloat: x / 2
        function add(x: CDouble, y: Float) => Double: x + y
        function take(v: CShort | Double) => Bool:
            match v:
                Short: (n) => n == -5
                CDouble: (n) => n == 42.5
        big: ULongLong := 18446744073709551615
        n: Short := -5
        f: Float := 1.5
        total := add(41.75, half(f))
        42 if sum(20, 22) == 42 and big + 1 == 0 and take(n) and take(total)
    """)
    run()
    build("""
        function asLong(x: Short) => CLong: x
        function isMax(v: Bool | ULongLong): v == 18446744073709551615 if v is CULongLong else false
        n: F32 := 1.25
        d := 2.5
        42 if d is F64 and n * 2 == d and asLong(-5) == -5 and isMax(18446744073709551615)
    """)
    run()
    build('x: LongLong := -1\ny: ULongLong := x\n42', error='does not fit CULongLong')
    build('n: UChar := -1\n42', error='outside target CUChar range')
    build('n: UShort := 18446744073709551615\n42', error='outside target CUShort range')
    if ctypes.sizeof(ctypes.c_float) == 4:
        build('n: Float := 16777217\n42', error='cannot be represented exactly')
    build('function wrong(n: Int | CInt): 42', error='duplicate')
    build('x: c.Int := 42\nx', error='unknown import namespace')

    # A local At module wins over the bundled one and gets the same header check.
    (root / 'cstdlib.at').write_text('function abs(value: CInt) => Bool\n')
    err = build('import cstdlib\ncstdlib.abs(-42)', error='incompatible C binding for abs')
    assert 'cstdlib.at:1' in err, err
    if int_bits != 64:
        (root / 'cstdlib.at').write_text('function abs(value: CInt) => I64\n')
        build('import cstdlib\ncstdlib.abs(-42)', error='incompatible C binding for abs')
    (root / 'cstdlib.at').write_text('function missingFromStdlib() => CInt\n')
    build('import cstdlib\n42', error='missingFromStdlib')
