# at Language Design Draft

Working design record • 15 November 2026

at is a statically typed language implemented in C, intended to offer concise, high-level source code with C-like performance and explicit memory management. The first compiler translates .at files into C11 and invokes a C compiler.

This draft records the current design. Settled rules are stated directly; provisional choices and unresolved interactions are identified separately. It is a design record, not yet a complete grammar or an implemented specification.

# Names and source conventions

Source files use the .at extension and kebab-case filenames. Types use PascalCase, including built-in types; functions, fields, and ordinary names use camelCase. Whether casing is compiler-enforced remains open.

Names have fixed declared or inferred types. Holding different types requires a variant. An inner scope may shadow an outer name; a second declaration of the same name in one scope is an error.

```text
value: ~I64 := 5
value = 6
value = "hello"  # Type error.

if condition:
	value := "hello"
	# This is a separate inner name.
```

The language no longer supports unrestricted rebinding between unrelated types.

# Statements and blocks

Indentation defines blocks. Tabs are the intended indentation style; exact whitespace validation remains unspecified. Named declarations and control-flow headers introduce blocks with a colon.

A newline ends a statement. A semicolon separates statements on the same line. A semicolon immediately followed by a newline is an error. A period is member access, not a statement terminator.

```text
a := 1; b := 2

if ready: work(); finish()
afterward()
```

Both work() and finish() belong to the inline if body. An inline block consumes the rest of its logical line; this also applies to inline functions and lambdas.

Struct, union, and enum members are separate declarations, separated by newlines or semicolons rather than commas. Commas remain required between initializers, array elements, parameters, arguments, and import-list items, including across newlines. Trailing commas are permitted in those lists outside function calls; call commas have argument-slot semantics.

Parentheses do not make newlines expression continuations. Multiline arithmetic must be split into intermediate expressions. Complete rules for delimiter-only lines, multiline argument lists, and continuation after commas still need a formal grammar.

# Comments and documentation

A # starts a comment through the end of the line. Consecutive # comments can span several lines; a separate block-comment delimiter is not yet settled.

```text
# A line comment.
value := 5  # An inline comment.

# A multiline comment.
```

Character and byte literals retain c"..." and b"..." syntax.

Earlier, all comments were proposed as structurally attached doc strings retained as debug metadata. Ordinary comments have since returned. The relationship between ordinary comments, attached documentation, and debug documentation metadata is unresolved; the earlier attachment model must not silently be treated as finalized.

# Storage and assignment

| Syntax | Meaning |
| --- | --- |
| name := expression | Declare storage and initialize it with a shallow copy of the expression value. |
| name: Type := expression | The same, with an explicit type. |
| target = expression | Assign into existing storage, subject to type and write permissions. |
| pointer @= expression | Write through the pointer; conceptually C's *pointer = expression. |
| &value | Take the address of storage. |
| *pointer | Read the pointed-to value; forbidden as an lvalue. |
| pointer@.field | Access a field through a pointer. |
| value.field | Access an inline field. |

```text
a: ~I64 := 5
b: ~I64 := 10
p: ~@~I64 := &a

q := p       # Copies the pointer.
p @= 20      # Writes 20 into a.
p = &b       # Changes p itself.
readback := *p
```

q is a separate, read-only pointer value to writable integer storage. Changing p does not redirect q.

Assignment expressions yield the assigned value. Operations without a meaningful result yield 0. No separate Unit return model has been adopted.

Chained assignments are forbidden. An assignment may yield a value, but it cannot be nested inside another assignment.

Whole-struct and whole-array assignment with = is not supported. Their contents must be copied through library functions. Declaration with :=, parameter passing, and returns retain shallow value-copy semantics. There is no copy keyword.

# Read permissions and write permissions

Everything is read-only by default. A ~ qualifier grants read/write access to the immediately following type layer.

| Type | Permissions |
| --- | --- |
| I64 | Read-only integer. |
| ~I64 | Writable integer. |
| @I64 | Fixed pointer to a read-only integer. |
| @~I64 | Fixed pointer to a writable integer. |
| ~@I64 | Writable pointer to a read-only integer. |
| ~@~I64 | Writable pointer to a writable integer. |

