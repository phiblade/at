"""Exercise the At compiler on reproducible programs using only the Python standard library."""
import argparse
import os
from pathlib import Path
import random
import re
import subprocess
from tempfile import TemporaryDirectory
import time


def run(command, root, *, expected=0, env=None):
    result = subprocess.run(command, cwd=root, text=True, capture_output=True, timeout=60, env=env)
    if result.returncode != expected:
        raise RuntimeError(f"{command} exited {result.returncode}, expected {expected}\n"
                           f"{result.stdout}{result.stderr}")
    return result


def build_and_run(at, root, *args):
    for profile in ("--debug", "--release"):
        run([at, "main.at", profile, "-o", "program", *args], root)
        run([root / "program"], root)


def expression(rng, depth):
    """This small grammar uses the same integer and branching semantics in At and Python."""
    if depth == 0 or rng.randrange(5) == 0:
        return rng.choice(("x", "peek()", "0", str(rng.randint(-12, 12))))
    a = expression(rng, depth - 1)
    op = rng.choice(("mark", "*", "+", "-", "and", "or", "mix", "if"))
    if op == "mark":
        return f"mark({a})"
    if op == "*":
        return f"({a} * {rng.randrange(5)})"
    b = expression(rng, depth - 1)
    if op == "mix":
        return f"mix({a}, {b})"
    if op == "if":
        condition = expression(rng, depth - 1)
        return f"({a} if {condition} < {rng.randrange(8)} else {b})"
    return f"({a} {op} {b})"


def expressions(at, root, rng):
    declarations = [
        "import @stdio",
        "mark := (trace: ~I64@, v: I64): I64 =>",
        "    trace @= (@trace * 19 + 1 + (v & 7)) % 65521",
        "    return v",
        "mix := (a: I64, b: I64) => 3 * a - b",
    ]
    # Independent interpreter for the generated grammar. Its inputs contain only
    # the operators, bounded literals and identifiers constructed by expression().
    checks = ["verify := (): I64 =>", "    trace: ~I64 := 0"]
    for i in range(64):
        expr = expression(rng, 5)
        code = compile(expr, "<generated expression>", "eval")
        source = expr.replace("peek()", "(@trace)").replace("mark(", "mark(trace, ")
        declarations.append(f"expr{i} := (x: I64, trace: ~I64@): I64 => {source}")
        for x in rng.sample(range(-20, 21), 4):
            trace = rng.randrange(32)

            def mark(value):
                nonlocal trace
                trace = (trace * 19 + 1 + (value & 7)) % 65521
                return value

            checks.append(f"    trace = {trace}")
            expected = eval(code, {"__builtins__": {}},
                            {"x": x, "peek": lambda: trace, "mark": mark, "mix": lambda a, b: 3 * a - b})
            checks.extend([f"    if expr{i}({x}, &trace) != {expected} or trace != {trace}:",
                           f'        stdio.puts("expr{i}, x={x}: {expr}")', "        return 1"])
    (root / "main.at").write_text("\n".join(declarations + checks + ["    return 0", "verify()", ""]))
    build_and_run(at, root)


