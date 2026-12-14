import hashlib
import json
import os
import tempfile
from pathlib import Path
import unittest

from ai_overlay import TFR
import compare
import evidence
import replay
import review_states
import trial
import pdx_rules
import state_overlay as layer
import state_probe
from test_compare import session
from test_state_index import SELECTORS, decision, trigger


def records(size=1):
    prefix = b"[01:02:03][2020.02.02.08]: "
    markers = [
        b"MAC_REGION %s %d %s %d" % (tag, i, mode, int(tag == b"USA"))
        for tag in (b"USA", b"JAP")
        for i in range(size)
        for mode in (b"original", b"indexed")
    ]
    markers.extend([b"MAC_TARGET original enter"] * 3)
    markers.extend(
        [
            b"MAC_TARGET original hit",
            b"MAC_TARGET indexed enter",
            b"MAC_TARGET indexed hit",
            b"MAC_TARGET original enter",
            b"MAC_TARGET original hit",
        ]
    )
    day = b"".join(prefix + line + b"\r\n" for line in markers)
    return b"".join(day.replace(b".02.02.", b".02.%02d." % n) for n in range(1, 4))


class MapLayer(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.home = self.base / "home"
        self.root = self.base / "workshop"
        self.tfr = self.root / TFR
        self.mod = self.home / "mod/mac_test_clock"
        (self.mod / "common/on_actions").mkdir(parents=True)
        self.mods = [f"mod/ugc_{TFR}.mod", "mod/ugc_2.mod"]
        (self.root / "2").mkdir(parents=True)
        for folder in layer.FOLDERS:
            (self.tfr / folder).mkdir(parents=True)
        (self.home / self.mods[0]).write_text(
            "".join(f'replace_path="{n}"\n' for n in layer.FOLDERS) + f'path="{self.tfr}"\n'
        )
        (self.home / self.mods[1]).write_text(f'path="{self.root}/2"\n')
        for i in (2, 4, 7):
            (self.tfr / layer.STATES / f"{i}-area.txt").write_bytes(b"state = { id = %d }" % i)
        (self.tfr / layer.DECISION).write_bytes(decision())
        (self.tfr / layer.TRIGGER).write_bytes(SELECTORS + trigger())
        self.logs = self.home / "logs"
        self.logs.mkdir()
        (self.logs / "setup.log").write_text(f"Decisions loaded '{layer.DECISION}' decisions #1\n")
        (self.logs / "error.log").write_text(f"[1]: generic message in {layer.DECISION}\n")
        (self.logs / "game.log").write_bytes(records())

    def stage(self, mode):
        return layer.prepare(self.home, self.mods, mode, self.root)

    def check(self, info):
        return layer.verify(self.home, self.mods, info, self.root)

    def test_only_byte_preserving_control_and_two_indexed_files(self):
        a, one = layer.build(self.home, self.mods, "control", self.root)
        self.assertEqual(set(a), {layer.TRIGGER, layer.DECISION})
        self.assertEqual(a[layer.DECISION], decision())
        self.assertEqual(a[layer.TRIGGER], SELECTORS + trigger())
        b = self.stage("indexed")
        self.assertEqual(b["source_sha256"], one["source_sha256"])
        self.assertNotEqual(b["control_sha256"], b["indexed_sha256"])
        self.assertIn(b"targets = { 7 }", (self.mod / layer.DECISION).read_bytes())
        self.assertNotIn(b"all_state", (self.mod / layer.TRIGGER).read_bytes())
        self.assertEqual(self.check(b)["warnings"], 1)
        with self.assertRaises(FileExistsError):
            self.stage("control")
        (self.tfr / layer.TRIGGER).write_bytes(SELECTORS + trigger() + b" # edited")
        with self.assertRaises(ValueError):
            self.check(b)
        (self.tfr / layer.TRIGGER).write_bytes(SELECTORS + trigger())
        (self.mod / layer.TRIGGER).write_bytes(b"newer")
        with self.assertRaises(ValueError):
            self.check(b)

    def test_conflicts_and_duplicate_ids_fail_closed(self):
        for i, (name, data) in enumerate(
            [
                (layer.TRIGGER, b"other = {}"),
                (layer.TRIGGERS + "/alias.txt", b"USA_is_x_state = { other = yes }"),
                (layer.STATES + "/new.txt", b"state = { id = 4 }"),
                (layer.DECISIONS + "/more.txt", b"USB_test = {}"),
            ]
        ):
            other = self.root / "2" / name
            other.parent.mkdir(parents=True, exist_ok=True)
            other.write_bytes(data)
            with self.subTest(i=i), self.assertRaises(ValueError):
                self.stage("indexed")
            other.unlink()
        (self.tfr / layer.STATES / "bad.txt").write_bytes(b"state = { id = 2 }")
        with self.assertRaises(ValueError):
            self.stage("indexed")
        self.assertFalse((self.mod / layer.DECISION).exists())

    def test_probe_scripts_and_log_rejection(self):
        info = self.stage("probe")
        self.assertEqual(info["files"], 5)
        for file in self.mod.rglob("*.txt"):
            pdx_rules.parse(file.read_bytes(), decisions=True)
        result = self.check(info)["probe"]
        self.assertEqual(result["regions"], dict(pairs=6, positive=3, negative=3))
        self.assertEqual(result["targets"]["original"], 12)
        (self.logs / "error.log").write_text("Bad mac_check_state_category")
        with self.assertRaises(ValueError):
            self.check(info)
        good = records(4)
        for bad in (
            b"",
            good + good,
            good.replace(b"indexed 1", b"indexed 0", 1),
            good.replace(b"JAP", b"ITA"),
            good.replace(b" 0 original", b" 7 original"),
            good.replace(b"indexed hit", b"original hit"),
            good.replace(b"02.02", b"03.02"),
            good.replace(b"MAC_TARGET", b"other"),
        ):
            with self.assertRaises(ValueError):
                state_probe.count(bad, 4, 3, 3)

    def test_map_scan_and_late_entry_rechecks_are_separate(self):
        enter = b"original enter"
        matched = b"original hit"
        first = [enter, enter, matched, enter, enter]
        pair = [b"indexed enter", b"indexed hit", enter, matched]

        def rows(day, trace):
            return b"".join(
                b"[12:34:56][2020.02.%02d.18]: MAC_TARGET %s\r\n" % (day, mark) for mark in trace
            )

        full = rows(2, first + pair + pair)
        later = rows(5, pair)
        result = state_probe.targets(full + later, 4, 2)
        self.assertEqual(
            result,
            dict(
                checks=2,
                full_scans=1,
                matched_rechecks=3,
                original=7,
                indexed=3,
                original_hits=4,
                indexed_hits=3,
            ),
        )
        for bad in (
            later,
            full + rows(4, first + pair),
            rows(1, first),
            rows(2, pair),
            rows(2, first + pair[:-1]),
            rows(2, first + pair[2:]),
            rows(2, [enter, matched, enter, enter, enter] + pair),
            rows(2, first[:-1] + pair),
            rows(2, first + [enter] + pair),
            rows(2, first + [matched] + pair),
        ):
            with self.assertRaises(ValueError):
                state_probe.targets(bad, 4, 2)

    def test_review_never_rewrites_or_promotes_failed_reports(self):
        self.stage("probe")
        for kind, name, text in [
            ("defines", "zz_test_clock.lua", trial.CLOCK),
            ("on_actions", "zz_test_clock.txt", trial.DAILY),
        ]:
            directory = self.mod / "common" / kind
            directory.mkdir(exist_ok=True)
            (directory / name).write_bytes(text)
        seed = self.base / "seed"
        for folder in (seed, self.home):
            (folder / replay.SAVE.parent).mkdir(parents=True)
            (folder / replay.SAVE).write_bytes(b"validated")
        (seed / replay.CONTINUE).write_text(
            json.dumps(dict(filename="autosave.hoi4", title="test 2020.2.1.2", is_remote=False))
        )
        (self.home / "dlc_load.json").write_text(
            json.dumps(dict(enabled_mods=self.mods + [trial.METER], disabled_dlcs=[]))
        )
        (self.logs / "code_revisions.log").write_text("game_hash_long: abc\n")
        os.utime(self.logs / "code_revisions.log", (1, 1))
        (self.logs / "system.log").write_text(
            "Active Mod Count: 3\n"
            + "".join(f"[t][t]: Active Mod: {n}\n" for n in ("TFR", "Test", "Mac Trial Clock"))
        )
        with (self.logs / "setup.log").open("a") as stream:
            stream.write("Startup time: 55000ms\n")
        with (self.logs / "game.log").open("ab") as stream:
            stream.write(b"Launching SINGLEPLAYER-game\nStart-date: 2020.2.1.2\n")
            for i in range(1, 6):
                stream.write(b"[11:11:00][2020.02.%02d.08]: MAC_TEST_V1 day\n" % i)
        data = dict(
            status="complete",
            isolated=True,
            exit_code=0,
            observations=evidence.snapshot(self.home),
            meter_sha256=hashlib.sha256(trial.CLOCK + trial.DAILY).hexdigest(),
        )
        (seed / "report.json").write_text(json.dumps(dict(data, seed=replay.seed_info(seed))))
        before = json.dumps(
            dict(
                data,
                status="validation failed",
                dates=[[f"2020-02-{i:02d}", 8] for i in range(1, 6)],
            )
        )
        (self.home / "report.json").write_text(before)
        result = review_states.review(self.home, seed, self.root)
        self.assertFalse(result["timing_eligible"])
        self.assertEqual(result["original_status"], "validation failed")
        self.assertEqual((self.home / "report.json").read_text(), before)
        (self.home / replay.SAVE).write_bytes(b"changed")
        with self.assertRaises(ValueError):
            review_states.review(self.home, seed, self.root)

    def test_comparisons_reject_probes_and_changed_groups(self):
        info = self.check(self.stage("control"))
        a, b = session(1, False, 1000), session(2, False, 950)
        for r in (a, b):
            r.update(
                daily_cpu_ms=[2300],
                sampled_footprint_bytes=[11, 12],
                save_sha256="abc",
                start=[2020, 2, 1, 1],
                warnings_sha256="a",
                load_warnings=0,
                logged_events=1,
                events_sha256="1",
            )
        a["state_index"] = info
        b["state_index"] = dict(info, mode="indexed", layer_bytes=500)
        self.assertEqual(compare.compare([a], [b], "states")["state_index"]["states"], 3)
        for patch in (
            dict(mode="probe"),
            dict(probe={}),
            dict(warnings=2),
            dict(files=4),
            dict(triggers=2),
            dict(selected_states=10000),
            dict(source_sha256="e" * 64),
        ):
            with self.assertRaises(ValueError):
                compare.compare(
                    [a], [dict(b, state_index=dict(b["state_index"], **patch))], "states"
                )
        for factor in ("ai", "threads", "icons"):
            with self.assertRaises(ValueError):
                compare.compare([a], [b], factor)
