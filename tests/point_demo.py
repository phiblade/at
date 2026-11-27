from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

compiler, entry = sys.argv[1:]
with TemporaryDirectory() as temp:
    program = Path(temp) / "point-demo"
    subprocess.run([compiler, entry, "-o", program], check=True)
    subprocess.run([program], check=True, timeout=5)
