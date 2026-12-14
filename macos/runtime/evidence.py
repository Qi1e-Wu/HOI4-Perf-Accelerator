"""Report launcher selection, HOI4 startup and in-game evidence independently."""

import argparse
import json
import re
from pathlib import Path

USER = Path.home() / "Documents/Paradox Interactive/Hearts of Iron IV"
MOD_NAME = "HOI4 Mac Runtime"
MOD_ID = "mac_runtime"
MOD_REF = f"mod/{MOD_ID}.mod"
MARKER = "MAC_RUNTIME_V2"
REQUIREMENTS = {
    "loaded": "mod_loaded_in_new_run",
    "map": "ingame_script_ran",
    "runtime": "runtime_evidence_complete",
}


def read(path):
    try:
        return path.read_text(encoding="utf-8-sig", errors="replace")
    except FileNotFoundError:
        return ""


def modified(path):
    return path.stat().st_mtime_ns if path.is_file() else 0


def captured_assignment(home, run):
    # The trial runner retains only the exact readback line, not the Steam
    # account or any other application output. Bind it to this engine launch.
    try:
        result = json.loads(read(home / "runtime-observation.json"))
    except ValueError:
        return False
    return run > 0 and result == {"run_id": run, "line": f"{MARKER} icon_budget=6"}


def snapshot(home):
    logs = home / "logs"
    syslog = read(logs / "system.log")
    setup = read(logs / "setup.log")
    game = read(logs / "game.log")
    errors = read(logs / "error.log")
    build = read(logs / "code_revisions.log")
    revision = re.search(r"^game_hash_long: (\w+)", build, re.M)
    startup = re.findall(r"Startup time: (\d+)ms", setup)
    samples = re.findall(r"Using multisampling:\s*(\d+)", syslog)
    mods = re.findall(r"^\[[^\]]+\]\[[^\]]+\]: Active Mod: (.+)$", syslog, re.M)
    try:
        playset = json.loads(read(home / "dlc_load.json"))
        order = playset["enabled_mods"]
        dlcs = playset["disabled_dlcs"]
        if not all(
            isinstance(v, list) and all(isinstance(s, str) for s in v) for v in (order, dlcs)
        ):
            raise ValueError("invalid playset")
    except (ValueError, KeyError, TypeError):
        order, dlcs = None, None

    # HOI4 writes code_revisions at startup. Appending to game.log alone does not
    # make an old run eligible for verification. Reject stale, mixed log files.
    run = modified(logs / "code_revisions.log")
    session_files = ["system.log", "setup.log", "game.log"]
    fresh = run > 0 and all(modified(logs / f) >= run for f in session_files)
    launch = game.rfind("Launching SINGLEPLAYER-game")
    events = game[launch:] if launch >= 0 else ""
    dated_marker = r"^\[\d+:\d+:\d+\]\[(\d+\.\d+\.\d+\.\d+)\]: " + MARKER
    starts = re.findall(dated_marker + r" map_start[ \t]*$", events, re.M)
    lua_marker = re.compile(
        r"^(?:\[\d+:\d+:\d+\]\[[^\]\n]+\]: )?" + MARKER + r" icon_budget=6[ \t]*$", re.M
    )
    expected_count = re.findall(r"Active Mod Count: (\d+)", syslog)
    return {
        "run_id": run,
        "logs_current": fresh,
        "game_hash": revision.group(1) if revision else None,
        "startup_ms": int(startup[-1]) if startup else None,
        "mod_order": order,
        "disabled_dlcs": dlcs,
        "active_mods": sorted(mods),
        "complete_mod_list": bool(expected_count and int(expected_count[-1]) == len(mods)),
        "multisampling": int(samples[-1]) if samples else None,
        "selected": order is not None and order.count(MOD_REF) == 1,
        "loaded": mods.count(MOD_NAME) == 1,
        "registration_line": bool(
            re.search(r"common/on_actions/zz_mac_runtime\.txt: .*tag = on_startup\b", setup)
        ),
        "game_started": launch >= 0,
        "map_start_logged": len(starts) == 1,
        "lua_assignment_captured": captured_assignment(home, run),
        "lua_assignment_logged": any(lua_marker.search(log) for log in (syslog, game, setup)),
        "related_errors": [s[:200] for s in errors.splitlines() if MOD_ID in s.lower()],
    }


def compare(before, now):
    order = now["mod_order"]
    checks = {
        "clean_baseline": bool(
            before["logs_current"]
            and before["startup_ms"]
            and not before["selected"]
            and not before["loaded"]
            and before["complete_mod_list"]
            and not before["related_errors"]
        ),
        "new_engine_run": bool(now["logs_current"] and now["run_id"] > before["run_id"] > 0),
        "same_build": bool(before["game_hash"] and before["game_hash"] == now["game_hash"]),
        "same_other_mods": before["active_mods"]
        == [m for m in now["active_mods"] if m != MOD_NAME],
        "complete_mod_list": now["complete_mod_list"],
        "same_order": order is not None
        and before["mod_order"] == [m for m in order if m != MOD_REF],
        "same_dlcs": now["disabled_dlcs"] is not None
        and before["disabled_dlcs"] == now["disabled_dlcs"],
        "startup_complete": bool(now["startup_ms"]),
        "no_related_errors": not now["related_errors"],
    }
    comparable = all(checks.values())
    loaded = comparable and now["selected"] and now["loaded"]
    script = loaded and now["map_start_logged"]
    assigned = loaded and (now["lua_assignment_logged"] or now["lua_assignment_captured"])
    return {
        "checks": checks,
        "mod_loaded_in_new_run": loaded,
        "ingame_script_ran": script,
        "lua_assignment_reported": assigned,
        # TFR replaces common/on_actions. Require the local mod last, and
        # independent evidence of both assignment and entry into the map.
        "runtime_evidence_complete": script and assigned and order[-1] == MOD_REF,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--home", type=Path, default=USER)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument(
        "--require", choices=REQUIREMENTS, help="Exit 1 if the requested evidence is missing"
    )
    args = parser.parse_args()
    if args.require and not args.baseline:
        parser.error("--require needs a baseline captured without the local mod")
    now = snapshot(args.home)
    report = {"observations": now}
    if args.baseline:
        try:
            before = json.loads(args.baseline.read_text())["observations"]
            report.update(compare(before, now))
        except (OSError, ValueError, KeyError, TypeError) as exc:
            parser.error(f"invalid baseline: {exc}")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    if args.require and not report[REQUIREMENTS[args.require]]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
