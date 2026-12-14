import io
import json
import tempfile
import unittest
from pathlib import Path

import evidence
import trial


class Trial(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.source = self.root / "real"
        (self.source / "mod").mkdir(parents=True)
        (self.source / "mod/ugc_123.mod").write_text('name="fixture"')
        (self.source / "settings.txt").write_text(
            """
size={ x=1728 y=1117 }
fullScreen=no
borderless=yes
master_volume=80
autosave="HALFYEAR"
save_career_to_cloud=yes
autosave_tocloud=no
telemetry_enabled=yes
use_ingame_browser=yes
multi_sampling=2
max_refresh_rate=75
"""
        )
        self.manifest = self.source / "dlc_load.json"
        self.manifest.write_text(
            json.dumps(dict(enabled_mods=["mod/ugc_123.mod"], disabled_dlcs=[]))
        )
        (self.source / "save games").mkdir()
        (self.source / "save games/real.hoi4").write_text("do not import")

    def test_separate_profiles(self):
        state = trial.original_files(self.source)
        base = self.root / "base"
        mod = self.root / "mod"
        trial.prepare(self.source, base, icons=False, meter=True)
        trial.prepare(self.source, mod, icons=True, meter=True)
        self.assertEqual((base / "settings.txt").read_bytes(), (mod / "settings.txt").read_bytes())
        for d in [base, mod]:
            self.assertFalse((d / "save games").exists())
            self.assertEqual(
                (d / "mod/mac_test_clock/common/defines/zz_test_clock.lua").read_bytes(),
                trial.CLOCK,
            )
            self.assertNotIn("on_daily =", trial.DAILY.decode())
            self.assertIn("on_daily_USA", trial.DAILY.decode())
        self.assertEqual(evidence.snapshot(base)["mod_order"], ["mod/ugc_123.mod", trial.METER])
        self.assertEqual(
            evidence.snapshot(mod)["mod_order"], ["mod/ugc_123.mod", trial.METER, evidence.MOD_REF]
        )
        self.assertEqual(trial.original_files(self.source), state)
        self.assertFalse((self.source / "mod/mac_runtime").exists())
        smoke = self.root / "smoke"
        trial.prepare(self.source, smoke, icons=True, meter=False)
        self.assertFalse((smoke / trial.METER).exists())
        self.assertFalse((smoke / "mod/mac_test_clock").exists())

    def test_invalid_or_used_profile(self):
        with self.assertRaises(ValueError):
            trial.prepare(self.source, self.source, icons=True, meter=True)
        for text in ["mod/../personal.mod", "mod/ugc_123.mod/../../personal.mod", "other.mod"]:
            self.manifest.write_text(json.dumps(dict(enabled_mods=[text], disabled_dlcs=[])))
            with self.assertRaises(ValueError):
                trial.prepare(self.source, self.root / "test", icons=True, meter=True)
            self.assertFalse((self.root / "test").exists())

    def test_readback(self):
        (self.source / "logs").mkdir()
        flag = self.source / "logs/code_revisions.log"
        flag.write_text("new build")
        run = evidence.modified(flag)
        marker = trial.READBACK.encode()
        for data in [b"unrelated " + marker, marker + b"0", marker + b"\n" + marker]:
            trial.record_capture(self.source, io.BytesIO(data))
            self.assertFalse(evidence.captured_assignment(self.source, run))
        trial.record_capture(self.source, io.BytesIO(b"PRIVATE\n" + marker + b"\r\n"))
        self.assertNotIn("PRIVATE", (self.source / "runtime-observation.json").read_text())
        self.assertTrue(evidence.captured_assignment(self.source, run))
        self.assertFalse(evidence.captured_assignment(self.source, run + 1))

    def test_days(self):
        samples = (
            b"[21:28:59][2020.02.28.08]: MAC_TEST_V1 day\r\n"
            b"[21:29:01][2020.03.01.08]: MAC_TEST_V1 day\n"
        )
        observed = trial.ticks(samples)
        self.assertEqual(len(observed), 2)
        self.assertEqual(trial.game_day(observed[1][0]) - trial.game_day(observed[0][0]), 1)
        self.assertEqual(observed[1][1], 8)
        self.assertEqual(
            trial.game_day(trial.date(2021, 1, 1)) - trial.game_day(trial.date(2020, 12, 31)), 1
        )
        with self.assertRaises(ValueError):
            trial.game_day(trial.date(2020, 2, 29))


if __name__ == "__main__":
    unittest.main()
