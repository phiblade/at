# Point demo

A multi-file example of the [at language design](../../DESIGN.md). The `at` compiler is still planned.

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

The manifest sets the source root to `src`, so `src/main.at` is the executable entry point. It imports the `geometry` barrel as `geo`. Inside `geometry`, `distance.at` explicitly imports `Point` from `point.at`.

The demo copies a writable point into a read-only snapshot, then moves the original through `@~Point`. The first call to `translate` spreads a `Translation` struct with the provisional `..` syntax. The second uses an empty argument slot for the default horizontal offset.

Debug assertions check squared distances of `25`, `52`, and `65` and confirm that the snapshot stays at `(3, 4)`. The final expression sets exit status `0`.

The planned build commands from this directory are `at bd` for debug and `at br` for release. Release builds omit assertions.
