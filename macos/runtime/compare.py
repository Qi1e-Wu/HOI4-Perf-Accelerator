"""Compare completed 365-day-calendar trials without pooling unrelated runs."""

import argparse
from datetime import date
import json
import math
import re
from pathlib import Path
from statistics import median

import evidence
import trial


def read_report(path):
    report = json.loads(path.read_text(encoding="utf-8"))
    obs = report["observations"]
    times = report["daily_ms"]
    dates = [(trial.game_day(date.fromisoformat(s)), h) for s, h in report["dates"]]
    if (
        "seed" in report
        or report["status"] != "complete"
        or report["exit_code"] != 0
        or not report["isolated"]
        or not obs["logs_current"]
        or not obs["game_started"]
        or not obs["startup_ms"]
        or not obs["complete_mod_list"]
        or not obs["game_hash"]
        or obs["related_errors"]
        or not report["settings_sha256"]
        or not report["meter_sha256"]
        or obs["mod_order"].count(trial.METER) != 1
        or "Mac Trial Clock" not in obs["active_mods"]
    ):
        raise ValueError(f"{path}: incomplete or incomparable engine session")
    if (
        not times
        or len(dates) != len(times) + 1
        or not all(math.isfinite(t) and t > 0 for t in times)
        or any(b != a + 1 or h != k for (a, h), (b, k) in zip(dates, dates[1:]))
    ):
        raise ValueError(f"{path}: invalid daily samples")
    return report


def has_counters(report):
    cpu, memory = "daily_cpu_ms", "sampled_footprint_bytes"
    if cpu not in report and memory not in report:
        return False
    n = len(report["daily_ms"])
    if (
        not isinstance(report.get(cpu), list)
        or not isinstance(report.get(memory), list)
        or len(report[cpu]) != n
        or len(report[memory]) != n + 1
        or any(type(v) not in (int, float) or not math.isfinite(v) or v <= 0 for v in report[cpu])
        or any(type(v) is not int or v <= 0 for v in report[memory])
    ):
        raise ValueError("invalid CPU or physical footprint samples")
    return True


def aggregate(group):
    runs = []
    for r in group:
        t = r["daily_ms"]
        runs.append(
            {
                "total_s": round(sum(t) / 1000, 4),
                "day_median_ms": round(median(t), 2),
                "day_p95_ms": round(sorted(t)[math.ceil(len(t) * 0.95) - 1], 2),
                "day_max_ms": round(max(t), 2),
                "startup_ms": r["observations"]["startup_ms"],
            }
        )
        if has_counters(r):
            cpu = sum(r["daily_cpu_ms"])
            runs[-1].update(
                cpu_s=round(cpu / 1000, 4),
                mean_active_cores=round(cpu / sum(t), 3),
                max_sampled_footprint_mib=round(max(r["sampled_footprint_bytes"]) / 2**20, 2),
            )
    totals = [r["total_s"] for r in runs]
    result = {"runs": runs, "median_s": median(totals), "range_s": [min(totals), max(totals)]}
    if "cpu_s" in runs[0]:
        result["median_cpu_s"] = median(r["cpu_s"] for r in runs)
        result["max_sampled_footprint_mib"] = max(r["max_sampled_footprint_mib"] for r in runs)
    return result


RULE_FIELDS = {
    "ai": ("ai_filter", ("files", "rules", "warnings")),
    "states": (
        "state_index",
        ("files", "states", "triggers", "decisions", "selected_states", "warnings"),
    ),
}


def verify_rule_groups(controls, candidates, factor):
    field, keys = RULE_FIELDS[factor]
    common = None
    sizes = {}
    for mode, group in [("control", controls), ("indexed", candidates)]:
        for r in group:
            data = r.get(field, {})
            hashes = [
                data.get(k, "")
                for k in (
                    "source_sha256",
                    "control_sha256",
                    "indexed_sha256",
                    "loaded_sha256",
                    "warnings_sha256",
                )
            ]
            if (
                data.get("mode") != mode
                or not r.get("save_sha256")
                or not has_counters(r)
                or not all(re.fullmatch("[0-9a-f]{64}", h) for h in hashes)
                or hashes[1] == hashes[2]
                or "probe" in data
                or any(type(data.get(k)) is not int or data[k] < 1 for k in keys if k != "warnings")
                or (factor == "ai" and data["files"] > data["rules"])
                or (
                    factor == "states"
                    and (
                        data["files"] != 2
                        or not data["triggers"]
                        <= data["selected_states"]
                        <= data["states"] * data["triggers"]
                    )
                )
                or type(data.get("warnings")) is not int
                or data["warnings"] < 0
                or type(data.get("layer_bytes")) is not int
                or data["layer_bytes"] <= 0
            ):
                raise ValueError("missing or invalid rule experiment evidence")
            key = (hashes, *(data[k] for k in keys))
            if common is None:
                common = key
            if common != key or sizes.setdefault(mode, data["layer_bytes"]) != data["layer_bytes"]:
                raise ValueError("rule source, layer, engine load or warnings changed")
    if factor == "ai" and sizes["indexed"] <= sizes["control"]:
        raise ValueError("AI filter layer is missing")


