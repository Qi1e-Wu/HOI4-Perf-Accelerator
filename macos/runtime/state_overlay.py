"""Build a bounded, revision-checked map rule layer from the active TFR files."""

import hashlib
import json
from pathlib import Path
import re

from ai_overlay import DEFAULT_ROOT, LIMIT, digest, read_file, workshop
import state_index
import state_native

STATES = "history/states"
DECISIONS = "common/decisions"
TRIGGERS = "common/scripted_triggers"
DECISION = DECISIONS + "/TFR_decisions_USB.txt"
TRIGGER = TRIGGERS + "/TFR_scripted_triggers_USA.txt"
FOLDERS = (STATES, DECISIONS, TRIGGERS)
MODES = ("control", "indexed", "probe")
RESERVED = b"mac_check_state_"


def sources(profile, mods, root):
    versions = {}
    effective = {}
    cases = {}
    total = 0

    def record(key, raw):
        nonlocal total
        total += len(raw)
        if total > 16 * LIMIT or len(versions) >= 4096:
            raise ValueError("map inputs exceed size limit")
        versions[key] = raw

    for i, mod, ref, descriptor, replaces in workshop(profile, mods, root):
        record(f"{i}/{ref}", descriptor)
        if not i and not set(FOLDERS).issubset(replaces):
            raise ValueError("expected the TFR map and script replacements")
        for path in replaces:
            path = path.replace("\\", "/").lower().strip("/")
            if i and any(f == path or f.startswith(path + "/") for f in FOLDERS):
                raise ValueError("another mod replaces TFR map inputs")
        for folder in FOLDERS:
            directory = mod / folder
            if directory.parent.is_symlink() or directory.is_symlink():
                raise ValueError("linked map directory")
            if not directory.exists():
                continue
            for path in directory.iterdir():
                if path.name.startswith("."):
                    continue
                if path.is_symlink():
                    raise ValueError("linked map content")
                if path.is_dir():
                    if folder == DECISIONS and path.name == "categories":
                        continue
                    raise ValueError("unexpected map subfolder")
                if path.suffix.lower() != ".txt":
                    continue
                name = f"{folder}/{path.name}"
                if cases.setdefault(name.casefold(), name) != name or path.suffix != ".txt":
                    raise ValueError("ambiguous map filename")
                if i and (folder == STATES or name in (DECISION, TRIGGER)):
                    raise ValueError("later mod overrides the map or indexed content")
                raw = read_file(path, 2 * LIMIT)
                record(f"{i}/{name}", raw)
                effective[name] = raw
    if not {DECISION, TRIGGER}.issubset(effective):
        raise ValueError("missing TFR map rules")
    states = set()
    for path, raw in effective.items():
        if not path.startswith(STATES + "/"):
            continue
        data = re.sub(rb"#[^\r\n]*", b"", raw.removeprefix(b"\xef\xbb\xbf"))
        pattern = rb"^\s*state\s*=\s*\{\s*id\s*=\s*([1-9][0-9]{0,4})\b"
        match = re.match(pattern, data)
        if not match or int(match[1]) in states or len(re.findall(rb"\bid\s*=", data)) != 1:
            raise ValueError("ambiguous map state ID")
        states.add(int(match[1]))
    if not states:
        raise ValueError("missing TFR map data")
    return effective, states, digest(versions)


