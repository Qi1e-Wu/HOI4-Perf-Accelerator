"""Recheck a stored state diagnostic offline without editing or timing a replay."""

import argparse
import hashlib
import json
from pathlib import Path

import evidence
import replay
import state_overlay
import trial


def review(profile, seed, root=state_overlay.DEFAULT_ROOT):
    prior = json.loads((profile / "report.json").read_text())
    source = json.loads((seed / "report.json").read_text())
    observed = evidence.snapshot(profile)
    init = replay.seed_info(seed)
    order = observed["mod_order"]
    meter = hashlib.sha256(trial.CLOCK + trial.DAILY).hexdigest()
    if (
        source.get("seed") != init
        or source["status"] != "complete"
        or source["exit_code"] != 0
        or not source["isolated"]
        or source["meter_sha256"] != meter
        or prior["meter_sha256"] != meter
        or prior["status"] not in ("complete", "validation failed")
        or prior["exit_code"] != 0
        or not prior["isolated"]
        or observed != prior["observations"]
        or not observed["logs_current"]
        or not observed["complete_mod_list"]
        or not observed["game_started"]
        or not observed["startup_ms"]
        or not order
        or order[-1] != trial.METER
        or any(
            observed[key] != source["observations"][key]
            for key in ("mod_order", "disabled_dlcs", "game_hash")
        )
        or init["start"][:3] != [2020, 2, 1]
    ):
        raise ValueError("incomplete run or changed seed, playset, logs or game")
    folder = profile / "mod/mac_test_clock/common"
    if (folder / "defines/zz_test_clock.lua").read_bytes() != trial.CLOCK or (
        folder / "on_actions/zz_test_clock.txt"
    ).read_bytes() != trial.DAILY:
        raise ValueError("the diagnostic clock changed")
    log = (profile / "logs/game.log").read_bytes()
    dates = [[str(day), hour] for day, hour in trial.ticks(log)]
    if (
        dates != prior["dates"]
        or not 5 <= len(dates) <= 8
        or any(
            day != f"2020-02-{i:02d}" or hour != dates[0][1]
            for i, (day, hour) in enumerate(dates, 1)
        )
    ):
        raise ValueError("unexpected diagnostic date range")
    replay.load_result(profile, dict(init, game_hash=observed["game_hash"]), observed["game_hash"])
    _, current = state_overlay.build(profile, order[:-1], "probe", root)
    data = state_overlay.verify(profile, order[:-1], current, root)
    if "state_index" in prior and prior["state_index"] != data:
        raise ValueError("diagnostic summary changed")
    return dict(
        original_status=prior["status"],
        offline_review=True,
        timing_eligible=False,
        original_report_sha256=replay.digest(profile / "report.json"),
        log_sha256=hashlib.sha256(log).hexdigest(),
        state_index=data,
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--seed", type=Path, required=True)
    args = parser.parse_args()
    try:
        print(json.dumps(review(args.profile, args.seed), indent=2))
    except (OSError, ValueError, TypeError, KeyError) as e:
        parser.error(str(e))
