import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


builder = Path(sys.argv[1]).resolve()
repo = Path(sys.argv[2]).resolve()
pkg_config = os.environ.get('PKG_CONFIG') or 'pkg-config'
if not shutil.which(pkg_config) or subprocess.run([pkg_config, '--exists', 'flecs']).returncode:
    print('Install the Flecs SDK or set PKG_CONFIG_PATH to its flecs.pc directory.')
    sys.exit(77)

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    entry = repo / 'examples/flecs-move/src/main.at'
    args = [entry, '--package', 'app', entry.parent, '--package', 'binding', repo / 'bindings/flecs/src',
            '--dep', 'app', 'flecs', 'binding']
    for query, option in [('--cflags', '--cc-arg'), ('--libs', '--link-arg')]:
        flags = subprocess.check_output([pkg_config, query, 'flecs'], text=True)
        for flag in shlex.split(flags):
            args.extend([option, flag])
    for profile in ('--debug', '--release'):
        subprocess.run([builder, *args, profile, '--emit-c'], cwd=root, check=True)
        # The two self columns are looked up once per batch, before iteration.
        c = (root / 'main.c').read_text()
        helper = c.rsplit('_fn_eachSelf(', 1)[1].split('\n}', 1)[0]
        setup, rows = helper.split('while (', 1)
        assert setup.count('ecs_field_w_size') == 2 and 'ecs_field_w_size' not in rows
        subprocess.run([root / 'main'], cwd=root, check=True, timeout=10)
