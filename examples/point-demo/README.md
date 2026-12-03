# Point demo

The point starts at `(3, 4)`, walks to `(4, 6)` and `(4, 7)`, then follows the same steps home. Its squared distances from the origin are `25`, `52`, and `65`. The program packs those readings into `255265`, decodes them newest first into a separate array, and checks both arrays and the return trip.

## Run it

From the repository root, run the package builder against the demo's [ap.yml](ap.yml).

```sh
cd examples/point-demo
ap build
./bin/main
echo $?  # 0 for success, 1 for a route mismatch, 2 for a trace mismatch
```

The manifest selects `src/main.at`. The package builder creates `bin/` and writes the executable there. The entry file imports `math`, `stdlib`, and `text` from the bundled library and finds `geometry` and `trace` beside `main.at`. For a standalone build from the demo directory, run `mkdir -p bin && ../../build/at src/main.at -o bin/main`.

## Where to look

| What to try | Source |
| --- | --- |
| Follow the outbound and homeward legs in `Route.legs`, a two-dimensional array of point addresses. Each row holds a departure and an arrival. `route.legs[0][1]` selects the outbound arrival, and `route.legs[1]` selects the homeward pair. | [main.at](src/main.at) |
| The geometry module publishes selected types, functions, and the scale factor `milesPerBlock`. Its defining module initializes the scale before the route runs. The entry file imports the namespace as `geo` and `measure` by name. The `offset` lambda matches `Rune` map arrows and returns a `geo.Offset` for each step. The second call spells ↑ as `c"\u{2191}"`. Compare the live position with its by-value snapshot. | [main.at](src/main.at), [index.at](src/geometry/index.at) |
| Advance with `sample += 1` and store each distance with `sample@ = measure(...)`. The difference `sample - first` counts steps between slots. `trace.replay` allocates a decoded buffer and returns an initialized heap `Samples` structure. The caller walks it backward and frees both allocations. Stepping past the first reading panics with `MissingSample`. The `!:` handler turns that into a failed comparison. Using `trace.previous(&reverse, newest)!` here would propagate the panic. | [main.at](src/main.at), [trace.at](src/trace.at) |
| Compare readings through `I64@` references. The byte `verified` tracks the forward and reverse comparisons separately. `forwardOK << 1` selects the next flag bit. A mismatch clears its bit with `&= !mask`. Both bits must be set for the trace to pass. | [main.at](src/main.at) |
| Retrace the route home. Use `~geo.Offset@` references to reverse each displacement in the original array, then visit the steps in reverse order. | [main.at](src/main.at) |
| Iterate over the `Checkpoint` range table. A values-only loop packs the expected trace, and a key/value loop checks each reading at its ordinal. `$LastTurn` is the expected final distance. The final key-only loop checks failures in priority order with an exhaustive `match` and uses the first failing ordinal as the exit status. | [main.at](src/main.at) |
| See how `trace.Samples` pairs a read-only pointer with a `U32` count. `trace.encode(..view)` spreads both fields into a call and widens the count to the encoder's `I64` parameter. `trace.sampleAt` declares `MissingSample` for an invalid index. The compiler infers the same contract for `trace.last` from its `sampleAt(...)?` call. The caller assigns `trace.last` to a `trace.SampleReader` callback and recovers with a null pointer in its typed `?:` arm. | [trace.at](src/trace.at), [main.at](src/main.at) |
| Follow the inferred `I64 | EncodeError` result of packing the trace. The caller names it with the imported alias `trace.EncodeResult`. The outer `if` and inner `match` in `trace.encode` contribute all three outcomes. A successful zero is an integer, and the failure ordinal `InvalidInput` also has numeric value zero. The caller uses `encoded is I64` to read the packed number. `invalidInput` checks the error type before comparing the ordinal. | [trace.at](src/trace.at), [main.at](src/main.at) |
| Translate a point in place. `shift(&@point.x, step.dx)` updates the original coordinate with `@axis += amount`. The second coordinate uses `@point.y += step.dy`. | [point.at](src/geometry/point.at) |
| `measure` spreads a displacement into its callback with `metric(..delta)`. The first trace reading calls `geo.squaredLength(start)` with a point. An offset selects the other one-argument overload, and a `geo.Metric` callback selects the two-coordinate overload. The inline `vertical` lambda measures the climb of 3, and the indented `manhattan` lambda adds the absolute displacements to count 7 blocks from the starting point to the origin. | [main.at](src/main.at), [distance.at](src/geometry/distance.at) |
| Pack and unpack with pre-test and post-test loops, integer arithmetic, and block and inline conditionals. `samples == 0` guards the first read. `takeNewest(&code)` edits a value parameter's local copy. The check digit recurses `unless code < 10`. Its single-digit base case uses the zero supplied by an omitted `else`. | [trace.at](src/trace.at) |
| Build the readable trace in a writable byte array initialized from `"00/00/00"`. The `if status := firstFailure(routeOK, samplesOK):` header scopes the failure code to the reporting branch. On failure, `reportFailure(Route, readings, status)` supplies the type whose name labels the diagnostic and `sizeof(readings) - 1` gives `trace.saveReadings` the number of bytes preceding the terminator. Exclusive creation preserves any earlier report. | [main.at](src/main.at) |
| Read the first saved trace when a subsequent run fails. `readLine` doubles its byte buffer with `realloc` as needed and accepts a final line without a newline. The caller can reuse the buffer for another line or free it. | [lines.at](src/lines.at), [trace.at](src/trace.at) |
| Sort the recorded distances in place with `stdlib.qsort` and verify the median. The comparator casts each C `Void@` back to a read-only pointer to a sample. | [main.at](src/main.at) |
| Cross-check the Manhattan distance with libc's `abs`. The call converts the coordinates to the binding's parameter type with `CInt(start.x)` and `CInt(start.y)`. Multiplying `Double(blocksToOrigin)` by the half-mile `Float` scale converts seven blocks to 3.5 miles. | [main.at](src/main.at), [stdlib.at](../../lib/stdlib.at) |
| In `takeNewest`, the `match` arm extracts the newest reading. Its final `*:` drops that pair of digits from the packed number after saving the reading to return. | [trace.at](src/trace.at) |
| Try the trace encoder at both ends of a byte's range. The `U8[]` buffer supplies hexadecimal `0x00`, which packs successfully, and octal `0o377` (255), which exceeds the two-digit reading limit and produces `InvalidReading`. | [main.at](src/main.at) |
