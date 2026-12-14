"""Instrumentation for two TFR policies with the same initial country tag."""

from collections import Counter, defaultdict
import re

RULES = (b"SOV_support_PTF", b"SOV_support_LOS")
MODES = ("probe-a", "probe-b")
MARKER = b"MAC_AI_PROBE"


def instrument(sources, changes, mode):
    """Switch which rule has a filter. Never compare timings from these runs."""
    edits = []
    for name, guards in changes.items():
        for guard in guards:
            if guard.name in RULES and guard.tag == b"SOV":
                edits.append((name, guard))
    if len(edits) != 2 or {guard.name for _, guard in edits} != set(RULES):
        raise ValueError("this TFR version does not have the expected probe pair")
    result = {}
    for name, guard in sorted(edits, key=lambda e: e[1].offset, reverse=True):
        data = result.get(name, sources[name])
        at = guard.offset
        pattern = rb"enable\s*=\s*\{\s*tag\s*=\s*SOV\b"
        match = re.compile(pattern).match(data, at)
        if not match or MARKER in sources[name]:
            raise ValueError("unexpected probe syntax or existing instrumentation")
        indexed = guard.name == RULES[MODES.index(mode)]
        marker = MARKER + (b" cached" if indexed else b" control")
        prefix = b"allowed = { tag = SOV } " if indexed else b""
        result[name] = (
            data[:at]
            + prefix
            + b'enable = { log = "'
            + marker
            + b' begin" tag = SOV log = "'
            + marker
            + b' eligible"'
            + data[match.end() :]
        )
    return result


def count(log):
    pattern = re.compile(
        rb"^\[\d+:\d+:\d+\]\[(\d+\.\d+\.\d+\.\d+)\]: "
        + MARKER
        + rb" (control|cached) (begin|eligible)\r?$",
        re.M,
    )
    checks = defaultdict(Counter)
    for date, mode, what in pattern.findall(log):
        checks[date][mode, what] += 1
    if not checks:
        raise ValueError("no AI check evidence")
    totals = Counter()
    for check in checks.values():
        if not (
            check[b"control", b"begin"]
            >= check[b"cached", b"begin"]
            == check[b"cached", b"eligible"]
            == check[b"control", b"eligible"]
            > 0
        ):
            raise ValueError("incomplete or mismatched AI probe at game time")
        totals.update(check)
    return dict(
        checks=len(checks),
        original=totals[b"control", b"begin"],
        indexed=totals[b"cached", b"begin"],
        original_eligible=totals[b"control", b"eligible"],
        indexed_eligible=totals[b"cached", b"eligible"],
    )
