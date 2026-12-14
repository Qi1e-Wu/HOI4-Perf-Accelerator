import unittest

from eligibility import compile_filters
from pdx_rules import parse


def strategy(condition=b"tag = AAA", extra=b"", name=b"sample"):
    return (
        name
        + b""" = {
          # enable = { tag = BBB } }
          enable = { """
        + condition
        + b""" }
          abort = { always = no }
          ai_strategy = { type = support id = "B#B}" value = 21 }
        """
        + extra
        + b"}"
    )


class Rules(unittest.TestCase):
    tags = {b"AAA", b"BBB"}

    def test_idempotent_and_byte_preserving(self):
        raw = (
            b"\xef\xbb\xbf"
            + strategy(b"tag = AAA date > 2030.1.1", b"ai_strategy = { states = { 17 4 } }")
            + b"\r\n"
        )
        result, changes = compile_filters({"a": raw}, self.tags)
        target = result["a"]
        self.assertEqual(len(changes["a"]), 1)
        self.assertEqual(raw, target.replace(b"allowed = { tag = AAA } ", b"", 1))
        self.assertEqual(compile_filters(result, self.tags), ({}, {}))
        self.assertEqual(len(parse(target)[0].named(b"ai_strategy")), 2)

    def test_ambiguous_and_dynamic_tests_do_not_qualify(self):
        for condition in [
            b"OR = { tag = AAA tag = BBB }",
            b"NOT = { tag = AAA }",
            b"FROM = { tag = AAA }",
            b"tag = FROM",
            b"tag = CCC",
            b"tag = D04",
            b"tag != AAA",
            b'tag = "AAA"',
            b"tag = AAA tag = BBB",
            b"original_tag = AAA",
            b"check = yes tag = AAA",
            b"tag = { value = AAA }",
            b"",
        ]:
            with self.subTest(condition=condition):
                self.assertEqual(compile_filters({"a": strategy(condition)}, self.tags), ({}, {}))
        for extra in [
            b"allowed = { tag = BBB }",
            b"enable = { tag = AAA }",
            b"new = no",
            b"abort_when_not_enabled = yes",
        ]:
            self.assertEqual(compile_filters({"a": strategy(extra=extra)}, self.tags), ({}, {}))
        self.assertEqual(
            compile_filters({"a": strategy(), "b": strategy(name=b"SAMPLE")}, self.tags), ({}, {})
        )

    def test_unsupported_file(self):
        for raw in [
            b"k = {",
            b"}",
            b"k = { tag = }",
            b'k = "bad',
            b"k = $value$",
            b"states = { A }",
            b"states = { 4",
            b"g = { x = y } }",
            b"g = {" * 66 + b"}" * 66,
        ]:
            with self.assertRaises(ValueError):
                parse(raw)

    def test_result_table(self):
        for name in self.tags:
            raw = strategy(b"tag = " + name + b" flag = yes")
            outputs, _ = compile_filters({"a": raw}, self.tags)
            item = parse(outputs["a"])[0]
            first = item.named(b"allowed")[0].value[0].value
            old = parse(raw)[0].named(b"enable")[0].value[0].value
            for country in [*self.tags, b"D04", b"CCC"]:
                for flag in [False, True]:
                    self.assertEqual(
                        country == first and country == old and flag, country == old and flag
                    )