def block(rng, depth, loop):
    """Return a random statement list as parallel At and Python source lines."""
    at, py = [], []
    for _ in range(rng.randint(1, 4)):
        kinds = ["mark", "discard", "guard", "set"]
        if depth:
            kinds += ["if", "if", "for", "while", "do", "match", "match"]
        if loop:
            kinds += ["jump", "jump"]
        kind = rng.choice([*kinds, "return"] if depth < 3 else kinds)
        call = f"mark(t, {rng.randrange(9)})"
        value = rng.choice(("v", "t[0]", call))
        test = f"{value} % {rng.randint(2, 5)} {rng.choice(('==', '!=', '<', '>', '<=', '>='))} {rng.randrange(4)}"
        if rng.randrange(3) == 0:
            test = f"({test} {rng.choice(('and', 'or'))} {call} % 2 == {rng.randrange(2)})"
        if rng.randrange(4) == 0:
            test = f"not {test}"
        if kind == "mark":
            at.append(call)
            py.append(call)
        elif kind == "discard":
            line = f"{test} {rng.choice(('and', 'or'))} {call} > 3"
            at.append(line)
            py.append(line)
        elif kind == "guard":
            word = rng.choice(("if", "unless"))
            at.append(f"{call} {word} {test}")
            py.append(f"if {'not ' if word == 'unless' else ''}({test}): {call}")
        elif kind == "set":
            line = f"v = (v * 7 + {value}) % 1009"
            at.append(line)
            py.append(line)
        elif kind == "return":
            line = f"return v + {rng.randrange(9)}"
            at.append(f"if {test}: {line}")
            py.append(f"if {test}: {line}")
        elif kind == "jump":
            line = f"if {test}: {rng.choice(('break', 'continue'))}"
            at.append(line)
            py.append(line)
        elif kind == "if":
            word = rng.choice(("if", "unless"))
            a, b = block(rng, depth - 1, loop)
            at.extend([f"{word} {test}:", *a])
            py.extend([f"if {'not ' if word == 'unless' else ''}({test}):", *b])
            for _ in range(rng.randrange(3)):
                other = f"{call} % 3 == {rng.randrange(3)}"
                a, b = block(rng, depth - 1, loop)
                at.extend([f"elif {other}:", *a])
                py.extend([f"elif {other}:", *b])
            if rng.randrange(2):
                a, b = block(rng, depth - 1, loop)
                at.extend(["else:", *a])
                py.extend(["else:", *b])
        elif kind == "for":
            a, b = block(rng, depth - 1, True)
            start, stop, step = rng.randrange(4), rng.randrange(6), rng.choice((1, 2, -1))
            at.extend([f"for i{depth} from {start} to {stop} by {step}:", f"    mark(t, i{depth})", *a])
            py.extend([f"for i{depth} in range({start}, {stop}, {step}):", f"    mark(t, i{depth})", *b])
        elif kind in ("while", "do"):
            # A counter that advances first keeps 'continue' from looping forever.
            name = f"n{depth}"
            a, b = block(rng, depth - 1, True)
            limit = rng.randrange(5)
            step = f"    {name} += 1"
            if kind == "while":
                at.extend(["if true:", f"    {name}: ~I64 := 0", f"    while {name} < {limit}:", f"    {step}",
                           *("    " + line for line in a)])
                py.extend([f"{name} = 0", f"while {name} < {limit}:", step, *b])
            else:
                at.extend(["if true:", f"    {name}: ~I64 := 0", "    do:", f"    {step}",
                           *("    " + line for line in a), f"    while {name} < {limit} and {call} != 9"])
                py.extend([f"{name} = 0", f"while {name} == 0 or ({name} < {limit} and {call} != 9):", step, *b])
        elif kind == "match":
            a, b = block(rng, depth - 1, loop)
            c, d = block(rng, depth - 1, loop)
            at.extend([f"match {value} % 3:", f"    {rng.randrange(3)}:", *("    " + line for line in a), "    _:",
                       *("    " + line for line in c), f"    *: mark(t, {depth})"])
            label = at[-len(a) - len(c) - 3].strip(" :")
            py.extend(["try:", f"    if {value} % 3 == {label}:", *("    " + line for line in b), "    else:",
                       *("    " + line for line in d), "finally:", f"    mark(t, {depth})"])
    return ["    " + line for line in at], ["    " + line for line in py]