The earlier r, rw, and w syntax is superseded. Write-only access has no current replacement.

Permissions can be dropped implicitly but cannot be gained through assignment or casts. Read-only access restricts that access path; another authorized writable alias can change the same storage.

A writable struct does not override a read-only field. Both the access to the containing storage and the member's declaration must permit the write.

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
struct Box: item: @~I64

number: ~I64 := 5
box: Box := {&number}

box.item @= 20  # Allowed: changes number.
```

Replacing box.item itself would be forbidden.

# Initialization and deferred expressions

Uninitialized writable storage is allowed:

```text
answer: ~I64
answer = 42
```

Reading before initialization is a compile-time error. The intended compiler analysis includes initialization across branches and function calls, but exact guarantees through aliases, foreign calls, and output parameters are still to be designed.

A read-only declaration cannot be left without an initializer. It must have an immediate initializer or an explicit deferred expression.

```text
answer: I64             # Error.
answer: I64 := 42       # Valid.
answer: I64 := ?pending # Valid deferred initializer.
pending = 42
```

?name introduces or refers to a local single-binding placeholder. It exists in compiler bookkeeping and has no independent runtime object. Its eventual binding may still compute a runtime value.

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
- Ordinary values in that initializer are read at execution time, not captured at declaration time.
- Repeated references to one placeholder within a scope share that placeholder.
- If a binding resolves multiple initializers, they execute in declaration order.
- A placeholder is bound at most once on each execution path.
- Placeholders follow lexical scope; nested blocks may bind an outer placeholder.
- Every deferred initializer must resolve before its declaring scope exits, on every path, even if its result is unused.
- Reading the result before resolution is an error.
- Dependency cycles are errors.
- A binding inside a loop is accepted only if the compiler proves it executes exactly once.
- Placeholder types are constrained by their uses; complete inference rules remain open.

Branch-dependent initialization is supported:

```text
answer: I8 := ?choice

if condition:
	choice = 1
else:
	choice = 2
```

Read-only struct fields can be initialized this way too. The object remains unreadable until its deferred initialization resolves.

# Primitive types and literals

Integer types are I8, I16, I32, I64, U8, U16, U32, and U64. Floating-point types are F32 and F64. Bool literals are true and false.

Unconstrained integer literals default to I64; floating-point literals default to F64. An expected type can determine a literal's type when the value fits.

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

Hexadecimal, binary, and octal prefixes are 0x, 0b, and 0o. A leading zero alone does not imply octal. There are no numeric suffixes or underscore digit separators.

Platform-dependent C types coexist with fixed-width types, with proposed names such as c.Int, c.Long, and c.Size. Their exact binding catalog remains open.

Char represents one Unicode scalar value in four bytes. U8 represents a byte.

```text
letter := c"猫"
newline := c"\n"
byte := b"a"
```

A character literal must contain one scalar; a byte literal must fit one byte. C-style escapes, Rust-style Unicode escapes such as \u{732B}, and byte escapes \xNN are provisionally accepted.

# Strings

String literals contain null-terminated UTF-8 bytes in static, read-only storage. Their default type is @U8 under the read-only defaults.

An expected array type instead creates an inline copy including the null terminator:

```text
text := "hello"             # @U8.
buffer: ~U8[] := "hello"    # Writable inline U8[6].
```

Double-quoted strings are single-line. Triple double quotes delimit multiline strings; common indentation and opening and closing blank lines are stripped. Exact edge-case stripping rules remain unspecified.

There is no string interpolation. Formatting uses runtime library functions with printf-style percent placeholders.

String == and != compare pointer addresses. Text comparison is a library operation.

# Arithmetic and evaluation

`sizeof(...)` reports the byte size of a type or expression. Its operand is not evaluated; `sizeof(Point)` and `sizeof(point)` are the type and expression forms. Fixed-array size is known at compile time.

Implicit numeric conversions must be lossless over the source type's range. Known literal values can be checked individually. Potentially lossy conversions require explicit function-style casts:

```text
small := I16(value)
decimal := F64(integer)
```

Signed integer overflow is undefined behavior; unsigned arithmetic wraps. Integer division truncates toward zero, and remainder follows C's sign rules.

C-style arithmetic, comparison, shift, and bitwise operators are retained, except bitwise NOT is !. The ~ token is reserved for writable type qualification. Logical negation is not.

Compound assignments such as +=, -=, *=, /=, %=, &=, |=, ^=, <<=, and >>= are supported. There are no ++ or -- operators.

Operands and function arguments evaluate left to right. Short-circuit operators and conditional expressions evaluate only the required operands.

Conditions use C-style truthiness: zero and null are false, nonzero values are true.

and and or short-circuit and return the selected operand, as in Python. not produces Bool. Different possible operand-result types can form a tagged variant.

C arithmetic and bitwise precedence and Python-style logical precedence are the intended baseline; an exact operator table still needs to be written. Chained comparisons are a low-priority possibility, not a required initial feature.

# Functions and callable values

Named functions use fn, parentheses for parameters, optional postfix return types, and a colon before the body:

```text
fn add(a: I64, b: I64): I64:
	a + b
