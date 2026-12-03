from pathlib import Path
import os
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as directory:
    root = Path(directory)
    entry = root / "main.at"
    (root / "layout.at").write_text(dedent("""
        structure Layout: name: CChar@; bytes: I64; alignment: I64
        function layout(T: Type) => Layout: {nameof(T), sizeof(T), alignof(T)}
        function forward(T: Type): layout(T)
        function label(T: Type) => CChar@: nameof(T)
        function sum(A: Type, x: I64, B: Type, y: I64): sizeof(A) + x + sizeof(B) + y
        function recursive(T: Type, n: I64) => I64:
            if n > 0: recursive(T, n - 1)
            else: sizeof(T)
        type Callback = () => I64
        function callback(T: Type) => Callback: () => sizeof(T)
        function width(T: Type): sizeof(T)
        function forwardWidth(T: Type): width(T)
        structure Err: bytes: I64
        function checked(T: Type, n: I64) => I64 throws Err:
            if n < 0: throw Err{sizeof(T)}
            n
        function propagated(T: Type): checked(T, -1)?
        function scratch(T: Type) => I64:
            data: U8[sizeof(T)] := "x"
            sizeof(data)
    """).strip() + "\n")
    (root / "motion.at").write_text(dedent("""
        import layout
        structure Velocity: x: CFloat; y: CFloat
        type Speed = Velocity
        velocity := layout.layout(Velocity)
    """).strip() + "\n")
    entry.write_text(dedent("""
        import motion as m
        import motion: Velocity as V
        import layout as l
        import stdio
        function bump(p: ~I64@): @p += 1; @p
        first := l.forward(V)
        alias := l.layout(m.Speed)
        stdio.puts(first.name)
        stdio.puts(alias.name)
        stdio.puts(l.label(stdio.FILE))
        n: ~I64 := 0
        two := l.sum(U8, bump(&n), I64, bump(&n))
        cb := l.callback(U8)
        cb2 := l.callback(I64)
        caught := l.propagated(V) ?:
            l.Err: (e: l.Err) => e.bytes
        compound := l.forwardWidth(I64[2][3]) == 48 and l.width(~I64@) == sizeof(I64@) and l.width(I64 | U8) == sizeof(I64 | U8)
        0 if compound and first.bytes == sizeof(V) and alias.alignment == alignof(V) and m.velocity.bytes == caught and two == 12 and n == 2 and cb() == 1 and cb2() == 8 and l.recursive(U8, 3) == 1 and l.scratch(I16) == 2 else 1
    """).strip() + "\n")
    for profile in ('--debug', '--release'):
        subprocess.run([at, profile, '--emit-c'], cwd=root, check=True)
        assert subprocess.check_output([root / 'main'], cwd=root) == b'Velocity\nSpeed\nFILE\n'
        c = (root / 'main.c').read_text()
        layouts = re.findall(r'^static struct \w+ (\w+_fn_layout)\(void\)\n\{', c, re.M)
        assert len(set(layouts)) == 2, layouts
        assert not re.search(r'\bat_var_T\b', c)

    for source, message in [
        ('function f(T: Type): sizeof(T)\nn := 1; f(n)', 'expected a type for this Type argument'),
        ('function f(T: Type): 1\nf(I64 if true else U8)', 'expected a type for this Type argument'),
        ('function f(T: Type): T\nf(I64)', 'runtime value'),
        ('function f(T: Type): 1\ncallback := f', 'requires a direct call'),
        ('function f(T: Type) => I64', 'requires an At body'),
        ('v: Type := 1', 'only valid as a compile-time parameter'),
        ('type Cb = (Type) => I64', 'only valid as a compile-time parameter'),
        ('function f(T: ~Type): 1', 'read-only parameter'),
        ('function f(T: Type, x: T) => I64: 1', 'runtime signature'),
        ('function f(T: Type) => T: 1', 'runtime signature'),
        ('function f(T: Type): nameof(T)\nf(I64@)', 'nameof requires a named type argument'),
        ('function f(T: Type): sizeof(T)\nf(Void)', 'complete object type'),
        ('function f(T: Type): 1\nf()', 'too few arguments'),
    ]:
        entry.write_text(source + '\n')
        run = subprocess.run([at], cwd=root, env={**os.environ, 'CC': str(root / 'missing-cc')},
                             text=True, capture_output=True)
        assert run.returncode == 1 and message in run.stderr, (source, run.stderr)
