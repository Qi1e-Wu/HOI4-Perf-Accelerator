import itertools
import unittest

from pdx_rules import parse
from state_index import Edit, apply, decisions, triggers


def decision(test=b"FROM = { state = 7 }", extra=b""):
    return (
        b'\xef\xbb\xbfcategory = { USB_test = { icon = "target_trigger # }"\r\n'
        b"state_target = yes state_target = yes "
        + extra
        + b"\r\n# targets = { 8 }\r\ntarget_trigger = { "
        + test
        + b" } complete_effect = { remove_ideas = { a b } resources = { oil } } } }\r\n"
    )


SELECTORS = b"""
USA_is_x_state = { OR = { state = 7 state = 2 state = 2 } }
USA_is_y_state = { OR = { state = 4 USA_is_x_state = yes } }
"""


def trigger(condition=b"USA_is_y_state = yes"):
    return (
        b"USA_has_x_state = { custom_trigger_tooltip = { tooltip = keep\r\n"
        b"all_state = { if = { limit = { "
        + condition
        + b" } # literal } ignored\r\nis_fully_controlled_by = ROOT } } } }\r\n"
    )


class Targets(unittest.TestCase):
    states = frozenset(range(1, 9))

    def test_fixed_target_preserves_all_original_conditions(self):
        old = decision()
        edits = decisions(old, self.states)
        new = apply(old, edits)
        self.assertEqual(len(edits), 1)
        self.assertEqual(new.replace(b"targets = { 7 } ", b""), old)
        self.assertEqual(decisions(new, self.states), [])
        self.assertEqual(edits[0].states, (7,))
        # List handling is opt-in. Mixed command/list syntax remains invalid.
        with self.assertRaises(ValueError):
            parse(new)
        with self.assertRaises(ValueError):
            decisions(decision(extra=b"targets = { 7 x = 1 }"), self.states)

    def test_reject_ambiguous_target(self):
        for test in (
            b"",
            b"state = 7",
            b"FROM = { state = 0 }",
            b"FROM = { state = 9 }",
            b"FROM = { state = 07 }",
            b"FROM = { state = var:id }",
            b"FROM = { state != 7 }",
            b"NOT = { FROM = { state = 7 } }",
            b"FROM = { state = 7 state = 4 }",
            b"FROM = { state = 7 } log = x",
        ):
            with self.subTest(test=test):
                self.assertEqual(decisions(decision(test), self.states), [])
        for extra in (
            b"state_target = no",
            b"state_target = any_owned_state",
            b"targets = { 1 }",
            b"TaRgEts = { 7 }",
            b"target_array = controlled_states",
            b"target_trigger = { FROM = { state = 7 } }",
        ):
            with self.subTest(extra=extra):
                self.assertEqual(decisions(decision(extra=extra), self.states), [])
        self.assertEqual(decisions(decision() + decision()[3:], self.states), [])

    def test_exhaustive_control_and_scope_equivalence(self):
        raw = SELECTORS + trigger(b"OR = { USA_is_y_state = yes USA_is_x_state = yes state = 1 }")
        edits = triggers(raw, self.states)
        new = apply(raw, edits)
        self.assertEqual(len(edits), 1)
        self.assertIn(b"tooltip = keep", new)
        self.assertEqual(new.count(b"\r\n"), raw.count(b"\r\n"))
        self.assertEqual(triggers(new, self.states), [])
        self.assertEqual(new[: edits[0].start], raw[: edits[0].start])
        self.assertTrue(new.endswith(raw[edits[0].end :]))
        # Reparse generated text, exercising the emitted state scopes themselves.
        clause = parse(new)[-1].value[0].value[1]
        self.assertEqual(clause.key, b"AND")
        scopes = [int(e.key) for e in clause.value]
        self.assertEqual(scopes, [1, 2, 4, 7])
        for entry in clause.value:
            self.assertRegex(
                new[entry.offset : entry.end], rb"^\d+ = \{ is_fully_controlled_by = ROOT \}$"
            )
        for own in itertools.product([False, True], repeat=8):

            def previous(i):
                x = i == 7 or i == 2
                y = i == 4 or x
                return not (y or x or i == 1) or own[i - 1]

            self.assertEqual(all(previous(i) for i in self.states), all(own[i - 1] for i in scopes))

    def test_no_relaxation_of_unresolved_or_live_conditions(self):
        for cond in (
            b"USA_is_x_state = no",
            b"USA_is_missing_state = yes",
            b"USA_is_x_state = yes state = 4",
            b"OR = { state = 7 date > 2040.1.1 }",
            b"NOT = { state = 7 }",
            b"OR = {}",
            b"OR = { USA_is_x_state = yes state = 99 }",
            b"state = FROM",
        ):
            with self.subTest(cond=cond):
                self.assertEqual(triggers(SELECTORS + trigger(cond), self.states), [])
        for raw in (
            SELECTORS + trigger() * 2,
            SELECTORS * 2 + trigger(),
            SELECTORS.replace(b"state = 7", b"USA_is_y_state = yes") + trigger(),
            SELECTORS.replace(b"state = 7", b"has_state_flag = abc") + trigger(),
            SELECTORS + trigger().replace(b"ROOT", b"PREV"),
            SELECTORS + trigger().replace(b"ROOT", b"ROOT extra = yes"),
            SELECTORS + trigger().replace(b"if =", b"if = {} else_if ="),
            SELECTORS + trigger().replace(b"limit", b"limit = { always = yes } limit"),
        ):
            with self.subTest(raw=raw):
                self.assertEqual(triggers(raw, self.states), [])

    def test_bounds(self):
        ids = range(1, 514)
        condition = b"OR = { " + b" ".join(b"state = %d" % i for i in ids) + b" }"
        self.assertEqual(triggers(trigger(condition), ids), [])
        with self.assertRaises(ValueError):
            apply(b"sample", [Edit(b"bad", 2, 7, (1,))])