```

The final expression is the result. There is no early return keyword. Parameters and returned values use shallow value-copy semantics, including structs and arrays.

Reference parameters are explicit:

```text
fn change(value: @~I64):
	value @= 20
```

Returning a fresh value may construct it directly in caller-provided storage, avoiding unnecessary copying. Returning a pointer to expired local storage remains programmer error; there is no general automatic promotion of escaping locals.

Lambdas use fn and =>:

```text
square := fn x => x * x
add := fn a: I64, b: I64 => a + b
typedAdd := fn (a: I64, b: I64): I64 => a + b
convertedAdd := fn a: I64, b: I64 => I64(a + b)
```

An explicit lambda return annotation requires the parenthesized signature. Otherwise the return type is inferred.

Lambdas are function pointers, not closures. They cannot capture enclosing function locals, but can access module-level names. Named local functions are also allowed without captures; they compile to ordinary C functions with unique internal names.

Callable types use signatures without a body:

```text
type Operation = fn (I64, I64): I64
```

Callable values use ordinary call syntax, including callable fields. No implicit dot-call rewriting of ordinary functions is supported.

Unannotated parameters make a function subject to compile-time specialization. The compiler emits concrete versions for argument types used; unsupported operations fail when a specialization is checked. No runtime type dispatch is required. Recursive functions are supported; inference limits for recursive definitions remain open.

Explicit generic structs and their syntax are deferred. No generic-struct feature was adopted merely to support containers.

# Default arguments and overloads

Calls are positional only. Named function-call arguments were removed. Parameter defaults remain, but callers request each default using an empty argument slot:

```text
fn foo(a: I64 = 1, b: I64 = 2, c: I64 = 3, d: I64):
	a + b + c + d

foo(,,,5)
foo(1, 2, 3, 5)
```

Skipping a parameter without a default is an error. Defaults never reduce argument-slot count:

```text
foo(5)    # A one-slot call.
foo(5,,)  # A three-slot call with two explicit default requests.
```

A trailing call comma therefore cannot be treated as optional punctuation. Exact grammar for a single empty default slot and an empty zero-argument call remains to be settled.

Default expressions:

- Are type-checked and resolve names in the declaration's context.
- Cannot refer to other parameters initially.
- Execute once per requested omission at the call site.
- Execute after supplied arguments, in parameter declaration order.
- Follow ordinary lifetime rules.
- May call functions and have side effects.

Function overloading is supported. Exact matches are preferred; permitted implicit conversions are ranked following the general C++ approach. A candidate must be no worse for every supplied argument and better for at least one, with a uniquely best candidate required. Detailed conversion ranks and interactions with specialization remain open.

Return types alone do not distinguish overloads. Omitted slots do not supply argument types for disambiguation.

An expected callable type can select an overloaded function. Otherwise taking an ambiguous overloaded function value is an error.

Indirect function calls remain positional. The availability of declaration defaults through callable values has not been fully settled.

# Structs and untagged unions

struct declares a struct with C-compatible field order, alignment, and padding. Members are separated by newlines, or semicolons on the same line (for example, `struct Point: x: ~F64; y: ~F64`):

```text
struct Point:
	x: ~F64 = 0.0
	y: ~F64 = 0.0
