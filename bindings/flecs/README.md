# Flecs for At

The raw package exposes 254 C functions from the Flecs core, system, pipeline, and frame headers, including world lifecycle, entity and component access, queries, and system registration. The declarations target the default Flecs 4.2.0 configuration at revision `7d1bc7d`. Warlock’s Meson wrap tracks upstream HEAD. [Upstream revision](https://github.com/SanderMertens/flecs/tree/7d1bc7d80df5a5ac73a773c5dad87226903aa3f9)

Install the headers, library, and `flecs.pc` from that revision. Make the metadata visible through `pkg-config`. Add the binding as a local package dependency, with the path relative to your manifest.

```yaml
dependencies:
  flecs:
    path: ../../bindings/flecs
```

Use `import * as flecs from "flecs"` and the original C names. The compiler checks the generated signatures against the installed header during every import. Time values use Flecs’ default `float` configuration.

```text
import * as flecs from "flecs"
world := flecs.ecs_init()
flecs.ecs_fini(world)
```

From the At checkout, run the movement example in either build profile.

```sh
cd examples/flecs-move
ap build --release
./bin/main
```

The example registers two component types and an At callback, advances the world by half a second, and checks the positions of three entities. Exit status zero means both matching entities moved and the third stayed still.

The example’s `eachSelf` helper uses `paramsof(visit)` to fetch the two typed column pointers once per batch. It advances both pointers after each call because both terms are required, dense, and owned by the current entity. A shared source must stay fixed, and an absent optional field must remain null. The query and the callback must agree on column order and access. At cannot verify those details inside a Flecs query string.

The binding borrows Flecs-owned component storage. Use iterator fields during the callback, and respect the query’s access modes and field sources when casting pointers. [Movement example](../../examples/flecs-move/src/main.at)

The package includes selected native fields for descriptors, query results and iterators. C owns the complete record layouts. Other record types are opaque. For the first system query the example uses `ecs_query_desc_t.expr`. Macro-only C operations, fixed-array fields such as `terms`, and other optional add-ons are outside this binding’s current scope.

## Regeneration

The checked-in declarations are ready to build. Regeneration needs Python, libclang, the matching Python `clang` package, and a Flecs source checkout. For example, with LLVM 19 and its resource headers installed:

```sh
python3 -m pip install clang==19.1.7
git clone https://github.com/SanderMertens/flecs.git /tmp/flecs
git -C /tmp/flecs checkout 7d1bc7d80df5a5ac73a773c5dad87226903aa3f9
python3 bindings/flecs/generate.py /tmp/flecs
python3 bindings/flecs/generate.py /tmp/flecs --check
```

Set `LIBCLANG_FILE` when libclang is outside the loader’s search path. Use repeatable `--clang-arg` options for target include paths if needed. The generator reads declarations from the C syntax tree and reports unmapped function signatures. The generated Flecs API declarations carry the upstream [MIT notice](FLECS-LICENSE).