def build(profile, mods, mode, root=DEFAULT_ROOT, *, compiler=None):
    if mode not in MODES:
        raise ValueError("unknown map index mode")
    contents, states, revision = sources(profile, mods, root)
    original = {k: contents[k] for k in (DECISION, TRIGGER)}
    if compiler is not None and mode != "indexed":
        raise ValueError("native compilation only supports the indexed map layer")
    program = state_native.Program(states) if compiler is not None else None
    changes = {
        DECISION: state_index.decisions(original[DECISION], states),
        TRIGGER: state_index.triggers(original[TRIGGER], states, program=program),
    }
    if not all(0 < len(edits) <= 96 for edits in changes.values()):
        raise ValueError("unexpected number of TFR state rules")
    # A same-name definition in another file could change the meaning of an
    # alias. Refuse the entire layer, even for ambiguous or unusual layouts.
    names = {edit.name.lower() for edits in changes.values() for edit in edits}
    names.update(n.lower() for n in re.findall(rb"\bUSA_is_[a-z_]+_state\b", original[TRIGGER]))
    for path, data in contents.items():
        if path.startswith(STATES + "/"):
            continue
        if RESERVED in data.lower():
            raise ValueError("pre-existing map instrumentation")
        if path not in original:
            matches = re.findall(rb"\b([A-Za-z0-9_]+)\s*=\s*\{", re.sub(rb"#[^\r\n]*", b"", data))
            if any(name.lower() in names for name in matches):
                raise ValueError("conflicting map rule")
    compiled = None
    if program is not None:
        compiled = program.compile(compiler, changes[TRIGGER], changes[DECISION])
    indexed = {
        k: state_index.apply(raw, changes[k], compiled=compiled) for k, raw in original.items()
    }
    output = original if mode == "control" else indexed.copy()
    if mode == "probe":
        import state_probe

        output.update(
            state_probe.scripts(original[TRIGGER], changes[TRIGGER], changes[DECISION][0].states[0])
        )
    details = dict(
        mode=mode,
        source_sha256=revision,
        control_sha256=digest(original),
        indexed_sha256=digest(indexed),
        files=len(output),
        layer_bytes=sum(map(len, output.values())),
        states=len(states),
        decisions=len(changes[DECISION]),
        triggers=len(changes[TRIGGER]),
        selected_states=sum(len(e.states) for e in changes[TRIGGER]),
    )
    if mode == "probe":
        details["ordinal"] = sorted(states).index(changes[DECISION][0].states[0]) + 1
    if max(map(len, output.values())) > 2 * LIMIT:
        raise ValueError("oversized generated map layer")
    return output, details


def prepare(profile, mods, mode, root=DEFAULT_ROOT):
    output, details = build(profile, mods, mode, root)
    for key, raw in output.items():
        path = profile / "mod/mac_test_clock" / key
        path.parent.mkdir(exist_ok=True, parents=True)
        with path.open("xb") as f:
            f.write(raw)
    return details


def verify(profile, mods, before, root=DEFAULT_ROOT):
    expected, details = build(profile, mods, before["mode"], root)
    folder = profile / "mod/mac_test_clock"
    if details != before:
        raise ValueError("TFR map or generated layer changed during the trial")
    for path, raw in expected.items():
        if read_file(folder / path, 2 * LIMIT) != raw:
            raise ValueError("changed map layer")
    for name in (DECISIONS, TRIGGERS):
        if {str(p.relative_to(folder)) for p in (folder / name).rglob("*.txt")} != {
            n for n in expected if n.startswith(name + "/")
        }:
            raise ValueError("unexpected files in the map layer")
    logs = profile / "logs"
    setup = (logs / "setup.log").read_text(errors="replace")
    counts = re.findall(r"Decisions loaded 'common/decisions/([^']+)' decisions #(\d+)", setup)
    target = [int(n) for name, n in counts if name == Path(DECISION).name]
    if len(target) != 1 or target[0] < details["decisions"]:
        raise ValueError("missing or duplicate TFR decisions in engine log")
    errors = (logs / "error.log").read_text(errors="replace")
    if RESERVED in errors.lower().encode() or TRIGGER.lower() in errors.lower():
        raise ValueError("engine rejected a map check")
    warnings = sorted(
        line.split("]: ", 1)[-1] for line in errors.splitlines() if DECISION.lower() in line.lower()
    )
    if before["mode"] == "probe":
        import state_probe

        details["probe"] = state_probe.count(
            (logs / "game.log").read_bytes(),
            details["triggers"],
            details["states"],
            details["ordinal"],
        )
    return dict(
        details,
        loaded_sha256=hashlib.sha256(json.dumps(counts).encode()).hexdigest(),
        warnings=len(warnings),
        warnings_sha256=hashlib.sha256("\n".join(warnings).encode()).hexdigest(),
    )