```

Field defaults are allowed. Initializers use braces and can be either wholly positional or wholly named:

```text
a: Point := {3.0, 4.0}
b: Point := {x = 3.0, y = 4.0}
c: Point := {x = 3.0}
```

No mixing is allowed. The recorded policy requires complete positional initialization; named initializers may omit fields. Omitted fields use declared defaults, otherwise zero initialization when valid. A type without a valid zero requires an explicit initializer or field default, including a permitted deferred initializer.

Distinct struct declarations create distinct types. Explicit value conversion is allowed between structs with matching field names, regardless of declaration order. Corresponding types must match or permit lossless field conversions.

```text
position := Position(velocity)
```

This creates a new value; it does not reinterpret the source object. Narrowing must be explicit in individual field expressions.

Whole-struct =, ==, and != are not supported. Content copying and equality are library operations.

Recursion through pointers is allowed; infinitely sized inline recursive layouts are errors. Declarations resolve throughout a module regardless of source-file order, and the C backend generates forward declarations.

union declares a C-layout untagged union:

```text
union Number:
	integer: I64
	decimal: F64
```

Members overlap and the programmer tracks valid interpretation. This is distinct from tagged variants. Opaque types are deferred until foreign declarations are designed.

# Variants and type tests

A | B is a tagged variant. It contains one active alternative and enough metadata to identify its type.

```text
value: I64 | F64 := 42

if value is I64:
	value + 1
else:
	value + 1.0
```

is tests the active type and narrows the value in the matching branch. Branches and match arms with differing result types infer variants.

Variant alternatives form a closed, explicit set. There is no universal Any type. Variant representation, alternative normalization, and qualifier interactions still need specification.

# Symbols and enums

$ is the symbol type and $Name denotes a symbol. A symbol's identity is unique within its namespace, and its runtime representation is opaque. Standalone symbols do not require an enum declaration.

An enum is a closed, ordered set of symbols, optionally with one associated value type shared by all members:

```text
enum HttpStatus: I64:
	Ok = 200
	Missing = 404
	Failed = 500
```

A symbol cannot be redeclared with conflicting associated values in the same namespace. Separate namespaces may contain distinct symbols with the same spelling.

Symbols belong to the surrounding namespace, not an additional enum-member namespace. Using the discussion's namespaced spelling, a symbol declared in foo is foo.$Ok, not foo.HttpStatus.$Ok. Final module/file namespace mapping follows the module rules below and still needs complete name-resolution details.

```text
import responses.$Ok
import process.$Ok as $ExitOk

symbol := $Ok            # Type $.
status: HttpStatus := $Ok
code: I64 := $Ok          # Associated integer value.
```

An enum type accepts only its member symbols. Enum-to-$ conversion is implicit. Converting $ back to an enum requires proven membership; is can establish and narrow that membership.

A compatible expected value type retrieves a symbol's associated value. The resulting value no longer carries symbol identity. A conversion without proof of a compatible associated value is a compile-time type error.

Order is guaranteed within an enum by declaration order. No specific numeric ordinal, contiguous numeric representation, or public numeric index is promised. Internal dense table indices are an implementation detail. Numeric conversion retrieves an associated value, never the hidden representation.

Ordering operators compare members of the same enum in declaration order. Plain $ values support identity equality but no global ordering. Enum iteration visits members in declaration order.

The older suggestion that enums themselves are U8 | T variants is superseded.

# Conditions and matching

if is an expression and statement form. Python-style conditional expressions are also supported:

```text
result := 5 if condition else 10
```

An omitted else produces the result type's zero value only if that is valid. Types without a valid zero, including restricted symbol types, require else. Zero initialization of structs follows their field types' validity requirements; variants need further rules.

There are no early returns.

match is an expression supporting enum symbols, variant types, and integer, character, and Boolean constants:

```text
message := match status:
	$Ok: "success"
	$Missing, $Failed: "error"
