"""Stage an opt-in HOI4 user directory without changing the Steam launch options."""

import argparse
import json
import os
from pathlib import Path
import tempfile

import ai_overlay
import evidence
import rule_mod


MANIFEST = "dlc_load.json"


def inputs(home, root, *, selected=False):
    if (home / "mod").is_symlink():
        raise ValueError("linked mod directory")
    data = json.loads(ai_overlay.read_file(home / MANIFEST))
    if not isinstance(data, dict) or set(data) != {"enabled_mods", "disabled_dlcs"}:
        raise ValueError("unrecognized launcher manifest")
    for values in data.values():
        if not isinstance(values, list) or not all(isinstance(v, str) for v in values):
            raise ValueError("invalid launcher selections")
    order = data["enabled_mods"]
    if selected:
        if not order or order[-1] != rule_mod.REF:
            raise ValueError("expected the compiled rule package last")
        order.pop()
    # workshop() checks descriptor paths, duplicates, sizes and the TFR base.
    files = {ref: raw for _, _, ref, raw, _ in ai_overlay.workshop(home, order, root)}
    return data, files


def prepare(source, dest, compiler, root=ai_overlay.DEFAULT_ROOT, game=rule_mod.GAME):
    if dest.is_symlink() or dest.exists() or compiler is None:
        raise ValueError("a new profile directory and the local compiler are required")
    dest = dest.resolve()
    if any(dest.is_relative_to(path.resolve()) for path in (source, root, game)):
        raise ValueError("keep the separate profile outside the game, Workshop and normal profile")
    if any(c in str(dest) for c in ('"', "\r", "\n")):
        raise ValueError("invalid profile path")
    initial, descriptors = inputs(source, root)
    plan = rule_mod.render(source, "states", root, compiler=compiler, target=dest)
    _, rules, external = plan
    manifest = dict(initial, enabled_mods=initial["enabled_mods"] + [rule_mod.REF])

    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        stage = Path(temp)
        for name, raw in {**descriptors, rule_mod.REF: external}.items():
            path = stage / name
            path.parent.mkdir(exist_ok=True)
            with path.open("xb") as out:
                out.write(raw)
        for name, raw in rules.items():
            path = stage / "mod" / rule_mod.KEY / name
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("xb") as out:
                out.write(raw)
        (stage / MANIFEST).write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        # Rebuild with the independent reference from the exact staged inputs.
        # Don't publish if Steam changed the active playset or Workshop files.
        if (
            inputs(stage, root, selected=True) != (initial, descriptors)
            or rule_mod.render(stage, "states", root, target=dest) != plan
            or inputs(source, root) != (initial, descriptors)
        ):
            raise ValueError("source changed while staging the profile")
        dest.mkdir(mode=0o700)
        (stage / "mod").rename(dest / "mod")
        # Only a complete profile gets an activation manifest. Never overwrite.
        os.link(stage / MANIFEST, dest / MANIFEST)
    return check(source, dest, root)


def check(source, dest, root=ai_overlay.DEFAULT_ROOT):
    if dest.is_symlink() or dest.resolve() == source.resolve():
        raise ValueError("expected a separate profile directory")
    current_inputs = inputs(dest, root, selected=True)
    installed = rule_mod.inspect(dest)
    if not installed or installed[0] != "states":
        raise ValueError("expected the isolated state package")
    state = rule_mod.status(dest, root)
    state["source_matches"] = current_inputs == inputs(source, root)
    state["ready"] = all(state[key] for key in ("current", "selected_last", "source_matches"))
    if state["ready"]:
        state["launch_option"] = f'-userdir="{dest.resolve()}"'
    return state


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cmds = cli.add_subparsers(dest="action", required=True)
    create = cmds.add_parser("create", help="stage a new, independent single-player directory")
    create.add_argument("directory", type=Path)
    create.add_argument("--compiler", type=Path, required=True)
    status = cmds.add_parser("status", help="check the files and any existing engine logs")
    status.add_argument("directory", type=Path)
    status.add_argument("--require-loaded", action="store_true")
    args = cli.parse_args()
    try:
        version = json.loads(ai_overlay.read_file(rule_mod.GAME / "launcher-settings.json"))
        if version["rawVersion"] != rule_mod.VERSION:
            raise ValueError(f"only HOI4 {rule_mod.VERSION} is supported")
        if args.action == "create":
            info = prepare(evidence.USER, args.directory, args.compiler)
        else:
            info = check(evidence.USER, args.directory)
        print(json.dumps(info, indent=2, ensure_ascii=False))
        if args.action == "status" and args.require_loaded and not info["loaded_in_last_game"]:
            return 1
        return int(not info["ready"])
    except (OSError, ValueError, KeyError, TypeError) as error:
        cli.error(str(error))


if __name__ == "__main__":
    raise SystemExit(main())
