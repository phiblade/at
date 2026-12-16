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

The manifest selects `src/main.at`. The package builder creates `bin/` and writes the executable there. The entry imports the bundled modules `"math"`, `"stdlib"` and `"text"` alongside `"./geometry"` and `"./trace"`. For a standalone build from the demo directory, run `mkdir -p bin && ../../build/atc src/main.at -o bin/main`.

## Compile one file at a time

With `atc` on your path, run these commands from the demo directory.

```sh
mkdir -p bin
atc -c src/geometry/point.at
atc -c src/geometry/distance.at
atc -c src/geometry/root.at
atc -c src/lines.at
atc -c src/trace.at
atc -c src/main.at
atc src/geometry/point.o src/geometry/distance.o src/geometry/root.o \
    src/lines.o src/trace.o src/main.o -o bin/main
./bin/main
```

Each library build writes an object and a matching `.ati` interface. The entry file produces just `main.o`. Try editing the body of `shift` in `point.at`. If the interface stays unchanged you only need to rebuild `point.o` and repeat the link step.

## Where to look

| What to try | Source |
| --- | --- |
| Follow the outbound and homeward legs in `Route.legs`, a two-dimensional array of point addresses. Each row holds a departure and an arrival. `route.legs[0][1]` selects the outbound arrival, and `route.legs[1]` selects the homeward pair. | [main.at](src/main.at) |
| The geometry module publishes selected types, functions, and the scale factor `milesPerBlock`. Its defining module initializes the scale before the route runs. The entry imports `Offset` and `Point` directly and uses the `geo` namespace for calls. The `offset` lambda matches `Rune` map arrows and returns an `Offset` for each step. The second call spells ↑ as `c"\u{2191}"`. Compare the live position with its by-value snapshot. | [main.at](src/main.at), [root.at](src/geometry/root.at) |
| Advance with `sample += 1` and store each distance with `sample@ = measure(...)`. The difference `sample - first` counts steps between slots. `trace.replay` allocates a decoded buffer and returns an initialized heap `OwnedSamples` structure. The caller walks it backward and frees both allocations. Stepping past the first reading panics with `MissingSample`. The `!:` handler turns that into a failed comparison. Using `trace.previous(&reverse, newest)!` here would propagate the panic. | [main.at](src/main.at), [trace.at](src/trace.at) |
| Compare readings through `I64@` references. The byte `verified` tracks the forward and reverse comparisons separately. `forwardOK << 1` selects the next flag bit. A mismatch clears its bit with `&= !mask`. Both bits must be set for the trace to pass. | [main.at](src/main.at) |
| Retrace the route home. Use `~Offset@` references to reverse each displacement in the original array, then visit the steps in reverse order. | [main.at](src/main.at) |
| Iterate over the `Checkpoint` enum table. A values-only loop packs the expected trace, and a key/value loop checks each reading at its ordinal. `valueof(LastTurn)` is the expected final distance. The final key-only loop checks failures in priority order with an exhaustive `match` and uses the first failing ordinal as the exit status. | [main.at](src/main.at) |
| See how `trace.Samples` pairs a read-only pointer with a `U32` count. `trace.encode(..view)` spreads both fields into a call and widens the count to the encoder's `I64` parameter. `trace.sampleAt` declares `MissingSample` for an invalid index and `MissingBuffer` for absent storage. The `SampleFailure` union names both causes in the contract and in the handler where `trace.last` wraps them as `UnreadableTrace`. The caller assigns `trace.last` to a `trace.SampleReader` callback and recovers with a null pointer in its typed `?:` arm. | [trace.at](src/trace.at), [main.at](src/main.at) |
| Follow the declared `I64 | EncodeError` result of packing the trace. The caller names it with the local path `trace.EncodeResult`. The outer `if` and inner `match` in `trace.encode` produce all three outcomes. A successful zero is an integer, and the failure ordinal `InvalidInput` also has numeric value zero. The caller uses `encoded is I64` to read the packed number. `invalidInput` checks the error type before comparing the ordinal. | [trace.at](src/trace.at), [main.at](src/main.at) |
| Translate a point in place. `shift(&@point.x, step.dx)` updates the original coordinate with `@axis += amount`. The second coordinate uses `@point.y += step.dy`. | [point.at](src/geometry/point.at) |
| `measure` spreads a displacement into its callback with `metric(..delta)`. The named `geo.squaredLength` function gives the trace readings. The inline `vertical` lambda measures the climb of 3, and the indented `manhattan` lambda adds the absolute displacements to count 7 blocks from the starting point to the origin. | [main.at](src/main.at), [distance.at](src/geometry/distance.at) |
| Pack and unpack with pre-test and post-test loops, integer arithmetic, and block and inline conditionals. `samples == 0` guards the first read. `takeNewest(&code)` edits a value parameter's local copy. The check digit recurses `unless code < 10`. Its single-digit base case uses the zero supplied by an omitted `else`. | [trace.at](src/trace.at) |
| Build the readable trace in a writable byte array initialized from `"00/00/00"`. The `if status := firstFailure(routeOK, samplesOK):` header scopes the failure code to the reporting branch. On failure, `reportFailure(Route, readings, status)` supplies the type whose name labels the diagnostic and `sizeof(readings) - 1` gives `trace.saveReadings` the number of bytes preceding the terminator. Exclusive creation preserves any earlier report. | [main.at](src/main.at) |
| Read the first saved trace when a subsequent run fails. `readLine` doubles its byte buffer with `realloc` as needed and accepts a final line without a newline. The caller can reuse the buffer for another line or free it. | [lines.at](src/lines.at), [trace.at](src/trace.at) |
| Sort the recorded distances in place with `stdlib.qsort` and verify the median. The comparator casts each C `Void@` back to a read-only pointer to a sample. | [main.at](src/main.at) |
| Cross-check the Manhattan distance with libc's `abs`. The call converts the coordinates to the binding's parameter type with `CInt(start.x)` and `CInt(start.y)`. Multiplying `Double(blocksToOrigin)` by the half-mile `Float` scale converts seven blocks to 3.5 miles. | [main.at](src/main.at), [stdlib.at](../../lib/stdlib.at) |
| In `takeNewest`, the `match` arm extracts the newest reading. Its final `*:` drops that pair of digits from the packed number after saving the reading to return. | [trace.at](src/trace.at) |
| Try the trace encoder at both ends of a byte's range. The `U8[]` buffer supplies hexadecimal `0x00`, which packs successfully, and octal `0o377` (255), which exceeds the two-digit reading limit and produces `InvalidReading`. | [main.at](src/main.at) |