```

_ is the fallback arm:

```text
message := match code:
	200: "success"
	404: "missing"
	_: "error"
```

Multiple comma-separated cases can share an arm. Guards are allowed. Guarded cases do not establish exhaustive coverage by themselves. Type arms narrow the value in their bodies.

Every possible case must be covered or a fallback supplied. Different arm result types infer a variant. The earlier $: fallback spelling is superseded.

# Loops

while checks before its body. do while runs the body at least once. There is no break or continue.

```text
while condition:
	work()

do:
	work()
while condition
```

Range loops use to and optional by, with an exclusive stopping bound:

```text
for i in 0 to 10:
	process(i)

for i in 10 to 0 by -1:
	process(i)
```

by defaults to 1. Start, stop, and step evaluate once, left to right, before iteration. A statically known zero step is an error. Behavior for a runtime zero step still needs a rule.

Loop names are read-only by default. Array iteration copies elements unless an explicit reference type is requested:

```text
for item: ~I64 in values:
	item *= 2  # Changes the local copy.

for item: @~I64 in writableValues:
	item @= *item * 2  # Changes the array element.
```

Enum iteration is supported. Iteration protocols for library containers are not yet designed.

# Arrays

Arrays have fixed size and inline storage:

```text
values: I64[3] := [10, 20, 30]
inferred: I64[] := [10, 20, 30]
automatic := [10, 20, 30]
```

An omitted array length is inferred from the initializer; it does not mean a dynamic array. Explicit lengths must be compile-time known. Runtime-sized storage uses alloc.

Zero-length arrays are allowed when the element type is known. Their C11 representation and interaction with C-compatible layouts need special treatment.

Arrays are zero-indexed. Known out-of-bounds accesses are compile errors. There are no runtime bounds checks; invalid accesses have C-style undefined behavior.

There is no built-in array-length operation. sizeof(array) reports byte size, not element count.

Arrays shallow-copy on declaration, parameter passing, and return. Whole-array assignment and comparison operators are not supported; library functions handle contents.

An expected pointer type permits array-to-element-pointer decay. Other contexts retain array value semantics.

Multidimensional arrays use C-style row-major layout:

```text
grid: I64[2][3] := [
	[1, 2, 3],
	[4, 5, 6],
]

