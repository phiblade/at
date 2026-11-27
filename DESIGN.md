# at Language Design Draft

`at` is a statically typed language designed for concise source code, fast compilation, C-like runtime performance, and explicit memory management. This draft records the current design and its open questions. The compiler is written in C and translates `.at` files to C11.

## Names and source conventions

Source files use `.at` and kebab-case filenames. Types, including built-in types, use PascalCase. Functions, fields, and ordinary names use camelCase. Compiler enforcement of casing remains open.

Names have fixed declared or inferred types. A variant can hold values of different types. An inner scope can shadow an outer name. Each name is declared once per scope, with an exception for function overloads.

```text
value: ~I64 := 5
value = 6
value = "hello"  # Type error.

if condition:
	value := "hello"
	# This is a separate inner name.
```

## Statements and blocks

Indentation defines blocks. Tabs are the intended indentation style; exact whitespace validation remains unspecified. Function declarations, aggregate declarations, and control-flow headers introduce blocks with a colon. Lambdas introduce their bodies with `=>`.

A newline ends a statement. A semicolon separates statements on the same line and is an error immediately before a newline. A period denotes member access.

```text
a := 1; b := 2

if ready: work(); finish()
afterward()
```

Both work() and finish() belong to the inline if body. An inline block consumes the rest of its logical line. An inline lambda body also ends at the closing delimiter of its enclosing construct or at a comma that separates entries in its enclosing list.

Newlines or semicolons separate struct and union member declarations. Struct initializers, arrays, parameter lists, argument lists, and import lists use commas and allow a trailing comma.

A comma-separated list can continue on the next line after a comma. A delimited list can also break just after its opening delimiter or just before its matching closing delimiter. Multiline arithmetic must be split into intermediate expressions, including inside grouping parentheses.

## Comments and documentation

`#` starts a comment through the end of the line. Consecutive `#` lines can form a longer comment. A separate block-comment delimiter remains open.

A block of `#` comments immediately above a declaration can document it. The provisional tag `@param name` describes a parameter, and `@compiletime` documents intended compile-time use.

```text
# @param x The value to increment.
# @compiletime Supports compile-time inputs.
function increment(x: I64) => I64:
	x + 1
```

Documentation tools and the linter interpret the tags. The linter can check parameter names and documented compile-time usage. Whether to retain documentation in debug metadata remains open.

## Storage and assignment

| Syntax | Meaning |
| --- | --- |
| `name := expression` | Declare storage and initialize it with a shallow copy. |
| `name: Type := expression` | Declare and initialize storage with an explicit type. |
| `target = expression` | Assign into existing storage, subject to type and write permissions. |
| `pointer @= expression` | Write through the pointer. |
| `&value` | Take the address of storage. |
| `*pointer` | Read the pointed-to value. |
| `pointer@.field` | Access a field through a pointer. |
| `value.field` | Access an inline field. |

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

A declaration with `:=` is a statement and has no value of its own. Its initializer must be an expression, so `x := y := 5` is invalid. Both `=` and compound assignments yield the stored value. An assignment cannot be nested inside another assignment. Expression operations without a meaningful result yield `0`.

Use library operations to copy into existing structs or arrays and to compare their contents. Declaration with `:=`, parameter passing, and returns use shallow value copies.

## Read permissions and write permissions

Storage is read-only by default. `~` grants read/write access to the immediately following type layer.

| Type | Permissions |
| --- | --- |
| `I64` | Read-only integer. |
| `~I64` | Writable integer. |
| `@I64` | Fixed pointer to a read-only integer. |
| `@~I64` | Fixed pointer to a writable integer. |
| `~@I64` | Writable pointer to a read-only integer. |
| `~@~I64` | Writable pointer to a writable integer. |

Assignments and casts can preserve or drop permissions. A writable alias can still modify storage accessed through a read-only alias.

A struct field write requires writable access to both the containing storage and the field.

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

The read-only `box` fixes the pointer stored in `box.item`.

## Initialization and deferred expressions

