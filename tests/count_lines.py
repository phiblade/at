from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

compiler, entry = sys.argv[1:]
with TemporaryDirectory() as temp:
    program = Path(temp) / "count-lines"
    subprocess.run([compiler, entry, "-o", program], check=True)
    for data, expected in [
        (b"", b"0\n"),
        (b"unterminated", b"0\n"),
        (b"one\ntwo\nthree", b"2\n"),
        (b"\xff\x00\n\r\n\xff\r", b"2\n"),
        (b"\n" * 105, b"105\n"),
    ]:
        result = subprocess.run([program], input=data, capture_output=True, check=True, timeout=5)
        assert result.stdout == expected, (data, expected, result.stdout)
