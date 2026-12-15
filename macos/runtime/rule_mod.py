"""Opt-in, local-only TFR rule mod. Never changes a playset or starts a game."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

import ai_overlay
import evidence
import state_overlay


NAME = "HOI4 Mac Rules"
KEY = "mac_rule_index"
REF = f"mod/{KEY}.mod"
VERSION = "1.20.2.0"
GAME = Path.home() / "Library/Application Support/Steam/steamapps/common/Hearts of Iron IV"
OPTIONS = ("states", "ai")
META = "descriptor.mod"
MAX = 2 * ai_overlay.LIMIT


def selection(home):
    order = json.loads(ai_overlay.read_file(home / "dlc_load.json"))["enabled_mods"]
    if not isinstance(order, list) or not all(isinstance(item, str) for item in order):
        raise ValueError("invalid playset")
    if REF in order and (order.count(REF) != 1 or order[-1] != REF):
        raise ValueError("place HOI4 Mac Rules last in the dedicated playset")
    return [item for item in order if item != REF], REF in order


def describe(folder, mode, source, content):
    # Both Workshop revision and output bytes contribute to the visible name.
    # The name can be checked independently in the normal Steam session log.
    identity = ai_overlay.digest({"source": source.encode(), "layer": content.encode()})
    name = f"{NAME} - {mode} - {identity[:12]}"
    where = str(folder.resolve())
    if any(c in where for c in ('"', "\r", "\n")):
        raise ValueError("invalid local mod path")
    data = (
        f'name="{name}"\nversion="1"\nsupported_version="1.20.2.*"\n'
        f"# inputs {source}\n# content {content}\n"
    ).encode()
    return name, data, data + f'path="{where}"\n'.encode()


def render(home, mode, root=ai_overlay.DEFAULT_ROOT, *, compiler=None, target=None):
    order, _ = selection(home)
    if compiler is not None and mode != "states":
        raise ValueError("a native state compiler requires states mode")
    if mode == "states":
        output, info = state_overlay.build(home, order, "indexed", root, compiler=compiler)
        files = output
        if set(files) != {state_overlay.DECISION, state_overlay.TRIGGER}:
            raise ValueError("unexpected TFR state files")
    elif mode == "ai":
        _, output, info = ai_overlay.build(home, order, "indexed", root)
        files = {str(ai_overlay.FOLDER / n): raw for n, raw in output.items()}
    else:
        raise ValueError("unsupported local rule mode")
    if ai_overlay.digest(output) != info["indexed_sha256"]:
        raise ValueError("only uninstrumented rules can be packaged")
    folder = (home if target is None else target) / "mod" / KEY
    name, internal, external = describe(
        folder, mode, info["source_sha256"], ai_overlay.digest(files)
    )
    return name, {**files, META: internal}, external


def inspect(home):
    folder, external = home / "mod" / KEY, home / REF
    if folder.parent.is_symlink() or folder.is_symlink() or external.is_symlink():
        raise ValueError("linked local mod path")
    if not folder.exists() and not external.exists():
        return None
    raw = ai_overlay.read_file(folder / META)
    match = re.search(rb"\Aname=\"HOI4 Mac Rules - (ai|states) - [a-f0-9]{12}\"\n", raw)
    stamps = re.findall(rb"(?m)^# (?:inputs|content) ([0-9a-f]{64})$", raw)
    if not match or len(stamps) != 2:
        raise ValueError("unrecognized mod, leaving it unchanged")
    mode = match[1].decode()
    name, internal, descriptor = describe(folder, mode, stamps[0].decode(), stamps[1].decode())
    if raw != internal or ai_overlay.read_file(external) != descriptor:
        raise ValueError("local descriptors changed, leaving them unchanged")
    files = {}
    accepted = (
        {"common/ai_strategy"}
        if mode == "ai"
        else {state_overlay.DECISIONS, state_overlay.TRIGGERS}
    )
    total = 0
    for path in folder.rglob("*"):
        rel = str(path.relative_to(folder))
        if path.is_symlink():
            raise ValueError("linked file in local mod")
        if path.is_dir() and rel in accepted | {"common"}:
            continue
        if rel == META:
            continue
        if not (str(Path(rel).parent) in accepted and path.suffix == ".txt"):
            raise ValueError("unrecognized file in local mod")
        files[rel] = ai_overlay.read_file(path, MAX)
        total += len(files[rel])
        if total > 8 * ai_overlay.LIMIT or len(files) > 1024:
            raise ValueError("oversized local mod")
    if not files or ai_overlay.digest(files) != stamps[1].decode():
        raise ValueError("local mod contents changed, leaving them unchanged")
    return mode, name, {**files, META: raw}, descriptor


def install(home, mode, root=ai_overlay.DEFAULT_ROOT, *, compiler=None):
    current = inspect(home)
    name, files, external = render(home, mode, root, compiler=compiler)
    if current:
        if current != (mode, name, files, external):
            raise ValueError("disable and remove the existing local copy before rebuilding")
        return name
    mods = home / "mod"
    with tempfile.TemporaryDirectory(dir=mods) as work:
        stage = Path(work)
        for rel, data in files.items():
            file = stage / KEY / rel
            file.parent.mkdir(parents=True, exist_ok=True)
            with file.open("xb") as out:
                out.write(data)
        descriptor = stage / (KEY + ".mod")
        descriptor.write_bytes(external)
        # Detect Workshop updates while staging. Do not publish a mixed revision.
        if (name, files, external) != render(home, mode, root) or inspect(home):
            raise ValueError("local or Workshop sources changed while generating")
        (stage / KEY).rename(mods / KEY)
        try:
            os.link(descriptor, home / REF)
        except OSError:
            (mods / KEY).rename(stage / KEY)
            raise
    return name


def remove(home):
    if not inspect(home):
        return "not installed"
    mods = home / "mod"
    with tempfile.TemporaryDirectory(dir=mods) as work:
        stage = Path(work)
        (home / REF).rename(stage / "modfile")
        try:
            (mods / KEY).rename(stage / KEY)
        except OSError:
            (stage / "modfile").rename(home / REF)
            raise
    return "removed"


def matches_names(home, order, package, observed):
    # HOI4 emits the active names in a different order from dlc_load.json.
    # Check exact membership, and use the manifest for selection order.
    expected = [package]
    for ref in order:
        text = ai_overlay.read_file(home / ref).decode("utf-8-sig")
        entries = re.findall(r'(?im)^\s*name\s*=\s*"([^"\\\r\n]+)"\s*$', text)
        if len(entries) != 1 or len(re.findall(r"(?im)^\s*name\s*=", text)) != 1:
            return False
        expected.extend(entries)
    return len(set(expected)) == len(expected) and sorted(expected) == sorted(observed)


def status(home, root=ai_overlay.DEFAULT_ROOT):
    current = inspect(home)
    order, selected = selection(home)
    result = dict(
        installed=bool(current), selected_last=selected, current=False, loaded_in_last_game=False
    )
    if not current:
        return result
    mode, name, files, external = current
    result.update(name=name, files=len(files) - 1)
    if (name, files, external) != render(home, mode, root):
        return result
    result["current"] = True
    if selected:
        log = evidence.snapshot(home)
        latest = max(
            [evidence.modified(home / REF), evidence.modified(home / "dlc_load.json")]
            + [evidence.modified(home / ref) for ref in order]
            + [evidence.modified(home / "mod" / KEY / rel) for rel in files]
        )
        result["loaded_in_last_game"] = bool(
            log["logs_current"]
            and log["game_started"]
            and log["startup_ms"]
            and log["game_hash"]
            and log["complete_mod_list"]
            and log["run_id"] > latest
            and log["mod_order"] == [*order, REF]
            and matches_names(home, order, name, log["active_mods"])
        )
    return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cmds = cli.add_subparsers(dest="action", required=True)
    install_cmd = cmds.add_parser("install")
    install_cmd.add_argument("mode", choices=OPTIONS)
    install_cmd.add_argument(
        "--compiler", type=Path, help="local hoi4_state_compiler (states only)"
    )
    check = cmds.add_parser("check-states", help="verify compiled scripts without installing")
    check.add_argument("--compiler", type=Path, required=True)
    cmds.add_parser("status").add_argument(
        "--require-loaded",
        action="store_true",
        help="return failure without matching evidence from the last Steam game",
    )
    cmds.add_parser("remove")
    args = cli.parse_args()
    try:
        if (
            args.action != "remove"
            and json.loads((GAME / "launcher-settings.json").read_text())["rawVersion"] != VERSION
        ):
            raise ValueError(f"only HOI4 {VERSION} is supported")
        if args.action == "check-states":
            order, _ = selection(evidence.USER)
            _, info = state_overlay.build(evidence.USER, order, "indexed", compiler=args.compiler)
            print(json.dumps(info, indent=2))
            return 0
        if args.action == "status":
            data = status(evidence.USER)
            print(json.dumps(data, indent=2))
            if args.require_loaded:
                return int(not data["loaded_in_last_game"])
            return int((data["selected_last"] or data["installed"]) and not data["current"])
        if subprocess.run(["/usr/bin/pgrep", "-x", "hoi4"], capture_output=True).returncode != 1:
            raise ValueError("close HOI4 before changing local mod files")
        if args.action == "install":
            print(install(evidence.USER, args.mode, compiler=args.compiler))
            print(
                "Experimental. Use a dedicated single-player playset. Enable last and check for updates before each launch."
            )
        else:
            print(remove(evidence.USER))
        return 0
    except (OSError, KeyError, ValueError, TypeError) as e:
        cli.error(str(e))


if __name__ == "__main__":
    raise SystemExit(main())