Uninitialized writable storage is allowed:

```text
answer: ~I64
answer = 42
```

Reading before initialization is a compile-time error. The intended analysis covers branches and function calls. Guarantees through aliases, foreign calls, and output parameters remain open.

A read-only declaration requires an immediate initializer or an explicit deferred expression.

```text
answer: I64             # Error.
answer: I64 := 42       # Valid.
answer: I64 := ?pending # Valid deferred initializer.
pending = 42
```

`?name` introduces or refers to a local single-binding placeholder tracked by the compiler. Binding it can compute a runtime value.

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

## Primitive types and literals

Integer types are `I8`, `I16`, `I32`, `I64`, `U8`, `U16`, `U32`, and `U64`. Floating-point types are `F32` and `F64`. `Bool` literals are `true` and `false`.

Integer and floating-point literals default to `I64` and `F64`, respectively. An expected type can determine a literal's type when the value fits.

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

## Strings

String literals contain null-terminated UTF-8 bytes in static, read-only storage. Their default type is @U8 under the read-only defaults.

An expected array type instead creates an inline copy including the null terminator:

```text
text := "hello"             # @U8.
buffer: ~U8[] := "hello"    # Writable inline U8[6].
```

Double-quoted strings are single-line. Triple double quotes delimit multiline strings; common indentation and opening and closing blank lines are stripped. Exact edge-case stripping rules remain unspecified.

There is no string interpolation. Formatting uses runtime library functions with printf-style percent placeholders.

String == and != compare pointer addresses. Text comparison is a library operation.

## Arithmetic and evaluation

`sizeof(...)` reports the byte size of a type or expression. Its operand is not evaluated; `sizeof(Point)` and `sizeof(point)` are the type and expression forms. Fixed-array size is known at compile time.

Implicit numeric conversions must be lossless over the source type's range. Known literal values can be checked individually. Potentially lossy conversions require explicit function-style casts:

```text
small := I16(value)
decimal := F64(integer)
```

Signed integer overflow is undefined behavior. Unsigned arithmetic wraps. Integer division truncates toward zero, and remainder follows C's sign rules.

C-style arithmetic, comparison, shift, and bitwise operators are retained, except bitwise NOT is !. The ~ token is reserved for writable type qualification. Logical negation is not.

Compound assignments such as `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, and `>>=` evaluate the target once. The operation's result must be assignable to the target type. The compiler currently implements the five arithmetic forms on writable `I64` storage. There are no `++` or `--` operators.

Operands, arguments, and initializer entries evaluate left to right in source order. Short-circuit operators and conditional expressions evaluate only the required operands.

Conditions use C-style truthiness. Zero and null are false, and nonzero values are true.

`and` and `or` short-circuit and return the selected operand, as in Python. `not` produces `Bool`. Different possible operand-result types can form a tagged variant.

C arithmetic and bitwise precedence and Python-style logical precedence are the baseline for the operator table.

## Compile-time evaluation

The compiler evaluates expressions at compile time when a construct requires a known value, such as a fixed array length or a range binding. It resolves calls normally and evaluates a call if its inputs are known and the executed operations are supported at compile time. Failure is a compile error at the use site. Ordinary calls take the runtime compilation path.

```text
range Codes((x) => increment(x), 1):
	$First,
	$Second
```

## Call arguments

A call encloses its arguments in parentheses. `f()` supplies zero arguments, and `f(value,)` supplies the same single argument as `f(value)`. In a standalone expression, `(value)` groups the expression.

An argument list is wholly positional or wholly labeled. Positional arguments match parameters in declaration order. Labeled arguments use `name = value` and match parameters by name, independent of order. Labels must be unique and name parameters of the callable.

`foo(..g)` passes the fields of the struct `g` as the entire positional argument list. The struct expression is evaluated once. Each field supplies one argument in field declaration order, using the same arity and type checks as an ordinary positional call.

```text
function foo(a: I64, b: I64):
	a + b

struct Bar:
	a: I64
	b: I64

