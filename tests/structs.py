from pathlib import Path
import os
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

with TemporaryDirectory() as temp:
    root = Path(temp)
    entry = root / "main.at"

    def build(source, error=None):
        entry.write_text(dedent(source))
        env = os.environ.copy()
        if error:
            env["CC"] = str(root / "absent-cc")
        result = subprocess.run([at, "--emit-c"], cwd=root, capture_output=True, text=True, env=env)
        if error:
            assert result.returncode == 1 and error in result.stderr, result.stderr
        else:
            assert result.returncode == 0, result.stderr
            assert subprocess.run([root / "main"]).returncode == 42
        return result.stderr

    size = "struct Size:\n\twidth: I64\n\theight: I64\n"
    build(size + "box := Size{6, 7}\nbox.width * box.height\n")
    build("structure Old: value: I64\n0", "unexpected text after expression")
    build(size + "makeSize := (width: I64, height: I64): Size =>\n\t{width, height}\n"
          "area := (size: Size): I64 =>\n\tsize.width * size.height\n"
          "area(makeSize(6, 7))\n")
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
                    root / "main.c", "-o", root / "from-c"], check=True)
    assert subprocess.run([root / "from-c"]).returncode == 42

    # Forward types, nested layouts, qualified annotations, and inferred returns.
    (root / "shapes.at").write_text(
        "box := (w: I64, h: I64): Box => dims := Size{w, h}; return {dims}\n"
        "struct Box: size: Size\n" + size)
    build("import shapes as s\nforward := (b: s.Box) => b\n"
          "make := (): s.Box => saved: s.Box := s.box(6, 7); return forward(saved)\n"
          "make().size.width * make().size.height\n")
    build("import shapes as s\narea := (b: s.Box) => b.size.width * b.size.height\n"
          "area({{height = 7, width = 6}})\n")

    # Labeled values run in source order, including an earlier read of a later write.
    build(size + "n: ~I64 := 6\ns := Size{height = n, width = (n = 7)}\ns.width * s.height")
    build("struct Pair: a: ~I64; b: I64\n"
          "p: ~Pair := {1, 2}; copy := p; p.a = 40; p.a + copy.b + copy.a - 1")
    build("struct Box: pair: ~Pair\nstruct Pair: field: ~I64\n"
          "b: ~Box := {{1}}; copy := b; b.pair.field = 41; b.pair.field + copy.pair.field")
    build("struct Box: pair: ~Pair\nstruct Pair: field: ~I64\n"
          "b: ~Box := {{6}}; b.pair.field *= 7")
    main_c = (root / "main.c").read_text().split("int main(void)", 1)[1]
    assert main_c.count(".at_field_field") == 1, main_c
    build(size + "a := Size{width = 42}; b: Size := {}; a.width + a.height + b.width")
    build(size + "choose := (p: Size): Size => first := p; return first\n"
          "forward := (p: Size) => choose(p)\nforward({42, 0}).width")
    build(size + "make := (): Size => n := 42; return {n, 0}\nmake().width")
    build("make := (): Size => n := 42; return {n, 0}\nmake().width\n" + size)
    build(size + "make := (): Size => v: Size := {42, 0}; return v\nmake().width")

    build("struct P: x: ~I64\nbump := (p: ~P): I64 => p.x = p.x + 2; return p.x\n"
          "p: ~P := {20}; bump(p) + p.x")

    point = "struct Point: x: ~I64\n"
    build("""
        struct Row: value: I64@
        n := 42
        rows: Row[] := [{&n}]
        p := &rows[0]
        rows[0].value@ if @p.value == &n else 0
    """)
    build(point + "struct Box: point: ~Point\n"
          "set := (p: ~I64@): I64 => p@ = 42; return p@\n"
          "write := (b: ~Box@) => set(&@b.point.x)\n"
          "read := (b: Box@) => @b.point.x\n"
          "b: ~Box := {{0}}; write(&b); read(&b)")

    # Each compound update selects its destination exactly once.
    build(point + "choose := (calls: ~I64@) => (calls[0] += 1) == 1\n"
          "bump := (p: ~Point@, q: ~Point@, calls: ~I64@): I64 =>\n"
          "\tstored := @(p if choose(calls) else q).x += 1\n\treturn stored\n"
          "a: ~Point := {40}; b: ~Point := {10}; calls: ~I64 := 0\n"
          "first := bump(&a, &b, &calls); second := bump(&a, &b, &calls)\n"
          "42 if calls == 2 and first == 41 and second == 11 and a.x == 41 and b.x == 11 else 0")

    for source, error in [
        ("f := (p: Point@) => p@.x", "use prefix dereference before field access"),
        ("f := (p: ~Point@) => p@ .x = 1", "use prefix dereference before field access"),
        ("f := (p: Point@) => @p.x = 1", "assignment requires writable storage"),
        ("f := (p: ~Size@) => @p.width += 1", "assignment requires writable storage"),
        ("f := (p: Point@): I64 => q := &@p.x; return q@ = 1", "requires writable storage"),
        ("f := (p: Point@) => @p.missing", "unknown structure field"),
        ("f := (p: Point) => @p.x", "dereference requires a pointer"),
        ("f := (p: I64@) => @p.x", "field access requires a structure"),
        ("f := (p: Point@) => @p.", "expected a field name after '.'"),
    ]:
        build(point + size + source, error)

    (root / "other.at").write_text(size)
    build("import shapes\nimport other\narea := (s: shapes.Size) => s.width * s.height\n"
          "p: other.Size := {6, 7}; area(p)", "different structure declarations")

    build("""
        struct Node: value: I64; next: Node~@
        sum := (head: Node@): I64 =>
            p: Node~@ := head
            total: ~I64 := 0
            while p != 0:
                total += @p.value
                p = @p.next
            return total
        tail := Node{value = 22}
        head: ~Node := {20, 0}
        head.next = &tail
        copy := head
        head.next = 0
        sum(&copy) if head.next == 0 else 0
    """)
    build("""
        struct Buffer: data: ~I64@; count: I64
        update := (data: ~I64@, count: I64): I64 => data[count - 1] += data[0]; return data[count - 1]
        view := (data: ~I64@) => Buffer{data, 2}
        values: ~I64[] := [20, 2]
        fixed := Buffer{count = 2, data = values}
        update(..fixed)
        update(..view(values))
        values[1]
    """)

    # Two imported layouts can refer back to each other through a pointer.
    (root / "owner.at").write_text("import link\nstruct Owner: link: ~link.Link\n")
    (root / "link.at").write_text("import owner\nstruct Link: back: owner.Owner~@; value: I64\n")
    build("""
        import owner
        obj: ~owner.Owner := {{value = 42}}
        obj.link.back = &obj
        @(obj.link.back).link.value
    """)

    # The field's type comes from a forward call. It supplies the element type
    # for a positional literal, whose initializer uses the original block scope.
    warnings = build("""
        struct Slot: data: Point~@
        struct Point: x: I64
        struct Ref: slot: ~Slot@
        read := (slot: ~Slot@, n: I64): I64 =>
            ref := wrap(slot)
            return if true:
                x := n + 2
                @(ref.slot).data = [{x}]
                point := @(ref.slot).data
                @point.x
            else: 0
        wrap := (slot: ~Slot@) => Ref{slot}
        storage: ~Slot := {}
        read(&storage, 40)
    """)
    assert "unused local" not in warnings, warnings

    build("""
        struct Cursor: p: I64~@
        step := () => 1
        values := [20, 22]
        cursor: ~Cursor := {}
        cursor.p = values if true else values
        saved := cursor.p
        cursor.p += step()
        @saved + cursor.p@
    """)
    build("""
        struct Cursor: data: ~I64~@
        redirect := (c: ~Cursor@, dest: ~I64@): I64 => @c.data = dest; return 2
        old: ~I64 := 40
        other: ~I64 := 1
        c: ~Cursor := {&old}
        c.data[0] += redirect(&c, &other)
        42 if old == 42 and other == 1 and c.data == &other else 0
    """)
    for source, error in [
        ("struct S: p: Missing@", "unknown type"),
        ("struct S: p: ~I64@\na := 0; s := S{&a}", "requires writable storage"),
        ("struct S: p: ~I64@\na: ~I64 := 0; s: ~S := {&a}; s.p = &a; 0", "requires writable storage"),
        ("struct S: p: ~I64~@\na: ~I64 := 0; s := S{&a}; s.p = 0; 0", "requires writable storage"),
        ("struct S: p: I64~@\na: ~I64 := 0; s: ~S := {&a}; s.p@ = 42", "requires writable storage"),
        ("struct S: p: ~I64~@\na := [1]; s: ~S := {}; s.p = a; 0", "requires writable storage"),
        ("import shapes\nimport other\nstruct S: p: shapes.Size@\nv := other.Size{}; s := S{&v}", "expected pointer"),
    ]:
        build(source, error)

    pair = "struct Pair: first: I64; second: I64\n"
    pack = "pack := (tens: I64, ones: I64) => tens * 10 + ones\n"
    build(pair + pack + "p := Pair{second = 2, first = 4}; pack(..p)")
    build("import shapes as s\n" + pack +
          "pack(\n  ..s.box(..s.Size{4, 2}).size, # trailing comma\n)")
    build(pair + "struct Args: digits: Pair; offset: I64\n" + pack +
          "add := (p: Pair, n: I64) => pack(..p) + n\nadd(..Args{{3, 9}, 3})")

    # A forward call with inferred result must run once, along with its inputs.
    build(pair + pack + "n: ~I64 := 2; packed := pack(..makePair((n = n + 1)))\n"
          "packed + n\nmakePair := (tens: I64) => Pair{tens, 9}")
    main_c = (root / "main.c").read_text().split("int main(void)", 1)[1]
    assert main_c.count("at_fn_makePair(") == 1, main_c
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors",
                    root / "main.c", "-o", root / "from-c"], check=True)
    assert subprocess.run([root / "from-c"]).returncode == 42

    for call, error in [
        ("pack(..42)", "main.at:4:6: error: argument spread requires a structure"),
        ("pack(..One{4})", "too few arguments from structure spread"),
        ("none(..Pair{4, 2})", "too many arguments from structure spread"),
        ("pack(..Nested{4, {2}})", "main.at:4:6: error: expected type 'I64', got 'One'"),
        ("pack(..p, 2)", "spread must supply the entire argument list"),
        ("pack(4, ..p)", "spread must supply the entire argument list"),
        ("pack(..p, ..p)", "spread must supply the entire argument list"),
        ("pack(. .p)", "expected an expression"),
    ]:
        build(pair + pack + "p := Pair{4, 2}\n" + call +
              "\nstruct One: digit: I64\nstruct Nested: a: I64; b: One\nnone := () => 0", error)

    for source, error in [
        ("struct A: a: A", "no finite by-value layout"),
        ("struct A: b: B\nstruct B: a: A", "no finite by-value layout"),
        ("struct A: x: I64; x: I64", "duplicate field name"),
        ("struct Size: a: I64", "structure name already in use"),
        ("struct A: x: Missing", "unknown type"),
        ("struct A: x: I64 = 42", "declared field defaults"),
        ("s := {}", "initializer needs a structure type"),
        ("s := Size{1}", "too few structure initializers"),
        ("s := Size{1, 2, 3}", "too many structure initializers"),
        ("s := Size{width = 6, 7}", "cannot mix"),
        ("s := Size{depth = 6}", "unknown structure field"),
        ("s := Size{width = 6, width = 7}", "duplicate field initializer"),
        ("Size{6, 7}.depth", "unknown structure field"),
        ("1 .width", "field access requires a structure"),
        ("Size{1, 2} + 1", "expected type"),
        ("f := (): Size => 42", "expected type"),
        ("f := (s: Size) => s.width\nf(0)", "expected type"),
        ("f := (s: Size) => s.width\nf(Other{6, 7})\nstruct Other: width: I64; height: I64",
         "expected type"),
        ("Size{1, 2}", "expected type"),  # Entry results must be integers.
        ("s: ~Size := {1, 2}; s.width = 42", "assignment requires writable storage"),
        ("struct P: x: ~I64\np := P{1}; p.x = 2", "assignment requires writable storage"),
        ("struct P: x: ~I64\nP{1}.x = 2", "assignment requires writable storage"),
        ("s: ~Size := {1, 2}; s.width += 2", "assignment requires writable storage"),
        ("struct P: x: ~I64\np := P{1}; p.x -= 2", "assignment requires writable storage"),
        ("s: ~Size := {1, 2}; s = Size{3, 4}; 0", "assignment requires a scalar target"),
        ("s: ~Size := {1, 2}; s += 2; 0", "assignment requires a scalar target"),
        ("n: ~I64 := 1; n *= Size{1, 2}", "expected type 'I64', got 'Size'"),
    ]:
        build(size + source, error)
    assert subprocess.run([root / "main"]).returncode == 42