value := grid[1][2]
```

Rows must have the declared lengths. Writable element types are explicitly marked with ~.

There are no built-in dynamic-array or hash-map types or literals. The earlier angle-bracket dynamic literals and .. concatenation proposal were removed.

# Pointers and cursors

Ordinary pointer arithmetic follows C: increments are measured in pointed-to elements, and pointer subtraction counts elements within the same array/allocation. There are no runtime checks.

p[i] reads the same element as *(p + i). Unlike explicit dereference, indexing is allowed as an assignment target:

```text
p[2] = 42
```

Null is written 0 when a pointer type is expected.

Explicit pointer casts use type-conversion syntax, preserve the address, and do not copy or convert the pointed-to object:

```text
typed := @~Point(raw)
```

Alignment, layout, valid storage, and C access rules remain the programmer's responsibility. Casts cannot add write permissions.

@Void represents an opaque C object pointer. It has no dereferenceable value or known element stride. Any object pointer may convert to the corresponding opaque pointer while preserving permissions; converting back requires an explicit cast.

Taking a temporary's address is allowed. The temporary lives to the end of the enclosing block, and follows at's read-only defaults:

```text
inspect(&Point{3.0, 4.0})
modify(&~Point{3.0, 4.0})
```

A cursor is the special pointer-to-fixed-array case:

```text
row: I64[3] := [1, 2, 3]
whole: @(I64[3]) := &row
```

whole + 1 advances one complete row. Dereference and indexing yield row values; explicit dereference remains forbidden as an lvalue. Whole-row copying uses library operations.

Cursors carry an address at runtime and derive their byte stride from their type. They store no bounds. Construction requires compile-time proof that backing byte size is divisible by byte stride:

```text
sizeof(array) % cursorStride == 0
```

Construction over larger backing arrays and casts from raw pointers remains to be specified. No cursor(...) built-in was adopted.

# Allocation and runtime libraries

There is no garbage collection, ownership system, automatic destruction, or defer statement. Allocation and cleanup are explicit. Dangling references, double frees, and invalid memory access remain programmer responsibilities.

Typed allocation is a thin malloc wrapper:

```text
p := alloc(Point)
buffer := alloc(I64, 100)
free(p)
free(buffer)
```

alloc(Type) allocates space for one value; alloc(Type, count) allocates contiguous storage. Memory is uninitialized. Allocation failure returns 0.

Fresh allocation is intended to permit initialization and writable access; the exact writable result type and how it interacts with read-only field declarations must be formalized.

Typed realloc is included provisionally, with C-style movement and failure behavior. Its signature and examples need to be updated to the final = versus @= rules; no final wrapper signature has been settled.

GLib supplies containers through runtime bindings. C prefixes map to namespaces, and names adapt to at casing conventions. Exact binding naming is not final.

GLib void* payloads can point to at tagged variants with a closed set of alternatives. The variant's active-type metadata remains available to is and match. No generic container type or universal Any is required.

The programmer supplies payload storage, on the stack or heap, and keeps it alive. Freeing list nodes does not automatically free payloads.

Wrappers may improve C APIs by accepting the address of a head pointer and updating it internally:

```text
append(&items, &payload)
```

This avoids requiring callers to reassign the head returned by g_list_append. The wrapper uses ordinary pointer assignment semantics; old examples that used items @= append(...) are superseded.

# Modules and package imports

Modules come from directory structure. There is no md/module declaration and no ex export modifier. Each directory can supply index.at as its barrel, selecting and aliasing its intended public surface.

Imports use import, comma-separated lists, and optional as. The final component supplies the default local name. Conflicting imported names require aliases.

```text
import math.sqrt
import math.sin, math.cos as cosine
```

Module imports bind namespaces; individual-name imports bind the name:

```text
import tools
tools.run()

import tools.run
run()
```

Ordinary source imports resolve downward from the importing file's directory. They cannot traverse to parents or a source root. Shared code needed across branches is a separate declared package.

A module import resolves its barrel. Direct file imports may bypass the barrel; they are allowed, including across packages, but discouraged for consumers.

For example, from the directory containing foo:

```text
import foo.bar       # Loads foo/bar/index.at.
import foo.bar.blah  # Loads foo/bar/blah.at.
```

A barrel author chooses the names it exposes through imports and aliases. A barrel is an API convention, not an enforced privacy boundary.

Local functions obey lexical scope, and local helper files need not be re-exported by a barrel. Exact distinctions between directory-module shared names, file namespaces, and explicit imports need consolidation.

Module-level initializers run once before main, with dependencies first and source order preserved within a file. Cycles among function and type declarations are allowed where layouts remain finite; initialization cycles are errors. Cross-file initialization order is not finalized.

# Package manifest

at.yml declares the package, source root, executable entry, dependencies, and native build requirements. The following shape is provisional:

```yaml
name: example
source: src
entry: src/main.at
dependencies:
  glib:
    path: ../at-glib
    as: g
native:
  pkg-config:
    - glib-2.0
```

Dependencies initially use local filesystem paths. The manifest may explicitly name paths outside the package even though source imports cannot traverse upward. Registry and version-resolution features are deferred.

Declaring a dependency automatically binds its package namespace throughout the consuming package. Without an alias, use its declared dependency name; with an alias, use only that alias. No separate import is required merely to access the package namespace. import can still import individual names or internal files.

Local/dependency root-name collisions must be rejected or resolved by manifest aliasing. The exact YAML schema is not final.

Native binding packages can declare pkg-config requirements; dependent applications inherit those native build needs.

# Entry point and build tools

Executables retain an explicit fn main. Its return type can be inferred:

```text
fn main():
	0
