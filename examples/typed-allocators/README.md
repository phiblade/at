# Typed allocators

Run `at && ./main` from this directory. A zero exit status means both allocators
worked. The example uses At's existing `(T: Type)` syntax and inferred return
types. The type argument does not reach the generated C function.

- `heap(Pair)` calls libc `malloc` for exactly one `Pair`. Check for a null
  result and pass successful allocations back to libc `free`. The wrapper is
  for types that fit libc's fundamental alignment guarantee.
- `fromArena(Pair, &arena)` pads the cursor to `alignof(Pair)` and returns a
  typed pointer into caller-owned storage. The caller supplies an appropriately
  aligned backing buffer and keeps it alive. Individual arena allocations are
  not freed. Exhaustion returns null without advancing the cursor.
- `alignmentOf(Pair)` returns an ordinary concrete function pointer. The
  specialized pointer is not a generic function value.

The example doesn't use At's allocation built-ins and doesn't remove them.
