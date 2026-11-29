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
        assert (result.stdout, result.stderr) == (expected, b""), result

    # Redirect to descriptors open in the wrong direction to exercise stdio errors.
    path = Path(temp) / "stream"
    with path.open("wb") as write_only:
        result = subprocess.run([program], stdin=write_only, capture_output=True, timeout=5)
    assert (result.returncode, result.stdout, result.stderr) == (1, b"", b"count-lines: read error\n"), result
    with path.open("rb") as read_only:
        result = subprocess.run([program], input=b"x\n", stdout=read_only, stderr=subprocess.PIPE, timeout=5)
    assert (result.returncode, result.stderr) == (1, b"count-lines: write error\n"), result
