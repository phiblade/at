# Compiler performance

Benchmark compiler changes alongside the test suite. Use a release build of At, the same workload revision, native compiler and flags for the before and after runs. Measure At-to-C and C-to-object separately, with linking excluded. Record the medians and generated C size in the change description. Add comparable reference runs to [benchmarks.md](benchmarks.md).

Use the bundled point demo for routine changes. Include the [pinned Warlock workload](benchmarks.md#pinned-warlock-workload) for changes to parsing, resolution, specialization, or C emission. Use the optional phase timers to investigate a change in front-end time. Keep instrumentation disabled when measuring the standard baseline.
