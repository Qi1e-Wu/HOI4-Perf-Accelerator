import tempfile
import unittest
from pathlib import Path

import ai_overlay as layers
import compare
from test_compare import session
from test_eligibility import strategy


class Overlay(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        base = Path(temp.name)
        self.user = base / "profile"
        self.root = base / "Workshop"
        self.folder = self.user / "mod/mac_test_clock/common"
        self.folder.mkdir(parents=True)
        self.logs = self.user / "logs"
        self.logs.mkdir()
        self.setup = self.logs / "setup.log"
        self.setup.write_text("AI strategies loaded 'common/ai_strategy/test.txt' #1\n")
        (self.logs / "error.log").write_text("[17:22]: common/ai_strategy/other.txt: issue\n")
        self.mods = []
        for name in [layers.TFR, "2"]:
            mod = self.root / name
            (mod / layers.FOLDER).mkdir(parents=True)
            (mod / layers.FOLDER / "test.txt").write_bytes(
                strategy(b"tag = AAA" if name == layers.TFR else b"tag = BBB")
            )
            desc = f"mod/ugc_{name}.mod"
            self.mods.append(desc)
            text = 'replace_path="common/ai_strategy"\n' if name == layers.TFR else ""
            (self.user / desc).write_text(text + f'path="{mod}"\n')
        tags = self.root / layers.TFR / layers.TAGS
        tags.mkdir()
        (tags / "tags.txt").write_bytes(b'AAA = "countries/A.txt"\nBBB = "countries/B.txt"\n')
        self.src = self.root / "2" / layers.FOLDER / "test.txt"
        self.out = self.folder / "ai_strategy/test.txt"

    def stage(self, mode):
        return layers.prepare(self.user, self.mods, mode, self.root)

    def check(self, info):
        return layers.verify(self.user, self.mods, info, self.root)

    def test_latest_source_without_editing_workshop(self):
        raw = self.src.read_bytes()
        info = self.stage("indexed")
        self.assertIn(b"allowed = { tag = BBB }", self.out.read_bytes())
        self.assertNotIn(b"AAA", self.out.read_bytes())
        self.assertEqual(raw, self.src.read_bytes())
        self.assertEqual(self.check(info)["warnings"], 1)
        with self.assertRaises(FileExistsError):
            self.stage("control")
        self.src.write_bytes(raw + b" # updated")
        with self.assertRaises(ValueError):
            self.check(info)
        self.src.write_bytes(raw)
        self.out.write_bytes(raw)
        with self.assertRaises(ValueError):
            self.check(info)

    def test_control_uses_matching_overlay_and_validates_loads(self):
        info = self.stage("control")
        self.assertEqual(self.out.read_bytes(), self.src.read_bytes())
        self.assertEqual(self.check(info)["rules"], 1)
        for setup in [
            "",
            "AI strategies loaded 'common/ai_strategy/invalid.txt' #1",
            self.setup.read_text() * 2,
        ]:
            self.setup.write_text(setup)
            with self.assertRaises(ValueError):
                self.check(info)

    def test_invalid_inputs(self):
        for mods in ([], self.mods[::-1], self.mods * 2, [self.mods[0], "mod/../fake.mod"]):
            with self.assertRaises(ValueError):
                layers.build(self.user, mods, "control", self.root)
        desc = self.user / self.mods[1]
        old = desc.read_text()
        for extra in ['replace_path="common/ai_strategy"\n', 'path="/wrong"\n']:
            desc.write_text(old + extra)
            with self.assertRaises(ValueError):
                self.stage("indexed")
        desc.write_text(old)
        self.src.write_bytes(b" " * (layers.LIMIT + 1))
        with self.assertRaises(ValueError):
            self.stage("indexed")
        self.src.unlink()
        self.src.symlink_to(desc)
        with self.assertRaises(ValueError):
            self.stage("indexed")
        self.assertFalse(self.out.exists())

    def test_replay_comparison(self):
        a, b = session(1, False, 1000), session(2, False, 900)
        for r in [a, b]:
            r.update(
                daily_cpu_ms=[3000],
                sampled_footprint_bytes=[1024, 1030],
                save_sha256="save",
                start=[2020, 2, 1, 2],
                warnings_sha256="w",
                load_warnings=2,
                events_sha256="abc",
                logged_events=5,
            )
        a["ai_filter"] = self.check(self.stage("control"))
        b["ai_filter"] = dict(a["ai_filter"], mode="indexed", layer_bytes=500)
        self.assertEqual(compare.compare([a], [b], "ai")["time_saved_percent"], 10)
        with self.assertRaises(ValueError):
            compare.compare([a], [b], "threads")
        for field, value in [
            ("warnings_sha256", "d" * 64),
            ("mode", "control"),
            ("files", 3),
            ("rules", 7),
            ("loaded_sha256", "e" * 64),
            ("source_sha256", "e" * 64),
            ("layer_bytes", 5),
        ]:
            broken = dict(b, ai_filter=dict(b["ai_filter"], **{field: value}))
            with self.assertRaises(ValueError):
                compare.compare([a], [broken], "ai")
