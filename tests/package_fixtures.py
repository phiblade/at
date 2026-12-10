"""Separate public fixture packages used by tests of other language features."""
from textwrap import dedent


def public_fixture(root, alias, source):
    directory = root / "packages" / alias
    directory.mkdir(parents=True, exist_ok=True)
    # These fixtures exercise clients of a fully public API. Package visibility
    # itself is tested using explicit export declarations in package_args.py.
    lines = dedent(source).splitlines(keepends=True)
    public = "".join("export " + line if line.strip() and not line[0].isspace()
                     and not line.startswith(("header ", "import ", "#", "export ", "else:")) else line
                     for line in lines)
    (directory / (alias.split(".")[-1] + ".at")).write_text(public)


def package_args(root):
    args = ["--package", "test", str(root)]
    packages = root / "packages"
    if packages.exists():
        for directory in sorted(packages.iterdir()):
            args.extend(["--alias", "test", directory.name, "test", str(directory)])
    return args
