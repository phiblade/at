import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at, pat = (Path(arg).resolve() for arg in sys.argv[1:])
cc = os.environ.get("CC") or "cc"

with TemporaryDirectory() as temp:
    root = Path(temp)

    def check(source, error=None):
        (root / "main.at").write_text(dedent(source).strip() + "\n")
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, "--emit-c"], cwd=root, env=env, capture_output=True, text=True)
        if error:
            assert result.returncode == 1 and error in result.stderr, (source, result.stderr)
            return
        assert result.returncode == 0, (source, result.stderr)
        assert "warning" not in result.stderr, (source, result.stderr)
        assert subprocess.run([root / "main"], timeout=5).returncode == 42, source
        subprocess.run([cc, "-std=c11", "-pedantic-errors", "-Werror",
                        "-O2", "main.c", "-o", "strict", "-lm"], cwd=root, check=True)
        assert subprocess.run([root / "strict"], timeout=5).returncode == 42, source

    # Arrays supply their count. Slices nest, index, iterate and split.
    check("""
        sum := (xs: I64[]@): I64 =>
            total: ~I64 := 0
            for x in xs:
                total += x
            return total

        fixed := [10, 20, 12]
        more: ~I64[5] := [1, 2, 3, 4, 5]
        all: I64[]@ := fixed
        assertions := [sum(fixed) == 42, sum(more) == 15, sum([20, 22]) == 42,
                       all.count == 3, all[1] == 20, sum(more[1 to 4]) == 9,
                       sum(all[1 to all.count]) == 32, sum(all[2 to 2]) == 0,
                       more[1 to 5][1 to 3].count == 2, more[1 to 5][1 to 3][1] == 4]
        ok: ~Bool := true
        for a in assertions:
            ok = ok and a
        42 if ok else 1
    """)

    # Writes go to the original storage, including through reference loops.
    check("""
        double := (xs: ~I64[]@): Void =>
            for x: ~I64@ in xs:
                @x *= 2
        bump := (xs: ~I64[]@): Void =>
            for i from 0 to xs.count:
                xs[i] += 1
        last := (xs: I64[]@): I64@ => &xs[xs.count - 1]
        values: ~I64[4] := [1, 2, 3, 10]
        double(values)
        bump(values[2 to 4])
        view: ~I64[]@ := values
        copy := view
        copy[0] = 12
        last(view)@ + values[2] + values[0] + 2
    """)

    # A reassignable slice, a pointer with an explicit count, and the empty slice.
    check("""
        values := [1, 2, 3, 36]
        p: I64@ := values
        rest: I64[]~@ := p[0 to 4]
        total: ~I64 := 0
        while rest.count > 0:
            total += rest[0]
            rest = rest[1 to rest.count]
        rest = values
        total += rest.count
        rest = []
        none: I64[]@ := []
        for x in none:
            total += x
        total - 4 + rest.count
    """)

    # An omitted end is the count of an array or slice, read once before the start.
    (root / "data.at").write_text("a := [1, 2, 3, 4]\nb := a[1 to]\nc := b[1 to]\nd := c[0] + c.count\n")
    check("""
        import data
        struct Batch: items: I64[]@
        pick := (n: ~I64@, xs: I64[]@): I64[]@ =>
            @n += 1
            return xs
        redirect := (slot: I64[]~@@, xs: I64[]@): I64 =>
            @slot = xs
            return 1
        values: ~I64[4] := [1, 2, 3, 4]
        rest: I64[]~@ := values
        total: ~I64 := 0
        while rest.count > 0:
            total += rest[0]
            rest = rest[1 to]
        calls: ~I64 := 0
        tail := pick(&calls, values)[calls to]
        batch := Batch{values}
        inner := batch.items[2 to]
        writable := values[3 to]
        writable[0] = 9
        slot: I64[]~@ := values
        old := slot[redirect(&slot, []) to]
        to := 1
        ok := total == 10 and calls == 1 and tail.count == 3 and tail[0] == 2 and inner.count == 2
        more := inner[1] == 9 and old.count == 3 and slot.count == 0 and values[to to].count == 3
        42 if ok and more and values[4 to].count == 0 and data.d == 5 else 1
    """)

    # Each part of an expression runs once, in source order.
    check("""
        next := (n: ~I64@, tag: I64): I64 =>
            @n = @n * 10 + tag
            return tag
        pick := (n: ~I64@, xs: ~I64[]@): ~I64[]@ =>
            @n = @n * 10 + 9
            return xs
        n: ~I64 := 0
        values: ~I64[4] := [0, 0, 0, 0]
        part := pick(&n, values)[next(&n, 1) to next(&n, 3)]
        part[next(&n, 1)] += next(&n, 2)
        for x in pick(&n, part):
            n += x
        i: ~I64 := 1
        moved := values[i to (i = 3)]
        42 if n == 913129 + 2 and values[2] == 2 and part.count == 2 and moved.count == 2 and moved[1] == 2 else 1
    """)

    # Slices are ordinary values in structures, arrays, branches, closures and variants.
    check("""
        struct Batch:
            name: U8@
            items: I64[]@
        struct Tree:
            value: I64
            children: Tree[]@
        weigh := (t: Tree@): I64 =>
            total: ~I64 := (@t).value
            for child: Tree@ in (@t).children:
                total += weigh(child)
            return total
        size := (v: I64[]@ | Bool): I64 =>
            match v:
                I64[]@: (xs: I64[]@) => xs.count
                Bool: 0
        use := (f: (I64[]@): I64, xs: I64[]@): I64 => f(xs)
        a := [1, 2, 3]
        b := [4, 5]
        batch := Batch{name = "a", items = a}
        empty := Batch{"none", []}
        groups: I64[]@[2] := [a, b]
        long := true
        chosen: I64[]@ := a if long else b
        short: I64[]@ := [7, 8] if long else [9]
        leaves := [Tree{3, []}, Tree{4, []}]
        tree := Tree{1, leaves}
        shifted := use((xs: I64[]@) => xs.count + chosen[0], b)
        score := batch.items.count + empty.items.count + groups[1].count + chosen.count + short.count
        ok := score == 10 and short[1] == 8 and weigh(&tree) == 8 and shifted == 3
        42 if ok and size(a) == 3 and size(true) == 0 else score
    """)

    # Module slices are complete at startup and need no run-time initialization.
    (root / "data.at").write_text(dedent("""
        numbers := [10, 20, 30]
        middle := numbers[1 to 3]
        names: U8@[]@ := ["a", "b"]
        table: I64[]@[2] := [[1, 2], [7]]
        none: I64[]@ := []
        total := middle.count + none.count
        inner := middle[1 to 2]
        first := middle[0] + inner[0] + inner.count
        counters: ~I64[2] := [0, 0]
        live: ~I64[]@ := counters
    """).lstrip())
    check("""
        import data
        data.live[1] = 4
        ok := data.names.count == 2 and data.names[1][0] == 98 and data.middle[1] == 30 and data.middle.count == 2
        more := data.table[1].count == 1 and data.table[1][0] == 7 and data.total == 2 and data.first == 51
        42 if ok and more and data.counters[1] == 4 else 1
    """)

    (root / "data.at").write_text("a := [1, 2, 3]\nb := a[0 to 1]\nc := b[1]\n")
    check("import data\ndata.c", "slice index out of bounds")

    # Constant evaluation finds bad bounds that depend on a function's argument.
    for source, error in [
        ("a := [1, 2]\nat := (n: I64): I64@ => &a[n]\nb := at(2)\n", "array index out of bounds"),
        ("a := [1, 2]\ncut := (n: I64): I64[]@ => a[0 to n]\nb := cut(3)\n", "slice bounds are outside the array"),
        ("a := [1, 2]\nb: I64[]@ := a\nc := b[1 to 3]\n", "slice bounds are outside the array"),
    ]:
        (root / "data.at").write_text(source)
        check("import data\ndata.a[0]", error)

    # Generic functions infer the item type from arrays and slices.
    check("""
        index := <T>(xs: T[]@, wanted: T): I64 =>
            for i from 0 to xs.count:
                if xs[i] == wanted: return i
            return -1
        swap := <T>(xs: ~T[]@, i: I64, j: I64): Void =>
            old := xs[i]
            xs[i] = xs[j]
            xs[j] = old
        values: ~I64[4] := [5, 6, 7, 8]
        bytes: U8[] := "abc"
        view: I64[]@ := values
        swap(values, 0, 3)
        found := index(values, 5) + index(view[1 to 3], 7) + index([1, 2], 9)
        small: U8 := 99
        42 if found == 3 and index(bytes, small) == 2 and index<I64>(view, 8) == 0 else 1
    """)

    # The C layout is a pointer and an I64, whatever the permissions.
    check("""
        same := (a: I64[]@, b: ~I64[]@): Bool => a.items == b.items and a.count == b.count
        xs: ~I64[2] := [1, 2]
        size := sizeof(I64[]@)
        T: Type := ~I64[]@
        42 if same(xs, xs) and size == sizeof(I64@) + 8 and sizeof(T) == size and not (T == I64[]@) else 1
    """)

    # Contexts where a slice passes through another construct.
    for source in [
        """
            g: ~I64[2][3] := [[1,2,3],[4,5,6]]
            row: ~I64[]@ := g[1]
            row[2] = 40
            r2 := g[0][0 to 2]
            r2[1] + g[1][2]
        """,
        """
            a := [1,2,3]
            b := [30,6]
            gs := [a[0 to 3], b[0 to 2]]
            all: I64[]@[]@ := gs
            t: ~I64 := 0
            for g in all:
                for x in g:
                    t += x
            t
        """,
        """
            grow := (xs: ~I64[]~@@, by: I64): Void =>
                old := @xs
                @xs = old.items[0 to old.count + by]
            a: ~I64[4] := [1,2,3,42]
            s: ~I64[]~@ := a[0 to 2]
            grow(&s, 2)
            s[3]
        """,
        """
            id := <T>(x: T): T => x
            firstOf := <T>(xs: T[]@): T => xs[0]
            a := [42]
            s: I64[]@ := a
            ss := [s]
            n := id(s).count + firstOf(ss).count - 2
            firstOf(id(s)) + n
        """,
        """
            pick := (k: I64, a: I64[]@, b: I64[]@): I64[]@ =>
                match k:
                    0: a
                    1: b
                    _: []
            x := [1,2]
            y := [40]
            pick(0,x,y)[1] + pick(1,x,y)[0] + pick(3,x,y).count
        """,
        """
            k := 1
            xs: I64[]@ := match k:
                0: [1]
                1: [40,2]
                _: []
            xs[0] + xs[1]
        """,
        """
            a: ~I64[2] := [40,2]
            b := [1]
            w: ~I64[]@ := a
            r: I64[]@ := b
            c := w if a[0] == 40 else r
            c[0] + c[1]
        """,
        """
            f := (v: I64[]@ | I64@ | Bool): I64 =>
                match v:
                    I64[]@: (x: I64[]@) => x.count
                    I64@: 0
                    Bool: 1
            a: ~I64[3] := [1,2,3]
            w: ~I64[]@ := a
            14 * f(w)
        """,
        """
            struct Bad: code: I64
            half := (xs: I64[]@): I64[]@ throws Bad =>
                if xs.count < 2: throw Bad{1}
                return xs[0 to xs.count / 2]
            a := [42, 0, 0, 0]
            fallback := [9]
            x := (half(a)?: Bad: fallback)
            y := (half(fallback)?: Bad: a)
            x[0] + y.count - 4 + x.count - 2
        """,
        """
            a: ~I64[1] := [40]
            b: ~I64[1] := [1]
            s: ~I64[]@ := a
            t: ~I64[]@ := b
            for p: ~I64@ in s if a[0] == 40 else t:
                @p += 2
            a[0]
        """,
        """
            a: ~I64[1] := [40]
            s: ~I64[]@ := a
            k := 0
            src := match k:
                0: s
                _: s[0 to 0]
            for p: ~I64@ in src:
                @p += 2
            a[0]
        """,
        """
            struct P: x: ~I64; y: ~I64
            ps: ~P[2] := [{1,2},{3,4}]
            v: ~P[]@ := ps
            v[1].x = 30
            for p: ~P@ in v[1 to 2]:
                @p.y += 5
            ps[1].x + ps[1].y + v[0].x + v[0].y
        """,
        """
            alias Fold = (I64[]@, I64): I64[]@
            skip := (xs: I64[]@, n: I64): I64[]@ => xs[n to xs.count]
            f: Fold := skip
            a := [1, 41, 1]
            s := f(a, 1)
            s[0] + s[1]
        """,
        """
            f := (xs: I64[]@) => g(xs)[0 to 1]
            g := (xs: I64[]@) => xs[1 to 3]
            a := [1, 42, 3]
            f(a)[0]
        """,
        """
            count := <T>(xs: T@[]@): I64 => xs.count
            a := 1
            ps := [&a, &a]
            42 if count(ps) == 2 else 0
        """,
        """
            a := [1,2,3,4]
            s := a[
              1 to
              3
            ]
            s[0] + s[1] + 37
        """,
        """
            a := [1,2,3,4]
            i: U32 := 1
            j: I32 := 3
            a[i to j].count + 40
        """,
        """
            to := 2
            a := [1,2,39]
            a[0] + a[to] + a[to to 3].count + 1
        """,
        """
            struct B: xs: ~I64[3]
            sum := (xs: I64[]@): I64 =>
                t: ~I64 := 0
                for x in xs: t += x
                return t
            b: ~B := {[1,2,3]}
            make := (): B => {[10, 10, 9]}
            fill := (b: ~B@): Void =>
                for x: ~I64@ in b[0].xs[1 to 3]: @x += 1
            fill(&b)
            sum(b.xs) + sum(make().xs) + sum(make().xs[0 to 0]) + sum(b.xs[0 to 1]) + 4
        """,
        """
            a := [1, 41]
            s: I64[]@ := pick(a, ?n)
            pick := (xs: I64[]@, n: I64): I64[]@ => xs[0 to n]
            n = 2
            s[0] + s[1]
        """,
        """
            struct Args: xs: I64[]@; n: I64
            f := (xs: I64[]@, n: I64): I64 => xs[n]
            a := [1, 42]
            args := Args{a, 1}
            f(..args)
        """,
    ]:
        check(source)

    for source, error in [
        ("a := [1]; xs: ~I64[]@ := a; xs[0]", "writable slice requires writable storage"),
        ("a := [1]; r: I64[]@ := a; w: ~I64[]@ := r; w[0]", "writable slice requires writable storage"),
        ("a: ~I64[1] := [1]; r: I64[]@ := a; r[0] = 2; 0", "assignment requires writable storage"),
        ("a: ~I64[1] := [1]; r: ~I64[]@ := a; r.count = 2; 0", "assignment requires writable storage"),
        ("a: ~I64[1] := [1]; r: ~I64[]@ := a; r = a; 0", "assignment requires writable storage"),
        ("a := [1]; xs: U8[]@ := a; xs.count", "array element type does not match the slice"),
        ("a := [1]; p: I64@ := a; xs: I64[]@ := p; xs.count", "a pointer has no count"),
        ("xs: U8[]@ := \"abc\"; xs.count", "a pointer has no count"),
        ("a := [1]; xs: I64[]@ := a; p: I64@ := xs; p[0]", "a slice does not convert to a pointer"),
        ("a := [1]; xs: I64[]@ := a; ys: U8[]@ := xs; ys.count", "expected type 'U8[]@', got 'I64[]@'"),
        ("xs: I64[]@ := 0; xs.count", "expected type 'I64[]@', got 'I64'"),
        ("a := [1]; xs: I64[]@ := {a, 1}; xs.count", "make a slice from an array"),
        ("a := [1]; xs: I64[]@ := a; xs.length", "a slice has only the fields 'count' and 'items'"),
        ("a := [1]; xs: I64[]@ := a; p := &xs.items; p@@", "cannot take the address of a slice's field"),
        ("a := [1]; xs: I64[]@ := a; xs[-1]", "slice index cannot be negative"),
        ("a := [1, 2]; a[0 to 3].count", "slice bounds are outside the array"),
        ("a := [1, 2]; a[-1 to 1].count", "slice bounds are outside the array"),
        ("a := [1, 2]; a[2 to 1].count", "slice end comes before its start"),
        ("a := [1, 2]; a[3 to].count", "slice bounds are outside the array"),
        ("a := [1, 2]; p: I64@ := a; p[1 to].count", "a pointer has no count, so its slice needs an end"),
        ("a := 3; a[0 to 1].count", "slicing requires an array, pointer, or slice"),
        ("[1, 2][0 to 1].count", "bind the array to a name before slicing it"),
        ("a := [1]; for x: ~I64@ in a[0 to 1]: @x = 2", "writable pointer requires writable storage"),
        ("a := [1]; for x: U8@ in a[0 to 1]: 0", "expected pointer of type 'U8@'"),
        ("xs: Void[]@ := []; xs.count", "a slice requires a known element size"),
        ("f := (): I64[]@ => a := [1]; return a\nf().count", "cannot return a pointer to local array storage"),
        ("f := (): I64[]@ => a := [1, 2]; b := a[0 to 1]; return b[0 to 1]\nf().count",
         "cannot return a pointer to local array storage"),
        ("f := (): I64@ => a := [1, 2]; b := a[0 to 1]; return b.items\nf()@", "cannot return a pointer to local array storage"),
        ("f := (): I64@ => a := [1, 2]; b := a[0 to 1]; return &b[1]\nf()@", "cannot return a pointer to local array storage"),
        ("f := (xs: I64[]~@): I64 => xs.count\nf([1])", "rebinding slice parameters is not supported yet"),
        ("f := (xs: I64[]@): I64\nf([1])", "a C function cannot use a slice"),
        ("f := <T>(xs: T[]@): I64 => xs.count\nf(3)", "expected a slice while inferring a generic type"),
        ("struct E: xs: I64[]@\nf := (): Void throws E => a := [1]; throw E{a}\n0",
         "exception payload borrows local array storage"),
        ("a := [1]; xs: I64[]@ := a; xs == xs", "got 'I64[]@'"),
    ]:
        check(source, error)

    # Module slices cannot keep a function's storage alive.
    (root / "data.at").write_text("live: I64[]~@ := []\nkeep := (): Void => a := [1]; live = a\n")
    check("import data\ndata.keep(); 0", "local array storage in a module binding")

    # Objects built separately agree on the layout. The interface keeps the spelling.
    (root / "stats.at").write_text(dedent("""
        numbers := [40, 1, 2]
        all: I64[]@ := numbers
        sum := (xs: I64[]@): I64 =>
            total: ~I64 := 0
            for x in xs:
                total += x
            return total
        clear := (xs: ~I64[]@): Void =>
            for x: ~I64@ in xs:
                @x = 0
        head := (xs: I64[]@, count: I64): I64[]@ => xs[0 to count]
        size := <T>(xs: T[]@): I64 => xs.count
        kind := (v: I64[]@ | U8[]@): I64 =>
            match v:
                I64[]@: 1
                U8[]@: 2
    """).lstrip())
    (root / "main.at").write_text(dedent("""
        import * as stats from "./stats"
        values: ~I64[3] := [20, 21, 9]
        stats.clear(values[2 to 3])
        bytes: U8[] := "a"
        view: U8[]@ := bytes
        ok := stats.sum(values) == 41 and stats.head(stats.all, 2).count == 2 and stats.size(view) == 2
        42 if ok and stats.kind(view) == 2 and stats.kind(values) == 1 and stats.sum(stats.all) == 43 else 1
    """).lstrip())
    for profile in ("--debug", "--release"):
        for source in ("stats.at", "main.at"):
            subprocess.run([at, profile, "-c", source], cwd=root, check=True)
        subprocess.run([at, "main.o", "stats.o", "-o", "app"], cwd=root, check=True)
        assert subprocess.run([root / "app"], timeout=5).returncode == 42
    assert "head := (xs: I64[]@, count: I64): I64[]@ => ..." in (root / "stats.ati").read_text()

    # Pat spaces a slice type like a pointer and wraps a long signature around it.
    long = "f := (" + ", ".join(f"parameter{i}: ~I64[]~@@" for i in range(4)) + "): I64[]@ => g(a[1 to -n])\n"
    (root / "main.at").write_text(long.replace(": ", ":").replace(" => ", "=>"))
    subprocess.run([pat, "main.at"], cwd=root, check=True)
    wrapped = "f := (\n" + ",\n".join(f"    parameter{i}: ~I64[]~@@" for i in range(4))
    assert (root / "main.at").read_text() == wrapped + "\n): I64[]@ => g(a[1 to -n])\n"
