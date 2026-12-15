"""Differential tests for the finite-set compiler, with no game installed."""

from pathlib import Path
import random
import json
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "runtime"))
import rule_mod
import steam_profile
import test_rule_mod

COMPILER = sys.argv.pop(1)


def compile_program(data):
    return subprocess.run(
        [COMPILER], input=data.encode("ascii"), capture_output=True, timeout=10, check=False
    )


class StateCompiler(unittest.TestCase):
    def test_words_aliases_and_order(self):
        rng = random.Random(619)
        for count in (1, 63, 64, 65, 255, 512):
            states = sorted(rng.sample(range(1, 100000), count))
            rows = [f"D 1 {states[0]}"]
            expected = [f"targets = {{ {states[0]} }} "]
            aliases = {}
            for _ in range(96):
                terms = rng.choices(states + list(aliases), k=32)
                members = set()
                for term in terms:
                    if term > 0:
                        members.add(term)
                    else:
                        members.update(aliases[term])
                body = " ".join(str(t) for t in terms)
                rows.append(f"A {len(terms)} {body}")
                aliases[-len(rows)] = members
                rows.append(f"T 2 {-len(rows)} {terms[0]}")
                tests = " ".join(
                    f"{i} = {{ is_fully_controlled_by = ROOT }}" for i in sorted(members)
                )
                expected.append(f"AND = {{ {tests} }}")
            result = compile_program(
                f"{count} {len(rows)}\n" + " ".join(map(str, states)) + "\n" + "\n".join(rows)
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.decode("ascii").splitlines(), expected)

    def test_script_package_with_real_compiler(self):
        fixture = test_rule_mod.LocalRules()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        before = fixture.manifest.read_bytes()
        source = (fixture.home, "states", fixture.root)
        self.assertEqual(rule_mod.render(*source, compiler=COMPILER), rule_mod.render(*source))
        rule_mod.install(*source, compiler=COMPILER)
        self.assertTrue(fixture.status()["current"])
        self.assertFalse(fixture.status()["selected_last"])
        self.assertFalse(fixture.status()["loaded_in_last_game"])
        self.assertEqual(rule_mod.remove(fixture.home), "removed")
        self.assertEqual(before, fixture.manifest.read_bytes())

    def test_steam_profile_is_isolated(self):
        fixture = test_rule_mod.LocalRules()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        source, root = fixture.home, fixture.root
        before = fixture.manifest.read_bytes()
        for name in ("settings.txt", "launcher-v2.sqlite", "campaign.hoi4"):
            (source / name).write_text("leave here")
        dest = source.parent / "Steam test profile"
        info = steam_profile.prepare(source, dest, COMPILER, root)
        self.assertTrue(info["ready"] and info["selected_last"])
        self.assertFalse(info["loaded_in_last_game"])
        self.assertEqual(info["launch_option"], f'-userdir="{dest.resolve()}"')
        self.assertEqual({p.name for p in dest.iterdir()}, {"mod", "dlc_load.json"})
        self.assertEqual(
            json.loads((dest / "dlc_load.json").read_bytes())["enabled_mods"],
            [*fixture.mods, rule_mod.REF],
        )
        self.assertFalse(fixture.folder.exists())
        self.assertEqual(fixture.manifest.read_bytes(), before)
        (dest / "keep.hoi4").write_text("existing")
        with self.assertRaises(ValueError):
            steam_profile.prepare(source, dest, COMPILER, root)
        self.assertEqual((dest / "keep.hoi4").read_text(), "existing")
        fixture.choose(fixture.mods[:1])
        stale = steam_profile.check(source, dest, root)
        self.assertFalse(stale["ready"] or stale["source_matches"])
        self.assertNotIn("launch_option", stale)
        fixture.choose(fixture.mods)
        (root / "3350890356" / rule_mod.state_overlay.TRIGGER).write_bytes(
            (root / "3350890356" / rule_mod.state_overlay.TRIGGER).read_bytes() + b" # change"
        )
        self.assertFalse(steam_profile.check(source, dest, root)["ready"])

    def test_no_partial_publication(self):
        cases = (
            "",
            "1 0 2",
            "1 1025 2",
            "2 1 7 7 D 1 7",
            "2 1 9 7 D 1 7",
            "1 1 1 D 1 0",
            "1 1 1 D 1 9",
            "1 1 1 A 1 1",
            "1 1 1 T 1 -1",
            "1 1 1 D 2 1 1",
            "1 1 1 D 1 1 trailing",
            "1 1 1 T 1 owned",
            "1 2 1 D 1 1 T 1 -1",
            "1 2 1 A 1 1 D 1 -1",
            "1 2 1 D 1 1 X 1 1",
            "1 2 1 D 1 1 T 2 1",
            "1 2 1 D 1 1 T 262144 1",
            "1 1 1 T 1 -2147483648",
            "513 1 "
            + " ".join(map(str, range(1, 514)))
            + " T 513 "
            + " ".join(map(str, range(1, 514))),
        )
        for data in cases:
            with self.subTest(prefix=data[:32]):
                result = compile_program(data)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(result.stdout, b"")


if __name__ == "__main__":
    unittest.main()
