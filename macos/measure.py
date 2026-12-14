"""Read-only reports for HOI4 game logs, days.csv, profile JSON and the offline benchmark."""

import argparse
import csv
import json
import math
import re
import statistics
from collections import defaultdict
from datetime import time
from pathlib import Path

STAMP = re.compile(r"^\[(\d\d:\d\d:\d\d)\]\[(\d{4}\.\d\d\.\d\d\.\d\d)\]")
GAME_LOG = Path.home() / "Documents/Paradox Interactive/Hearts of Iron IV/logs/game.log"


def log_window(lines, start, end):
    """Use only observed endpoints. Events in game.log are irregular and second-resolution."""
    if start >= end:
        raise ValueError("expected increasing dates in YYYY.MM.DD.HH format")
    previous, last, offset = "", 0, 0
    first, final = None, None
    for line in lines:
        match = STAMP.match(line)
        if not match:
            if first is not None and final is None and "[no_game_date]" in line:
                raise ValueError("session boundary inside the requested window")
            continue
        wall, stamp = match.groups()
        if first is None and stamp != start:
            continue
        clock = time.fromisoformat(wall)
        second = clock.hour * 3600 + clock.minute * 60 + clock.second
        if stamp < previous:
            raise ValueError("game date moved backwards, split log by session")
        if second < last:
            if last - second < 12 * 3600:
                raise ValueError("wall clock moved backwards")
            offset += 86400
        if first is None:
            first = second
        if stamp == end and final is None:
            final = offset + second
        last, previous = second, stamp
    if final is None or final <= first:
        raise ValueError("missing exact timestamps or insufficient time resolution")
    return final - first


def number(raw, *, zero=False):
    value = float(raw)
    if not math.isfinite(value) or value < 0 or (not zero and value == 0):
        raise ValueError(f"invalid measurement {raw!r}")
    return value


def daily(lines):
    reader = csv.DictReader(lines)
    if reader.fieldnames != ["day", "wall_ms", "hourly_work_ms"]:
        raise ValueError("expected day,wall_ms,hourly_work_ms")
    wall, work = [], []
    for expected, row in enumerate(reader, 1):
        if int(row["day"]) != expected or None in row:
            raise ValueError(f"expected one row for day {expected}")
        wall.append(number(row["wall_ms"]))
        work.append(number(row["hourly_work_ms"], zero=True))
    if not wall:
        raise ValueError("no days recorded")
    return wall, work


def metrics(times):
    return dict(
        total_ms=sum(times),
        median_ms=statistics.median(times),
        p95_ms=sorted(times)[math.ceil(0.95 * len(times)) - 1],
        max_ms=max(times),
    )


def baseline(paths):
    rows = []
    for path in paths:
        with path.open(encoding="utf-8-sig", newline="") as stream:
            wall, work = daily(stream)
        if rows and rows[0]["days"] != len(wall):
            raise ValueError("runs have different day counts")
        rows.append(
            dict(file=path.name, days=len(wall), wall=metrics(wall), hourly_work=metrics(work))
        )
    totals = [r["wall"]["total_ms"] for r in rows]
    return dict(
        runs=rows,
        wall_total_ms=dict(min=min(totals), median=statistics.median(totals), max=max(totals)),
    )


def profile(data):
    """Convert the nested timer format used by tools/profiler_json_visualizer.html."""
    scale = number(data["duration_in_ms"]) / number(data["duration"])
    timers = []

    def visit(node, path):
        for key, child in node.items():
            if isinstance(child, dict):
                nested = [*path, key]
                if "duration" in child:
                    ms = number(child["duration"], zero=True) * scale
                    timers.append(dict(path=nested, inclusive_ms=ms))
                visit(child, nested)

    visit(data, [])
    if not timers:
        raise ValueError("no nested timers found")
    return sorted(timers, key=lambda x: x["inclusive_ms"], reverse=True)


def air(lines):
    samples = defaultdict(lambda: defaultdict(dict))
    for row in csv.DictReader(lines):
        series = samples[row["scenario"], int(row["step"])][row["method"]]
        index = int(row["round"])
        if index in series:
            raise ValueError("duplicate round")
        series[index] = number(row["us"])
    result = []
    required = {"mask64", "adaptive", "snapshot"}
    if any("phase" in methods for methods in samples.values()):
        required.add("phase")
    for (name, step), methods in samples.items():
        if set(methods) != required or any(
            set(series) != set(range(18)) for series in methods.values()
        ):
            raise ValueError(f"incomplete rounds for {name}/{step}")
        us = {m: statistics.median(v.values()) for m, v in methods.items()}
        result.append(
            dict(
                scenario=name,
                step=step,
                median_us=us,
                speedup={m: us["mask64"] / v for m, v in us.items()},
            )
        )
    if not result:
        raise ValueError("no measurements")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    log = modes.add_parser("log", help="elapsed seconds between two observed game.log timestamps")
    log.add_argument("start", metavar="YYYY.MM.DD.HH")
    log.add_argument("end", metavar="YYYY.MM.DD.HH")
    log.add_argument("--file", type=Path, default=GAME_LOG)
    days = modes.add_parser("days", help="days.csv files from independent runs of the same save")
    days.add_argument("paths", type=Path, nargs="+")
    modes.add_parser("profile", help="nested timer JSON").add_argument("file", type=Path)
    modes.add_parser("air", help="hoi4_air_bench CSV").add_argument("file", type=Path)
    args = parser.parse_args()
    try:
        if args.mode == "days":
            result = baseline(args.paths)
        else:
            with args.file.open(encoding="utf-8-sig", errors="replace") as stream:
                if args.mode == "log":
                    result = dict(
                        start=args.start,
                        end=args.end,
                        elapsed_s_including_pauses=log_window(stream, args.start, args.end),
                    )
                elif args.mode == "profile":
                    result = profile(json.load(stream))
                else:
                    result = air(stream)
        print(json.dumps(result, indent=2, ensure_ascii=False, allow_nan=False))
    except (ValueError, OSError, KeyError, TypeError, csv.Error) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
