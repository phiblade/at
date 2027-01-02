project('at', 'c', default_options: ['c_std=c11', 'warning_level=3'])

library_dir = '-DAT_LIBRARY_DIR="' + (meson.current_source_dir() / 'lib') + '"'
core_args = [library_dir]
if get_option('phase_timings')
    core_args += ['-DAT_PHASE_TIMINGS']
endif
core = static_library('at-core', 'src/driver.c', 'src/compile.c', 'src/lexer.c',
    'src/emit.c', 'src/interface.c', 'src/source.c', 'src/native.c', 'src/constant.c', 'src/table.c', 'src/variant.c',
    c_args: core_args)
atc = executable('atc', 'src/main.c', 'src/cli_package.c', link_with: core, c_args: [library_dir])
pat = executable('pat', 'src/pat.c', 'src/pat_format.c', link_with: core, install: true)
if not get_option('package_builder').disabled()
    custom_target('at-build launcher', input: 'tools/at-build', output: 'at-build',
                  command: ['cp', '@INPUT@', '@OUTPUT@'], build_by_default: true)
endif

test('driver help', atc, args: ['--help'])
python = find_program('python3')
test('pat formatter', python, args: [files('tests/pat.py'), pat, atc])
profiles = files('tests/profiles.py')
test('standalone build profiles', python, args: [profiles, atc, 'main'])
test('debug symbols', python, args: [files('tests/debug_symbols.py'), atc])
test('standalone compilation', python,
     args: [files('tests/standalone.py'), atc])
test('path imports', python, args: [files('tests/path_imports.py'), atc, pat])
test('separate compilation', python, args: [files('tests/separate.py'), atc])
test('direct file imports', python, args: [files('tests/imports.py'), atc])
test('structures by value', python, args: [files('tests/structs.py'), atc])
test('conditions and comparisons', python, args: [files('tests/conditions.py'), atc])
test('seeded compiler stress', python,
     args: [files('tools/stress-compiler.py'), atc, '--seeds', '1', '--modules', '16'])
test('explicit returns', python, args: [files('tests/returns.py'), atc])
test('integer range loops', python, args: [files('tests/ranges.py'), atc])
test('enum tables', python, args: [files('tests/tables.py'), atc])
test('explicit variants', python, args: [files('tests/variants.py'), atc])
test('compile-time Type parameters', python, args: [files('tests/type_parameters.py'), atc])
test('generic functions', python, args: [files('tests/generic_functions.py'), atc])
test('typed allocators', python, args: [files('tests/typed_allocators.py'), atc])
test('value aliases', python, args: [files('tests/value_aliases.py'), atc])
test('compile-time reflection', python, args: [files('tests/reflection.py'), atc])
test('callback parameter reflection', python, args: [files('tests/parameters.py'), atc])
benchmark('point-demo compile', python,
    args: [files('tools/time-compile.py'), atc, files('examples/point-demo/src/main.at')])
test('function pointers', python, args: [files('tests/callables.py'), atc])
test('generated C11 bindings', python, args: [files('tools/generate-libc.py'), '--check'])
test('C interop', python, args: [files('tests/interop.py'), atc])
test('local arrays', python, args: [files('tests/arrays.py'), atc])
test('slices', python, args: [files('tests/slices.py'), atc, pat])
test('elif, break and continue', python, args: [files('tests/control_flow.py'), atc])
test('test blocks and assertions', python, args: [files('tests/unit_tests.py'), atc])
test('variadic arguments', python, args: [files('tests/variadic.py'), atc])
test('member defaults', python, args: [files('tests/defaults.py'), atc])
test('heap allocation and sizeof', python, args: [files('tests/memory.py'), atc])
test('checked exceptions', python, args: [files('tests/exceptions.py'), atc])
test('callbacks with fewer failures', python, args: [files('tests/callback_failures.py'), atc])
test('text and buffers', python, args: [files('tests/text.py'), atc])

test('documentation examples', python, args: [files('tests/documentation.py'), atc])
test('point demo', python,
     args: [files('tests/point_demo.py'), atc, files('examples/point-demo/src/main.at')])
test('count lines', python,
     args: [files('tests/count_lines.py'), atc, files('examples/count-lines/main.at')])

test('local module paths', python, args: [files('tests/local_paths.py'), atc])
test('configured module references', python, args: [files('tests/configured_references.py'), atc])
test('package arguments', python, args: [files('tests/package_args.py'), atc])
test('raw Flecs movement system', python,
     args: [files('tests/flecs.py'), atc, meson.current_source_dir()])
test('explicit directory module aliases', python, args: [files('tests/module_dirs.py'), atc])
