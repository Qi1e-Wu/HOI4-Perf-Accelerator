import unittest

import ai_probe
from eligibility import compile_filters
from pdx_rules import parse
from test_eligibility import strategy


class Probe(unittest.TestCase):
    def test_exchange(self):
        data = b"\n".join(
            strategy(b"tag = SOV date > 2024.1.1", name=rule) for rule in ai_probe.RULES
        )
        files = {"a": data}
        _, changes = compile_filters(files, {b"SOV"})
        for offset, mode in enumerate(ai_probe.MODES):
            output = ai_probe.instrument(files, changes, mode)
            rules = parse(output["a"])
            self.assertEqual(sum(bool(rule.named(b"allowed")) for rule in rules), 1)
            self.assertTrue(rules[offset].named(b"allowed"))
            for i, rule in enumerate(rules):
                enabled = rule.named(b"enable")[0]
                self.assertEqual(
                    [item.key for item in enabled.value], [b"log", b"tag", b"log", b"date"]
                )
                self.assertEqual(b"cached" in enabled.value[0].value, i == offset)
        with self.assertRaises(ValueError):
            ai_probe.instrument(files, {}, ai_probe.MODES[0])

    def test_dates_and_missing_markers(self):
        def mark(s):
            return b"[12:00:00][2020.02.03.01]: MAC_AI_PROBE " + s + b"\r\n"

        ctrl = mark(b"control begin") * 4 + mark(b"control eligible")
        opt = mark(b"cached begin") + mark(b"cached eligible")
        self.assertEqual(
            ai_probe.count(ctrl + opt),
            dict(checks=1, original=4, indexed=1, original_eligible=1, indexed_eligible=1),
        )
        for log in [b"", ctrl, ctrl + opt * 2, ctrl + opt.replace(b".03.", b".04.")]:
            with self.assertRaises(ValueError):
                ai_probe.count(log)
