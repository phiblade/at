import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from textwrap import dedent

at = Path(sys.argv[1]).resolve()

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
        else:
            assert result.returncode == 0, result.stderr
            assert subprocess.run([root / "main"], timeout=5).returncode == 42, source

    check("""
        values: ~I64[3] := [10, 20, 10]
        values[1] += 2
        total: ~I64 := 0
        for i from 0 to 3:
            total += values[i]
        total
    """)
    check("""
        nextIndex := () => 1
        amount := () => 2
        a: ~I64[] := [0, 19]
        copy := a
        result := a[nextIndex()] += amount()
        result + a[1] + copy[1] - 19
    """)
    main_c = (root / "main.c").read_text().split("int main(void)", 1)[1]
    assert main_c.count("at_fn_nextIndex(") == main_c.count("at_fn_amount(") == 1, main_c
    assert main_c.index("at_fn_nextIndex(") < main_c.index("at_fn_amount("), main_c
    subprocess.run([os.environ.get("CC") or "cc", "-std=c11", "-pedantic-errors", "-O2",
                    "main.c", "-o", "strict"], cwd=root, check=True)
    assert subprocess.run([root / "strict"]).returncode == 42

    check("""
        index := (calls: ~I64@): I64 => @calls += 1; return @calls
        cols := 3
        grid: ~I64[][cols] := [[1, 2, 3], [4, 5, 6]]
        calls: ~I64 := -1
        grid[index(&calls)][index(&calls)] += 40
        row: ~I64@ := grid[1]
        row[2] = 9
        42 if calls == 1 and grid[0][1] == 42 and grid[1][2] == 9 else 0
    """)
    check("""
        struct Board: cells: ~U8[2][3]
        board: ~Board := {[[1, 2, 3], [4, 5, 6]]}
        copy := board
        board.cells[1][2] = 255
        blank := Board{}
        42 if copy.cells[1][2] == 6 and board.cells[1][2] == 255 and blank.cells[1][2] == 0 else 0
    """)
    check("""
        total := (): I64 =>
            blocks := [[[one(), 2], [3, 4]], [[5, 6], [7, 14]]]
            sum: ~I64 := 0
            for block in blocks:
                for row in block:
                    for value in row: sum += value
            return sum
        one := () => 1
        total()
    """)

    check("""
        n := 1
        i: ~I64 := 0
        numbers: I64[n + 2] := [
            i, i += 1, i += 1,
        ]
        i = 0
        40 + numbers[(i += 1)] + i + numbers[0]
    """)
    check("""
        answer := (): I64 => flags: Bool[] := [false, true]; return 42 if flags[1] else 0
        answer()
    """)
    check("""
        alias Byte = U8
        struct Packet: marker: Byte
        highest := (): Byte => 255
        store := (p: ~Byte@, b: Byte): Byte => p@ = b; return p@
        low: Byte := 0
        buffer: ~Byte[] := [low, 65, +255]
        buffer[0] = 42
        packet := Packet{65}
        written := store(&buffer[1], 255)
        42 if buffer[0] == 42 and packet.marker == 65 and buffer[1] == written and buffer[2] == highest() else 0
    """)
    check("""
        pick := (): I64 => arr := [forward(), forward()]; return arr[1]
        forward := (): I64 => p := 42; return p
        pick()
    """)
    check("""
        second := (flag: Bool): I64 =>
            a: I64[] := [true, 42] if flag else [false, 0]
            b: ~I64[] := a
            b[0] = b[1]
            return b[0]
        second(true)
    """)
    (root / "lib.at").write_text("struct Box: n: ~I64\n")
    check("""
        import lib as item
        boxes: ~item.Box[] := [{10}, {20}]
        start := &boxes[0]
        for box: ~item.Box@ in boxes:
            @box.n += 5 if box == start else 7
        boxes[0].n + boxes[1].n
    """)
    check("""
        items: ~I64[] := [1, 2]
        saved: I64~@ := 0
        for item: I64@ in items:
            if item == &items[0]: saved = item
        items[0] = 42
        @saved
    """)
    check("""
        flags: ~Bool[] := [false, true]
        for flags: ~Bool@ in flags: flags@ = not @flags
        42 if flags[0] and not flags[1] else 0
    """)
    check("""
        import lib
        n: ~I64 := 0
        total: ~I64 := 0
        for box: lib.Box@ in [{n += 1}, make(n += 1)]:
            total += @box.n
        42 if total == 3 and n == 2 else 0
        make := (n: I64) => lib.Box{n}
    """)
    for source, error in [
        ("a := [1]; for p: ~I64@ in a: 0", "writable pointer requires writable storage"),
        ("for p: ~I64@ in [1]: 0", "writable pointer requires writable storage"),
        ("a: ~I64[] := [1]; for p: ~I64@ in (a if true else a): 0", "requires writable storage"),
        ("a: ~I64[] := [1]; for p: I64@ in a: p@ = 0", "assignment requires writable storage"),
        ("a: ~I64[] := [1]; for p: ~I64@ in a: p = 0", "assignment requires writable storage"),
        ("struct S: x: I64\na: ~S[] := [{1}]; for p: ~S@ in a: @p.x = 0", "requires writable storage"),
        ("a := [true]; for p: I64@ in a: 0", "expected pointer of type 'I64@'"),
        ("import lib\nstruct Box: n: ~I64\na := [Box{1}]; for p: lib.Box@ in a: 0", "expected pointer"),
        ("a := [1]; p: I64@ := a; for q: I64@ in p: 0", "reference iteration requires an array"),
        ("for p: I64@ from 0 to 2: 0", "reference iteration requires an array"),
        ("for p: I64~@ in [42]: 0", "binding mutability is not allowed"),
        ("for p: Missing@ in [42]: 0", "unknown type"),
    ]:
        check(source, error)
    check("""
        import lib
        get := (): I64 => boxes: lib.Box[2] := [lib.Box{1}, {20}]; return boxes[1].n
        boxes: ~lib.Box[] := [{1}, {20}]
        boxes[1].n += 2
        boxes[1].n + get()
    """)
    check("42 if [true, false][0] else 0")
    check("a: ~I64[] := [20]; a[0] + (a[0] += 2)")
    check("a := [42] if false else [0]; 42 - a[0]")
    check("runtimeLength := (n: I64) => n\na: I64[1 or runtimeLength(0)] := [42]; a[0]")
    check("""
        values: ~I64[] := [10, 20]
        total: ~I64 := 0
        for value in values:
            if value == 10:
                values[0] = 0
                values[1] = 32
            total += value
        total
    """)
    check("""
        struct Box: n: ~I64
        sum := (): I64 =>
            total: ~I64 := 0
            for box in [makeBox(12), makeBox(30)]: total += box.n
            return total
        makeBox := (n: I64) => Box{n}
        sum()
    """)
    check("""
        weight := (flag: Bool) => 21 if flag else 0
        to := [true, false]
        total: ~I64 := 0
        for to in to:
            for i from 0 to 2: total += weight(to)
        total
    """)
    check("""
        n: ~I64 := 0
        total: ~I64 := 0
        for value in [n += 1, n += 1, n += 1]:
            total += value
        n * 12 + total
    """)
    check("""
        values: ~I64[] := [10, 32]
        take: ~Bool := true
        total: ~I64 := 0
        for v in (values if take else [0, 0]):
            values[1] = 0
            take = false
            total += v
        total
    """)
    check("""
        n: ~I64 := 40
        result := n + if true:
            for unused in [n = 1, n += 1]: 0
            n
        else: 0
        result
    """)
    check("""
        sum := (values: I64@, count: I64): I64 =>
            total: ~I64 := 0
            for i from 0 to count: total += values[i]
            return total
        numbers: ~I64[3] := [10, 20, 12]
        sum(numbers, 3) + sum(0, 0)
    """)
    # The second argument writes to the same storage borrowed by the first.
    check("""
        pick := (p: I64@, i: I64) => p[i]
        a: ~I64[] := [0, 0]
        observed := pick(a, a[1] = 1)
        a[1] = 41
        observed + pick(a, 1)
    """)
    check("""
        forward := (p: Bool@): I64 => saved := p; return score(saved)
        score := (flags: Bool@) => 42 if @flags else 0
        flags := [true]
        forward(flags)
    """)
    (root / "lib.at").write_text("struct Box: n: ~I64\nread := (p: Box@) => (@p).n\n")
    check("""
        import lib
        second := (boxes: lib.Box@) => boxes[1].n
        boxes: lib.Box[] := [{20}]
        lib.read(boxes) + second([{0}, {22}])
    """)
    check("""
        second := (p: I64@) => p[1]
        n: ~I64 := 0
        part := second([n += 1, n += 1] if true else [0, 0])
        part + n * 20
    """)
    check("""
        bumpFirst := (p: ~I64@): Void => p@ = @p + 1
        numbers: ~I64[] := [41]
        bumpFirst(numbers)
        numbers[0]
    """)
    check("""
        read := (p: I64@) => @p
        update := (p: ~I64@, q: I64@): I64 =>
            alias := p
            stored := alias@ = read(p) + 1
            p[1] += stored
            return read(p if false else q) + p[1]
        a: ~I64[] := [19, 2]
        update(a, a)
    """)
    check("""
        import lib
        update := (p: ~lib.Box@): I64 =>
            p[1].n += p[0].n
            return lib.read(p)
        boxes: ~lib.Box[] := [{10}, {22}]
        update(boxes) + boxes[1].n
    """)
    check("""
        set := (flag: ~Bool@): Bool => flag@ = true; return flag@
        flags: ~Bool[] := [false]
        42 if set(flags) and flags[0] else 0
    """)
    # The target index runs once, before the RHS overwrites that same element.
    check("""
        index := (calls: ~I64@): I64 => calls[0] += 1; return calls[0]
        replace := (p: ~I64@): I64 => p[1] = 99; return 2
        update := (p: ~I64@, calls: ~I64@): I64 => stored := p[index(calls)] += replace(p); return stored
        values: ~I64[] := [0, 18]
        calls: ~I64[] := [0]
        stored := update(values, calls)
        stored + values[1] + calls[0] * 2
    """)
    check("""
        bump := (p: ~I64@): I64 => p@ = @p + 1; return p@
        count: ~I64 := 40
        alias := &count
        bump(alias)
        bump(&count)
        count
    """)
    check("""
        a: ~I64 := 20
        b: ~I64 := 0
        p: ~I64~@ := &a
        original: I64@ := p
        selected := p = &b
        selected@ = 1
        p@ = b + 21
        @original + b
    """)
    check("""
        import lib
        read := (box: lib.Box@): I64 => view: lib.Box@ := box; return @view.n
        boxes: ~lib.Box[] := [{0}, {21}]
        cursor: ~lib.Box~@ := 0
        cursor = boxes
        @cursor.n = 21
        view: lib.Box~@ := cursor
        view = &boxes[1] if true else 0
        read(view) + boxes[0].n
    """)
    check("""
        flag: ~Bool := false
        fixed: ~Bool@ := &flag
        fixed@ = true
        p: I64~@ := [1, 2]
        first := p[0] + p[1]
        p = [0, 39] if flag else [0, 0]
        result := first + p[1]
        p = 0
        result
    """)
    # Read the base pointer before the index expression rebinds it.
    check("""
        zero := (p: I64@) => @p - @p
        a := 20; b := 22
        p: I64~@ := &a
        old := p[zero((p = &b))]
        old + @p
    """)
    check("""
        readOr := (p: I64@, fallback: I64): I64 => fallback if p == 0 else @p
        a: ~I64 := 0; b: ~I64 := 0
        p: ~I64~@ := &a
        view: I64@ := p
        same: Bool := p == view and view == p
        moved := p != (p = &b)
        p = 0
        nulls := 0 == p and 0 != view and view != 0
        reads := readOr(p, 1) == 1 and readOr(view, 1) == 0
        42 if same and moved and p != view and nulls and reads else 0
    """)
    check("""
        import lib
        index := (calls: ~I64@): I64 => calls[0] += 1; return calls[0]
        boxes: ~lib.Box[] := [{1}, {1}]
        calls: ~I64 := -1
        distinct := &boxes[index(&calls)] != &boxes[index(&calls)]
        p: lib.Box@ := boxes
        selected := (&boxes[0] if distinct else 0) == (p if distinct else &boxes[1])
        42 if selected and calls == 1 else 0
    """)
    check("""
        struct Pair: x: I64; y: ~I64
        step := (calls: ~I64@): I64 => calls[0] += 1; return 1
        pairs: ~Pair[] := [{1, 10}, {2, 20}, {3, 12}]
        p: ~Pair~@ := pairs
        start: Pair@ := p
        calls: ~I64 := 0
        second := p += step(&calls)
        @second.y += 1
        end := 2 + second
        delta: I64 := start - end
        back := p -= step(&calls)
        forward := @(end - 1).y
        ok := delta == -3 and end - start == 3 and back == start and p == start and calls == 2
        42 if ok and pairs[1].y == 21 and forward == 12 else 0
    """)
    # A later operand can redirect p after the left operand captured its address.
    check("""
        offset := (view: I64@) => @view - 20
        values := [10, 21, 42]
        p: I64~@ := values
        chosen := p + offset((p = &values[1]))
        42 if chosen == p and @chosen == 21 and (p + -1)@ == 10 else 0
    """)
    check("""
        span := (p: I64@, q: I64@): I64 => advanced := p + stride(); return advanced - q
        stride := (): I64 => amount := 2; return amount
        values := [10, 20, 42]
        p: I64@ := values
        fromEnd := (0 if false else p) + (true if false else 2)
        42 if @fromEnd == 42 and span(p, &values[1]) == 1 else 0
    """)
    check("""
        set := (p: ~Bool@): Void => p@ = true
        change := (flag: ~Bool): Bool => set(&flag); return flag
        read := (p: Bool@) => @p
        original := (flag: Bool) => read(&flag)
        flag := false
        42 if change(flag) and not original(flag) else 0
    """)
    check("""
        import lib
        struct Outer: box: ~lib.Box
        bump := (p: ~I64@): I64 => p[0] += 1; return p[0]
        update := (p: ~Outer@) => bump(&(@p).box.n)
        obj: ~Outer := {{41}}
        update(&obj)
        lib.read(&obj.box)
    """)
    check("""
        nextIndex := (calls: ~I64@): I64 => calls[0] += 1; return calls[0]
        bump := (p: ~I64@): I64 => p@ = @p + 1; return p@
        update := (p: ~I64@) => bump(&p[0])
        calls: ~I64 := 0
        values: ~I64[] := [0, 40, 0]
        update(&values[nextIndex(&calls)])
        values[1] + calls
    """)
    # A later call can now mutate a named operand or initializer through its address.
    check("""
        struct Pair: a: I64; b: I64
        set := (p: ~I64@): I64 => p@ = 1; return p@
        sum := (a: I64, b: I64) => a + b
        n: ~I64 := 41
        a := n + set(&n)
        n = 41
        b := sum(n, set(&n))
        n = 41
        c := [n, set(&n)]
        n = 41
        d := Pair{n, set(&n)}
        42 if a == 42 and b == 42 and c[0] + c[1] == 42 and sum(..d) == 42 else 0
    """)

    # An inferred forward call preserves write access. An annotated result can drop it.
    check("""
        second := (p: ~I64@) => advance(p)
        advance := (p: ~I64@) => p + 1
        readOnly := (p: ~I64@): I64@ => p
        choose := (p: I64@, present: Bool): I64@ => p if present else 0
        values: ~I64[] := [7, 40]
        second(values)[0] += 2
        found := choose(readOnly(second(values)), true)
        42 if found == &values[1] and @found == 42 and choose(found, false) == 0 else 0
    """)
    assert "static const int64_t * at_fn_readOnly(" in (root / "main.c").read_text()
    check("""
        import lib
        select := (p: ~lib.Box@, n: I64): ~lib.Box@ =>
            if n == 0: p
            else: select(p + 1, n - 1)
        boxes: ~lib.Box[] := [{1}, {40}]
        @(select(boxes, 1)).n += 2
        boxes[1].n
    """)
    check("""
        relay := (p: Bool@): Bool@ => alias: Bool@ := p; return &@alias
        absent := (): Bool@ => 0
        flag := true
        42 if relay(&flag)@ and absent() == 0 else 0
    """)
    check("""
        select := (p: I64@): I64@ =>
            local := 1
            cursor: I64~@ := &local
            cursor = p
            return cursor
        value := 42
        select(&value)@
    """)
    # Prefix @ binds before a subscript. Postfix @ follows the lookup result.
    check("""
        enum Labels: First = "A"; Second = "*"
        slots := Labels
        i := Second
        p := &slots
        word := @p[i]
        42 if word@ == 42 and slots[i]@ == 42 else 0
    """)
    # Both spellings name writable storage. A computed target runs once and
    # a compound update captures its old value before the RHS writes to it.
    check("""
        select := (p: ~I64@, calls: ~I64@): ~I64@ => @calls += 1; return p
        replace := (p: ~I64@): I64 => p@=100; return 2
        x: ~I64 := 0
        calls: ~I64 := 0
        p := &x
        @p = 40
        result := select(p, &calls)@ += replace(p)
        42 if x == 42 and result == 42 and calls == 1 else 0
    """)
    check("""
        relay := (slot: I64@@): I64@ => slot@
        struct Cursor: p: I64~@
        redirect := (slot: I64~@@, dest: I64@): Void => @slot = dest
        a := 10
        b := 42
        cursor: ~Cursor := {&a}
        slot: I64~@@ := &cursor.p
        redirect(slot, &b)
        42 if relay(slot) == &b and slot[0][0] == 42 else 0
    """)
    check("""
        borrow := (p: ~I64@): ~I64@ => slot := &p; return @slot
        n: ~I64 := 0
        p := borrow(&n)
        slot := &p
        indirect: ~I64@@@ := &slot
        indirect@@@ = 42
        n
    """)
    # Snapshot the store destination before the RHS redirects the caller's pointer.
    check("""
        redirect := (slot: ~I64~@@, dest: ~I64@): I64 => @slot = dest; return 21
        a: ~I64 := 0
        b: ~I64 := 0
        p: ~I64~@ := &a
        p@ = redirect(&p, &b)
        p[0] = redirect(&p, &a)
        a + b
    """)
    check("""
        a := 1; b := 42
        first := &a; second := &b
        p: I64@~@ := &first
        p = &second
        @@p
    """)
    check("""
        redirect := (slot: I64~@@, dest: I64@): Void => slot@ = dest
        a := 1; b := 20; c := 22
        slots: I64~@[2] := [&a, 0]
        redirect(slots, &b)
        slots[1] = &c
        aliases := slots
        slots[0] = 0
        total: ~I64 := 0
        for p in aliases: total += p@
        for slot: I64~@@ in slots: slot@ = &a
        42 if total == 42 and slots[1] == &a else 0
    """)
    check("""
        a: ~I64 := 20
        b: ~I64 := 21
        fixed := [&a, &b]
        fixed[0]@ += 1
        fixed[0]@ + fixed[1]@
    """)
    check("""
        struct Route: legs: ~Leg[1 + 1]
        struct Leg: points: ~I64[2]; next: Route@[1]
        second := (route: ~Route@): ~I64@ => @route.legs[1].points
        fill := (values: ~I64@, n: I64): Void => values[0] += n
        struct Args: data: ~I64[2]; n: I64
        args: ~Args := {data = [1, 2], n = 19}
        fill(..args)
        route: ~Route := {}
        route.legs[1].points[0] = args.data[0]
        before := route
        p := second(&route)
        for v: ~I64@ in route.legs[1].points: v@ += 1
        p[0] + p[1] + before.legs[1].points[0]
    """)
    check("""
        struct Buffer: data: ~U8[3]
        make := (): Buffer => {"AB"}
        set := (p: ~U8@, n: U8): Void => p[1] = n
        get := (p: U8@) => p[0]
        b: ~Buffer := make()
        set(b.data, 21)
        picked: U8@ | Bool := b.data if true else false
        b.data[0] = 21
        n: U8 := get(picked) if picked is U8@ else 0
        n + b.data[1]
    """)
    # Borrow the selected field before the next argument redirects the base.
    check("""
        struct Row: data: ~I64[1]
        redirect := (slot: ~Row~@@, other: ~Row@): I64 => slot@ = other; return 21
        put := (data: ~I64@, n: I64): Void => data[0] = n
        a: ~Row := {}; b: ~Row := {}
        p: ~Row~@ := &a
        put(@p.data, redirect(&p, &b))
        @p.data[0] = redirect(&p, &a)
        a.data[0] + b.data[0]
    """)
    local_address = "cannot return the address of a local"
    param_address = "cannot return the address of a value parameter"
    for source, error in [
        ("f := (): I64@ => n := 1; return &n", local_address),
        ("f := (p: I64@) => &p", param_address),
        ("f := (p: I64@): I64@@ => copy := p; return &copy", local_address),
        ("f := (): I64@ => n := 1; p := &n; slot := &p; return slot@", local_address),
        ("f := (): I64@ => n := 1; p := &n; slot := &p; triple := &slot; return triple[0][0]", local_address),
        ("f := (n: ~I64): ~I64@ => &n", param_address),
        ("import lib\nf := (b: lib.Box) => &b.n", param_address),
        ("f := (): I64@ => a := [1]; p := &a[0]; return 0 + p", local_address),
        ("f := (p: I64@, yes: Bool): I64@ => n := 1; return p if yes else &n", local_address),
        ("f := (): I64@ => [1, 2]", "cannot return a pointer to local array storage"),
        ("f := (): I64@ => a := [1]; p: I64@ := a; return p", "cannot return a pointer to local array storage"),
        ("f := (p: I64@): ~I64@ => p", "requires writable storage"),
        ("f := (p: I64@): Bool@ => p", "expected pointer of type 'Bool@'"),
        ("f := (p: ~I64@): I64@ => p\nn: ~I64 := 1; f(&n)@ = 2", "requires writable storage"),
        ("f := (): I64@ => 1", "expected pointer of type 'I64@'"),
        ("f := (): I64@ 0", "expected '=>' before function body"),
    ]:
        check(source, error)

    for source, error in [
        ("p: @I64 := 0", "pointer types use postfix '@'"),
        ("f := (): @~I64 => 0", "pointer types use postfix '@'"),
        ("p: I64~ := 0", "expected '@' after pointer qualifier"),
        ("f := (p: I64@@) => @p = 0", "assignment requires writable storage"),
        ("f := (p: I64~@@) => p@@ = 1", "assignment requires writable storage"),
        ("f := (p: ~I64~@@): I64~@@ => p", "expected pointer of type 'I64~@@'"),
        ("f := (p: I64~@@): ~I64~@@ => p", "expected pointer of type '~I64~@@'"),
        ("f := (p: ~I64@@): ~I64~@@ => p", "writable pointer requires writable storage"),
        ("p: I64@[1] := [0]; p[0] = 0; 0", "assignment requires writable storage"),
        ("n := 1; p: ~I64@[] := [&n]", "writable pointer requires writable storage"),
        ("n := 1; p: I64~@[] := [&n]; p[0]@ = 2", "assignment requires writable storage"),
        ("n: ~I64 := 1; p := [&n]; q: I64@@ := p", "expected pointer"),
        ("p: I64[4]@ := 0", "pointers to whole arrays"),
        ("p: I64@ := 0; q: Bool@ := 0; p == q", "pointers to the same type"),
        ("import lib\nstruct Box: n: ~I64\np: Box@ := 0; q: lib.Box@ := 0; p != q", "pointers to the same type"),
        ("p: Bool@ := 0; false == p", "literal 0"),
        ("p: I64@ := 0; p != 1", "literal 0"),
        ("p: I64@ := 0; zero := 0; zero == p", "literal 0"),
        ("p: I64@ := 0; p == (1 - 1)", "literal 0"),
        ("p: I64@ := 0; values := [1]; p == values", "pointers to the same type"),
        ("p: I64@ := 0; p < 0", "unexpected pointer value"),
        ("a: ~I64 := 1; p: ~I64@ := &a; p = &a; 0", "assignment requires writable storage"),
        ("a: ~I64 := 1; p: I64~@ := &a; p@ = 2", "assignment requires writable storage"),
        ("a := 1; p: ~I64@ := &a", "requires writable storage"),
        ("a := [1]; p: ~I64~@ := 0; p = a; 0", "requires writable storage"),
        ("a: ~I64 := 1; p: I64~@ := &a; q: ~I64@ := (p = &a)", "requires writable storage"),
        ("b: ~Bool := true; p: ~I64~@ := 0; p = &b; 0", "expected pointer of type '~I64@'"),
        ("p: I64@ := 1", "expected pointer of type 'I64@'"),
        ("p: I64~@ := 0; p = 42; 0", "expected pointer of type 'I64@'"),
        ("f := (p: ~I64@) => p@ = 1\nn := 0; f(&n)", "requires writable storage"),
        ("f := (p: ~I64@) => @p\ng := (n: I64) => f(&n)", "requires writable storage"),
        ("f := (p: ~I64@) => @p\na := [0]; f(&a[0])", "requires writable storage"),
        ("f := (p: ~I64@) => @p\ng := (q: I64@) => f(&q[0])", "requires writable storage"),
        ("struct S: n: ~I64\ns := S{0}; p := &s.n; p@ = 1", "requires writable storage"),
        ("struct S: n: I64\ns: ~S := {0}; p := &s.n; p@ = 1", "requires writable storage"),
        ("a := [1]; p := &a[1]", "array index out of bounds"),
        ("x := 1; p := &(x + 1)", "address of a temporary"),
        ("struct S: n: I64\nmake := () => S{1}\np := &make().n", "address of a temporary"),
        ("p := &[1][0]", "address of a temporary"),
        ("a := [1]; p := &a", "pointers to whole arrays"),
        ("f := (p: ~I64@) => p@ = 1\na := [0]; f(a)", "requires writable storage"),
        ("f := (p: ~I64@) => p[0] += 1\nf([0])", "requires writable storage"),
        ("f := (p: ~I64@) => p@ = 1\ng := (q: I64@) => f(q)", "requires writable storage"),
        ("f := (p: ~I64@) => p@ = 1\ng := (p: ~I64@, q: I64@) => f(p if true else q)",
         "requires writable storage"),
        ("f := (p: I64@) => p@ = 1", "assignment requires writable storage"),
        ("f := (p: ~I64@, q: ~I64@) => p = q", "assignment requires writable storage"),
        ("f := (p: ~I64@) => *p = 3", "expected an expression"),
        ("f := (p: I64@) => @p += 3", "requires writable storage"),
        ("f := (p: I64@) => p@ *= 3", "requires writable storage"),
        ("getPoint := (p: I64@) => p\nx := 42; @getPoint(&x)", "dereference requires a pointer"),
        ("f := (p: ~I64@) => p@ = (p[0] += 1)", "assignments cannot be nested"),
        ("f := (p: ~I64@) => (p@ = 1)@ = 2", "assignments cannot be nested"),
        ("f := (p: ~Bool@) => p@ = 42", "expected type 'Bool'"),
        ("f := (p: ~Bool@) => p[0] += 1", "expected type 'Bool'"),
        ("f := (p: ~I64@) => @p\na: ~Bool[] := [true]; f(a)", "expected pointer of type '~I64@'"),
        ("f := () => 5@ = 1", "dereference requires a pointer"),
        ("struct S: n: I64\nf := (p: ~S@) => p[0].n = 2", "assignment requires writable storage"),
        ("struct S: n: ~I64\nf := (p: ~S@) => p@ = S{0}", "assignment requires a scalar target"),
        ("f := (p: I64@) => p[0] = 1", "assignment requires writable storage"),
        ("struct Box: n: ~I64\nf := (p: Box@) => p[0].n += 2", "assignment requires writable storage"),
        ("f := (p: I64@, q: I64@) => p = q", "assignment requires writable storage"),
        ("f := (p: I64@) => @p\na := [true]; f(a)", "pointer"),
        ("f := (p: I64@) => @p\nf(42)", "pointer"),
        ("f := (p: I64@) => @p\ng := (q: Bool@) => f(q)", "pointer"),
        ("f := (p: I64@) => p + p", "cannot add two pointers"),
        ("f := (p: I64@) => 1 - p", "cannot subtract a pointer from an integer"),
        ("f := (p: I64@, q: Bool@) => p - q", "pointers to the same type"),
        ("p: I64~@ := 0; p *= 2; 0", "pointer compound assignment"),
        ("p: I64~@ := 0; p += p; 0", "unexpected pointer value"),
        ("p: I64@ := 0; p -= 1; 0", "assignment requires writable storage"),
        ("f := (p: I64@) => (p + 1)@ = 5", "requires writable storage"),
        ("f := (p: I64@, q: ~I64@) => ((p if false else q) + 1)@ = 5", "requires writable storage"),
        ("struct S: x: I64\nf := (p: I64@) => p + S{1}", "expected type 'I64'"),
        ("f := (p: I64@) => -p", "unexpected pointer value"),
        ("f := () => @42", "dereference requires a pointer"),
        ("for x in 5: 0", "'in' iteration requires an array"),
        ("for x in [42]: x = 1", "assignment requires writable storage"),
        ("struct Box: n: ~I64\nb: ~Box[] := [{42}]\nfor x in b: x.n += 1",
         "assignment requires writable storage"),
        ("for x in [42]: x := 1", "duplicate local name"),
        ("for x in [42]: x\nx", "unknown name"),
        ("a := [1, 2]; a[2]", "array index out of bounds"),
        ("a: ~I64[] := [1]; a[-1] = 2", "array index out of bounds"),
        ("n := 1; a: ~I64[] := [1]; a[n + 0] += 2", "array index out of bounds"),
        ("a := [1]; a[0] += 1", "assignment requires writable storage"),
        ("a: ~I64[] := [1]; b := a; b[0] = 2", "assignment requires writable storage"),
        ("a: ~I64[] := [1]; a = [2]; 0", "assignment requires a scalar target"),
        ("a: I64[3] := [1, 2]", "array length does not match"),
        ("a: I64[] := [1] if true else [1, 2]", "conditional branches must supply the same array length"),
        ("a := [1, 2]; b: Bool[] := a", "array element types do not match"),
        ("a := [1, 2]; b: I64[1] := a", "array length does not match"),
        ("n: ~I64 := 2; a: I64[n] := [1, 2]", "array length must be a compile-time integer"),
        ("f := () => 1\na: I64[if true: f(); 1\nelse: 0] := [42]", "array length must be a compile-time integer"),
        ("a: I64[0] := []", "array length must be positive"),
        ("a := []", "zero-length arrays"),
        ("a := [[1], [2, 3]]", "array rows must have the same length"),
        ("a: I64[2][3] := [[1, 2], [3, 4, 5]]", "array length does not match"),
        ("a: I64[2][3] := [[1, 2, 3]]", "array length does not match"),
        ("a := [[1, 2], [3, 4]]; a[2][0]", "array index out of bounds"),
        ("a := [[1, 2], [3, 4]]; a[1][2]", "array index out of bounds"),
        ("a := [[42]]; a[0][0] = 1", "assignment requires writable storage"),
        ("struct S: m: I64[2][0]", "array length must be positive"),
        ("struct S: m: I64[2][]", "array fields require an explicit length"),
        ("a: I64[2][] := [[1], [2]]", "inner array dimensions require an explicit length"),
        ("n: ~I64 := 2; a: I64[1][n] := [[0, 0]]", "array length must be a compile-time integer"),
        ("enum R from 1 to 2: One\nstruct S: m: R[1][2]\ns := S{}", "requires an explicit initializer"),
        ("a := [[1]]; p: I64@ := a", "expected pointer"),
        ("f := (): I64@ => a := [[1]]; return a[0]", "local array storage"),
        ("a := [1, false]", "inferred array elements must have the same type"),
        ("a: Bool[] := [42]", "expected type 'Bool'"),
        ("b: U8 := -1", "outside U8 range"),
        ("a: U8[] := [0, 256]", "outside U8 range"),
        ("a: ~U8[] := [0]; a[0] = -1", "outside U8 range"),
        ("f := (b: U8) => b\nf(256)", "outside U8 range"),
        ("f := (): U8 => 256", "outside U8 range"),
        ("n := 65; b: U8 := n", "expected type 'U8'"),
        ("b: U8 := true", "expected type 'U8'"),
        ("a: I64[] := 1", "expected an array"),
        ("a := 2; a[0]", "indexing requires an array"),
        ("struct S: n: I64\na := [42]; a[S{0}]", "expected type 'I64'"),
        ("f := () => [42]", "array return types"),
        ("f := (x: I64[1]) => 42", "array parameters"),
        ("f := (): I64[1] => [42]", "array return types"),
        ("struct S: x: I64[]", "array fields require an explicit length"),
        ("struct S: x: I64[0]", "array length must be positive"),
        ("size := () => 2\nstruct S: x: I64[size()]", "array length must be a compile-time integer"),
        ("struct S: x: S[1]", "recursive structure has no finite by-value layout"),
        ("struct S: x: I64[S{}.x[0]]", "recursive array field length"),
        ("struct S: x: I64[2]\ns := S{[1]}", "array length does not match"),
        ("struct S: x: I64[2]\ns: ~S := {}; s.x[0] = 1", "assignment requires writable storage"),
        ("struct S: x: ~I64[2]\ns := S{}; s.x[0] = 1", "assignment requires writable storage"),
        ("struct S: x: I64[2]\ns := S{}; s.x[2]", "array index out of bounds"),
        ("struct S: x: I64[2]\nbad := (s: S): I64@ => s.x", "local array storage"),
        ("enum Code from 1 to 2: One\nstruct S: x: Code[1]\ns := S{}", "requires an explicit initializer"),
    ]:
        check(source, error)
