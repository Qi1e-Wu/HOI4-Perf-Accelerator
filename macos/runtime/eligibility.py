"""Derive an engine eligibility filter from an existing mandatory country test."""

from collections import Counter
from dataclasses import dataclass
import re
from pdx_rules import parse


@dataclass(frozen=True)
class Guard:
    name: bytes
    tag: bytes
    offset: int


def guards(items, known_tags, names):
    # A literal test must be the first child of the top-level enable AND.
    # Never extract predicates from OR, NOT, scopes, or scripted conditions.
    for item in items:
        if (
            names[item.key.lower()] != 1
            or not isinstance(item.value, tuple)
            or not re.fullmatch(rb"[A-Za-z0-9_]+", item.key)
            or not item.named(b"ai_strategy")
            or not all(isinstance(e.value, tuple) for e in item.named(b"ai_strategy"))
            or any(
                e.key not in (b"enable", b"abort", b"abort_when_not_enabled", b"ai_strategy")
                for e in item.value
            )
            or len(item.named(b"abort")) + len(item.named(b"abort_when_not_enabled")) != 1
        ):
            continue
        enabled = item.named(b"enable")
        if len(enabled) != 1:
            continue
        enable = enabled[0]
        tag = enable.named(b"tag")
        if len(tag) != 1 or tag[0] is not enable.value[0] or tag[0].op != b"=":
            continue
        value = tag[0].value
        if (
            not isinstance(value, bytes)
            or not re.fullmatch(rb"[A-Z]{3}", value)
            or value not in known_tags
        ):
            continue
        yield Guard(item.key, value, enable.offset)


def compile_filters(sources, known_tags):
    trees = {name: parse(data) for name, data in sources.items()}
    names = Counter(item.key.lower() for tree in trees.values() for item in tree)
    outputs = {}
    changed = {}
    for name, tree in trees.items():
        edits = list(guards(tree, known_tags, names))
        if not edits:
            continue
        raw = sources[name]
        chunks = []
        last = 0
        for edit in edits:
            # Keep byte order, original guard, comments, BOM, and line numbers.
            chunks += [raw[last : edit.offset], b"allowed = { tag = " + edit.tag + b" } "]
            last = edit.offset
        outputs[name] = b"".join([*chunks, raw[last:]])
        changed[name] = edits
    return outputs, changed
