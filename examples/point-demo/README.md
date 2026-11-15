# Point demo

A small at project using a directory module and an `index.at` barrel. It follows the current [language design](../../DESIGN.md); no at compiler exists yet, so these sources are illustrative rather than executable today.

```text
point-demo/
  at.yml
  src/
    main.at
    geometry/
      index.at
      point.at
      distance.at
```

`main.at` imports the geometry barrel as `geo`. The barrel exposes `Point` and `translate` from `point.at`, and `distanceSquared` from `distance.at`. The distance implementation imports its type from the local `point.at` file. All source imports resolve within the importing directory or below it; no parent traversal or external dependency is needed.

The example constructs a read-only origin and a writable point, then copies the point with `:=`. Moving the original through `@~Point` leaves the copy unchanged. Both the containing point and its coordinate fields explicitly permit writes. The second translation uses an empty argument slot to request the default horizontal offset.

The squared distance starts at 25, becomes 52 after moving to `(4, 6)`, and becomes 65 after moving to `(4, 7)`. Debug assertions check these results and the unchanged snapshot. `main` ends with exit status zero; there is no console output.

Once the compiler is implemented, the intended build command from this directory is `at bd` (debug) or `at br` (release). The manifest selects `src/main.at` as the entry point. Assertions are omitted in release builds.
