import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

import evidence
import install

ROOT = Path(__file__).resolve().parent


class Runtime(unittest.TestCase):
    def setUp(self):
        resources = tempfile.TemporaryDirectory()
        self.addCleanup(resources.cleanup)
        self.home = Path(resources.name)
        self.logs = self.home / "logs"
        self.logs.mkdir()
        self.mods = self.home / "mod"
        self.playset = self.home / "dlc_load.json"
        self.write_run(1, False)
        self.before = evidence.snapshot(self.home)

    def write_run(self, epoch, enabled):
        mods = ["mod/test.mod"]
        syslog = "[00:10:10][no_game_date]: Active Mod: test\n"
        if enabled:
            mods.append(evidence.MOD_REF)
            syslog += "[00:10:10][no_game_date]: Active Mod: HOI4 Mac Runtime\n"
        self.playset.write_text(json.dumps(dict(enabled_mods=mods, disabled_dlcs=[])))
        syslog = f"[00:10:10][no_game_date]: Active Mod Count: {len(mods)}\n" + syslog
        syslog += "[00:10:12][no_game_date]: Using multisampling: 2\n"
        (self.logs / "system.log").write_text(syslog)
        (self.logs / "setup.log").write_text("[00:10:55][no_game_date]: Startup time: 52010ms\n")
        (self.logs / "game.log").write_text("[00:10:45][no_game_date]: 4497 defines loaded\n")
        path = self.logs / "code_revisions.log"
        path.write_text("game_hash_long: 110aac85\n")
        os.utime(path, (epoch, epoch))

    def observe(self):
        return evidence.compare(self.before, evidence.snapshot(self.home))

    def test_selection_is_not_execution(self):
        self.write_run(2, True)
        checks = self.observe()
        self.assertTrue(checks["mod_loaded_in_new_run"])
        self.assertFalse(checks["ingame_script_ran"])
        self.assertFalse(checks["lua_assignment_reported"])
        game = self.logs / "game.log"
        game.write_text(
            "[[ Launching SINGLEPLAYER-game ]]\n"
            "[08:18:25][2020.01.08.01]: MAC_RUNTIME_V2 map_start\n"
        )
        self.assertTrue(self.observe()["ingame_script_ran"])
        self.assertFalse(self.observe()["lua_assignment_reported"])
        with game.open("a") as f:
            f.write("[08:18:35][no_game_date]: MAC_RUNTIME_V2 icon_budget=6\n")
        self.assertTrue(self.observe()["lua_assignment_reported"])
        (self.logs / "error.log").write_text("common/defines/zz_mac_runtime.lua:1 runtime error")
        self.assertFalse(self.observe()["lua_assignment_reported"])

    def test_runtime_gate(self):
        baseline = self.home / "before.json"
        baseline.write_text(json.dumps({"observations": self.before}))
        command = [
            sys.executable,
            "-B",
            ROOT / "evidence.py",
            "--home",
            self.home,
            "--require",
            "runtime",
            "--baseline",
            baseline,
        ]

        def verify(expected):
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, expected, result.stderr)
            self.assertEqual(json.loads(result.stdout)["runtime_evidence_complete"], expected == 0)

        verify(1)
        self.write_run(2, True)
        game = self.logs / "game.log"
        entry = "[[ Launching SINGLEPLAYER-game ]]\n[00:11:54][2020.01.01.01]: MAC_RUNTIME_V2 map_start\n"
        game.write_text(entry + "MAC_RUNTIME_V2 icon_budget=60\n")
        self.assertTrue(self.observe()["ingame_script_ran"])
        verify(1)
        game.write_text("MAC_RUNTIME_V2 icon_budget=6\n" + entry)
        verify(0)
        game.write_text(game.read_text() + "[[ Launching SINGLEPLAYER-game ]]\n")
        verify(1)

    def test_incomplete_list_and_replacement_order(self):
        self.write_run(2, True)
        launch = "[[ Launching SINGLEPLAYER-game ]]\n"
        (self.logs / "game.log").write_text(
            "MAC_RUNTIME_V2 icon_budget=6\n"
            + launch
            + "[00:11:54][2020.01.01.01]: MAC_RUNTIME_V2 map_start\n"
        )
        playset = json.loads(self.playset.read_text())
        playset["enabled_mods"].reverse()
        self.playset.write_text(json.dumps(playset))
        self.assertTrue(self.observe()["mod_loaded_in_new_run"])
        self.assertFalse(self.observe()["runtime_evidence_complete"])
        system = self.logs / "system.log"
        system.write_text(system.read_text().replace("Mod Count: 2", "Mod Count: 3"))
        self.assertFalse(self.observe()["mod_loaded_in_new_run"])

    def test_bound_capture_and_probe_cost(self):
        script = (ROOT / "mod/mac_runtime/common/on_actions/zz_mac_runtime.txt").read_text()
        self.assertNotIn("on_weekly", script)
        self.assertNotIn("on_daily", script)
        self.assertEqual(script.count(f'log = "{evidence.MARKER} map_start"'), 1)
        self.write_run(2, True)
        game = self.logs / "game.log"
        entry = f"[00:11:54][2020.01.01.01]: {evidence.MARKER} map_start\n"
        game.write_text("[[ Launching SINGLEPLAYER-game ]]\n" + entry)
        path = self.home / "runtime-observation.json"

        def capture(epoch):
            path.write_text(
                json.dumps(dict(run_id=epoch * 10**9, line=f"{evidence.MARKER} icon_budget=6"))
            )

        capture(1)
        self.assertFalse(self.observe()["runtime_evidence_complete"])
        capture(2)
        self.assertTrue(self.observe()["runtime_evidence_complete"])
        game.write_text(game.read_text() + entry)
        self.assertFalse(self.observe()["runtime_evidence_complete"])

    def test_mixed_or_stale_logs(self):
        self.write_run(1, True)
        self.assertFalse(self.observe()["mod_loaded_in_new_run"])
        self.write_run(2, True)
        os.utime(self.logs / "game.log", (1, 1))
        self.assertFalse(self.observe()["mod_loaded_in_new_run"])
        self.write_run(3, True)
        self.playset.write_text("{}")
        self.assertFalse(self.observe()["mod_loaded_in_new_run"])

    def test_changed_playset_and_build(self):
        self.write_run(3, True)
        self.playset.write_text(json.dumps(dict(enabled_mods=[evidence.MOD_REF], disabled_dlcs=[])))
        self.assertFalse(self.observe()["checks"]["same_order"])
        self.assertFalse(self.observe()["mod_loaded_in_new_run"])
        self.write_run(4, True)
        (self.logs / "code_revisions.log").write_text("game_hash_long: aabbcc\n")
        self.assertFalse(self.observe()["checks"]["same_build"])

    def test_reversible_install(self):
        baseline = self.playset.read_bytes()
        install.apply(self.mods)
        self.assertTrue(install.installed(self.mods))
        self.assertEqual(install.apply(self.mods), "already installed")
        self.assertEqual(self.playset.read_bytes(), baseline)
        self.assertEqual(install.remove(self.mods), "removed")
        self.assertFalse(install.installed(self.mods))
        self.assertEqual(self.playset.read_bytes(), baseline)

    def test_refuse_user_edits(self):
        install.apply(self.mods)
        extra = self.mods / "mac_runtime" / "personal.txt"
        extra.write_text("user data")
        for action in [install.apply, install.remove]:
            with self.assertRaises(ValueError):
                action(self.mods)
            self.assertEqual(extra.read_text(), "user data")

    def test_graphics_cap(self):
        lua = shutil.which("lua") or shutil.which("texlua")
        if not lua:
            self.skipTest("no Lua interpreter")
        script = ROOT / "mod/mac_runtime/common/defines/zz_mac_runtime.lua"
        check = self.home / "fixture.lua"
        check.write_text(
            r"""
local count = 0
print = function(m)
    assert(m == "MAC_RUNTIME_V2 icon_budget=6")
    count = count + 1
end
NDefines = { NGame = { EVENT_PROCESS_OFFSET = 40 } }
for _, baseline in ipairs({0, 4, 6, 10, 20}) do
    NDefines_Graphics = { NGraphics = { MAPICON_GROUP_PASSES = baseline } }
    dofile(arg[1])
    assert(NDefines_Graphics.NGraphics.MAPICON_GROUP_PASSES == math.min(baseline, 6))
    dofile(arg[1])
end
assert(count == 2)
NDefines_Graphics = nil
dofile(arg[1])
assert(NDefines.NGame.EVENT_PROCESS_OFFSET == 40)
print = nil
NDefines_Graphics = { NGraphics = { MAPICON_GROUP_PASSES = 10 } }
dofile(arg[1])
assert(NDefines_Graphics.NGraphics.MAPICON_GROUP_PASSES == 6)
"""
        )
        subprocess.run([lua, check, script], cwd=self.home, check=True)


if __name__ == "__main__":
    unittest.main()
