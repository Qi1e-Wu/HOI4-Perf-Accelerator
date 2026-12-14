import json
from pathlib import Path
import tempfile
import unittest

import compare
import evidence
import trial


def session(id, icons, elapsed):
    names = ["Mac Trial Clock"]
    mods = [trial.METER]
    if icons:
        names.append(evidence.MOD_NAME)
        mods.append(evidence.MOD_REF)
    return dict(
        observations=dict(
            run_id=id,
            logs_current=True,
            startup_ms=50000,
            game_hash="aaa",
            active_mods=names,
            mod_order=mods,
            disabled_dlcs=[],
            complete_mod_list=True,
            selected=icons,
            loaded=icons,
            related_errors=[],
            game_started=True,
            multisampling=2,
            lua_assignment_logged=False,
            lua_assignment_captured=icons,
            map_start_logged=icons,
        ),
        status="complete",
        exit_code=0,
        isolated=True,
        requested_threads=None,
        meter_sha256="clock",
        settings_sha256="same",
        daily_ms=[elapsed],
        dates=[["2020-02-28", 8], ["2020-03-01", 8]],
    )


class Results(unittest.TestCase):
    def test_comparison(self):
        a = [session(i, False, t) for i, t in [(1, 1000), (4, 1050), (5, 950)]]
        b = [session(i, True, t) for i, t in [(2, 700), (3, 720), (6, 680)]]
        self.assertFalse(compare.compare(a[:1], b[:1])["clear_separation"])
        result = compare.compare(a, b)
        self.assertEqual(result["time_saved_percent"], 30)
        self.assertTrue(result["clear_separation"])
        b[-1]["daily_ms"] = [1030]
        self.assertFalse(compare.compare(a, b)["clear_separation"])

    def test_changed_run(self):
        a = session(1, False, 1000)
        for key, value in [
            ("game_hash", "bbb"),
            ("active_mods", ["another"]),
            ("mod_order", [evidence.MOD_REF, trial.METER]),
            ("run_id", 1),
            ("lua_assignment_captured", False),
            ("map_start_logged", False),
        ]:
            b = session(2, True, 700)
            b["observations"][key] = value
            with self.assertRaises(ValueError):
                compare.compare([a], [b])
        for key, value in [("requested_threads", 8), ("settings_sha256", "new"), ("dates", [])]:
            b = session(2, True, 800)
            b[key] = value
            with self.assertRaises(ValueError):
                compare.compare([a], [b])
        other = session(2, False, 700)
        other["requested_threads"] = 10
        self.assertEqual(compare.compare([a], [other], "threads")["time_saved_percent"], 30)

    def test_reject_corrupt_runs(self):
        with tempfile.TemporaryDirectory() as temp:
            file = Path(temp) / "report.json"
            control = session(1, False, 1000)
            file.write_text(json.dumps(control))
            self.assertEqual(compare.read_report(file), control)
            for key, value in [
                ("daily_ms", [-1]),
                ("daily_ms", [float("nan")]),
                ("isolated", False),
                ("status", "timeout"),
                ("dates", [["2020-02-28", 8], ["2020-03-02", 8]]),
            ]:
                file.write_text(json.dumps({**control, key: value}))
                with self.assertRaises(ValueError):
                    compare.read_report(file)


if __name__ == "__main__":
    unittest.main()
