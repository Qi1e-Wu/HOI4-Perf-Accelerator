import json
from pathlib import Path
from unittest.mock import patch
import unittest

import steam_profile
import test_rule_mod


class SteamProfile(unittest.TestCase):
    def setUp(self):
        self.fixture = test_rule_mod.LocalRules()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.home = self.fixture.home
        self.root = self.fixture.root
        self.dest = self.home.parent / "separate"

    def test_forbidden_or_linked_destinations(self):
        game = self.home.parent / "game"
        game.mkdir()
        self.dest.symlink_to(self.home.parent / "missing")
        for dest in (self.home / "sub", self.root / "local", game / "local", self.dest):
            with self.subTest(dest=dest), self.assertRaises(ValueError):
                steam_profile.prepare(self.home, dest, __file__, self.root, game)
        self.assertFalse(self.dest.exists())

    def test_unknown_selection_is_not_copied(self):
        manifest = self.fixture.manifest
        for data in (
            {"enabled_mods": [], "disabled_dlcs": [], "another": True},
            {"enabled_mods": ["../../example"], "disabled_dlcs": []},
            {"enabled_mods": self.fixture.mods, "disabled_dlcs": "bad"},
        ):
            manifest.write_text(json.dumps(data))
            with self.assertRaises(ValueError):
                steam_profile.prepare(self.home, self.dest, __file__, self.root)
            self.assertFalse(self.dest.exists())

    def test_playset_change_during_generation(self):
        def changing(*_, **kwargs):
            self.fixture.choose(self.fixture.mods[:1])
            return "test", {}, b"test"

        with patch("rule_mod.render", side_effect=changing):
            with self.assertRaisesRegex(ValueError, "changed"):
                steam_profile.prepare(self.home, self.dest, Path(__file__), self.root)
        self.assertFalse(self.dest.exists())