g: Bar := {0, 1}
foo(..g)  # Same arguments as foo(g.a, g.b).
```

## Functions and callable values

Named function declarations start with `function`. An optional `=> Type` declares the result. A colon introduces the body, which can be inline or indented on the next line.

```text
function add(a: I64, b: I64) => I64:
	a + b
```

Lambda expressions use `=>` before an inline or indented body. A binding can store a lambda value.

```text
square := (x: I64): I64 => x * x
```

Both forms use a parenthesized parameter list, with `()` for zero parameters. A lambda can specify its result with `: Type` before its body arrow. Omit the result annotation on either form to infer it.

The final statement of a named function or lambda must produce a value, whether its result type is explicit or inferred. A final name expression reads the stored value. With the current assignment semantics, a final `x = value` also supplies a result. A final `x := value` leaves the function without a result and is a compile error.

Reference parameters are explicit:

```text
function change(value: @~I64):
	value @= 20
```

Returning a fresh value may construct it directly in caller-provided storage, avoiding unnecessary copying. A returned pointer keeps the lifetime of its backing storage. Functions can return `@T` or `@~T` explicitly or by inference. An explicit `@T` result can drop write access. The compiler rejects visible returns of local storage, including local arrays and addresses of by-value parameters. It follows pointer arithmetic and local aliases whose address binding stays fixed. The programmer is responsible for lifetimes through calls, stored pointers, and reassigned aliases.

Lambda values are function pointers. Named functions and lambdas can access file-scope declarations and imported names. Capturing locals from an enclosing function is forbidden. Named local functions compile to ordinary C functions with unique internal names.

Callable types use signatures without a body. Include parameter labels to make them available through the callable type:

```text
type Operation = (I64, I64): I64
type LabeledOperation = (left: I64, right: I64): I64
```

Callable values, including callable fields, use ordinary call syntax.

The compiler specializes unannotated parameters for the argument types used and checks the operations in each specialization. Recursive functions are supported. Inference limits for recursive definitions remain open.

## Exceptions and panics

An exception payload is an ordinary struct. `throw err` raises a checked exception and `panic err` raises an unchecked one. The same struct can travel either way. Plain values as exception payloads are deferred.

A function can declare its contract with `throws`. When omitted, the compiler infers the checked exceptions and panics that escape the body. Propagated failures contribute to the caller's contract. A callable type spells out its allowed failures, with a trailing `!` on each type that can escape as a panic. Assignment checks this contract along with the parameter and result types.

```text
type Reader = (I64): I64 throws ReadError
type CachedReader = (I64): I64 throws ReadError, BrokenCache!
```

| Call | Behavior |
| --- | --- |
| `read()?` | Propagate checked exceptions. The callable's contract must exclude panics. |
| `read() ?:` | Handle listed checked exceptions and propagate unmatched ones. The same panic-free requirement applies. |
| `read()!` | Propagate checked exceptions and panics. |
| `read() !:` | Handle listed failures of either kind and propagate unmatched ones. |

By convention, attach a propagation suffix to the call (`read()?`, `read()!`) and put a space before a handler block (`read() ?:`, `read() !:`).

Handler arms match the payload's struct type. An arm can supply a recovery value, call a lambda with the payload, or name a replacement exception type to wrap or convert the payload and rethrow it. A recovery value supplies the result of the call expression. The wildcard `_` matches all remaining eligible failures. A failure raised inside a handler goes outward after cleanup.

```text
file := openFile(path)?
readPort(file) ?:
	InvalidPort: 8080
	*: close(file)?
```

The optional final `*:` clause runs once on every exit from the call expression, after any matching handler. Its protection starts before argument evaluation. A failed `openFile` in this example never enters the protected call. If cleanup alone fails, its error propagates. If a failure is already escaping, it remains primary and the cleanup error is attached. The representation of an attached error remains open.

## Default arguments and overloads

Leave an empty slot in a positional call or omit a label in a labeled call to request a parameter's default.

```text
function foo(a: I64 = 1, b: I64 = 2, c: I64 = 3, d: I64):
	a + b + c + d