def compare(controls, candidates, factor="icons"):
    if not controls or len(controls) != len(candidates):
        raise ValueError("provide equal nonempty groups")
    all_runs = controls + candidates
    for name, (field, _) in RULE_FIELDS.items():
        if factor != name and any(field in r for r in all_runs):
            raise ValueError("mixed rule experiments")
    if factor in RULE_FIELDS:
        verify_rule_groups(controls, candidates, factor)
    elif factor not in ("icons", "threads"):
        raise ValueError("unexpected experiment factor")
    if len({has_counters(r) for r in all_runs}) != 1:
        raise ValueError("mix of runs with and without counters")
    before = min(controls, key=lambda r: r["observations"]["run_id"])
    first = before["observations"]
    seeded = bool(before.get("save_sha256"))
    if any(r.get("save_sha256") != before.get("save_sha256") for r in all_runs):
        raise ValueError("different saves or a mix of replays and new games")
    if any(r.get("pressure") != before.get("pressure") for r in all_runs):
        raise ValueError("inconsistent load fixture evidence")
    events_match = None
    if seeded:
        for key in ["start", "warnings_sha256", "load_warnings"]:
            if before.get(key) is None or any(r.get(key) != before[key] for r in all_runs):
                raise ValueError("inconsistent save load evidence")
        events_match = bool(
            before.get("events_sha256")
            and before.get("logged_events")
            and all(r.get("events_sha256") == before["events_sha256"] for r in all_runs)
        )
    ids = [r["observations"]["run_id"] for r in all_runs]
    if min(ids) <= 0 or len(set(ids)) != len(ids):
        raise ValueError("duplicate or missing engine launch")
    for is_variant, group in [(False, controls), (True, candidates)]:
        for current in group:
            now = current["observations"]
            expected_icons = is_variant and factor == "icons"
            if now["selected"] != expected_icons or now["loaded"] != expected_icons:
                raise ValueError("unexpected Mod state")
            if any(current[k] != before[k] for k in ["dates", "meter_sha256", "settings_sha256"]):
                raise ValueError("changed dates, clock or settings")
            expected_threads = (
                candidates[0]["requested_threads"]
                if is_variant and factor == "threads"
                else before["requested_threads"]
            )
            if current["requested_threads"] != expected_threads or (
                factor == "threads"
                and is_variant
                and expected_threads == before["requested_threads"]
            ):
                raise ValueError("inconsistent requested thread counts")
            cmp = evidence.compare(first, now)
            for name, ok in cmp["checks"].items():
                if not ok and not (current is before and name == "new_engine_run"):
                    raise ValueError("evidence check failed: " + name)
            if first["multisampling"] != now["multisampling"]:
                raise ValueError("multisampling changed")
            if expected_icons and not cmp["runtime_evidence_complete"]:
                raise ValueError("missing map or Lua readback evidence")
    base = aggregate(controls)
    alt = aggregate(candidates)
    delta = base["median_s"] - alt["median_s"]
    spread = base["range_s"][1] - base["range_s"][0]
    # A small series is descriptive. Do not recommend a default based on one
    # favorable launch, especially for independently randomized new games.
    result = {
        "factor": factor,
        "same_save": seeded,
        "load_warnings_per_run": before.get("load_warnings"),
        "logged_events_match": events_match,
        "days": len(before["daily_ms"]),
        "control": base,
        "candidate": alt,
        "time_saved_percent": round(delta / base["median_s"] * 100, 3),
        "control_spread_s": round(spread, 4),
        "clear_separation": len(controls) >= 3
        and alt["range_s"][1] < base["range_s"][0]
        and delta > spread
        and events_match is not False,
    }

    if "pressure" in before:
        load = before["pressure"]
        result["pressure"] = {
            "countries_at_war": len(load["save"]["countries_at_war"]),
            "same_20_at_save": load["same_20_at_save"],
            "at_war": load["save"]["at_war"],
            "world": load["save"]["world"],
        }
    if factor in RULE_FIELDS:
        field, keys = RULE_FIELDS[factor]
        result[field] = {k: before[field][k] for k in keys}
    if "median_cpu_s" in base:
        result["cpu_time_saved_percent"] = round(
            100 * (1 - alt["median_cpu_s"] / base["median_cpu_s"]), 3
        )
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", type=Path, nargs="+", required=True)
    parser.add_argument("--candidate", type=Path, nargs="+", required=True)
    parser.add_argument("--factor", choices=["icons", "threads", *RULE_FIELDS], default="icons")
    args = parser.parse_args()
    try:
        print(
            json.dumps(
                compare(
                    list(map(read_report, args.control)),
                    list(map(read_report, args.candidate)),
                    args.factor,
                ),
                indent=2,
            )
        )
    except (ValueError, TypeError, KeyError, AttributeError, OSError) as exc:
        parser.error(str(exc))
