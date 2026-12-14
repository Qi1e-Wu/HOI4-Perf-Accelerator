"""Run HOI4 in a fresh, private profile. No saves or launcher databases are imported."""

import argparse
from datetime import date
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

import ai_overlay
import ai_probe
import counters
import evidence
import install
import pressure
import replay
import rule_mod
import state_overlay

GAME = Path.home() / "Library/Application Support/Steam/steamapps/common/Hearts of Iron IV"
DAY = re.compile(rb"^\[\d+:\d+:\d+\]\[(\d+)\.(\d+)\.(\d+)\.(\d+)\]: MAC_TEST_V1 day\r?$", re.M)
METER = "mod/mac_test_clock.mod"
READBACK = f"{evidence.MARKER} icon_budget=6"
# A new game may start at the lowest speed even with -start_speed=5. Remove
# wall-clock waiting in BOTH benchmark groups. Never install this in Documents.
CLOCK = b"""NDefines.NGame.GAME_SPEED_SECONDS = { 0.0, 0.0, 0.0, 0.0, 0.0 }
"""
DAILY = b"""on_actions = {
    on_daily_USA = {
        effect = { log = "MAC_TEST_V1 day" }
    }
}
"""


def make_clock(dest):
    root = dest / "mod/mac_test_clock"
    descriptor = 'name="Mac Trial Clock"\nversion="1"\nsupported_version="1.20.2.*"\n'
    (root / "common/defines").mkdir(parents=True)
    (root / "common/on_actions").mkdir()
    (root / "descriptor.mod").write_text(descriptor)
    (dest / METER).write_text(descriptor + f'path="{root}"\n')
    (root / "common/defines/zz_test_clock.lua").write_bytes(CLOCK)
    (root / "common/on_actions/zz_test_clock.txt").write_bytes(DAILY)


def prepare(source, dest, *, icons, meter, samples=None, hz=None):
    if source.resolve() == dest.resolve() or dest.exists() or '"' in str(dest) or "\n" in str(dest):
        raise ValueError("a new, dedicated profile path is required")
    manifest = json.loads((source / "dlc_load.json").read_text())
    mods = manifest["enabled_mods"]
    if not isinstance(mods, list) or not isinstance(manifest["disabled_dlcs"], list):
        raise ValueError("invalid launcher manifest")
    if rule_mod.REF in mods:
        # These experiments always regenerate from the original Workshop
        # sources. Never silently import a selected local rule package.
        if (
            mods[-1] != rule_mod.REF
            or mods.count(rule_mod.REF) != 1
            or not rule_mod.inspect(source)
        ):
            raise ValueError("invalid local rule package")
        mods.remove(rule_mod.REF)
    if evidence.MOD_REF in mods:
        mods.remove(evidence.MOD_REF)
    if not all(isinstance(m, str) and re.fullmatch(r"mod/ugc_[0-9]+\.mod", m) for m in mods):
        raise ValueError("only Workshop descriptors are supported for comparison")
    if len(set(mods)) != len(mods):
        raise ValueError("duplicate mod descriptor")
    settings = (source / "settings.txt").read_text(encoding="utf-8-sig")
    overrides = {
        "borderless": "no",
        "fullScreen": "no",
        "master_volume": "0.0",
        "autosave": '"NEVER"',
        "save_career_to_cloud": "no",
        "autosave_tocloud": "no",
        "telemetry_enabled": "no",
        "use_ingame_browser": "no",
        "size": "{ x=1280 y=720 }",
    }
    if samples is not None:
        overrides["multi_sampling"] = str(samples)
    if hz is not None:
        overrides["max_refresh_rate"] = str(hz)
    for key, value in overrides.items():
        settings, n = re.subn(
            r"(?m)^([ \t]*" + key + r"[ \t]*=).*$", lambda match: match[1] + value, settings
        )
        if n != 1:
            raise ValueError(f"expected one setting for {key}")
    dest.mkdir(mode=0o700)
    (dest / "mod").mkdir()
    for mod in mods:
        src = source / mod
        if src.is_symlink() or not src.is_file():
            raise ValueError(f"invalid Workshop descriptor {mod}")
        shutil.copyfile(src, dest / mod)
    for name in ("naval_dist.cache", "naval_dist_checksum.cache"):
        src = source / name
        if src.is_file() and not src.is_symlink():
            shutil.copyfile(src, dest / name)
    if meter:
        make_clock(dest)
        mods.append(METER)
    if icons:
        install.apply(dest / "mod")
        mods.append(evidence.MOD_REF)
    (dest / "settings.txt").write_text(settings)
    (dest / "dlc_load.json").write_text(json.dumps(manifest, indent=2))


def original_files(home):
    paths = [home / "logs/code_revisions.log", home / "settings.txt", home / "dlc_load.json"]
    paths.extend((home / "save games").glob("*.hoi4"))
    return {p: evidence.modified(p) for p in paths}


def game_day(day):
    # Clausewitz uses 365-day years even in 2020. Python's Gregorian leap day
    # must not turn a Feb 28 -> Mar 1 transition into a missing sample.
    return day.year * 365 + day.replace(year=2001).timetuple().tm_yday