def statements(at, root, rng):
    """Compare control flow, jumps, cleanup and discarded conditions with Python."""
    source = ["import * as stdio from \"stdio\"", "mark := (t: ~I64@, v: I64): I64 =>",
              "    t[0] = (t[0] * 19 + 1 + v) % 65521", "    return (v * 5 + t[0]) % 10"]
    checks = ["verify := (): I64 =>", "    t: ~I64[1] := [0]"]

    def mark(t, v):
        t[0] = (t[0] * 19 + 1 + v) % 65521
        return (v * 5 + t[0]) % 10

    for i in range(24):
        body, model = block(rng, 3, False)
        source.extend([f"run{i} := (v: ~I64, t: ~I64@): I64 =>", *body, "    return v"])
        scope = {"mark": mark}
        exec("\n".join([f"def run(v, t):", *model, "    return v"]), scope)
        for v in rng.sample(range(100), 3):
            t = [v % 7]
            expected = scope["run"](v, t)
            checks.extend([f"    t[0] = {v % 7}", f"    if run{i}({v}, t) != {expected} or t[0] != {t[0]}:",
                           f'        stdio.puts("run{i}({v})")', "        return 1"])
    (root / "main.at").write_text("\n".join([*source, *checks, "    return 0", "verify()", ""]))
    build_and_run(at, root)


def diagnostics(at, root, rng):
    """Reject known syntax, name and type errors before invoking the C compiler."""
    for i in range(64):
        expr = expression(rng, 3).replace("peek()", "x").replace("mark(", "identity(")
        prefix = ("mix := (a: I64, b: I64) => a - b\nidentity := (v: I64) => v\n"
                  f"f{i} := (x: I64): I64 =>\n    v := {expr}\n")
        body, diagnostic = rng.choice([
            (f"    return v + absent{i}", "unknown name"),
            (f"    v := {rng.randrange(100)}\n    return v", "duplicate local name"),
            ("    v += x\n    return v", "assignment requires writable storage"),
            (f"    return (v + {rng.randrange(10)}", "expected ')'"),
            ("    return v +", "expected an expression"),
            (f"    small: U8 := {rng.randrange(256, 999)}\n    return I64(small)", "outside U8 range"),
        ])
        (root / "main.at").write_text(prefix + body + "\n")
        r = run([at, "main.at"], root, expected=1, env={**os.environ, "CC": str(root / "unused-cc")})
        if not re.search(r"main\.at:5:\d+: error: [^\n]*" + re.escape(diagnostic), r.stderr):
            raise RuntimeError(f"missing {diagnostic!r} for\n{prefix}{body}\n{r.stderr}")


def cleanups(at, root, rng):
    # Repeated recovery with exactly enough live slots also checks slot reuse.
    source = """struct Low: n: I64
struct Wrapped: n: I64
read := (v: I64): I64 throws Low =>
    if v < 0: throw Low{v}
    return v
wrap := (v: I64, closes: ~I64@): I64 throws Wrapped =>
    read(v) ?:
        Low: Wrapped((err) => {err.n})
        *: @closes += 1
recover := (v: I64, closes: ~I64@): I64 =>
    wrap(v, closes) ?: Wrapped: (err) => 42 - err.n
verify := (): I64 =>
    closes: ~I64 := 0
"""
    cases = []
    for i in range(64):
        value = rng.randint(-20, 20)
        expected = 42 - value if value < 0 else value
        cases.append(f"    if recover({value}, &closes) != {expected} or closes != {i+1}: return 1")
    (root / "main.at").write_text(source + "\n".join([*cases, "    return 0", "verify()", ""]))
    build_and_run(at, root, "--exception-slots", "2")


