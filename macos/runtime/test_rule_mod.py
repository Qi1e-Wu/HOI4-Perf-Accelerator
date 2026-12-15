import json
import os
import subprocess
import unittest
from unittest.mock import patch

import rule_mod
import test_ai_overlay
import test_state_overlay
import test_trial
import trial


class LocalRules(unittest.TestCase):
    def setUp(self):
        self.prepare(test_state_overlay.MapLayer())

    def prepare(self, fixture):
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        self.home = fixture.home if hasattr(fixture, "home") else fixture.user
        self.root = fixture.root
        self.mods = fixture.mods
        self.manifest = self.home / "dlc_load.json"
        self.folder = self.home / "mod" / rule_mod.KEY
        self.external = self.home / rule_mod.REF
        self.choose(self.mods)

    def choose(self, mods):
        self.manifest.write_text(json.dumps(dict(enabled_mods=mods, disabled_dlcs=[])))

    def install(self, mode="states"):
        return rule_mod.install(self.home, mode, self.root)

    def status(self):
        return rule_mod.status(self.home, self.root)

    def test_refuse_wrong_compiler_results_before_installing(self):
        before = self.manifest.read_bytes()
        index = b"AND = { 2 = { is_fully_controlled_by = ROOT } }\n"
        target = b"targets = { 7 } \n"
        for code, output in ((0, b""), (0, index + target), (0, target * 3), (1, target)):
            result = subprocess.CompletedProcess([], code, stdout=output)
            with self.subTest(code=code, output=output), patch(
                "state_native.subprocess.run", return_value=result
            ) as run:
                with self.assertRaises(ValueError):
                    rule_mod.install(self.home, "states", self.root, compiler=__file__)
                run.assert_called_once()
                # Aliases must reach the compiler before their use, without
                # being replaced by an already flattened reference answer.
                self.assertEqual(
                    run.call_args.kwargs["input"].splitlines(),
                    [b"3 4", b"2 4 7", b"A 3 7 2 2", b"A 2 4 -1", b"T 1 -2", b"D 1 7"],
                )
        with patch("state_native.subprocess.run", side_effect=subprocess.TimeoutExpired([], 15)):
            with self.assertRaisesRegex(ValueError, "timed out"):
                rule_mod.install(self.home, "states", self.root, compiler=__file__)
        with self.assertRaises(ValueError):
            rule_mod.install(self.home, "ai", self.root, compiler=__file__)
        self.assertFalse(self.external.exists())
        self.assertFalse(self.folder.exists())
        self.assertEqual(self.manifest.read_bytes(), before)

    def test_selection_and_fresh_engine_evidence_are_different(self):
        for ref, label in zip(self.mods, ("base", "last")):
            path = self.home / ref
            path.write_text(f'name="{label}"\n' + path.read_text())
            os.utime(path, (1, 1))
        self.assertFalse(self.status()["installed"])
        old = self.manifest.read_bytes()
        name = self.install()
        self.assertEqual(name, self.install())
        self.assertEqual(self.manifest.read_bytes(), old)
        self.assertEqual(
            self.status(),
            dict(
                installed=True,
                selected_last=False,
                current=True,
                loaded_in_last_game=False,
                name=name,
                files=2,
            ),
        )
        self.assertFalse((self.folder / "common/on_actions").exists())
        self.assertFalse((self.folder / "common/defines").exists())
        self.assertFalse((self.folder / "history").exists())
        self.choose([*self.mods, rule_mod.REF])
        self.assertFalse(self.status()["loaded_in_last_game"])
        logs = self.home / "logs"
        (logs / "code_revisions.log").write_text("game_hash_long: abc\n")
        (logs / "game.log").write_text("Launching SINGLEPLAYER-game\n")
        (logs / "setup.log").write_text("Startup time: 1000ms\n")
        syslog = logs / "system.log"
        syslog.write_text(
            "Active Mod Count: 3\n"
            + "".join(f"[10][0]: Active Mod: {m}\n" for m in ("base", "last", name))
        )
        # Deterministic ordering even with coarse timestamp precision.
        for leaf in (self.external, self.manifest, *self.folder.rglob("*")):
            os.utime(leaf, (1, 1))
        self.assertTrue(self.status()["loaded_in_last_game"])
        original = syslog.read_text()
        syslog.write_text(original.replace("Mod: base", "Mod: unrelated"))
        self.assertFalse(self.status()["loaded_in_last_game"])
        syslog.write_text(original.replace("Mod: base", "Mod: last"))
        self.assertFalse(self.status()["loaded_in_last_game"])
        syslog.write_text(original.replace(name, "previous build"))
        self.assertFalse(self.status()["loaded_in_last_game"])
        syslog.write_text(original)
        later = (logs / "code_revisions.log").stat().st_mtime_ns + 1_000_000_000
        os.utime(self.home / self.mods[0], ns=(later, later))
        self.assertFalse(self.status()["loaded_in_last_game"])
        self.choose([rule_mod.REF, *self.mods])
        with self.assertRaises(ValueError):
            self.status()
        self.choose(self.mods)
        self.assertEqual(rule_mod.remove(self.home), "removed")
        self.assertFalse(self.external.exists())
        self.assertFalse(self.folder.exists())

    def test_ai_files_are_reproducible_and_updates_fail_closed(self):
        self.prepare(test_ai_overlay.Overlay())
        self.install("ai")
        self.assertEqual(self.status()["files"], 1)
        self.assertTrue(self.status()["current"])
        path = self.root / "2/common/ai_strategy/test.txt"
        path.write_bytes(path.read_bytes() + b" # new revision")
        self.assertFalse(self.status()["current"])
        with self.assertRaises(ValueError):
            self.install("ai")
        self.assertEqual(rule_mod.remove(self.home), "removed")
        self.assertTrue(path.exists())

    def test_modified_or_foreign_content_is_not_removed(self):
        self.install()
        path = self.folder / rule_mod.state_overlay.TRIGGER
        path.write_bytes(b"user change")
        for action in (rule_mod.inspect, rule_mod.remove):
            with self.assertRaises(ValueError):
                action(self.home)
        self.assertEqual(path.read_bytes(), b"user change")
        with self.assertRaises(ValueError):
            self.install()
        self.assertTrue(self.external.exists())

    def test_selected_rule_package_does_not_leak_into_a_control(self):
        self.install()
        fixture = test_trial.Trial()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        (self.home / "settings.txt").write_bytes((fixture.source / "settings.txt").read_bytes())
        self.choose([*self.mods, rule_mod.REF])
        dest = self.home.parent / "control"
        trial.prepare(self.home, dest, icons=False, meter=True)
        order = json.loads((dest / "dlc_load.json").read_text())["enabled_mods"]
        self.assertEqual(order, self.mods + [trial.METER])
        self.assertFalse((dest / rule_mod.REF).exists())
        self.assertTrue(self.external.exists())

    def test_no_unsafe_mode_or_partial_install(self):
        for mode in ("probe", "control", "combined", ""):
            with self.assertRaises(ValueError):
                self.install(mode)
        with patch("rule_mod.os.link", side_effect=FileExistsError):
            with self.assertRaises(FileExistsError):
                self.install()
        self.assertFalse(self.external.exists())
        self.assertFalse(self.folder.exists())
        self.folder.symlink_to(self.root)
        with self.assertRaises(ValueError):
            self.install()
        with self.assertRaises(ValueError):
            rule_mod.remove(self.home)
        self.assertTrue(self.root.is_dir())
