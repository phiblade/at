project('at', 'c', default_options: ['c_std=c11', 'warning_level=3'])

library_dir = '-DAT_LIBRARY_DIR="' + (meson.current_source_dir() / 'lib') + '"'
core = static_library('at-core', 'src/driver.c', 'src/compile.c', 'src/lexer.c',
    'src/emit.c', 'src/source.c', 'src/native.c', 'src/constant.c', 'src/table.c', 'src/variant.c',
    c_args: [library_dir])
at = executable('at', 'src/main.c', link_with: core)
yaml = dependency('yaml-0.1', required: get_option('package_builder'))
if yaml.found()
    at_build = executable('at-build', 'src/package.c', c_args: [library_dir],
                          dependencies: yaml, link_with: core)
endif

test('driver help', at, args: ['--help'])
python = find_program('python3')
profiles = files('tests/profiles.py')
test('standalone build profiles', python, args: [profiles, at, 'main'])
test('standalone compilation', python,
     args: [files('tests/standalone.py'), at])
test('direct file imports', python, args: [files('tests/imports.py'), at])
test('structures by value', python, args: [files('tests/structs.py'), at])
test('conditions and comparisons', python, args: [files('tests/conditions.py'), at])
test('integer range loops', python, args: [files('tests/ranges.py'), at])
test('range tables', python, args: [files('tests/tables.py'), at])
test('explicit variants', python, args: [files('tests/variants.py'), at])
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

if yaml.found()
    test('package build profiles', python, args: [profiles, at_build, 'bin/main'])
    test('raw Flecs movement system', python,
         args: [files('tests/flecs.py'), at_build, meson.current_source_dir()])
    test('local package builds', python,
         args: [files('tests/packages.py'), at_build, meson.current_source_dir() / 'examples/point-demo'])
endif
