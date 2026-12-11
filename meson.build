project('at', 'c', default_options: ['c_std=c11', 'warning_level=3'])

library_dir = '-DAT_LIBRARY_DIR="' + (meson.current_source_dir() / 'lib') + '"'
core_args = [library_dir]
if get_option('phase_timings')
    core_args += ['-DAT_PHASE_TIMINGS']
endif
core = static_library('at-core', 'src/driver.c', 'src/compile.c', 'src/lexer.c',
    'src/emit.c', 'src/source.c', 'src/native.c', 'src/constant.c', 'src/table.c', 'src/variant.c',
    c_args: core_args)
at = executable('at', 'src/main.c', 'src/cli_package.c', link_with: core, c_args: [library_dir])
pat = executable('pat', 'src/pat.c', 'src/pat_format.c', link_with: core, install: true)
if not get_option('package_builder').disabled()
    custom_target('at-build launcher', input: 'tools/at-build', output: 'at-build',
                  command: ['cp', '@INPUT@', '@OUTPUT@'], build_by_default: true)
endif

test('driver help', at, args: ['--help'])
python = find_program('python3')
test('pat formatter', python, args: [files('tests/pat.py'), pat, at])
profiles = files('tests/profiles.py')
test('standalone build profiles', python, args: [profiles, at, 'main'])
test('standalone compilation', python,
     args: [files('tests/standalone.py'), at])
test('direct file imports', python, args: [files('tests/imports.py'), at])
test('structures by value', python, args: [files('tests/structs.py'), at])
test('conditions and comparisons', python, args: [files('tests/conditions.py'), at])
test('seeded compiler stress', python,
     args: [files('tools/stress-compiler.py'), at, '--seeds', '1', '--modules', '16'])
test('explicit returns', python, args: [files('tests/returns.py'), at])
test('integer range loops', python, args: [files('tests/ranges.py'), at])
test('enum tables', python, args: [files('tests/tables.py'), at])
test('explicit variants', python, args: [files('tests/variants.py'), at])
test('compile-time Type parameters', python, args: [files('tests/type_parameters.py'), at])
test('typed allocators', python, args: [files('tests/typed_allocators.py'), at])
test('value aliases', python, args: [files('tests/value_aliases.py'), at])
test('compile-time reflection', python, args: [files('tests/reflection.py'), at])
benchmark('point-demo compile', python,
    args: [files('tools/time-compile.py'), at, files('examples/point-demo/src/main.at')])
test('function pointers', python, args: [files('tests/callables.py'), at])
test('generated C11 bindings', python, args: [files('tools/generate-libc.py'), '--check'])
test('C interop', python, args: [files('tests/interop.py'), at])
test('local arrays', python, args: [files('tests/arrays.py'), at])
test('heap allocation and sizeof', python, args: [files('tests/memory.py'), at])
test('checked exceptions', python, args: [files('tests/exceptions.py'), at])
test('text and buffers', python, args: [files('tests/text.py'), at])

test('point demo', python,
     args: [files('tests/point_demo.py'), at, files('examples/point-demo/src/main.at')])
test('count lines', python,
     args: [files('tests/count_lines.py'), at, files('examples/count-lines/main.at')])

test('local module paths', python, args: [files('tests/local_paths.py'), at])
test('configured module references', python, args: [files('tests/configured_references.py'), at])
test('package arguments', python, args: [files('tests/package_args.py'), at])
test('raw Flecs movement system', python,
     args: [files('tests/flecs.py'), at, meson.current_source_dir()])
test('explicit directory module aliases', python, args: [files('tests/module_dirs.py'), at])
