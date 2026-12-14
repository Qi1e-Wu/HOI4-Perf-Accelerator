import json
from pathlib import Path
import tempfile
import unittest

import compare
import replay
from test_compare import session


class Replay(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.source = root / "seed"
        self.dest = root / "test"
        self.dest.mkdir()
        (self.source / replay.SAVE.parent).mkdir(parents=True)
        (self.source / replay.SAVE).write_bytes(b"controlled fixture")
        (self.source / replay.CONTINUE).write_text(
            json.dumps(
                {"filename": "autosave.hoi4", "title": "test 2020.2.1.2", "is_remote": False}
            )
        )
        data = session(1, False, 1000)
        data["seed"] = replay.seed_info(self.source)
        (self.source / "report.json").write_text(json.dumps(data))
        (self.dest / "dlc_load.json").write_text(
            json.dumps(dict(enabled_mods=data["observations"]["mod_order"], disabled_dlcs=[]))
        )

    def test_validate_copy_and_date(self):
        info = replay.copy_seed(self.source, self.dest, "clock")
        self.assertEqual(info["start"], [2020, 2, 1, 2])
        logs = self.dest / "logs"
        logs.mkdir()
        log = logs / "game.log"
        log.write_text(
            "[[ Launching SINGLEPLAYER-game ]]\nStart-date: 2020.2.1.2\n[11:01:01][2020.02.01.02]: event A\n"
        )
        (logs / "error.log").write_text("an error in save games/autosave.hoi4\n")
        result = replay.load_result(self.dest, info, "aaa")
        self.assertEqual(result["load_warnings"], 1)
        self.assertEqual(result["logged_events"], 1)
        with self.assertRaises(ValueError):
            replay.load_result(self.dest, info, "bbb")
        log.write_text("Start-date: 2020.1.1.1\n")
        with self.assertRaises(ValueError):
            replay.load_result(self.dest, info, "aaa")
        (self.dest / replay.SAVE).write_bytes(b"changed")
        self.assertEqual(replay.seed_info(self.source)["sha256"], info["sha256"])

    def test_invalid_seed(self):
        with self.assertRaises(ValueError):
            replay.copy_seed(self.source, self.dest, "different meter")
        (self.source / replay.SAVE).write_bytes(b"changed")
        with self.assertRaises(ValueError):
            replay.copy_seed(self.source, self.dest, "clock")
        (self.source / replay.CONTINUE).write_text(
            json.dumps({"filename": "../other", "is_remote": False})
        )
        with self.assertRaises(ValueError):
            replay.seed_info(self.source)
        self.assertFalse((self.dest / replay.SAVE).exists())

    def test_no_mixed_trials(self):
        a = session(1, False, 1000)
        b = session(2, False, 900)
        b["requested_threads"] = 10
        a.update(
            save_sha256="x",
            start=[2020, 2, 1, 2],
            warnings_sha256="e",
            load_warnings=0,
            logged_events=1,
            events_sha256="match",
        )
        with self.assertRaises(ValueError):
            compare.compare([a], [b], "threads")
        b.update(
            save_sha256="x",
            start=[2020, 2, 1, 2],
            warnings_sha256="e",
            load_warnings=0,
            logged_events=1,
            events_sha256="different",
        )
        self.assertFalse(compare.compare([a], [b], "threads")["logged_events_match"])
        b["events_sha256"] = "match"
        self.assertTrue(compare.compare([a], [b], "threads")["logged_events_match"])
        b["load_warnings"] = 1
        with self.assertRaises(ValueError):
            compare.compare([a], [b], "threads")
