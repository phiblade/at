project('at', 'c', default_options: ['c_std=c11', 'warning_level=3'])

at = executable('at', 'src/main.c', 'src/compile.c', 'src/lexer.c', 'src/emit.c')

test('driver help', at, args: ['--help'])
test('standalone compilation', find_program('python3'),
     args: [files('tests/standalone.py'), at])
