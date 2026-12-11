# Typed allocators

Run `atc --release && ./main` from this directory. A zero exit status means both
allocators worked. The example uses generic functions such as
`heap<Pair>()` and `fromArena<Pair>(&arena)`. The compiler infers `T` from a
value argument when that parameter is declared directly as `T`; otherwise the
caller supplies a type argument explicitly. Generic type arguments do not reach
the generated C function.

- `heap<Pair>()` calls libc `malloc` for exactly one `Pair`. Check for a null
  result and pass successful allocations back to libc `free`. The wrapper is
  for types that fit libc's fundamental alignment guarantee.
- `fromArena<Pair>(&arena)` pads the cursor to `alignof(Pair)` and returns a
  typed pointer into caller-owned storage. The caller supplies an appropriately
  aligned backing buffer and keeps it alive. Individual arena allocations are
  not freed. Exhaustion returns null without advancing the cursor.
- `alignmentOf<Pair>()` returns an ordinary concrete function pointer. Generic
  functions can be specialized and assigned to concrete callback types.

The example uses ordinary libc allocation and no allocator-specific language syntax.
