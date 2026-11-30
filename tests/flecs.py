import os
from pathlib import Path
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
    (root / 'bindings').symlink_to(repo / 'bindings', target_is_directory=True)
    project = root / 'examples/flecs-move'
    shutil.copytree(repo / 'examples/flecs-move', project, ignore=shutil.ignore_patterns('bin'))
    for profile in ('--debug', '--release'):
        subprocess.run([builder, profile], cwd=project, check=True)
        subprocess.run([project / 'bin/main'], cwd=project, check=True, timeout=10)