def unsigned_constants(at, root):
    """Compare folded and runtime conditions, patterns and comparisons across all U64 bits."""
    high = 1 << 63
    maximum = (1 << 64) - 1
    masks = [(0, "U64(0)"), (maximum, "!U64(0)")]
    masks.extend((1 << bit, f"U64(1) << {bit}") for bit in range(64))
    ops = ["==", "!=", "<", ">", "<=", ">="]
    checks = ["import flags", "import @stdio", "verify := (): I64 =>"]
    flags = ["truth := (x: U64): I64 => 41 if x else 1",
             "classify := (x: U64): I64 =>", "    match x:",
             "        0: 2", f"        {high}: 3", f"        {maximum}: 4", "        _: 5",
             "compare := (x: U64, y: U64): I64 => " +
             " + ".join(f"({1 << i} if x {op} y else 0)" for i, op in enumerate(ops))]
    for i, (value, expr) in enumerate(masks):
        flags.append(f"mask{i} := {expr}")
        # Compare each computed mask to a literal with only the high bit set.
        comparisons = (value == high, value != high, value < high, value > high,
                       value <= high, value >= high)
        expected = sum(1 << bit for bit, result in enumerate(comparisons) if result)
        for name, args, answer in [
            ("truth", "", 41 if value else 1),
            ("classify", "", {0: 2, high: 3, maximum: 4}.get(value, 5)),
            ("compare", f", U64({high})", expected),
        ]:
            flags.append(f"{name}{i} := {name}(mask{i}{args})")
            checks.extend([f"    if flags.{name}{i} != {answer} or "
                           f"flags.{name}(flags.mask{i}{args}) != {answer}:",
                           f'        stdio.puts("{name}({expr})")', "        return 1"])
    (root / "flags.at").write_text("\n".join(flags) + "\n")
    (root / "main.at").write_text("\n".join(checks + ["    return 0", "verify()", ""]))
    build_and_run(at, root)


def modules(at, root, rng, size):
    """A chain with extra diamond edges, shared static data and a same-named dependency."""
    app = root / "game"
    dep = root / "external"
    app.mkdir(exist_ok=True)
    dep.mkdir(exist_ok=True)
    (dep / "root.at").write_text("value := 7\n")
    (app / "scores.at").write_text("value := 19\n")
    graph = ["--package", "app", str(app), "--as", "game", "--dep", "app", "scores", "dep",
             "--package", "dep", str(dep)]
    values = []
    imports = []
    for i in range(size):
        offset = rng.randint(1, 100)
        parents = [] if i == 0 else sorted({i - 1, rng.randrange(i)})
        names = [f"import node{j} as p{j}" for j in parents]
        total = " + ".join([str(offset), *(f"p{j}.value" for j in parents)])
        (app / f"node{i}.at").write_text("\n".join([*names, f"value := ({total}) % 251", ""]))
        values.append((offset + sum(values[j] for j in parents)) % 251)
        imports.append(f"import node{i} as n{i}")
    imports.extend(["import @scores as external", "import scores as local"])
    # Check each node independently so swapping values cannot cancel out.
    body = ["verify := (): I64 =>",
            *(f"    if n{i}.value != {value}: return 1" for i, value in enumerate(values)),
            "    return 0 if local.value == 19 and external.value == 7 else 1", "verify()", ""]
    for _ in range(2):
        rng.shuffle(imports)
        (app / "main.at").write_text("\n".join(imports + body))
        build_and_run(at, app, *graph)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("at", type=Path)
    parser.add_argument("--seed", type=int, default=20261206)
    parser.add_argument("--seeds", type=int, default=4)
    parser.add_argument("--modules", type=int, nargs="+", default=[16, 64, 256])
    args = parser.parse_args()
    if args.seeds < 1 or min(args.modules) < 1:
        parser.error("seed count and module counts must be positive")
    at = args.at.resolve()
    with TemporaryDirectory() as temp:
        unsigned_constants(at, Path(temp))
    for seed in range(args.seed, args.seed + args.seeds):
        print(f"seed {seed}", flush=True)
        with TemporaryDirectory() as temp:
            root = Path(temp)
            rng = random.Random(seed)
            expressions(at, root, rng)
            statements(at, root, rng)
            cleanups(at, root, rng)
            diagnostics(at, root, rng)
    for size in args.modules:
        with TemporaryDirectory() as temp:
            start = time.monotonic()
            modules(at, Path(temp), random.Random(args.seed), size)
            print(f"{size} modules, two import orders and two profiles: {time.monotonic()-start:.2f}s",
                  flush=True)
    print(f"Passed per profile: {args.seeds * 256} expression/trace checks, {args.seeds * 72} control-flow checks, "
          f"{args.seeds * 64} recovery/cleanup checks and 66 compile-time/runtime U64 masks. "
          f"Rejected {args.seeds * 64} invalid programs.")


if __name__ == "__main__":
    main()
