"""Load only the compute library shipped beside our own host image."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def exercise(host: Path, compute: Path, bad: Path) -> None:
    with tempfile.TemporaryDirectory(prefix="air host ") as temp:
        root = Path(temp)
        program = root / host.name
        library = root / compute.name
        shutil.copy2(host, program)

        def check(status: str) -> None:
            # A working compute library is present in cwd throughout.
            subprocess.run([str(program), status], cwd=compute.parent, check=True, timeout=15)

        check("missing")
        library.symlink_to(compute)
        check("failed")
        library.unlink()
        library.write_bytes(b"invalid library")
        check("failed")
        library.unlink()
        shutil.copy2(bad, library)
        check("incompatible")
        library.unlink()
        shutil.copy2(compute, library)
        check("ready")


if __name__ == "__main__":
    exercise(*(Path(arg).resolve() for arg in sys.argv[1:]))
