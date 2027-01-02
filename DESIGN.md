# at Language Design Draft

`at` is a statically typed language designed for concise source code, fast compilation, C-like runtime performance, and explicit memory management. This draft records the current design and its open questions. The compiler is written in C and translates `.at` files to C11.

Rust is a reference for systems programming features. Where the languages solve the same problem, the goal is for the At version to be easier to read at a glance. Compare syntax using a complete example. For enums, read the declaration, construct a value, then match on it and use the data it carries.

## Names and source conventions

Source files use `.at` and kebab-case filenames. Types, including built-in types, use PascalCase. Functions, fields, and ordinary locals use camelCase. Named constants use `SCREAMING_SNAKE_CASE`. These are [style conventions](manual.md#idiomatic-at). The compiler does not enforce casing.

Names have fixed declared or inferred types. A variant can hold values of different types. An inner scope can shadow an outer name. Each name is declared once per scope. Two functions with the same name in one module are an error, even when their parameters differ.

```text
value: ~I64 := 5
value = 6
value = "hello"  # Type error.

if condition:
	value := "hello"
	# This is a separate inner name.
```

## Statements and blocks

Indentation defines blocks. Tabs are the intended indentation style; exact whitespace validation remains unspecified. Aggregate declarations and control-flow headers introduce blocks with a colon. Named functions and lambdas introduce their bodies with `=>`.

A newline ends a statement. A semicolon separates statements on the same line and is an error immediately before a newline. A period denotes member access.

```text
a := 1; b := 2

if ready: work(); finish()
afterward()
```

Both work() and finish() belong to the inline if body. An inline block consumes the rest of its logical line. An inline lambda body also ends at the closing delimiter of its enclosing construct or at a comma that separates entries in its enclosing list.

Newlines or semicolons separate structure and union member declarations. Structure initializers, arrays, parameter lists, argument lists, and lists of selected import names use commas and allow a trailing comma.

A comma-separated list can continue on the next line after a comma. A delimited list can also break just after its opening delimiter or just before its matching closing delimiter. Multiline arithmetic must be split into intermediate expressions, including inside grouping parentheses.

### Source formatting

For a function call, keep the whole line together through column 100, counting indentation and
everything after the closing parenthesis.

If a natural group fits beside the opening `(` and the rest fits on one
continuation line, break after the comma and align under the first argument.
In this Warlock call, the projectile’s direction and speed stay together.

```text
        if archer.timer <= 0:
            projectiles.launch(world, room, actor, bullet, origin,
                               archer.direction, constants.tileSize * 7.5)?
```

Otherwise, break immediately after `(`, indent the arguments one level and
align the closing `)` with the start of the statement. Related arguments
can share a line.

Keep a callable signature on one line when it fits through the body arrow.
When parameters or exceptions wrap, indent them one level. Give each item
its own line through 16 items and pack longer lists to 100 columns. Apply
the limit to each list independently. When an exception list wraps, put the
body arrow on its own line at the declaration indent. The body uses its usual
single indent.

```text
title := (v: Canvas, image: ~sdl.Texture@, world: ~flecs.World@): Bool throws
    flecs.EntityCreationFailed,
    flecs.InvalidArgument,
    flecs.InvalidEntity,
    flecs.InvalidOperation,
    flecs.OperationFailed,
    flecs.OutOfMemory,
    flecs.RegistrationNameInUse,
    sdl.Error
=>
    event: ~sdl.Event := {}
```

Keep a struct literal on one line when it fits within 100 columns. When it
wraps, leave `{` at the call or assignment, indent each field one level, and
align `}` with the start of the statement. The same layout works for positional
fields. A nested literal can stay compact on its field's line.

```text
    bodyShapes.staticBody(world, actor, {
        kind = ShapeRectangle,
        density = 1,
        rectangle = {width, height}
    })?
```

Prefer an indented body for `if`, `unless`, and `else`. An inline branch is
an occasional shorthand. Keep an existing block even when it fits on one line.

## Comments and documentation

`#` starts a comment through the end of the line. Consecutive `#` lines can form a longer comment. A separate block-comment delimiter remains open.

A block of `#` comments immediately above a declaration can document it. The provisional tag `@param name` describes a parameter, and `@compiletime` documents intended compile-time use.

```text
# @param x The value to increment.
# @compiletime Supports compile-time inputs.
increment := (x: I64): I64 =>
	x + 1
```

Documentation tools and the linter interpret the tags. The linter can check parameter names and documented compile-time usage. Whether to retain documentation in debug metadata remains open.

## Storage and assignment

| Syntax | Meaning |
| --- | --- |
| `name := expression` | Declare storage and initialize it with a shallow copy. |
| `name: Type := expression` | Declare and initialize storage with an explicit type. |
| `target = expression` | Assign into existing storage, subject to type and write permissions. |
| `pointer@ = expression` | Write through the pointer. |
| `&value` | Take the address of storage. |
| `@pointer` or `pointer@` | Dereference a pointer. A writable pointee can be an assignment target. |
| `@pointer.field` | Access a field through a pointer. |
| `value.field` | Access an inline field. |

```text
a: ~I64 := 5
b: ~I64 := 10
p: ~I64~@ := &a

q := p       # Copies the pointer.
p@ = 20      # Writes 20 into a.
p = &b       # Changes p itself.
readback := @p
```

q is a separate, read-only pointer value to writable integer storage. Changing p does not redirect q.

A `:=` declaration binds the value of its initializer. A block `if` or `unless` can use that value as its condition. The read-only name is visible in both branches and goes out of scope after the conditional. Declarations are accepted as statements and in these headers. Chained declarations such as `x := y := 5` are invalid. Both `=` and compound assignments yield the stored value. An assignment cannot be nested inside another assignment.

Use library operations to copy into existing structures or arrays and to compare their contents. Declaration with `:=`, parameter passing, and returns use shallow value copies.

## Read permissions and write permissions

Storage is read-only by default. Write the pointee type first and append `@` to form a pointer. Place `~` before the layer it makes writable.

| Type | Permissions |
| --- | --- |
| `I64` | Read-only integer. |
| `~I64` | Writable integer. |
| `I64@` | Fixed pointer to a read-only integer. |
| `~I64@` | Fixed pointer to a writable integer. |
| `I64~@` | Writable pointer to a read-only integer. |
| `~I64~@` | Writable pointer to a writable integer. |

Assignments and casts can preserve or drop permissions. A writable alias can still modify storage accessed through a read-only alias.

A structure field write requires writable access to both the containing storage and the field.

```text
struct Point:
	x: ~F64
	y: F64

point: ~Point := {3.0, 4.0}
point.x = 5.0  # Allowed.
point.y = 6.0  # Error.
```

Read-only containing storage does not remove permissions from pointer targets:

```text
struct Box: item: ~I64@

number: ~I64 := 5
box: Box := {&number}

box.item@ = 20  # Allowed: changes number.
```

The read-only `box` fixes the pointer stored in `box.item`.

## Initialization and deferred expressions

Both writable and read-only variables require an initializer. In the entry file or a callable, a local initializer can wait for one or more named inputs.

```text
answer: I64             # Error.
answer: ~I64            # Error.
answer: I64 := 42       # Valid.
answer: I64 := ?pending # Valid deferred initializer.
pending = 42
```

`?name` introduces or refers to a local single-binding placeholder. Bind it with a standalone `name = expression` statement. The expression runs once and can compute a runtime value. The compiler schedules the dependent initializers at the binding sites.

Deferred initializers may contain computation and multiple placeholders:

```text
offset: ~I64 := 10
result: I64 := ?left + ?right + offset

left = 2
offset = 20
right = 3  # result initializes here, to 25.
```

Rules:

- An initializer executes immediately after its final unresolved dependency is bound.
- Ordinary names resolve where the initializer is declared. Their values are read when it runs.
- Repeated references to one placeholder within a scope share that placeholder.
- If a binding resolves multiple initializers, they execute in declaration order.
- A placeholder is bound at most once on each execution path.
- Placeholders follow lexical scope; nested blocks may bind an outer placeholder.
- Every deferred initializer must resolve before its declaring scope exits, on every path, even if its result is unused.
- Reading the result before resolution is an error.
- Dependency cycles are errors.
- A binding inside a loop is accepted only if the compiler proves it executes exactly once.
- A concrete context such as a declared type, field or function parameter constrains the placeholder. Otherwise the compiler uses the type of its first binding. Other bindings must be compatible.
- Branches that continue past a join must agree on which placeholders are bound. The compiler checks each explicit return, throw, panic, break and continue before it leaves the scope.

Branch-dependent initialization is supported:

```text
answer: I8 := ?choice

if condition:
	choice = 1
else:
	choice = 2
```

Read-only structure fields can be initialized this way too. The object remains unreadable until its deferred initialization resolves.

## Primitive types and literals

Fixed-width integer types are `I8`, `I16`, `I32`, `I64`, `U8`, `U16`, `U32`, and `U64`. Fixed-width floating-point types are `F32` and `F64`. `Bool` literals are `true` and `false`.

The C11 backend maps each fixed-width integer to its exact-width typedef in `<stdint.h>`. A fixed-width integer widens implicitly to another whose range contains every source value. For example, `U16` widens to `I32`, while `U64` requires an explicit cast to `I64`.

Integer and floating-point literals default to `I64` and `F64`, respectively. An expected type can determine a literal's type when the value fits.

The compiler accepts integer literals from 0 through 255 in `U8` initializers, assignments, arguments, and results. In a `U8 | I64` variant, `65` selects `I64`. In `U8 | Bool`, it selects `U8`. In `U8 | I64@`, `0` selects the null pointer.

```text
small: U8 := 5
fraction: F32 := 1.5
```

Scientific notation is supported. Without a decimal point, an exactly integral value defaults to I64. Decimal-point forms and nonintegral values default to F64.

```text
million := 1e6
decimal := 1.0e6
fraction := 1e-3
```

Integral scientific literals must be parsed exactly, without an intermediate floating-point conversion.

Integer literals use the lowercase prefixes `0x`, `0b`, and `0o` for hexadecimal, binary, and octal. Hexadecimal digits accept either case. The base affects only the spelling of the value. A leading zero alone keeps the value decimal. There are no numeric suffixes or underscore digit separators.

At has fixed-width, native, and C ABI type names. Fixed-width types specify their storage width. The C-prefixed names specify the target C type. The current compiler maps each native At name to its C counterpart. The two spellings identify the same type in annotations, pointers, function signatures, and variant alternatives. A future At implementation may change a native mapping. Use the C spelling in bindings that must follow the C ABI.

| Native At | C ABI spelling | Target C type |
| --- | --- | --- |
| `Bool` | `CBool` | `_Bool` |
| `Char` | `CChar` | `char` |
| `SChar`, `UChar` | `CSChar`, `CUChar` | `signed char`, `unsigned char` |
| `Short`, `UShort` | `CShort`, `CUShort` | `short`, `unsigned short` |
| `Int`, `UInt` | `CInt`, `CUInt` | `int`, `unsigned int` |
| `Long`, `ULong` | `CLong`, `CULong` | `long`, `unsigned long` |
| `LongLong`, `ULongLong` | `CLongLong`, `CULongLong` | `long long`, `unsigned long long` |
| `Float`, `Double` | `CFloat`, `CDouble` | `float`, `double` |
| | `CSize`, `CPtrDiff` | `size_t`, `ptrdiff_t` |

C's three character types have separate identities. The target determines the signedness of `CChar`. `F32` and `F64` are fixed-width types with their own identities. The C11 backend checks their storage widths on targets where programs use them.

A `Rune` holds one Unicode scalar value in four bytes (`uint32_t` in C11). Runes compare in code point order. An explicit integer cast reads the code point, as in `U32(c"猫") == 0x732B`.

```text
letter: Rune := c"猫"
newline := c"\n"
byte := b"a"
```

A byte literal has type `U8` and must decode to exactly one byte. It accepts a literal ASCII character, the escapes `\n`, `\r`, `\t`, `\0`, `\\`, and `\"`, or `\x` followed by exactly two hexadecimal digits. A rune literal accepts one UTF-8 scalar, the same simple escapes, or `\u{…}` with one to six hexadecimal digits. Valid values are U+0000 through U+10FFFF, excluding U+D800 through U+DFFF. A base letter followed by a combining mark is two scalars.

## Strings

String literals contain null-terminated UTF-8 bytes in static, read-only storage. Their default type is `U8@`. A `CChar@` context supplies a read-only C string. A `CChar[]` context copies the bytes and the terminator into an array of C characters.

An expected array type instead creates an inline copy including the null terminator:

```text
text := "hello"             # U8@.
buffer: ~U8[] := "hello"    # Writable inline U8[6].
```

Double-quoted strings are single-line. Triple double quotes delimit multiline strings; common indentation and opening and closing blank lines are stripped. Exact edge-case stripping rules remain unspecified.

There is no string interpolation. The bundled `text` module writes NUL-terminated strings to stdout with `write(s)`. Its `print(format, args, count)` accepts a pointer to `U8@ | I64` arguments and a count. The supported placeholders are `%s` for text, `%d` for signed decimal, and `%%` for a percent sign.

String `==` and `!=` compare pointer addresses. `text.compare(a, b)` compares unsigned bytes up to the first NUL and returns a negative, zero, or positive integer.

## Arithmetic and evaluation

`sizeof(...)` reports the byte size of a complete object type or expression as an `I64`. The compiler type-checks the operand without evaluating it. `sizeof(Point)` includes target structure padding and `sizeof(point)` uses the expression's own type. Fixed arrays retain their full inline size. The At constant evaluator folds target-independent sizes for array bounds. The C compiler supplies ABI-dependent sizes.

Implicit numeric conversions must be lossless over the source type's range. Known literal values can be checked individually. Explicit numeric casts use `Type(value)` and evaluate the operand once. They accept fixed-width, native, and C ABI numeric types and their aliases. An ordinal supplies its integer value.

An integer cast to an unsigned integer reduces the value modulo one more than the destination's maximum. An out-of-range integer cast to a signed integer follows the target C11 implementation. Integer-to-float and float-to-float casts allow precision loss and follow the target C conversion rules.

A float-to-integer cast truncates toward zero. The compiler rejects a known NaN, infinity, or truncated value outside the destination's range. Dynamic conversions are unchecked and have undefined behavior for those inputs.

```text
small := U8(300)            # 44
whole := I8(-128.75)        # -128
miles := Double(blocks) * 0.5
```

Signed integer overflow is undefined behavior. Unsigned arithmetic wraps. Integer division truncates toward zero, and remainder follows C's sign rules.

For two different fixed-width integer operands, arithmetic uses the operand type that can represent both ranges. For example, adding a `U16` to a `U32` produces a `U32`. If neither operand type covers the other, the compiler uses `I64` when both ranges fit. Mixing a signed value with a `U64` value requires an explicit conversion. An in-range integer literal can take its peer's type.

`&`, `^`, and `|` compute integer AND, XOR, and OR. Prefix `!` complements every bit at the operand's width. For example, `!U8(0)` produces `U8(255)`. Two operands of the same integer type preserve that type. Mixed widths use the arithmetic conversion rules, and an ordinal contributes its `I64` value. Logical negation is `not`. Prefix `&` takes an address and `~` qualifies writable storage.

`<<` and `>>` keep the left integer's type and width. An ordinal contributes its `I64` value. The count may have any integer type and must be in `0..width-1`. The compiler rejects known invalid counts. A dynamic count outside that interval has undefined behavior. Shifting left multiplies by a power of two, so `-3 << 1` gives `-6`. Signed overflow is undefined and unsigned results wrap at the left operand's width. Unsigned right shift fills with zeros. Right shift of a negative signed value follows the target C implementation. Shifts associate left and bind between addition and comparisons.

Compound assignments evaluate the target once and yield the stored result. `&=`, `|=`, `^=`, `<<=`, and `>>=` accept writable integer storage, including `U8`. The compiler implements arithmetic compound assignments on writable native numeric storage and fixed-width integers other than `U8`. Remainder requires integer operands.

Operands, arguments, and initializer entries evaluate left to right in source order. Short-circuit operators and conditional expressions evaluate only the required operands.

Conditions use C-style truthiness. Zero and null are false, and nonzero values are true.

`and` and `or` short-circuit and return the selected operand, as in Python. `not` produces `Bool`. Different possible operand-result types can form a tagged variant.

Comparisons bind more tightly than bitwise AND, followed by XOR and OR. All three bind more tightly than logical `not`, `and`, and `or`. Write `(flags & mask) == mask` to test that every selected bit is set.

## Compile-time evaluation

The compiler evaluates expressions at compile time when a construct requires a known value, such as a fixed array length or an enum binding. It resolves calls normally and evaluates a call if its inputs are known and the executed operations are supported at compile time. Failure is a compile error at the use site. Ordinary calls take the runtime compilation path.

```text
enum Codes:
	First = increment(1)
	Second = increment(2)
```

## Call arguments

A call encloses its arguments in parentheses. `f()` supplies zero arguments, and `f(value,)` supplies the same single argument as `f(value)`. In a standalone expression, `(value)` groups the expression.

Function arguments match parameters in declaration order. An API that wants names at the call site can accept a structure, as in `openWindow({width = 640, height = 480})`. A binding can forward that structure to a positional C function with `..args` when its fields match the native parameters in declaration order.

`foo(..g)` passes the fields of the structure `g` as the entire positional argument list. The structure expression is evaluated once. Each field supplies one argument in field declaration order, using the same arity and type checks as an ordinary positional call.

```text
foo := (a: I64, b: I64) =>
	a + b

struct Bar:
	a: I64
	b: I64

g: Bar := {0, 1}
foo(..g)  # Same arguments as foo(g.a, g.b).
```

### Variadic arguments

`name: T...` as the last parameter of a named function accepts zero or more arguments of type `T`. The parameter is a read-only `T[]@` slice. The caller builds the array in temporary storage, so each argument has the usual conversions and type errors, evaluation stays left to right, and there is no separate calling convention. A variant element type accepts several types and keeps a tag with each item.

`f(..items)` passes an array or slice as the whole variadic list, after any earlier arguments. In a call to a function without a variadic parameter, `..` still expands a structure and must supply the entire list.

A function value drops the notation and takes the slice. Supporting `T...` in callback types would make two spellings of one signature.

An external C function can end its parameters with an unnamed `...`. At passes numbers, `Bool`, `Rune` and pointers there with their own type and leaves C’s default promotions to the native compiler. At cannot define such a function, because C variadic arguments carry neither a count nor types.

## Functions and callable values

Bind a lambda directly to a file-scope name with `:=` to declare a function. A result annotation follows the parameter list. The body starts at `=>` and can be inline or indented. Other files can import the function, and calls can precede its definition.

**Declare helpers in the narrowest scope that uses them.** Use an inline lambda when a short callback reads naturally at the call site. Give it a local name when the name explains its purpose or the enclosing function uses it more than once. Move a helper to file scope when several functions share it or another module needs to import it.

```text
distanceSquared := (dx: I64, dy: I64): I64 =>
    square := (n: I64) => n * n
    return square(dx) + square(dy)
```

A body consisting of one value-producing expression can omit both `return` and the result type.

```text
squared := (x: I64) => x * x
```

The compiler infers the result of a single value-producing expression, including a `match` with a single result expression per arm. Physical line breaks do not affect inference. Write the result type on a callable with multiple statements or an explicit `return`, and always write `: Void` for a callable that returns no value. These rules apply to named functions, standalone lambdas and inline arm lambdas. A single-expression function can declare its failures independently, as in `readPort := (file: File) throws InvalidPort => parsePort(file)?`. Bodyless C declarations and callable type aliases require an explicit result.

```text
clear := (value: ~I64@): Void =>
	value@ = 0
```

A file-scope declaration may end at its explicit result type. For example, `abs := (value: CInt): CInt` declares an external function whose linker name is `abs`. Adding `=>` commits the declaration to an At body. A header variable holding a function pointer uses an ordinary type annotation, such as `handler: Callback`. External functions use the same call and function-pointer syntax as functions defined in At.

A bodyless C declaration can return `Void`, as in `srand := (seed: CUInt): Void`. A callable type such as `(CUInt): Void` can hold that function. Direct and indirect calls run as statements. A context that needs a value, including a function’s final result, rejects a `Void` call.

The binding module determines the native header. The bundled modules `stdio`, `stdlib`, `string`, `ctype`, `errno`, and `math` each bind the corresponding C11 header. The original `c`-prefixed spellings resolve to the same modules and types. The target C compiler checks each bodyless declaration in those modules against the header. Ordinary At modules can declare functions supplied by native objects. The standalone driver accepts these through repeatable `--link-object FILE` arguments.

The goal is generated At bindings for the public C runtime. The portable baseline is the C11 standard library, with platform extensions derived from the target SDK. Imports read ordinary At declarations. The repeated C11 function families in `cctype.at` and `cmath.at` are generated ahead of builds with `python3 tools/generate-libc.py`. The other four modules are maintained directly in At. The shared compiler driver adds `-lm` when the import graph includes `math`. Coverage of variadic functions and target-specific typedefs passed by value is still open. A function-like macro with no linker symbol may need a generated C wrapper.

A binding may select a third-party C header with a leading `header "path/header.h"`. A `type Name:` field list exposes selected members of the C typedef with their native layout. `alignof(T)` supplies a complete type’s C11 alignment in bytes.

A bodyless `type FILE` in `stdio.at` names the typedef supplied by its C header. Such declarations are available in header binding modules and use the exact native name. An opaque type can be aliased and used behind pointers at any depth. Values, dereference, indexing, and pointer arithmetic on the opaque object require its layout and are rejected. The bundled stream functions take `~FILE@` and return libc’s ordinary status codes.

A file-scope declaration such as `stdout: ~FILE@` in a C header binding module exposes a read-only header value. Each use reads the C expression of that name, which may be an object-like macro. The target C compiler checks its type against the At declaration. These bindings allocate no At storage and require no module initializer. `stdio` exposes `stdin`, `stdout`, and `stderr` this way.

`CInt` represents the target C compiler's signed `int`. In-range integer literals can take this type, `U8` and `Bool` widen to it, and it widens to `I64`. Its identity is distinct from `I64` in callable signatures and variants.

Lambda expressions take typed parameters and use `=>` before their body. An inline body extends to the end of the line or its enclosing delimiter and can contain semicolon-separated statements. An indented body starts on the next line. The indentation of the line where the parameter list opens sets the baseline. A binding can store a lambda value.

```text
square := (x: I64) => x * x
```

Both forms use a parenthesized parameter list, with `()` for zero parameters. A lambda can declare its result with `: Type` before the body arrow. At checks the result against that type with the same conversions as a named function. A match-arm lambda applies its declared result conversion before the enclosing match combines the arm values.

A `: Void` body discards the result of its last expression. It can fall through or use a bare `return`. Callback signatures exposed to C require an empty exception contract.

When a value-returning body has multiple statements or uses `return`, every successful path must return explicitly. A final `if` with `return` in only one branch needs another return on the other path. A `throw` or `panic` already exits the function. The operand of `return` can itself be a value-producing `if`, `match` or handled call. A plain arm shares the enclosing function's return destination. Each inline arm lambda has its own. Declarations and assignments cannot supply a function result. To return a stored value, write `return name` after the assignment.

Reference parameters are explicit:

```text
change := (value: ~I64@): Void =>
	value@ = 20
```

Returning a fresh value may construct it directly in caller-provided storage, avoiding unnecessary copying. A returned pointer keeps the lifetime of its backing storage. Functions can return `T@` or `~T@` explicitly or by inference. An explicit `T@` result can drop write access. The compiler rejects visible returns of local storage, including local arrays and addresses of by-value parameters. It follows pointer arithmetic and local aliases whose address binding stays fixed. The programmer is responsible for lifetimes through calls, stored pointers, and reassigned aliases.

A lambda copies the enclosing locals and parameters it uses when the literal is evaluated. Each closure value owns that snapshot. Named functions and lambdas can access file-scope declarations and imported names directly. A lambda bound inside a function is a local callback value.

Callable type aliases and inline callback parameters use `(parameter types): result type` with an optional `throws` list. Parameter names are local to the function definition.

```text
alias Operation = (I64, I64): I64
```

A named function used as a value has its declared parameter types and its declared or inferred result type. Positional signatures require identical types in order, including pointer access permissions. Each parameter’s local binding mutability applies inside the function. Callable values use ordinary call syntax, including callable fields and returned callbacks. The call evaluates the callee once, then evaluates the arguments from left to right. The C11 backend uses a function pointer for a noncapturing callable and an inline environment passed to a shared function for a concrete closure.

When a direct native call takes a bare function pointer, At can register a capturing callable if it can bound the number of registrations at compile time. Each registration receives its own static capture storage and a C wrapper with the declared signature. At counts calls from the entry point through direct At helpers, including fixed-array, known-enum and constant-range loops. C may retain every callback for the lifetime of the program. Separate compilation preserves the chain of registering functions in generated interfaces. The entry unit emits those functions with internal linkage and sizes the wrappers from the complete At call graph. An unbounded registration is a compile error at the call or function reference that loses the bound.

Named functions and standalone lambdas currently require parameter types. Specializing unannotated parameters for the argument types used is a design proposal. Recursive functions are supported. Inference limits for recursive definitions remain open.

`paramsof(f)` projects a callable value or type into an anonymous positional structure type. Its identity depends on the ordered input types, including pointer access. The fields are assignable through mutable storage wherever the input type permits assignment. This distinguishes the type from the read-only fields of an inferred positional literal. A zero-parameter shape has no visible fields and uses one padding byte in C11. Spreading it supplies no arguments.

### Callbacks with fewer failures

**Proposed, not implemented.** A function should fit a callable type that allows more failures than the function declares. Today the two lists must match exactly.

```text
alias Reader = (I64): I64 throws InvalidPort

readWith := (read: Reader, n: I64): I64 throws InvalidPort => read(n)?
fixedPort := (n: I64): I64 => 8080

readWith(fixedPort, 1) ?: InvalidPort: 80
```

The caller's duties do not change. `read(n)` needs `?` because `Reader` can fail, whichever function arrives. The reverse stays an error: a function that can throw `InvalidPort` never fits a type that omits it.

| Question | Rule |
| --- | --- |
| Which functions fit | Same parameter and result types. Every failure of the function appears in the target type with the same kind, checked or panic. |
| Where it applies | Initialization, assignment, arguments, fields and returns, when the target type is written out. |
| Where it does not | Inferred types. A parameter of generic type `F` keeps the function's own contract. Types nested in another type must still match exactly, including pointers to callables and callback parameters of callbacks. |

The generated C depends on the two lists. A fallible function returns an exception pointer, and a function with no failures returns its result directly.

- **Both can fail.** The C signatures are the same, so the function pointer is used as is.
- **Only the target can fail.** At emits a small static adapter that calls the function, stores the result and returns `NULL`. This needs a function known at compile time: a named function, a lambda or a concrete closure.
- **The source is a callable value that cannot fail**, such as a field read at run time. There is nowhere to keep the original pointer, so this is an error that suggests a lambda around the call.

An adapter has its own address. Comparing a converted callback with the original function is false, and separately compiled files can each have their own adapter.

### Callbacks that outlive their caller

A callback often has to stay alive after the function that created it returns, and the number of callbacks may only be known at run time. Two cases work today.

| C API | Number of callbacks | Approach |
| --- | --- | --- |
| Takes a context pointer | Any | Copy the closure to the heap and pass it as the context |
| Takes only a function pointer | Bounded at compile time | Pass the lambda. At reserves a static slot and a C wrapper for each registration. |
| Takes only a function pointer | Known only at run time | Not supported |

The first row needs no compiler change. A binding writes a generic function that C can call and lets the API's destroy callback free the copy. This is the core of a GLib timer binding:

```text
call := <F>(f: F@): Bool =>
    run := @f
    return run()

invoke := <F>(data: ~Void@): CInt => 1 if call(F@(data)) else 0
release := (data: ~Void@): Void => stdlib.free(data)

every := <F>(ms: I64, f: F): Void =>
    copy := stdlib.alloc<F>(1)
    string.memcpy(copy, &f, CSize(sizeof(F)))
    g.g_timeout_add_full(0, CUInt(ms), invoke<F>, copy, release)
```

`F` keeps the closure's concrete layout, so each kind of lambda gets its own `invoke` and every call reads its own captures. A complete binding also checks for a failed allocation.

The binding owns the copy. It must free it once, after the API can no longer call it. Captures are plain values, so freeing the memory is the whole cleanup. A captured pointer still needs its target to outlive the callback. An At failure cannot pass through C, so a fallible closure needs a binding that stores the failure and raises it again after the C call returns, as the Flecs binding does.

**Proposed decision: do not add libffi.** It would cover only the third row, at the cost of a dependency, executable memory and platform-specific code. In the Flecs, SDL3, Box2D and C library bindings, the callbacks without a context are comparison functions, for `qsort` and Flecs sorting, and Flecs component constructors and destructors. Programs normally register a fixed number of those. GLib passes user data to its signal and timer callbacks. Revisit this if a real API needs the third row.

## Generic functions

A named At function introduces type parameters between `:=` and the value parameter list.

```at
identity := <T>(value: T): T => value
bytes := <T>() => sizeof(T)

n := identity(42)
size := bytes<I64>()
```

The compiler specializes a definition for each concrete combination of types and closure layouts. The resulting C function receives only the value arguments. A direct call may supply a prefix of type arguments. At infers the rest from argument types, including pointer layers and the inputs and result of an inline callback signature. Repeated uses must agree. At checks the full callback signature after substitution, including pointer permissions and declared failures. Each closure keeps its concrete storage layout.

A type argument may use `typeof(expr)` or `paramsof(expr)` without evaluating the expression. A function reference such as `identity<I64>` and a call with structure expansion require a complete list of type arguments.

A `Type` parameter lets a function accept a type as an ordinary positional argument for compile-time operations. A `Structure` parameter specializes on the caller’s field layout. Use a generic type parameter when the signature itself needs to relate the types of arguments and results. See [generic functions](manual.md#generic-functions).

## Exceptions and panics

Direct calls and calls through function pointers support checked exceptions and panics. Handler arms can wrap a failure at a change in abstraction.

An exception payload is an ordinary structure. `throw err` raises a checked exception and `panic err` raises an unchecked one. The same structure can travel either way. Plain values as exception payloads are deferred.

Named functions and lambdas list each allowed failure after `throws`. For example, `throws ReadError, BrokenCache!` allows a checked `ReadError` and a `BrokenCache` panic. Each payload type has one failure kind per callable contract. Callers rely on the whole declared list even when a particular implementation raises fewer failures.

Omitting `throws` promises that no checked exception or panic escapes. The compiler checks that promise on direct, indirect, and recursive calls, including argument evaluation and cleanup. Inline match arms contribute to the enclosing callable’s contract. At the executable entry point, an explicitly propagated failure reaches the default reporter. Unevaluated operands of `sizeof` contribute no failures. A function whose body only raises a failure needs an explicit result type because there is no successful result to infer.

A callable type spells out its allowed failures alongside its parameter and result types. Assigning a named function or lambda requires the same set of payload types and failure kinds, in any order. A callable type with no `throws` clause admits only functions with an empty contract.

```text
alias Reader = (I64): I64 throws ReadError
alias CachedReader = (I64): I64 throws ReadError, BrokenCache!
```

| Call | Behavior |
| --- | --- |
| `read()?` | Propagate checked exceptions. The callable's contract must exclude panics. |
| `read() ?:` | Handle listed checked exceptions and propagate unmatched ones. The same panic-free requirement applies. |
| `read()!` | Propagate checked exceptions and panics. |
| `read() !:` | Handle listed failures of either kind and propagate unmatched ones. |
| `read() ?_:` or `read() !_:` | A single wildcard arm, equivalent to `?: _:` or `!: _:`. |
| `read() ?*:` or `read() !*:` | A single cleanup arm, equivalent to `?: *:` or `!: *:`. |

A bare `!` on a call through a parameter declared with a generic type such as `visit: F` is erased when `F` specializes to an infallible callable. This includes a nested lambda calling the captured parameter. Fallible specializations still check every escaping failure against the enclosing contract. Fixed signatures, `?` and handler blocks retain the usual requirement for a fallible callee.

By convention, attach a propagation suffix to the call (`read()?`, `read()!`) and put a space before a handler block (`read() ?:`, `read() !:`).

Put a single case on the call line. Pat shortens a lone wildcard or cleanup arm to a three-character suffix. The expanded spellings remain valid. Keep a short body on that line. For a longer body, keep the case label beside the call and indent its statements one level. With multiple cases, give each case its own indented line. A recovery case followed by cleanup counts as two cases.

```text
run(&sim) !*: flecs.close(world)?

window(pair.renderer, sim, gear) !*:
    sdl.destroyRenderer(pair.renderer)
    sdl.destroyWindow(pair.window)
```

In a `throws` clause, a union of structures declares every member with the same checked or panic status. Handler arms match a concrete payload against a structure or a union of structures. Comma-separated labels share one arm. A parameter bound by that arm has the union of its listed types. A recovery value supplies the result of the call expression. The wildcard `_` matches all remaining eligible failures. An arm may handle a fallible operation locally. The compiler rejects a direct `throw`, a direct `panic`, or a call whose failure escapes the arm.

A replacement type as the arm outcome wraps the original failure. The enclosing callable must declare the replacement. Its declaration selects checked propagation (`throws InvalidSave`) or panic propagation (`throws InvalidSave!`). Matching at the next boundary sees the wrapper. All three forms retain the original as its cause.

```text
UnexpectedEof: InvalidSave
UnexpectedEof: InvalidSave({offset = start})
UnexpectedEof: InvalidSave((err) => {offset = err.offset})
```

The bare form uses the ordinary empty structure initializer. The mapper binds the caught payload and returns the new payload. Its parameter and result types come from the two exception types. A structure literal such as `InvalidSave{start}` still supplies an ordinary recovery value when the protected call returns that structure.

```text
file := openFile(path)?
readPort(file) ?:
	InvalidPort: 8080
	*: close(file)?
```

The optional final `*:` clause runs once on every exit from the call expression, after any matching handler. Its protection starts before argument evaluation. If an argument panics, it bypasses the enclosing call's `?:` arms and still runs its cleanup. If cleanup alone fails, its failure propagates. If a failure is already escaping, it remains at the head of a linked list. Each subsequent cleanup failure appends its chain in occurrence order. An explicit return saves its value before running every cleanup it exits, innermost first. A return from cleanup can replace a pending successful result. A pending exception still propagates.

Prefer listing the types a caller can handle directly, and wrap at a boundary where the caller needs a different error.

The default reporter prints each uncaught failure’s location and type, followed by its optional `message`. This applies independently to the primary failure, its causes and cleanup failures, including panics. Only a direct `CChar@` string or fixed `CChar[N]` field named `message` qualifies. Null, empty, missing and unsupported fields leave the line unchanged. The reporter reads buffers up to the first NUL or the array bound and writes the bytes literally. A handler can inspect the full payload without triggering the reporter.

### C11 calling convention

Fallible At functions return a pointer to the primary exception node. On success they return `NULL`. A value-returning function also writes through an output parameter. A `Void` function needs only the exception pointer return. Both a `Reader` callback and its target use this C calling convention.

```c
typedef AtException *(*Reader)(int64_t input, int64_t *result);
```

On failure the caller can propagate the same pointer through any number of calls. The runtime stores the payload once in the node alongside its type tag, failure kind, source location, and separate links for its cause and any cleanup failures. A handler matches the head of the chain. A selected handler binds its payload by value when requested and keeps the chain live until recovery completes, including an early return. Wrapping allocates one more slot and transfers ownership of the original chain to the wrapper. Recovering the wrapper releases the entire chain. At functions with no escaping failures use ordinary C returns.

The first implementation takes all exception nodes from a large, zero-initialized static array (typically in `.bss`). Each slot can hold any exception payload in the compiled program with its required alignment. Reclaiming a node makes its slot available for the next failure. Capacity is measured in simultaneously live failures. Propagating an existing failure consumes no additional slots.

The build option `--exception-slots N` on both `atc` and `ap build` sets the slot count for the whole executable, including its dependencies. For example, `atc --exception-slots 4` reserves space for four live nodes if the program needs exception storage. The array occupies `N * sizeof(slot)` bytes on the target. The default is 1024 slots. Builds that need no exception nodes omit the array entirely.

`--exception-slots 0` explicitly requests zero exception storage. The compiler diagnoses any generated operation that needs to create an exception node in that configuration, including failures handled within the same function. A throw or panic that exhausts the pool reports its source location and exception type to standard error and terminates with failure. Supporting extra nodes on the heap is a low-priority follow-up.

## Structures and untagged unions

`struct` defines a type with C-compatible field order, alignment, and padding.

```text
struct Point:
	x: ~F64 = 0.0
	y: ~F64 = 0.0
```

Nonempty braces with no contextual type infer an anonymous structure from their ordered field labels and types. Braces can also initialize a structure with a type inferred from context or written explicitly as in `Point{...}`. Entries are either all positional or all labeled. Labeled entries use `name = value` and match unique fields by name.

```text
a: Point := {3.0, 4.0}
b := Point{y = 4.0, x = 3.0}
c: Point := {x = 3.0}
```

A positional list supplies every field in declaration order. A labeled list or `{}` can omit fields. Omitted fields use declared defaults, otherwise zero initialization when valid. A type without a valid zero requires an explicit initializer or field default, including a permitted deferred initializer.

A field default follows the rules for a module initializer. It resolves names in the file that declares the structure and must reduce to static data at compile time. The compiler evaluates it once, even if no value uses it. Defaults reach into structures and arrays stored by value, so omitting a `Point` field fills in the defaults of `Point`. A default holding a pointer gives every value the same address. Records declared by a C header cannot have defaults, and neither can storage that C allocates.

Functions have no default arguments. A function with optional settings takes a structure, which also names them at the call site, as in `openWindow({width = 800})`.

Distinct structure declarations create distinct types. Explicit value conversion is allowed between structures with matching field names, regardless of declaration order. Corresponding types must match or permit lossless field conversions.

```text
position := Position(velocity)
```

This creates a new value by copying and converting fields. Narrowing must be explicit in individual field expressions.

A pointer field stores an address. Copying the structure copies that address, and an omitted pointer field defaults to null (`0`) unless it has a declared default. Rebinding the field requires writable containing storage and `~` immediately before the pointer’s `@`. Writing through the pointer requires `~T@` and is independent of whether the field can be rebound.

Only by-value fields contribute layout dependencies. A structure can point to itself or to a later or imported structure, including one that embeds it by value.

`union` defines an untagged union with C layout.

```text
union Number:
	integer: I64
	decimal: F64
```

Members share storage. The programmer tracks which member can be read.

## Variants and type tests

`A | B` is an anonymous, closed variant. Each value carries one active tag and its payload by value. Local bindings, parameters, function results, and structure fields accept variant annotations. A declaration can list more than two alternatives. Ordering is immaterial and a repeated type is an error.

```text
enum Status: Ok; Missing
alias Reply = I64 | Status

reply := (found: Bool): Reply =>
	0 if found else Missing

exitCode := (result: Status | I64): I64 =>
	match result:
		I64: (code: I64) => code
		Ok: 0
		Missing: 1
```

A file-level `alias Name = T` gives an existing type another name. The right-hand side can be a named type, a pointer, a `|` variant, or a positional callable signature. The right-hand side resolves in the declaring file and may refer to later declarations. Other files can use `module.Name` through a direct import. Alias cycles and duplicate alternatives after expansion are compile errors.

In an `is` test or a `match` arm, a variant alias matches any of its alternatives. For example, `reply is Reply` accepts an integer or a `Status` ordinal and checks the ordinal against the enum's keys. A matching arm can pass the tagged value to its lambda. To take the address of a narrowed variant with a different set of alternatives, bind the narrowed value to a local first.

An exact alternative wins. A constrained ordinal can enter the general `ordinal` alternative before widening to `I64`. A pointer can drop write access when needed. Assignment between variants preserves the active tag and requires the destination to admit every source alternative. A mixed enum lookup has the same type as an explicit variant of its value types.

The C11 backend stores the tag alongside a union. `I64` and ordinal tags can share integer storage. A variant containing a structure stores that structure inline. Pointer payloads retain the lifetime and access permissions of the selected pointer. A variant requires an explicit initializer.

A type pattern narrows the input to an arm's lambda. A group of labels with different types passes the original subject. Exhaustiveness checks every alternative, including the declared keys of a constrained ordinal.

`value is T` evaluates its operand once and returns a `Bool`. It uses the same type pattern as `match`. A constrained ordinal tests both the ordinal tag and membership in the named enum. The compiler rejects an incompatible type. Any ordinal can be tested for membership in a named enum.

A direct test of a read-only local, module binding, or parameter narrows that name to `T` on the matching path. The other path narrows when excluding `T` leaves a single alternative. These facts apply in block and inline `if`, in a `while` body or guarded non-lambda `match` arm, and wherever short-circuit `and`, `or`, or `not` establishes the test's outcome. A test on writable storage, a field, or a call still produces a Boolean. Bind its value to a read-only local to narrow the same snapshot.

Without a destination type, `if` and `match` keep a shared branch type or infer the set of distinct alternatives across their result expressions. Existing variants contribute their individual alternatives. A constrained ordinal retains its enum type, and arithmetic on it contributes `I64`. The retained operand of `and` or `or` participates in inference. An explicit result annotation can request compatible conversions in each branch.

Different table shapes contribute the descriptor type `enum`. Fixed arrays retain a single concrete storage type across branches. An explicit pointer or pointer-containing variant annotation can request array decay.

## Enum tables

An `enum` declaration defines a table of associated values. The table has type `enum` and its member names declare constants of type `ordinal`. Both the table and its members are named at package scope. Member names must be unique in the package.

```text
enum Foo from 0 to 10 by 2:
	Bar = "Hello"
	Baz = 5

Bar       # ordinal 0
Baz       # ordinal 2
valueof(Bar)      # "Hello", with the string literal's type
valueof(Baz)      # 5, an I64
Foo[Baz]  # lookup at key 2 finds 5
```

Each declared member takes the next key in the sequence. The optional `by` defaults to one. With a bare `enum Foo:` header, keys start at zero and the declarations determine the length. An entry without an associated value takes its key as its value. For example, declaring `Bar` on its own above would make `valueof(Bar)` equal to zero.

Ordinal bindings are read-only. Integer arithmetic on an ordinal produces an `I64`, even when the numeric value stays the same. For example, `Baz + 0` produces the `I64` value 2. Both `Baz = 4` and `Baz += 2` are compile errors.

A lookup with a known table and constant key has the entry’s type. Dynamic lookup and iteration yield the common value type for homogeneous tables and a tagged variant for mixed tables. Passing a table through a generic `enum` parameter erases its specific key set and value types. The values occupy contiguous storage in declaration order. An index selects a slot when its difference from the start is an exact multiple of the step and the resulting slot is within the number of entries. In the example, keys 0 and 2 select slots 0 and 1. Keys 1 and 4 are both out of bounds. The compiler currently emits a source-located runtime error that terminates the program. Catching it depends on exception support.

The compiler accepts signed integer literals in the header and integer, Boolean, or quoted string literals as values. A string supplies a read-only, null-terminated UTF-8 byte pointer (`U8@`).

## Conditions and matching

`if` and `unless` can be used as expressions or statements. In both block and postfix forms, `unless condition` means `if not (condition)`. Both evaluate the condition once and use the same branch scopes, type narrowing, and rules for an omitted `else`.

```text
active := 5 if enabled else 0
fallback := 10 unless enabled else 0
```

`elif condition:` aligns with an earlier block `if` or `unless`. It means an `if` nested in that conditional’s `else`, with the same rules for bindings, narrowing and results.

Whenever a caller uses the result of a conditional, both block and postfix forms require an explicit `else`. This applies to initializers, assignments, operands, arguments, conditions, returns, single-expression results and the exit status of `main.at`. The same rule applies to a branch whose final expression supplies a result to an enclosing expression. It holds even when the condition is constant.

When the result is discarded, `else` is optional. For example, `if ready: return 1` falls through when `ready` is false. In `return 1 if ready else 0` the return runs on either path. Match guards and short-circuit operators keep their own rules.

`match` evaluates its subject once. Arms are tested in source order, and the first matching arm supplies the result. An arm can give a value directly, execute an indented body, or invoke a lambda. A zero-parameter lambda takes no input. A one-parameter lambda receives the original subject. The compiler accepts integer, byte, rune, Boolean, ordinal, and associated-value patterns. On a `U8 | I64` subject, `b"A":` matches the byte tag and `65:` matches the integer tag. A type pattern on a mixed enum value narrows the input to a one-parameter lambda.

```text
digit := match @number:
	0: () => 0
	_: (n: I64) => n % 10
	*: number[0] /= 10
```

The current compiler also accepts `(n) =>` in a match arm because it knows the input type from the subject and the pattern. Multiple comma-separated labels can share an arm. An optional `if` or `unless` guard runs only after a label matches. The wildcard `_` matches any subject. Guarded arms do not establish exhaustive coverage by themselves. Type arms narrow the value in their bodies.

Every possible case must be covered or a fallback supplied. The optional final `*:` is cleanup. The arm's result is saved first, then cleanup runs once and its value is discarded. Cleanup can use enclosing locals. With exception handling, its protection starts before subject evaluation and follows the same failure rules as call-site cleanup.

All ordinary arms of a value-producing match contribute to its inferred result, including guarded arms. Cleanup runs after the result has been saved and contributes no alternative.

A type annotation such as `key: Foo` restricts an ordinal to the declared keys of `Foo`. The compiler can check a match on that type for exhaustiveness by checking coverage of each declared key. Value patterns preserve the subject's type. With the variant annotation `ordinal | I64`, passing `Baz` selects a `Baz:` arm and passing `Baz + 0` selects a `2:` arm.

## Loops

`while` checks its condition before each iteration. `do` checks after each iteration, so its body runs at least once. The trailing `while` aligns with `do` and can read bindings from that iteration's body. Both loops stop when the condition is false. Each iteration has a fresh local scope, and neither loop produces a value.

`break` leaves the innermost loop, and `continue` proceeds to its next iteration. After `continue`, a numeric loop advances and `do` evaluates its trailing condition. A `continue` cannot skip a body binding that this condition reads. Both are statements and, like `return`, can end a branch that would otherwise supply a value. They run each enclosing `*:` cleanup inside the loop and release a caught exception. The loop must belong to the same function or lambda, so a lambda arm cannot jump out of the loop around its `match`. A jump cannot appear in a loop header. There are no labels. Deferred initializers inside the loop must resolve before a jump leaves their scope. In a `fieldsof` loop, both apply to the expanded copies in order.

```text
while condition:
	work()

do:
	work()
while condition
```

Numeric loops use `from` for the start, `to` for the exclusive stop, and optional `by` for the step. Array, slice, and enum-table loops use `in`. All four header words can also be used as identifiers.

```text
for i from 0 to 10:
	process(i)

for i from 10 to 0 by -1:
	process(i)
```

`by` defaults to `1`. Start, stop, and step evaluate once, left to right, in the enclosing scope. A positive step visits values less than the stop. A negative step visits values greater than the stop. Iteration ends if the next value would go outside the integer type's range. A statically known zero step is a compile error. A runtime zero step reports an error and terminates the program before the first iteration, even for an empty range.

`for item in values` visits array elements in index order. The source expression evaluates once in the enclosing scope. A named array is read in place. A computed array supplies a value for the duration of the loop. Each iteration copies its element into a fresh read-only binding. Writes to later elements of a named array are visible when their turn comes.

A slice source copies its address and count once, before the first iteration. Its items are read in place.

With a pointer annotation, the loop binds a fixed pointer to each element. `T@` permits reads and `~T@` requires writable array storage. A pointer into a named array has that array's lifetime. A computed array supplies read-only storage for the duration of the loop.

```text
for item: ~I64@ in writableValues:
	item@ = @item * 2  # Changes the array element.
```

An enum-table loop evaluates its source once and visits only declared entries, in declaration order. `for k in Foo` binds each ordinal, `for k, v in Foo` binds the ordinal and its associated value, and `for _, v in Foo` discards the key. Both bindings are read-only. With the stepped table above, the keys are 0 and 2.

A writable local copy (`for item: ~I64 in values`) is planned. Iteration protocols for library containers remain open.

## Arrays

Arrays have fixed size and inline storage:

```text
values: I64[3] := [10, 20, 30]
inferred: I64[] := [10, 20, 30]
automatic := [10, 20, 30]
```

An omitted array length is inferred from the initializer; it does not mean a dynamic array. `I64[]@` is a [slice](#slices). Explicit lengths must be compile-time known. Runtime-sized storage uses alloc.

Zero-length arrays are allowed when the element type is known. Their C11 representation and interaction with C-compatible layouts need special treatment.

Arrays are zero-indexed. Known out-of-bounds accesses are compile errors. There are no runtime bounds checks; invalid accesses have C-style undefined behavior.

There is no built-in array-length operation. sizeof(array) reports byte size, not element count. A slice of the array reports its element count.

An expected pointer type permits array-to-element-pointer decay. An expected slice type borrows the array together with its length. Other contexts retain array value semantics.

Multidimensional arrays use C-style row-major layout. The outermost dimension comes first.

```text
grid: I64[2][3] := [
	[1, 2, 3],
	[4, 5, 6],
]

value := grid[1][2]
```

Rows must have the declared lengths. Writable element types are explicitly marked with ~.

The compiler supports positive-length arrays in locals and structure fields. A local annotation may omit the outer bound. An unannotated rectangular literal infers the whole shape. A field requires an explicit length for every dimension. Lengths and known indices use the integer constant evaluator, with local bindings available for local array declarations. A structure copy includes its inline array storage. A call expecting `T@` can borrow a row of `T` directly, including a row in a structure field. By-value array parameters and array returns are deferred.

## Slices

A slice is an address and an `I64` count. It borrows contiguous storage and never owns, grows, or releases it.

```text
items: I64[]@       # reads
items: ~I64[]@      # reads and writes
items: I64[]~@      # can be redirected to other items
```

The spelling follows pointers. The brackets go before the `@` of the layer they describe, and `~` keeps its position-dependent meaning. A layer can nest, as in `U8@[]@` for a slice of strings or `~I64[]~@@` for a pointer to a caller’s slice. `I64[]` without an `@` keeps its meaning as an array with an inferred length.

`items.count` and `items.items` are read-only fields. `items[i]` designates an element, with write access from the slice type. `source[a to b]` yields the elements from `a` up to but excluding `b`. The source can be an array, slice, or pointer, and it evaluates before `a` and then `b`. The result keeps the source’s write access. `source[a to]` runs to the end of an array or slice. Its count is read together with its address, before `a` evaluates. A pointer needs an explicit end. As in range loops, `to` can still be used as an identifier.

Slicing a pointer is the one way to attach a count to an address. Braces do not construct slices, so the fields cannot be filled in the wrong order. An array converts implicitly because its length is known. A slice does not convert to a pointer, because that would silently drop the count. `[]` in a slice context is an empty slice with a null address.

Dropping write access is implicit for the immediate items. Deeper layers must match, as with pointers. The escape rules treat a slice as a pointer to its items.

In C, both permissions of a slice type share one structure containing a writable element pointer and an `int64_t`. Slices pass and return by value. A C declaration cannot use a slice, since no C header defines a matching type. Pass `items` and `count` separately.

Known-invalid slice bounds and negative indices are compile errors, including those found while evaluating a module initializer. There are no runtime checks in any build profile.

## Pointers and cursors

In an expression, `@p` and `p@` designate the pointee. Prefix `@` binds before field access, indexing, and calls. Postfix `@` dereferences the result of the expression to its left. Use prefix dereference before a field selector. Thus `@slots[i]` groups as `(@slots)[i]`, and `slots[i]@` groups as `(slots[i])@`. Likewise, `@f(x)` dereferences the callee before the call, and `f(x)@` dereferences the result.

Both forms allow reads through `T@` and updates through `~T@`. For example, `@p = value` and `p@ += amount` update the pointed-to storage and yield the stored value. For a structure pointer, `@p.field` selects a field of the pointee. For a structure with a pointer field, `row.field@` dereferences the address stored in the field.

Local annotations support all four combinations of pointer and pointee permissions. A local of type `T~@` or `~T~@` can take a new address with `=`. The assignment yields the pointer with the destination’s pointee permissions. A named array supplies its original storage when initializing or reassigning a pointer local. A computed array supplies read-only storage for the lifetime of its enclosing block.

`&` takes the address of a local, value parameter, field, or indexed element, including a pointer stored there. The new pointer grants write access when that storage is writable. For a field, write access requires permission on both the containing storage and the field. Taking the address of a value parameter refers to the callee's own copy.

A named array argument supplies its original storage. Passing writable storage to `T@` drops write access for that call. A writable parameter requires a writable array or a pointer with write access. Computed arrays supply read-only temporary storage through the call. The literal `0` in either pointer context supplies a null pointer.

Pointer arithmetic follows C. `p + n`, `n + p`, and `p - n` offset the address by elements and preserve its pointee permissions. A reassignable pointer accepts `+= n` and `-= n`. Subtracting pointers to the same element type yields a signed `I64` distance regardless of write permissions. Positions must lie within the same array or one past its end. Only element positions may be dereferenced. These operations are unchecked.

`p[i]` reads the same element as `(p + i)@` and can be an assignment target.

```text
p[2] = 42
```

Null is written `0` when a pointer type is expected. Pointer `==` and `!=` compare addresses and produce a `Bool`. Both pointers must have the same pointee type, and their write permissions may differ. Either operand can be the integer literal `0` for a null check.

Explicit conversions to and from void pointers preserve the address. Write the destination pointer type or its alias before the parentheses.

```text
typed := ~Point@(raw)
```

Recovering a writable pointer requires `~Void@`. Either void pointer can yield a read-only pointer. The caller must recover a type compatible with the original object, including nested pointer qualifications, and respect its alignment and lifetime. A null address stays null.

`Void@` represents C’s `const void *`, and `~Void@` represents `void *`. Any object pointer or compatible array borrow can supply these types while preserving or dropping write permission. The conversion applies to the immediate pointee. Both types have no dereferenceable value or known element stride. The compiler follows a cast when checking whether a pointer to local storage escapes.

The design also permits taking a temporary's address. This form is planned. The temporary lives to the end of the enclosing block and follows At's read-only defaults.

```text
inspect(&Point{3.0, 4.0})
modify(&~Point{3.0, 4.0})
```

A planned cursor is a pointer to a fixed array:

```text
row: I64[3] := [1, 2, 3]
whole: I64[3]@ := &row
```

`whole + 1` advances one complete row. Dereference and indexing yield row values. Whole-row copying uses library operations.

Cursors carry an address at runtime and derive their byte stride from their type. They store no bounds. Construction requires compile-time proof that backing byte size is divisible by byte stride:

```text
sizeof(array) % cursorStride == 0
```

Construction over larger backing arrays and casts from raw pointers remain open.

### Pointers to pointers

Each postfix `@` adds a pointer layer. In `I64~@@`, the callee can redirect the caller’s `I64@` through `@p = other`. With `~I64@@` it can update the integer through `p@@`. A local declared `I64@~@` can itself take a new address. Taking `&` of a pointer local, parameter, or field preserves the permissions of that slot and its pointee.

A conversion can drop write access to the immediate pointee. All deeper layers must match, including their permissions. This keeps a writable pointer slot from accepting an address its original type would forbid. Returning the address of a local pointer slot follows the same lifetime rule as returning the address of any other local.

`I64@[4]` stores four pointers to read-only integers. In `I64~@[4]` the slots can be reassigned. In `~I64@[4]` the integers can be changed through fixed slots. A value loop copies each pointer, while a reference loop such as `for slot: I64~@@ in slots` borrows each writable slot. Pointers to whole arrays (`I64[4]@`) are planned.

## Allocation and runtime libraries

There is no garbage collection, ownership system, automatic destruction, or defer statement. Allocation and cleanup are explicit. Dangling references, double frees, and invalid memory access remain programmer responsibilities.

Allocation and release use ordinary functions. A generic function can
specialize a typed pointer cast around `stdlib.malloc` and `sizeof(T)`. Keep
allocation size checks and initialization in the wrapper or caller as
appropriate. Release a C allocation with `stdlib.free`, not an unrelated
allocator's cleanup. Separately allocated pointees remain the caller's
responsibility.

`realloc(p, count)` evaluates the pointer and integer element count once, in that order. The pointer must designate the base of a live allocation or be a typed null pointer. Its pointee must have a known size. The result has the same pointer type and access permissions. On success, the first `min(oldCount, count)` elements retain their contents, newly added storage is uninitialized, and all pointers into the old allocation become invalid even if the address stays the same. A typed null pointer starts a fresh allocation. A nonpositive count, byte-size overflow, or allocator failure returns `0` and preserves the old allocation. Use `stdlib.free(p)` to release a C allocation.

### Possible library bindings

An optional GLib binding could supply containers. A list of `void*` payloads can hold pointers to At variants. The caller would keep each payload alive and arrange its cleanup separately from freeing the list nodes. A wrapper such as `append(&items, &payload)` could update the caller’s head pointer.

## Modules and package imports

Each source file has its own scope. Import declarations name a quoted path and select the names visible in that file. The same syntax works for a sibling file, a directory module and a dependency.

```at
import * as math from "math"
import * as geo, Point from "./geometry"
import Button, Key as Control from "../input/controls"
```

`import * from "./geometry"` brings every declaration into scope and must stand alone. A namespace selection such as `* as geo` can precede named selections. Name collisions and missing selections are errors.

A path starting with `./` or `../` resolves relative to the importing file. A configured package confines relative paths to its source root. For a bare path, the first component identifies a configured module, a bundled module or a standalone search through `-I` directories. Use `--exclude-c-runtime` to disable the bundled aliases. For example, `"stdio"` selects the bundled binding by default and `"./stdio"` selects a local module.

A path can select a file (`geometry.at`) or a directory entry (`geometry/root.at`). If both exist, the extensionless path is ambiguous. Write `"./geometry.at"` to choose the file. Use `"./geometry/point"` to select a specific file inside the directory.

Only declarations in the selected file are exposed. Imports stay local even in `root.at`. To publish a name, declare an alias such as `alias Point = point.Point` after importing the namespace `point`. All paths to the same declaration share its identity. A leading underscore signals intended privacy by convention.

Pat groups bundled modules, packages, parent paths and local paths in that order. It sorts each group by path. A wrapped import indents the selections one level and places `from` at the indent of `import`. By default Pat gives each selection its own line through 16 items, then packs whole selections into lines of up to 100 columns.

Whole-program builds also support [legacy imports](manual.md#legacy-imports) during migration. Separate compilation uses explicit path imports.

Imported module bindings define static storage. The compiler may reduce an At helper call to data, including a concrete specialization over `Type`. Reduction follows known callees, substitutes arguments, and evaluates the selected branch. Aggregate literals, addresses of static objects, and target-dependent constants such as `sizeof` and `alignof` can appear in the resulting C11 initializers. Mutable storage starts with the same statically determined data and can change during execution.

A module initializer that requires runtime execution is a compile error. This includes calls into native functions, heap allocation, and writes performed while computing a value. An imported C header value used in static data must also be a valid static initializer on the target. Call setup functions explicitly from the entry file to order registration, I/O, and other effects.

Imports create name dependencies. Initial values can refer forward or across modules, including modules that import each other. A cycle in the values required to compute an initializer is a compile error. Taking the address of an object only requires its storage identity.

## Package manifest

`ap build` reads `ap.yml` in the working directory. Each package has a required name, an optional source directory (default `src`), and optional local, Git, and native dependencies.

```yaml
name: example
source: src
dependencies:
  glib:
    path: ../at-glib
    as: g
```

Each dependency path identifies a directory containing its own manifest. Relative paths start at the declaring manifest, including when a library declares its own dependencies. Multiple paths to the same package directory share one instance.

The dependency key supplies the compiler alias unless `as` gives another name. In this example, `import * as glib from "g"` selects the dependency’s `root.at`. A path such as `"g/widgets"` selects a module in the dependency even when the dependency has no source-root `root.at`.

The [manifest’s `aliases` map](manual.md#build-a-local-package) can name a local file or directory or a path within an existing dependency. Each alias must be an At identifier unique within the declaring package’s alias list. A sibling file may share a dependency’s name because a local import starts with `./`.

An optional `pkg-config` sequence lists native module names, such as `pkg-config: [sdl3]`. The builder collects distinct names from the root and its transitive local packages in manifest discovery order, preserving the order within each list. For a nonempty list it queries `pkg-config --cflags` and `pkg-config --libs`, passing the complete list to each. Compiler flags precede the generated C source, and linker flags follow it in the order returned by pkg-config. Native dependencies between libraries can be described by `Requires` in their `.pc` files.

A scalar dependency such as `flecs: phiblade/flecs-at` names a GitHub repository by owner and name. An HTTPS Git URL is also valid. The mapping form accepts exactly one of `git` and `path`, plus an optional `as`. The root project's `ap.lock` records the exact commit per Git URL for the reachable graph. The package manager restores those commits into `.ap-packages/<commit>`. The package manager passes the resolved graph and native flags as compiler arguments. The compiler reads source files and takes its configuration from its command line. Local dependencies declared by a Git package must resolve within that checkout.

The first target for native dependencies is a game prototype written in At, with Flecs for entities and systems and SDL for the window, input, and rendering.

## Entry point and build tools

The reserved filename `main.at` identifies the executable entry point at the package's source root. Entry files are excluded from source imports. A package without a source-root `main.at` is a library.

The top-level code in `main.at` runs once in source order with module data already available. Its runtime bindings are local to that execution.

If the final top-level executable statement is an expression, its value supplies the exit status and must be representable as C `int`. Otherwise the exit status is 0. The compiler checks literal arithmetic at compile time. For a final expression that reads a local, makes an assignment, or calls a function, the executable checks the result before converting it. General static range proofs and access to command-line arguments remain open.

The `atc` driver emits C11 and invokes a C compiler. It uses `#line` to map backend diagnostics to `.at` source locations. `--emit-c` preserves generated C.

Running `atc` with no arguments builds `./main.at` and its transitive imports as one translation unit and writes `./main`. An explicit entry path selects the input. Both `atc -o hello` and `atc main.at -o hello` write `./hello`.

For [separate compilation](manual.md#compile-and-link-separately), `atc -c geometry.at` writes `geometry.o` and the interface `geometry.ati`. Each invocation compiles a single translation unit. A client loads the interface in preference to the source. Interfaces can include definitions needed for specialization and static initialization. The entry object owns the exception pool. Link with `atc geometry.o main.o -o hello`. Recompile clients when a dependency’s interface changes.

For a local package, `ap build` reads `ap.yml` and invokes `atc` to produce `bin/main`.

Both drivers accept `--debug` (`-O0 -g`, the default) and `--release` (`-O2 -g0`). Both profiles use the same indexing rules and omit lifetime tracking.

### Tests

`test "name":` declares a test at file scope in any file. `atc --test FILE.at` builds a program that runs the tests declared in that file. Names are unique within a file. The body has its own scope, sees the file’s declarations, and handles an uncaught failure as the entry file does. `ap test` runs each test in its own process, so tests cannot affect each other’s module storage and one crash does not hide later results.

`assert condition` is a statement. A test build evaluates it wherever it appears, including in imported functions, and exits with the source line, condition and compared values if it is false. Ordinary debug and release builds type-check the condition but never evaluate it. A condition containing an assignment is an error because the program would behave differently without it. A test build also checks assertions while evaluating module initializers.

`assert` is a reserved word. `test` is special only before a quoted name at file scope. Fixtures, mocks and expected-failure syntax are left to ordinary functions, handlers and libraries.

Unused locals and imports produce warnings, not build failures by default. Ordinary unused function results are allowed. Explicit _ := expression discard syntax is tentative.

## Open design questions

- C macros, native bit-fields, and projections of native array fields.
- Reflection is compile-time. `typeof` yields a static type, `nameof` emits a string literal, `paramsof` yields a callable’s positional input structure type, and `fieldsof` expands a loop over the direct fields of a concrete structure with an optional zero-based index.
- `Type` and `Structure` parameters on named functions specialize direct calls. Dependent parameter and return annotations and explicit generic structures are deferred.
- Explicit discard syntax (`_ := expression` is tentative).
- Chained comparisons are optional and low priority.
- Callbacks created at run time for a C API that has no context pointer. See [callbacks that outlive their caller](#callbacks-that-outlive-their-caller) for the cases that already work.
- Consider how a field declared with just a callable signature can own different capture layouts, and how a binding can retain an At closure through a native callback and context pointer.
- Consider coroutines for game logic that suspends and resumes across ticks. Compare the archer’s aim delay with the explicit phase and timer stored in its ECS component.
- Consider guaranteeing bounded stack use for tail recursion and for tail calls between functions. Define which calls qualify when a `*:` cleanup still has to run.
- Consider bindings inside compound conditions, such as `if enabled and (found := hasItem()):`. Short-circuiting can skip the initializer. Which branches and later operands can read the name when initialization is guaranteed?
- Block-comment syntax, detailed documentation-tag syntax and lint rules, debug documentation metadata, and escape details remain open.
- The formal grammar still needs productions for logical lines, inline blocks, and callable edge cases.
- Initialization analysis must define proofs through pointer aliases and foreign calls, plus ordering when deferred dependencies resolve transitively.
- Read-only declarations, zero initialization, and deferred construction need one unified initialization model.
- Common numeric type ranking and the set of operations supported during compile-time evaluation remain open.
- Cursor construction from larger arrays, raw pointers, and runtime allocations needs a precise proof rule.
- Zero-length arrays need a C11 representation policy, especially when embedded in C-compatible structures.
- Array-by-value ABI lowering and temporary writable qualifiers need backend rules.
- Initialization effects of callbacks invoked from foreign code remain open.
- General static range proofs for entry-file exit conversion remain open.

The current design omits named function arguments, labeled loop exits, `defer`, increment and decrement operators, runtime bounds checks on arrays and slices, built-in dynamic containers, and implicit dot-call rewriting.

## Implementation targets

The [language manual](manual.md) describes the current front end. The C11 backend supports whole-program builds and separate object compilation. Both modes use the same type rules, native C bindings, and checked exception contracts.

The [point demo](examples/point-demo/README.md) shows both build modes. Meson runs it as an integration test and checks the README excerpts against its source.

### Shipping tasks

- [x] Build and run the same At program in debug and release profiles through both drivers, including a package with an exception-slot budget.
- [x] Generate the direct Flecs core, system, pipeline and frame bindings. Register an At-defined movement system and verify its callback in both build profiles. [Movement example](examples/flecs-move/src/main.at)
- [ ] Select static SDL3 linkage in a package build and link the SDK’s required platform dependencies. Run a headless window test and verify the executable has no SDL3 shared-library dependency.
- [ ] Ship an SDL3 starter that opens a window, moves a sprite with the keyboard, and quits cleanly.
- [ ] Package a relocatable compiler and its bundled libraries. Choose a version and license, then build a program importing `stdio` on a clean machine after moving the installation.
- [ ] Package the game for one desktop target. Launch the archive on a second machine, load an asset, save progress, and reload it from a different working directory.
- [ ] Make a bad tile index diagnosable in a development build. Document a sanitizer run and a debugger stop at the original `.at` line.
- [ ] Load a variable-sized level into a growable buffer, print a fractional frame time, and run a collision test without opening a window. Use that example to settle the buffer, formatting, and test helpers a game needs.
- [ ] Prove a freestanding build separately. Emit a linkable object with a public kernel entry point, supply startup code and a linker script, then boot it in QEMU and print from At over serial.
