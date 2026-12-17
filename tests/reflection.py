"""Compile-time reflection, structure specialization, and unrolled field storage."""
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

compiler = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as directory:
    root = Path(directory)
    entry = root / 'main.at'
    entry.write_text(dedent("""
        import @stdio
        struct Pair: a: ~I64; b: ~I64
        struct Fault: code: I64
        width := (T: Type) => sizeof(T)
        bytes := (batch: Structure): I64 =>
            size: ~I64 := 0
            for field in fieldsof(batch):
                T: Type := typeof(field)
                size += width(T)
            return size
        names := (batch: Structure): Void =>
            for field in fieldsof(batch):
                stdio.puts(nameof(typeof(field)))
        first := (batch: Structure): I64 =>
            for field in fieldsof(batch):
                if sizeof(field) > 1:
                    return sizeof(field)
            return 0
        bump := (n: ~I64@): Pair =>
            @n += 1
            return {@n, @n + 1}
        fallible := (): I64 throws Fault => throw Fault{1}
        attempt := (): I64 throws Fault => fallible()?
        retry := (): I64 throws Fault => fallible()?
        forward := () => bytes(make())
        make := () => {x = 1, y = U8(2)}
        run := (): I64 =>
            n: ~I64 := 0
            T := typeof(bump(&n))
            p: ~T := {3, 4}
            read := (pair: T) => pair.a
            unless read(p) == 3 and typeof(I64@) == Type: return 8
            for field in fieldsof(p):
                field += 1
            unless p.a == 4 and p.b == 5 and n == 0: return 1
            total: ~I64 := 0
            for field in fieldsof(bump(&n)):
                total += field
            unless total == 3 and n == 1: return 2
            unless typeof(fallible()) == I64 and typeof(p) != I64: return 3
            a := {x = I64(3), y = U8(4)}
            b := {x = I64(7), y = U8(8)}
            unless typeof(T) == Type and typeof(typeof(n)) == Type: return 7
            unless typeof(attempt) == typeof(retry): return 9
            names({p, n})
            unless a.x + b.x == 10 and bytes(a) == 9 and bytes(b) == 9: return 4
            unless forward() == 9 and bytes(p) == 16: return 5
            unless first({U8(0), p, U8(1)}) == sizeof(Pair): return 6
            return 0
        run()
    """))
    for profile in ('--debug', '--release'):
        subprocess.run([compiler, profile, '--emit-c'], cwd=root, check=True)
        assert subprocess.check_output([root / 'main']) == b'Pair\nI64\n'
        c = (root / 'main.c').read_text()
        definitions = re.findall(r'^static int64_t (\w+_fn_bytes)\([^;\n]*\)\n\{', c, re.M)
        assert len(definitions) == 2, definitions
        assert 'at_var_T' not in c
    for source, error in [
        ('f := (s: Structure) => 0\nf(3)', 'requires a structure value'),
        ('s := {3, 4}; s._0', 'no labels'),
        ('x := {}; 0', 'initializer needs a structure type'),
        ('x := {a = 1, a = 2}; 0', 'duplicate field initializer'),
        ('x := {a = 1, 2}; 0', 'cannot mix positional'),
        ('for f in fieldsof(1): f\n0', 'requires a structure value'),
        ('a := fieldsof({1, 2})\n0', 'requires a for loop'),
        ('f := (): I64@ =>\n    s := {x = 0}\n    for field in fieldsof(s): return &field\n    return 0\n0',
         'address of a local'),
        ('v := typeof(1); v + 2', 'runtime value'),
        ('v: ~Type := I64; 0', 'read-only'),
        ('s := {1, 2}; for f in fieldsof(s): f += 1\n0', 'writable storage'),
    ]:
        entry.write_text(source + '\n')
        run = subprocess.run([compiler], cwd=root, text=True, capture_output=True)
        assert run.returncode == 1 and error in run.stderr, (source, run.returncode, run.stderr)
