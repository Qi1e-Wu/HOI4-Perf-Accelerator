"""Paired logic probes in a dedicated February 2020 replay. Never use for timing."""

from collections import Counter, defaultdict
import re

TAGS = (b"USA", b"JAP")
WINDOW = b"date > 2020.2.1 date < 2020.2.4"
CATEGORY = b"""mac_check_state_category = {
    allowed = { original_tag = USA }
    visible = { always = yes }
}
"""


def scripts(source, edits, target):
    callbacks = [b"on_actions = {"]
    for tag in TAGS:
        callbacks.append(b"on_daily_%s = { effect = { if = { limit = { %s }" % (tag, WINDOW))
        for i, edit in enumerate(edits):
            # Run the original loop inline. Call the indexed trigger by its real
            # name, through the engine's scripted-trigger resolution path.
            for kind, condition in (
                (b"original", source[edit.start : edit.end]),
                (b"indexed", edit.name + b" = yes"),
            ):
                label = b"MAC_REGION %s %d %s" % (tag, i, kind)
                callbacks.append(
                    b'if = { limit = { %s } log = "%s 1" } else = { log = "%s 0" }'
                    % (condition, label, label)
                )
        callbacks.append(b"} } }")
    callbacks.append(b"}")

    # Two hidden, unavailable decisions exercise enumeration even if the
    # original country is inactive in a 2020 start. No game effects are added.
    pair = [b"mac_check_state_category = {"]
    for kind in (b"original", b"indexed"):
        pair.append(
            b"""mac_check_state_%s = {
            icon = generic_prepare_civil_war
            allowed = { original_tag = USA }
            visible = { always = no }
            available = { always = no }
            state_target = yes
            %s
            target_root_trigger = { %s }
            target_trigger = {
                log = "MAC_TARGET %s enter"
                FROM = { state = %d }
                log = "MAC_TARGET %s hit"
            }
            ai_will_do = { base = 0 }
        }"""
            % (
                kind,
                b"targets = { %d }" % target if kind == b"indexed" else b"",
                WINDOW,
                kind,
                target,
                kind,
            )
        )
    pair.append(b"}")
    return {
        "common/decisions/categories/mac_check_state_category.txt": CATEGORY,
        "common/decisions/mac_check_state_pair.txt": b"\n".join(pair) + b"\n",
        "common/on_actions/mac_check_state_regions.txt": b"\n".join(callbacks) + b"\n",
    }


STAMP = rb"^\[\d+:\d+:\d+\]\[(2020\.0?2\.0?[123]\.\d+)\]: "


def regions(log, size):
    pairs = defaultdict(dict)
    pattern = STAMP + rb"MAC_REGION (USA|JAP) (\d+) (original|indexed) ([01])\r?$"
    matches = re.findall(pattern, log, re.M)
    if not matches or len(matches) != log.count(b": MAC_REGION "):
        raise ValueError("missing or invalid region records")
    for time, tag, index, mode, outcome in matches:
        pair = pairs[time, tag, int(index)]
        if mode in pair or not 0 <= int(index) < size:
            raise ValueError("duplicate or unknown region result")
        pair[mode] = int(outcome)
    seen = Counter()
    passed = 0
    for (time, tag, _), pair in pairs.items():
        if pair.get(b"original") != pair.get(b"indexed"):
            raise ValueError("missing or mismatched map control result")
        seen[time, tag] += 1
        passed += pair[b"original"]
    if (
        {tag for _, tag in seen} != set(TAGS)
        or any(n != size for n in seen.values())
        or passed in (0, len(pairs))
    ):
        raise ValueError("incomplete map check coverage")
    return dict(pairs=len(pairs), positive=passed, negative=len(pairs) - passed)


def targets(log, states, ordinal):
    """Account for the scan and the checks of already selected entries separately.

    In this build a fixed target skips the enumeration pass. It still checks
    the chosen state. The unrestricted decision also checks its chosen state
    *after* scanning the map. Entry checks can outlive the root date window.
    """
    if not 1 <= ordinal <= states <= 4096:
        raise ValueError("invalid expected decision target")
    checks = defaultdict(list)
    pattern = (
        rb"^\[\d+:\d+:\d+\]\[(2020\.0?2\.0?[1-8]\.\d+)\]: "
        rb"MAC_TARGET (original|indexed) (enter|hit)\r?$"
    )
    matches = re.findall(pattern, log, re.M)
    if not matches or len(matches) != log.count(b": MAC_TARGET "):
        raise ValueError("missing or invalid decision target records")
    for time, mode, stage in matches:
        checks[time].append((mode, stage))
    enter, hit = (b"original", b"enter"), (b"original", b"hit")
    scan = [enter] * ordinal + [hit] + [enter] * (states - ordinal)
    pair = [(b"indexed", b"enter"), (b"indexed", b"hit"), enter, hit]
    full = paired = 0
    for time, trace in checks.items():
        if int(time.split(b".")[2]) <= 3:
            # Check the entire enumeration in state order. Exactly one
            # passing state, at the independently derived one-based position.
            if trace[: len(scan)] != scan:
                raise ValueError("missing state, unexpected match or reordered map scan")
            trace = trace[len(scan) :]
            full += 1
        if not trace or trace != pair * (len(trace) // len(pair)):
            raise ValueError("unpaired or failed live decision recheck")
        paired += len(trace) // len(pair)
    if not full:
        raise ValueError("no full map enumeration observed")
    return dict(
        checks=len(checks),
        full_scans=full,
        matched_rechecks=paired,
        original=full * states + paired,
        indexed=paired,
        original_hits=full + paired,
        indexed_hits=paired,
    )


def count(log, size, states, ordinal):
    days = {1, 2, 3}
    for marker in (b"MAC_REGION USA ", b"MAC_REGION JAP ", b"MAC_TARGET original "):
        active = {int(t.split(b".")[2]) for t in re.findall(STAMP + marker, log, re.M)}
        if active != days:
            raise ValueError("incomplete three-day map diagnostic")
    return dict(regions=regions(log, size), targets=targets(log, states, ordinal))