foo(,,,5)
foo(1, 2, 3, 5)
foo(d = 5)
```

An omitted argument requires a default. Positional calls have one slot per parameter. Each empty slot at the end requires an extra comma before the closing parenthesis.

```text
f()        # Zero slots.
f(,)       # One empty slot.
f(5,)      # One supplied slot.
f(5,,,)    # Three slots, two requesting defaults.
```

Default expressions:

- Are type-checked and resolve names in the declaration's context.
- Cannot refer to other parameters initially.
- Execute once per requested omission at the call site.
- Execute after supplied arguments, in parameter declaration order.
- Follow ordinary lifetime rules.
- May call functions and have side effects.

Multiple `function` declarations can overload a name with distinct parameter signatures. Exact matches are preferred. A candidate wins if its conversions are at least as good for every supplied argument and better for at least one against each other viable candidate. Conversion ranking and its interaction with specialization remain open.

Return types alone do not distinguish overloads. Omitted slots do not supply argument types for disambiguation.

An expected callable type can select an overloaded function. Otherwise taking an ambiguous overloaded function value is an error.

An indirect call can use labels exposed by its callable type. The availability of declaration defaults through callable values has not been fully settled.

## Structs and untagged unions

`struct` defines a type with C-compatible field order, alignment, and padding.

```text
struct Point:
	x: ~F64 = 0.0
	y: ~F64 = 0.0
```

Braces initialize a struct with a type inferred from context or written explicitly as in `Point{...}`. Entries are either all positional or all labeled. Labeled entries use `name = value` and match unique fields by name.

```text
a: Point := {3.0, 4.0}
b := Point{y = 4.0, x = 3.0}
c: Point := {x = 3.0}
```

A positional list supplies one slot per field in declaration order, with an empty slot requesting the field's default. A labeled list can omit fields. Omitted fields use declared defaults, otherwise zero initialization when valid. A type without a valid zero requires an explicit initializer or field default, including a permitted deferred initializer.

Distinct struct declarations create distinct types. Explicit value conversion is allowed between structs with matching field names, regardless of declaration order. Corresponding types must match or permit lossless field conversions.

```text
position := Position(velocity)
```

This creates a new value by copying and converting fields. Narrowing must be explicit in individual field expressions.

A pointer field stores an address. Copying the struct copies that address, and an omitted pointer field defaults to null (`0`) unless it has a declared default. Rebinding the field requires writable containing storage and a leading `~` on the field. Writing through the pointer requires `@~T` and is independent of whether the field can be rebound.

Only by-value fields contribute layout dependencies. A struct can point to itself or to a later or imported struct, including one that embeds it by value.

`union` defines an untagged union with C layout.

```text
union Number:
	integer: I64
	decimal: F64
```

Members share storage. The programmer tracks which member can be read.

## Variants and type tests

`A | B` is a tagged variant that stores one active alternative and its type information.

```text
value: I64 | F64 := 42

if value is I64:
	value + 1
else:
	value + 1.0
```

`is` tests the active type and narrows the value in the matching branch. Branches and `match` arms with differing result types infer variants.

Each variant has a closed set of alternatives. Representation, alternative normalization, and qualifier interactions remain open.

## Symbols and domains

`$` is a compile-time symbol type. Equality compares package and spelling. A bare `$Name` uses the current package by default. `state := $Pending` binds a symbol for equality or matching.

A dependency's symbol can be qualified as `storage.$Missing`, where `storage` is the dependency name or its alias in `at.yml`. An import such as `import storage.$Missing as $StorageMissing` binds another local name for the same symbol.

`domain` provisionally declares a type with a closed set of symbols. Members can come from the current package or a dependency, with newlines or semicolons between entries. An optional `= value` binds an associated value such as a string. A bare entry carries only its symbol identity.

```text
domain FileResult:
	$Ok = "success"
	$Missing = "file missing"
	$Denied

