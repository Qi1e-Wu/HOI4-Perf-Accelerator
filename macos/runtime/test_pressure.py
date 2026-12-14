from pathlib import Path
import json
import tempfile
import unittest

import inventory
import pressure
import trial


class Scenario(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.path = Path(t.name)
        self.saved = self.path / "autosave.hoi4"
        self.manifest = self.path / "dlc_load.json"
        self.manifest.write_text(
            json.dumps({"enabled_mods": [f"mod/ugc_{pressure.TFR}.mod", trial.METER]})
        )

    def test_bounded_load(self):
        units = self.path / pressure.TFR / "history/units"
        units.mkdir(parents=True)
        states = units.parent / "states"
        states.mkdir()
        (states / "666-Invalid.txt").write_text("id=666\nowner=JAP\n# air_base = 9\n")
        self.assertFalse(pressure.usable_base(states, "JAP", "666"))
        for number, tag in enumerate(pressure.TAGS, 1):
            (states / f"{number}-Valid.txt").write_text(f"id={number}\nowner={tag}\nair_base=2\n")
        self.assertTrue(pressure.usable_base(states, "JAP", "1"))
        self.assertFalse(pressure.usable_base(states, "JAP", "2"))
        for tag in pressure.TAGS:
            (units / f"{tag}_2020.txt").write_text(
                'division = { location = 4 division_template = "Example" }'
            )
            (units / f"{tag}_2000_naval_mtg.txt").write_text(
                'naval_base = 4\nship = { definition = example equipment = { row = { version_name = "Test" } } }'
            )
            (units / f"{tag}_2020_air_bba.txt").write_text(
                str(pressure.TAGS.index(tag) + 1)
                + ' = { small_plane_airframe_1 = { version_name = "Test" } }'
                + '666 = { small_plane_airframe_1 = { version_name = "Test" } }'
            )
        for ships in pressure.FLEETS:
            d = self.path / str(ships)
            target = d / "mod/mac_test_clock"
            (target / "common/on_actions").mkdir(parents=True)
            (d / self.manifest.name).write_bytes(self.manifest.read_bytes())
            pressure.prepare(d, ships, self.path)
            files = list((target / "history/units").glob("*.txt"))
            self.assertEqual(len(files), 20)
            text = "".join(f.read_text(encoding="utf-8-sig") for f in files)
            self.assertEqual(text.count("division = {"), 2500)
            self.assertEqual(text.count("ship = {"), ships)
            self.assertEqual(text.count("amount = 100 "), 1000)
            self.assertEqual(text.count("{"), text.count("}"))
            script = (target / pressure.SCRIPT).read_text()
            self.assertEqual(script.count("{"), script.count("}"))
            self.assertEqual(script.count("load_oob"), 20)
            self.assertIn("date > 2020.1.31 date < 2020.2.1", script)
            self.assertNotIn("on_startup", script)
        with self.assertRaises(ValueError):
            pressure.prepare(self.path, 0, self.path)
        for name in ['"', "tag\n", "x #", "x {", "x\\", "@key", "[dynamic]", "$name$"]:
            with self.assertRaises(ValueError):
                pressure.literal(name)

    def test_records(self):
        logs = self.path / "logs"
        logs.mkdir()
        (logs / "error.log").write_text("unrelated warning")
        marker = "[23:52:42][2020.01.31.08]: "
        rows = []
        for i, t in enumerate(pressure.TAGS):
            expected = "130 151 20005" if i < 5 else "130 1 5"
            rows.extend([f"MAC_LOAD before {t} 5 1 5", f"MAC_LOAD after {t} {expected}"])
        rows.append("MAC_COUNTRY before CPC")
        rows.extend("MAC_COUNTRY after " + t for t in pressure.TAGS)
        text = "".join(marker + row + "\n" for row in rows)
        (logs / "game.log").write_text(text)
        info = pressure.check_creation(text, 750)
        self.assertEqual(info["added_divisions"], 2500)
        self.assertEqual(set(info["war_after"]), set(pressure.TAGS))
        for bad in [
            text + text,
            text.replace("20005", "20004"),
            text.replace("MAC_COUNTRY after", "x"),
            text.replace("before JAP", "before FRA"),
            text.replace("before JAP", "before SOV"),
        ]:
            with self.assertRaises(ValueError):
                pressure.check_creation(bad, 750)
        self.write_save()
        result = pressure.verify(self.path, 750, self.saved)
        self.assertFalse(result["same_20_at_save"])
        with self.assertRaises(ValueError):
            pressure.verify(self.path, 500, self.saved)
        (logs / "error.log").write_text("error: history/units/MAC_TEST_UNIT_AAA.txt")
        with self.assertRaises(ValueError):
            pressure.verify(self.path, 750, self.saved)

    def write_save(self):
        self.saved.write_bytes(
            b"HOI4txt\r\ncountries={\n\tAAA={\n\t\tunits={\n\t\t\tdivision={\n"
            b"\t\t\t}\n\t\t}\n\t\t\t\t\twar_relation={\n"
            b'\t\t\t\t\t\tfirst="AAA"\n\t\t\t\t\t\tsecond="BBB"\n'
            b"\t\t\t\t\t}\n\t}\n\tBBB={\n\t\t\t\t\tship={\n\t\t\t\t\t}\n"
            b"\t}\n\tCCC={\n\t\t\tdivision={\n\t\t\t}\n\t}\n}\n"
            b"strategic_air={\n\tAAA={\n\t\t\tair_wings={\n\t\t\t}\n\t}\n}\n"
        )

    def test_inventory(self):
        self.write_save()
        expected = dict(divisions=1, ships=1, wings=1)
        result = inventory.read(self.saved)
        self.assertEqual(result["countries_at_war"], ["AAA", "BBB"])
        self.assertEqual(result["world"], dict(expected, divisions=2))
        self.assertEqual(result["at_war"], expected)
        raw = self.saved.read_bytes()
        for data in [
            raw.replace(b"BBB", b"AAA"),
            raw.replace(b"first=", b"x="),
            raw.replace(b"HOI4txt", b"HOI4bin"),
            raw.split(b"strategic_air")[0],
            b"HOI4txt\n" + b"x" * (1 << 20),
        ]:
            self.saved.write_bytes(data)
            with self.assertRaises(ValueError):
                inventory.read(self.saved)