```

A C-style argc/argv signature is also allowed, using the platform C integer type and nested byte pointers. Libraries omit the manifest entry.

The exit status must be representable as C int, with an empty body yielding 0. How an inferred I64 main result satisfies this boundary without violating the lossless-conversion rule remains unresolved; constants and proven ranges can be accepted.

The compiler is written in C and emits C11. It invokes a C compiler to build native executables. Generated #line directives map backend diagnostics to .at source locations. An --emit-c option preserves generated C for inspection.

| Command | Meaning |
| --- | --- |
| at build | Debug build. |
| at bd | Alias for at build. |
| at build --release | Optimized release build. |
| at br | Alias for at build --release. |

Debug builds enable debug symbols and disable optimization. Release builds enable optimization. Neither profile adds runtime bounds checks or lifetime tracking.

assert(condition) runs in debug builds and is omitted in release builds, including evaluation of its condition.

Unused locals and imports produce warnings, not build failures by default. Ordinary unused function results are allowed. Explicit _ := expression discard syntax is tentative.

# Deferred decisions and specification gaps

The next proposal pass should resolve interactions rather than add syntax indefinitely.

- Foreign function declaration syntax and opaque types are deferred together. ex previously meant foreign, then exported; both meanings were dropped.
- Exceptions are desired for later discussion. For now, errors use ordinary return values, without prejudging the eventual exception model.
- Closures and captures are deferred. Current lambdas are plain function pointers.
- Explicit generic structs are deferred.
- Test files use kebab-case and any filename matching *test.at is a test file; test files are excluded from ordinary builds. Test declarations and runner behavior are deferred.
- _ := expression for explicit discard is tentative.
- Chained comparisons are optional and low priority.
- Block-comment syntax, documentation attachment, and escape details remain open.
- Formal grammar must address inline-block extent, comma continuation, multiline delimiters, the ban on semicolon-newline, and callable/default-slot edge cases.
- Initialization analysis must define proofs through pointer aliases and foreign calls, plus ordering when deferred dependencies resolve transitively.
- Read-only declarations, field defaults, zero initialization, and deferred construction need one unified initialization model.
- Numeric conversion ranking, specialization, qualifier conversions, and overload ambiguity need one precise algorithm.
- Zero initialization of variants and structs containing nonzeroable members needs a complete validity rule.
- Symbol namespaces, repeated declarations, associated-value inference, enum layout, and linking across packages need a concrete representation model.
- Cursor construction from larger arrays, raw pointers, and runtime allocations needs a precise proof rule.
- Zero-length arrays need a C11 representation policy, especially when embedded in C-compatible structs.
- Array-by-value ABI lowering and temporary writable qualifiers need backend rules.
- Package/file namespace resolution and cross-file initialization order need consolidation.
- alloc permissions, realloc signatures, and main exit conversion need reconciliation with the final type rules.

No tuples, named function-call arguments, early return, break, continue, defer, increment/decrement operators, runtime bounds checks, built-in dynamic containers, whole-aggregate assignment/comparison, or implicit dot-call rewriting are part of the current design.

# Example using the current rules

```text
# point.at
struct Point:
	x: ~F64 = 0.0
	y: ~F64 = 0.0

fn distanceSquared(a: @Point, b: @Point): F64:
	dx := a@.x - b@.x
	dy := a@.y - b@.y
	dx * dx + dy * dy

fn translate(point: @~Point, dx: F64, dy: F64):
	point@.x += dx
	point@.y += dy
```

```text
# index.at in the same directory
import point.Point
import point.distanceSquared
import point.translate
```

```text
# main.at beside the geometry directory
import geometry.Point
import geometry.distanceSquared
import geometry.translate

fn main():
	origin: Point := {0.0, 0.0}
	point: ~Point := {3.0, 4.0}
	before := distanceSquared(&origin, &point)

	translate(&point, 1.0, 2.0)
	after := distanceSquared(&origin, &point)

	square := fn x => x * x
	squared := square(5)

	bonus: I64 := ?amount + 1
	amount = 4

	assert(after > before)
	assert(squared + bonus == 30)
	0
```

These are illustrative design examples, not compiler-validated programs.