domain LookupOutcome:
	$Found
	$Missing

result := LookupOutcome$Missing
fileMessage := @U8(FileResult$Missing)  # "file missing"
```

A symbol can belong to several domains and keeps its identity in each. Its associated value is fixed within each domain and retrieved by explicit conversion to the associated type.

To construct a domain or range value in an ordinary expression, write `Type$Name`. The symbol must be a member of that type. For example, `LookupOutcome$Missing` has type `LookupOutcome`. A bare `$Name` in an ordinary expression has type `$` regardless of the expected type.

## Ranges

`range` declares a type whose members are symbols with associated numeric values. Entries are comma-separated. The compiler evaluates the seed, explicit values, and needed step calls at compile time, resolving the entries in declaration order.

Each member uses its explicit `= value` if present. The first member otherwise requires a seed as the second item in the header. Later omissions apply the step lambda to the preceding value.

The step parameter determines how the range's associated values are typed.

- A concrete numeric annotation such as `I64` sets one type for the seed, explicit values, and step results. The ordinary conversion rules apply.
- A numeric variant annotation such as `I64 | F64` allows members with different numeric types. Each step uses the concrete type of the preceding value for its arithmetic. The result retains its numeric type as an active alternative of the declared variant.
- With an unannotated parameter, the compiler uses the seed and explicit assignments to infer a common numeric type. Ordinary literal defaults and lossless conversions guide inference.

```text
range Code((x) => x + 1, 1):
	$First,
	$Second,
	$Third
```

The members of `Code` get `1`, `2`, and `3` as `I64` values. A range with a numeric variant annotation can change the numeric type used for subsequent steps when an explicit assignment supplies a different alternative.

```text
range MixedCode((x: I64 | F64) => x + 1, 1):
	$First,           # I64 1
	$Second,          # I64 2
	$Fraction = 2.5,  # F64 2.5
	$Next             # F64 3.5
```

```text
range LookupResult((x) => x + 1):
	$Found = 0,
	$Missing = 1

range HttpStatus((x: I64) => x + 1):
	$Ok = 200,
	$Missing = 404,
	$MethodNotAllowed

lookup := LookupResult$Missing
httpStatus := HttpStatus$Ok
lookupCode := I64(lookup)  # 1
httpCode := I64(httpStatus)  # 200
missingCode := I64(HttpStatus$Missing)  # 404
```

A range fixes each member's associated value. An explicit conversion retrieves it. Different ranges and domains can bind the same symbol to different values and types.

At runtime, a domain or range value can use a C integer tag local to its type. The backend chooses a width that fits the number of members in that type. It can use those tags for matching and associated-value lookup, while the compiler tracks package-wide symbol identities during compilation.

## Conditions and matching

`if` can be used as an expression or a statement. The conditional expression also has a Python-style form.

```text
result := 5 if condition else 10
```

An omitted else produces the result type's zero value only if that is valid. Types without a valid zero require else. Zero initialization of structs follows their field types' validity requirements. Zero initialization of variants remains open.

`match` evaluates its subject once. Arms are tested in source order, and the first matching arm supplies the result. An arm can give a value directly, execute an indented body, or invoke a lambda. A zero-parameter lambda takes no input. A one-parameter lambda receives the original subject. The compiler currently accepts integer and Boolean patterns. The design also includes symbols, variant types, and character constants.

```text
digit := match *number:
	0: () => 0
	_: (n) => n % 10
	*: number[0] /= 10
```

Multiple comma-separated labels can share an arm. An optional `if` guard runs only after a label matches. The wildcard `_` matches any subject. Guarded arms do not establish exhaustive coverage by themselves. Type arms narrow the value in their bodies.

Every possible case must be covered or a fallback supplied. The optional final `*:` is cleanup. The arm's result is saved first, then cleanup runs once and its value is discarded. Cleanup can use enclosing locals. With exception handling, its protection starts before subject evaluation and follows the same failure rules as call-site cleanup.

Different arm result types infer a variant in the full design. Until variants are implemented, a value-producing match needs a common result type.

A `match` subject with a known domain or range type supplies the type for shorthand member labels. For example, `$Ok` stands for `HttpStatus$Ok` when the subject has type `HttpStatus`.

```text
message := match httpStatus:
	$Ok: "success"
	$Missing: "missing"
	$MethodNotAllowed: "method not allowed"
