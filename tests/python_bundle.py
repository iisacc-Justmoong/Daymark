"""A bundled Python client must not write into its signed application bundle."""

import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile


def main() -> None:
    """Import the distributable using normal bytecode settings, without writes."""
    archive = pathlib.Path(sys.argv[1]).resolve()
    if not archive.is_file():
        raise AssertionError("The packaged Python client archive is missing")
    with zipfile.ZipFile(archive) as client:
        if client.namelist() != ["calendar_client.py"]:
            raise AssertionError("The client archive has unexpected contents")
    state_dir = pathlib.Path(sys.argv[2])
    state_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="python-bundle-", dir=state_dir) as name:
        directory = pathlib.Path(name)
        copy = directory / archive.name
        shutil.copyfile(archive, copy)
        before = {path.relative_to(directory) for path in directory.rglob("*")}
        script = (
            "import sys; sys.path.insert(0, sys.argv[1]); "
            "from calendar_client import CalendarClient; "
            "assert CalendarClient.__name__ == 'CalendarClient'"
        )
        subprocess.run([sys.executable, "-I", "-c", script, str(copy)], check=True)
        after = {path.relative_to(directory) for path in directory.rglob("*")}
        if before != after:
            raise AssertionError("Importing the bundled client created files beside it")


if __name__ == "__main__":
    main()
