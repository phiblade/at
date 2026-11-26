project('at', 'c', default_options: ['c_std=c11', 'warning_level=3'])

at = executable('at', 'src/main.c')

test('driver help', at, args: ['--help'])