```

For domains and ranges, exhaustiveness is checked against their declared symbols. A match on the unrestricted `$` type selects its arm at compile time and requires a fallback arm.

## Loops

`while` checks its condition before each iteration. `do` checks after each iteration, so its body runs at least once. The trailing `while` aligns with `do` and can read bindings from that iteration's body. Both loops stop when the condition is false. Each iteration has a fresh local scope, and neither loop produces a value.

```text
while condition:
	work()

do:
	work()
while condition
```

Range loops use `to` for the exclusive stopping bound and optional `by` for the step. The header recognizes `in`, `to`, and `by` contextually. All three can also be used as identifiers.

```text
for i in 0 to 10:
	process(i)

for i in 10 to 0 by -1:
	process(i)
```

`by` defaults to `1`. Start, stop, and step evaluate once, left to right, in the enclosing scope. A positive step visits values less than the stop. A negative step visits values greater than the stop. Iteration ends if the next value would go outside the integer type's range. A statically known zero step is a compile error. A runtime zero step reports an error and terminates the program before the first iteration, even for an empty range.

`for item in values` visits array elements in index order. The source expression evaluates once in the enclosing scope. A named array is read in place. A computed array supplies a value for the duration of the loop. Each iteration copies its element into a fresh read-only binding. Writes to later elements of a named array are visible when their turn comes.

With a pointer annotation, the loop binds a fixed pointer to each element. `@T` permits reads and `@~T` requires writable array storage. A pointer into a named array has that array's lifetime. A computed array supplies read-only storage for the duration of the loop.

```text
for item: @~I64 in writableValues:
	item @= *item * 2  # Changes the array element.
