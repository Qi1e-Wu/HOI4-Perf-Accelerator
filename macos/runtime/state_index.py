"""Compile only fixed map membership. Current control always comes from the game."""

from collections import Counter
from dataclasses import dataclass
import re

from pdx_rules import parse


@dataclass(frozen=True)
class Edit:
    name: bytes
    start: int
    end: int
    states: tuple

    def replacement(self):
        if self.start == self.end:
            return b"targets = { %d } " % self.states[0]
        tests = (b"%d = { is_fully_controlled_by = ROOT }" % i for i in self.states)
        return b"AND = { " + b" ".join(tests) + b" }"


def apply(raw, edits, *, compiled=None):
    parts = []
    offset = 0
    for edit in edits:
        if not offset <= edit.start <= edit.end <= len(raw):
            raise ValueError("overlapping or invalid state edits")
        old = raw[edit.start : edit.end]
        # Retain line numbers for pre-existing engine diagnostics.
        text = compiled[edit] if compiled is not None else edit.replacement()
        parts.extend((raw[offset : edit.start], text, re.sub(rb"[^\r\n]", b"", old)))
        offset = edit.end
    return b"".join([*parts, raw[offset:]])


def children(entry, *keys):
    """Match a complete ordered block, without hidden conditions or duplicate keys."""
    items = entry.value
    return (
        isinstance(items, tuple)
        and len(items) == len(keys)
        and all(e.key == k and e.op == b"=" for e, k in zip(items, keys))
    )


def literal(value, states):
    if isinstance(value, bytes) and re.fullmatch(rb"[1-9][0-9]{0,4}", value):
        number = int(value)
        if number in states:
            return number
    return None


def decisions(raw, states):
    """Narrow an unrestricted state enumeration to its sole possible match."""
    items = [
        item
        for category in parse(raw, decisions=True)
        if isinstance(category.value, tuple)
        for item in category.value
        if isinstance(item.value, tuple)
    ]
    names = Counter(item.key.lower() for item in items)
    edits = []
    for item in items:
        if not re.fullmatch(rb"USB_[A-Za-z0-9_]+", item.key) or names[item.key.lower()] != 1:
            continue
        # Do not trust inconsistent case or an existing list/array selector.
        selectors = [
            e for e in item.value if e.key.lower().startswith((b"target", b"state_target"))
        ]
        if any(
            e.key not in (b"state_target", b"target_trigger", b"target_root_trigger")
            for e in selectors
        ):
            continue
        modes = item.named(b"state_target")
        triggers = item.named(b"target_trigger")
        if (
            not modes
            or any(e.op != b"=" or e.value not in (b"any", b"yes") for e in modes)
            or len(triggers) != 1
            or not children(triggers[0], b"FROM")
        ):
            continue
        source = triggers[0].value[0]
        if not children(source, b"state"):
            continue
        state = literal(source.value[0].value, states)
        if state is not None:
            pos = triggers[0].offset
            edits.append(Edit(item.key, pos, pos, (state,)))
    return edits


class Selectors:
    """Resolve a closed set of pure ORs. A single unknown branch rejects the set."""

    def __init__(self, items, states):
        counts = Counter(item.key.lower() for item in items)
        self.definitions = {item.key: item for item in items if counts[item.key.lower()] == 1}
        self.states = states
        self.memo = {}

    def resolve(self, terms, depth=0):
        if depth > 8 or not isinstance(terms, tuple) or not terms:
            return None
        numbers = set()
        for term in terms:
            if term.op != b"=":
                return None
            if term.key == b"state":
                state = literal(term.value, self.states)
                if state is None:
                    return None
                numbers.add(state)
            elif term.value == b"yes" and re.fullmatch(rb"USA_is_[a-z_]+_state", term.key):
                name = term.key
                if name not in self.memo:
                    self.memo[name] = None  # Break cycles before recursion.
                    entry = self.definitions.get(name)
                    if entry and children(entry, b"OR"):
                        self.memo[name] = self.resolve(entry.value[0].value, depth + 1)
                if not self.memo[name]:
                    return None
                numbers.update(self.memo[name])
            else:
                return None
            if len(numbers) > 512:
                return None
        return tuple(sorted(numbers))


def triggers(raw, states, *, program=None):
    """Replace an all-state implication with a conjunction over its literal set."""
    index = Selectors(parse(raw), states)
    edits = []
    for name, item in index.definitions.items():
        if not re.fullmatch(rb"USA_(has_[a-z_]+_state|controls_all_cores_trigger)", name):
            continue
        if not children(item, b"custom_trigger_tooltip"):
            continue
        wrapper = item.value[0]
        if not children(wrapper, b"tooltip", b"all_state"):
            continue
        tooltip, loop = wrapper.value
        if not isinstance(tooltip.value, bytes) or not children(loop, b"if"):
            continue
        check = loop.value[0]
        if not children(check, b"limit", b"is_fully_controlled_by"):
            continue
        limit, owner = check.value
        if owner.value != b"ROOT" or not isinstance(limit.value, tuple) or len(limit.value) != 1:
            continue
        terms = limit.value[0].value if children(limit, b"OR") else limit.value
        group = index.resolve(terms)
        if group:
            if program is not None:
                program.trigger(index, terms)
            edits.append(Edit(name, loop.offset, loop.end, group))
    return edits