def ticks(data):
    return [(date(int(y), int(m), int(d)), int(hour)) for y, m, d, hour in DAY.findall(data)]


def record_capture(dest, stream):
    # Lua print may be buffered until exit. Do not persist unrelated Steam output.
    stream.seek(0)
    line = READBACK.encode()
    count = sum(row.rstrip(b"\r\n") == line for row in stream)
    run = evidence.modified(dest / "logs/code_revisions.log")
    if run and count == 1:
        (dest / "runtime-observation.json").write_text(
            json.dumps({"run_id": run, "line": READBACK})
        )


def run(args):
    revision = json.loads((GAME / "launcher-settings.json").read_text())["rawVersion"]
    if revision != "1.20.2.0":
        raise ValueError(f"untested game version {revision}")
    if subprocess.run(["/usr/bin/pgrep", "-x", "hoi4"], capture_output=True).returncode != 1:
        raise ValueError("HOI4 already open or game status unavailable")
    observer = counters.Process() if args.counters else None
    samples = []
    dest = args.profile.resolve()
    source = evidence.USER
    if dest.is_relative_to(source.resolve()) or dest.is_relative_to(GAME.resolve()):
        raise ValueError("keep trials outside the game and user profile")
    initial = original_files(source)
    prepare(source, dest, icons=args.icons, meter=bool(args.days), samples=args.samples, hz=args.hz)
    meter_hash = hashlib.sha256(CLOCK + DAILY).hexdigest() if args.days else None
    if args.make_seed:
        settings = dest / "settings.txt"
        settings.write_text(
            re.sub(r'(?m)^([ \t]*autosave[ \t]*=)"NEVER"$', r'\1"MONTHLY"', settings.read_text())
        )
    if args.pressure:
        pressure.prepare(dest, args.pressure)
        text, replaced = re.subn(
            r"(?m)^([ \t]*save_as_binary[ \t]*=)(yes|no)$", r"\1no", settings.read_text()
        )
        if replaced != 1:
            raise ValueError("expected one save_as_binary preference")
        settings.write_text(text)
    seed = replay.copy_seed(args.seed.resolve(), dest, meter_hash) if args.seed else None
    if args.ai_filter or args.state_index:
        order = json.loads((dest / "dlc_load.json").read_text())["enabled_mods"]
        if order[-1] != METER:
            raise ValueError("a rule experiment needs the clock last")
        overlay = ai_overlay if args.ai_filter else state_overlay
        if args.state_index == "probe" and seed["start"][:3] != [2020, 2, 1]:
            raise ValueError("state probe needs a 1 February 2020 autosave")
        layer = overlay.prepare(dest, order[:-1], args.ai_filter or args.state_index)
    settings_hash = hashlib.sha256((dest / "settings.txt").read_bytes()).hexdigest()
    command = [
        str(GAME / "hoi4.app/Contents/MacOS/hoi4"),
        "-gdpr-compliant",
        "-userdir=" + str(dest),
        "-nosound",
        "-continuelastsave" if seed else "-start_tag=USA",
        "-start_speed=5",
    ]
    if args.threads:
        command.append(f"-threads={args.threads}")
    log_path = dest / "logs/game.log"
    mark = dest / "logs/code_revisions.log"
    times = []
    entries = []
    start = time.monotonic()
    status = "timeout"
    print(f"Starting {dest.name} in a separate profile", flush=True)
    with tempfile.TemporaryFile() as output:
        child = subprocess.Popen(
            command, cwd=GAME, stdin=subprocess.DEVNULL, stdout=output, stderr=output
        )
        try:
            last_guard = -1
            pos = 0
            while child.poll() is None:
                elapsed = time.monotonic() - start
                if elapsed > args.timeout:
                    break
                if elapsed - last_guard >= 1:
                    last_guard = elapsed
                    if initial != original_files(source) or (elapsed > 20 and not mark.is_file()):
                        status = "isolation failed"
                        break
                if log_path.is_file() and log_path.stat().st_size != pos:
                    data = log_path.read_bytes()
                    pos = len(data)
                    if b"Launching SINGLEPLAYER-game" in data:
                        if not args.days and (evidence.MARKER + " map_start").encode() in data:
                            status = "map entered"
                            break
                        now = ticks(data)
                        if len(now) > len(entries):
                            if len(now) != len(entries) + 1 or now[:-1] != entries:
                                status = "buffered or reordered log"
                                break
                            if entries and (
                                game_day(now[-1][0]) - game_day(entries[-1][0]) != 1
                                or now[-1][1] != entries[-1][1]
                            ):
                                status = "discontinuous clock"
                                break
                            entries = now
                            times.append(time.monotonic_ns())
                            if observer:
                                samples.append(observer.read(child.pid))
                            if len(now) == 1 or (len(now) - 1) % 10 == 0:
                                print(
                                    f"{now[-1]} elapsed={(times[-1]-times[0])/1e9:.3f}s", flush=True
                                )
                            if args.days and len(now) == args.days + 1:
                                status = "complete"
                                break
                time.sleep(0.01 if entries else 0.05)
            else:
                status = "early exit"
        finally:
            if child.poll() is None:
                child.terminate()
                child.wait(timeout=20)
        if child.returncode == 0:
            record_capture(dest, output)
    report = evidence.snapshot(dest)
    result = {
        "observations": report,
        "status": status,
        "exit_code": child.returncode,
        "isolated": initial == original_files(source),
        "requested_threads": args.threads,
        "settings_sha256": settings_hash,
        "meter_sha256": meter_hash,
        "dates": [[str(day), hour] for day, hour in entries],
        "daily_ms": [(t - s) / 1e6 for s, t in zip(times, times[1:])],
    }
    try:
        if status == "complete" and child.returncode == 0 and result["isolated"]:
            if args.ai_filter or args.state_index:
                key = "ai_filter" if args.ai_filter else "state_index"
                result[key] = overlay.verify(dest, order[:-1], layer)
            if observer:
                result.update(counters.summarize(samples))
            if args.make_seed:
                result["seed"] = replay.seed_info(dest)
                if args.pressure:
                    fixture = pressure.verify(dest, args.pressure, dest / replay.SAVE)
                    result["pressure"] = fixture
                    print(
                        "At save:",
                        len(fixture["save"]["countries_at_war"]),
                        "countries at war.",
                        "Verified same 20:",
                        fixture["same_20_at_save"],
                    )
            if seed:
                result.update(replay.load_result(dest, seed, report["game_hash"]))
    except (ValueError, OSError):
        result["status"] = "validation failed"
        result.pop("seed", None)
        (dest / "report.json").write_text(json.dumps(result, indent=2, ensure_ascii=False))
        raise
    (dest / "report.json").write_text(json.dumps(result, indent=2, ensure_ascii=False))
    print(
        status,
        "exit",
        child.returncode,
        "originals unchanged",
        result["isolated"],
        "startup_ms",
        report["startup_ms"],
        "map",
        report["map_start_logged"],
        "captured",
        report["lua_assignment_captured"],
        "days",
        len(result["daily_ms"]),
    )
    if status not in ("complete", "map entered") or not result["isolated"] or child.returncode != 0:
        return 1
    if args.icons and not (
        report["loaded"] and report["map_start_logged"] and report["lua_assignment_captured"]
    ):
        return 1
    return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path, help="new directory with an existing parent")
    parser.add_argument("--icons", action="store_true")
    parser.add_argument(
        "--days", type=int, default=0, help="measure unthrottled new-game days in BOTH groups"
    )
    parser.add_argument(
        "--counters",
        action="store_true",
        help="sample simulation CPU time and physical footprint on each day (native ARM64 Python)",
    )
    rules = parser.add_mutually_exclusive_group()
    rules.add_argument(
        "--state-index",
        choices=state_overlay.MODES,
        help="compare TFR state indexes or run paired February 2020 rule probes",
    )
    rules.add_argument(
        "--ai-filter",
        choices=ai_overlay.MODES,
        help="compare original and filtered TFR AI strategies in a seeded private replay",
    )
    parser.add_argument("--timeout", type=int, default=250)
    parser.add_argument("--threads", type=int, choices=range(1, 33))
    parser.add_argument("--samples", type=int, choices=[0, 2, 4])
    parser.add_argument("--hz", type=int, choices=[30, 45, 60, 75])
    seeds = parser.add_mutually_exclusive_group()
    seeds.add_argument(
        "--make-seed",
        action="store_true",
        help="create a local test autosave during 35 days of play",
    )
    seeds.add_argument("--seed", type=Path, help="fresh trial from a copy of a --make-seed profile")
    parser.add_argument(
        "--pressure",
        type=int,
        choices=pressure.FLEETS,
        metavar="SHIPS",
        help="only with --make-seed: generate a private TFR test scenario with 500, 750 or 1000 added ships",
    )
    args = parser.parse_args()
    if args.pressure and not args.make_seed:
        parser.error("--pressure requires --make-seed in a fresh trial directory")
    if args.make_seed:
        args.days = 35
    if args.ai_filter in ai_probe.MODES and args.days > 30:
        parser.error("limit probes to at most 30 days")
    if args.state_index == "probe" and not 4 <= args.days <= 7:
        parser.error("use 4 to 7 days for the February 2020 map probe")
    if (args.ai_filter or args.state_index) and not (args.seed and args.counters):
        parser.error("rule experiments need --seed and --counters")
    if args.counters and not args.days:
        parser.error("--counters needs --days")
    if (args.seed or args.make_seed) and (args.icons or not args.days):
        parser.error("use a clock-only playset and --days with a generated seed")
    if (
        not 0 <= args.days <= 365
        or not 30 <= args.timeout <= 1800
        or (not args.days and not args.icons)
    ):
        parser.error(
            "use --icons for smoke test, --days 1..365 for a timed test and --timeout 30..1800"
        )
    try:
        raise SystemExit(run(args))
    except (OSError, KeyError, ValueError, subprocess.SubprocessError) as exc:
        parser.error(str(exc))