```

A writable local copy (`for item: ~I64 in values`) is planned. Iteration protocols for library containers remain open.

## Arrays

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

The current compiler supports positive-length, one-dimensional local arrays of `I64`, `Bool`, and named structs. Lengths and known indices use the integer constant evaluator, which handles arithmetic and read-only scalar locals. A call expecting `@T` can take an array of `T`. By-value array parameters, array returns, and array fields in structs are deferred.

## Pointers and cursors

The compiler implements fixed pointer parameters for `I64`, `Bool`, and named structs. Both `@T` and `@~T` permit reads with `*p` or `p[i]`. For a struct pointer, `p@.field` means `(*p).field`. With `@~T`, `p @= value` stores a scalar into the first element and yields the stored value. Indexed stores follow the ordinary scalar and struct-field assignment rules.

Local annotations support all four combinations of pointer and pointee permissions. A local of type `~@T` or `~@~T` can take a new address with `=`. The assignment yields the pointer with the destination’s pointee permissions. A named array supplies its original storage when initializing or reassigning a pointer local. A computed array supplies read-only storage for the lifetime of its enclosing block.

`&` takes the address of an existing scalar or struct in a local, value parameter, field, or indexed element. Writable storage produces `@~T` and read-only storage produces `@T`. For a field, write access requires permission on both the containing storage and the field. Taking the address of a value parameter refers to the callee's own copy.

A named array argument supplies its original storage. Passing writable storage to `@T` drops write access for that call. A writable parameter requires a writable array or a pointer with write access. Computed arrays supply read-only temporary storage through the call. The literal `0` in either pointer context supplies a null pointer.

Pointer arithmetic follows C. `p + n`, `n + p`, and `p - n` offset the address by elements and preserve its pointee permissions. A reassignable pointer accepts `+= n` and `-= n`. Subtracting pointers to the same element type yields a signed `I64` distance regardless of write permissions. Positions must lie within the same array or one past its end. Only element positions may be dereferenced. These operations are unchecked.

`p[i]` reads the same element as `*(p + i)` and can be an assignment target.

```text
p[2] = 42
```

Null is written `0` when a pointer type is expected. Pointer `==` and `!=` compare addresses and produce a `Bool`. Both pointers must have the same pointee type, and their write permissions may differ. Either operand can be the integer literal `0` for a null check.

Explicit pointer casts use type-conversion syntax, preserve the address, and do not copy or convert the pointed-to object:

```text
typed := @~Point(raw)
```

Alignment, layout, valid storage, and C access rules remain the programmer's responsibility. Casts cannot add write permissions.

@Void represents an opaque C object pointer. It has no dereferenceable value or known element stride. Any object pointer may convert to the corresponding opaque pointer while preserving permissions; converting back requires an explicit cast.

The design also permits taking a temporary's address. This form is planned. The temporary lives to the end of the enclosing block and follows At's read-only defaults.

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

Construction over larger backing arrays and casts from raw pointers remain open.

## Allocation and runtime libraries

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

Typed `realloc` is provisional and follows C's movement and failure behavior. Its signature remains open.

GLib supplies containers through runtime bindings. C prefixes map to namespaces, and names adapt to at casing conventions. Exact binding naming is not final.

GLib `void*` payloads can point to `at` tagged variants, whose active type remains available to `is` and `match`.

The programmer supplies payload storage, on the stack or heap, and keeps it alive. Freeing list nodes does not automatically free payloads.

Wrappers may improve C APIs by accepting the address of a head pointer and updating it internally:

```text
append(&items, &payload)
```

The wrapper updates the head using ordinary pointer assignment.

## Modules and package imports

Directories define modules. A directory's `index.at` is its barrel and selects the public names through imports and aliases.

Each source file has its own scope. Declarations from another file enter that scope through explicit imports, including when both files are in the same directory.

`import` takes a comma-separated list. The last component supplies each local name unless `as` supplies an alias. Conflicting names require aliases.

```text
import math.sqrt
import math.sin, math.cos as cosine
```

File and module imports bind namespaces. An individual-name import binds that name directly:

```text
import tools
tools.run()

import tools.run
run()
```

Source imports resolve from the importing file's directory downward. A declared dependency shares code across directory branches.

A module import resolves its barrel. Direct file imports bypass the barrel and can cross package boundaries.

For example, from the directory containing foo:

```text
import foo.bar       # Loads foo/bar/index.at.
import foo.bar.blah  # Loads foo/bar/blah.at.
```

Local functions obey lexical scope.

File-scope initializers run once before the executable entry file runs, in source order within each file. Initialization dependencies take precedence across files. Independent imports initialize in their written order, including from left to right in a comma-separated import list. A shared dependency initializes once.

Cycles among function and type declarations are allowed where layouts remain finite. Initialization cycles are errors.

## Package manifest

at.yml declares the package, source root, dependencies, and native build requirements. The following shape is provisional:

```yaml
name: example
source: src
dependencies:
  glib:
    path: ../at-glib
    as: g
native:
  pkg-config:
    - glib-2.0
```

Dependencies initially use local filesystem paths. The manifest may explicitly name paths outside the package even though source imports cannot traverse upward. Registry and version-resolution features are deferred.

Declaring a dependency automatically binds its namespace throughout the consuming package. The manifest alias takes precedence over the dependency name. Source imports can bind individual names or files from that package.

Local/dependency root-name collisions must be rejected or resolved by manifest aliasing. The exact YAML schema is not final.

Native binding packages can declare pkg-config requirements; dependent applications inherit those native build needs.

## Entry point and build tools

The reserved filename `main.at` identifies the executable entry point at the package's source root. Entry files are excluded from source imports. A package without a source-root `main.at` is a library.

The top-level code in `main.at` runs once in source order after module initialization. Its runtime bindings are local to that execution.

If the final top-level executable statement is an expression, its value supplies the exit status and must be representable as C `int`. Otherwise the exit status is 0. The compiler checks literal arithmetic at compile time. For a final expression that reads a local, makes an assignment, or calls a function, the executable checks the result before converting it. General static range proofs and access to command-line arguments remain open.

The compiler emits C11 and invokes a C compiler to build native executables. It uses `#line` to map backend diagnostics to `.at` source locations. `--emit-c` preserves generated C.

