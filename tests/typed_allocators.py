"""Exercise typed libc and arena allocation with no allocation built-ins."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

at = Path(sys.argv[1]).resolve()
example = Path(__file__).resolve().parents[1] / "examples/typed-allocators"

with TemporaryDirectory() as directory:
    root = Path(directory)
    for source in example.glob("*.at"):
        shutil.copyfile(source, root / source.name)
    for profile in ("--debug", "--release"):
        subprocess.run([at, profile, "--emit-c"], cwd=root, check=True, timeout=15)
        subprocess.run([root / "main"], cwd=root, check=True, timeout=5)
        c = (root / "main.c").read_text()
        assert re.search(r"^static struct \w+_Pair \* \w+_fn_heap\(void\)\n\{", c, re.M)
        assert re.search(r"^static uint8_t \* \w+_fn_fromArena\(struct .*\)\n\{", c, re.M)
        assert re.search(r"^static struct \w+_Pair \* \w+_fn_fromArena\(struct .*\)\n\{", c, re.M)
        assert "(malloc)(" in c and "(free)(" in c
        assert not re.search(r"\bat_var_T\b", c)
