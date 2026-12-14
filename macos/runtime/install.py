"""Install only the local HOI4 Mac Runtime mod. Activation belongs to the Paradox launcher."""

import argparse
import os
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory

from evidence import MOD_ID, USER

SOURCE = Path(__file__).resolve().parent / "mod"
DIRECTORY = Path(MOD_ID)
DESCRIPTOR = Path(MOD_ID + ".mod")


def inventory(root):
    files = {}
    for path in root.rglob("*"):
        if path.is_symlink():
            raise ValueError("unexpected link: " + str(path))
        if path.is_file():
            files[path.relative_to(root)] = path.read_bytes()
        elif path.is_dir():
            files[path.relative_to(root)] = None
        else:
            raise ValueError("unexpected file type: " + str(path))
    return files


def descriptor(mods):
    destination = str(mods.resolve() / DIRECTORY)
    if any(c in destination for c in ('"', "\n", "\r")):
        raise ValueError("invalid destination")
    return (SOURCE / DIRECTORY / "descriptor.mod").read_bytes() + f'path="{destination}"\n'.encode()


def installed(mods):
    folder, file = mods / DIRECTORY, mods / DESCRIPTOR
    if folder.is_symlink() or file.is_symlink():
        raise ValueError("refusing linked mod files")
    if not folder.exists() and not file.exists():
        return False
    if not folder.is_dir() or not file.is_file() or file.read_bytes() != descriptor(mods):
        raise ValueError("partial or unrelated installation, leaving it unchanged")
    if inventory(folder) != inventory(SOURCE / DIRECTORY):
        raise ValueError("mod contents have changed, leaving them unchanged")
    return True


def apply(mods):
    if installed(mods):
        return "already installed"
    mods.mkdir(exist_ok=True, parents=True)
    with TemporaryDirectory(dir=mods) as tmp:
        stage = Path(tmp)
        shutil.copytree(SOURCE / DIRECTORY, stage / DIRECTORY)
        (stage / DESCRIPTOR).write_bytes(descriptor(mods))
        (stage / DIRECTORY).rename(mods / DIRECTORY)
        try:
            os.link(stage / DESCRIPTOR, mods / DESCRIPTOR)
        except OSError:
            (mods / DIRECTORY).rename(stage / DIRECTORY)
            raise
    return "installed, enable HOI4 Mac Runtime in the active playset"


def remove(mods):
    if not installed(mods):
        return "not installed"
    with TemporaryDirectory(dir=mods) as tmp:
        stage = Path(tmp)
        (mods / DESCRIPTOR).rename(stage / DESCRIPTOR)
        try:
            (mods / DIRECTORY).rename(stage / DIRECTORY)
        except OSError:
            (stage / DESCRIPTOR).rename(mods / DESCRIPTOR)
            raise
    return "removed"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("install", "remove", "status"))
    args = parser.parse_args()
    target = USER / "mod"
    try:
        if args.action == "status":
            print("installed" if installed(target) else "not installed")
        else:
            print((apply if args.action == "install" else remove)(target))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