For fast compilation, the intended front end parses each source file once per build and indexes its top-level declarations and imports as it parses. Name resolution and body checking use the index. The backend uses the resolved declarations and dependency order to emit C forward declarations and initialization calls.

For a standalone program, `at` compiles `./main.at` into the executable `./main`. The input and output can be specified independently. An explicit entry path selects the input, and `-o` selects the output path. For example, `at -o hello` and `at main.at -o hello` both compile `./main.at` into `./hello`. Standalone compilation requires only the source file and the C toolchain.

The project build interface is open. Earlier proposals include `at build` (`at bd`) and `at build --release` (`at br`). Whether project builds share the compiler executable can be decided after measuring the standalone compiler.

Debug builds enable debug symbols and disable optimization. Release builds enable optimization. Neither profile adds runtime bounds checks or lifetime tracking.

`assert(condition)` runs in debug builds. Release builds omit the assertion and evaluation of its condition.

Unused locals and imports produce warnings, not build failures by default. Ordinary unused function results are allowed. Explicit _ := expression discard syntax is tentative.

## Open design questions

- Foreign function declarations and opaque types.
- Closures and captures are deferred. Current lambdas are plain function pointers.
- Explicit generic structs are deferred.
- Test declarations and runner behavior. Ordinary builds exclude kebab-case test files matching `*test.at`.
- Explicit discard syntax (`_ := expression` is tentative).
- Chained comparisons are optional and low priority.
- Block-comment syntax, detailed documentation-tag syntax and lint rules, debug documentation metadata, and escape details remain open.
- The formal grammar still needs productions for logical lines, inline blocks, and callable/default-slot edge cases.
- Initialization analysis must define proofs through pointer aliases and foreign calls, plus ordering when deferred dependencies resolve transitively.
- Read-only declarations, field defaults, zero initialization, and deferred construction need one unified initialization model.
- Numeric conversion ranking, specialization, qualifier conversions, and overload ambiguity need one precise algorithm.
- Zero initialization of variants and structs containing nonzeroable members needs a complete validity rule.
- Domain declaration syntax, exact runtime tag layout, and membership checks for compile-time symbol values remain open.
- Common numeric type ranking and the set of operations supported during compile-time evaluation remain open.
- Cursor construction from larger arrays, raw pointers, and runtime allocations needs a precise proof rule.
- Zero-length arrays need a C11 representation policy, especially when embedded in C-compatible structs.
- Array-by-value ABI lowering and temporary writable qualifiers need backend rules.
- Cross-file initialization dependencies through function calls need a precise rule.
- alloc permissions, realloc signatures, and entry-file exit conversion need reconciliation with the final type rules.

The current design omits early return, `break`, `continue`, `defer`, increment and decrement operators, runtime bounds checks, built-in dynamic containers, and implicit dot-call rewriting.

## Implementation targets

The compiler builds `main.at` and its directly imported files into one C11 translation unit. It supports `I64` arithmetic, comparisons, `Bool`, `and`, `or`, `not`, block and inline conditional expressions, `while` and `do`/`while` loops, integer range loops, named structs with by-value and pointer fields, field access, positional calls, argument spreading, function returns, and local bindings. Fixed-size local arrays support indexing and iteration by value or by reference. Struct literals can name their type or take it from a binding, parameter, or declared return type. Direct file imports support qualified functions and struct types, forward references, and namespace aliases. Exception handling is planned.

The point demo exercises the implemented constructs, including read-only and writable pointer parameters and address-of. Meson compiles and runs it as an integration test. [Point demo](examples/point-demo/README.md)
