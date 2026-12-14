"""Build throwaway AI strategy layers from the enabled local Workshop sources."""

import hashlib
import json
from pathlib import Path
import re

import ai_probe
import eligibility

TFR = "3350890356"
DEFAULT_ROOT = Path.home() / "Library/Application Support/Steam/steamapps/workshop/content/394360"
FOLDER = Path("common/ai_strategy")
TAGS = Path("common/country_tags")
LIMIT = 2**20
MODES = ("control", "indexed", *ai_probe.MODES)


def read_file(path, limit=LIMIT):
    if path.is_symlink() or not path.is_file():
        raise ValueError("expected a regular Workshop file")
    with path.open("rb") as f:
        data = f.read(limit + 1)
    if len(data) > limit:
        raise ValueError("oversized Workshop input")
    return data


def workshop(profile, mods, root):
    """Only local, unambiguous Workshop descriptors in launcher order."""
    if not 1 <= len(mods) <= 128 or len(set(mods)) != len(mods):
        raise ValueError("need a unique Workshop playset of at most 128 mods")
    total = 0
    for i, ref in enumerate(mods):
        match = re.fullmatch(r"mod/ugc_([0-9]+)\.mod", ref)
        if not match or (i == 0 and match[1] != TFR):
            raise ValueError("expected a TFR-first Workshop playset")
        mod = root / match[1]
        descriptor = read_file(profile / ref)
        total += len(descriptor)
        if total > 4 * LIMIT:
            raise ValueError("oversized Workshop manifest")
        text = descriptor.decode("utf-8-sig")
        paths = re.findall(r'(?im)^\s*path\s*=\s*"([^"]+)"\s*$', text)
        if paths != [str(mod)] or not mod.is_dir() or mod.is_symlink():
            raise ValueError("unexpected Workshop folder")
        replaces = re.findall(r'(?im)^\s*replace_path\s*=\s*"([^"]+)"\s*$', text)
        if len(replaces) != len(re.findall(r"(?im)^\s*replace_path\s*=", text)):
            raise ValueError("unsupported replacement path syntax")
        yield i, mod, ref, descriptor, replaces


def sources(profile, mods, root):
    """Resolve the TFR replacement and later overrides in launcher order."""
    records = {}
    tables = {FOLDER: {}, TAGS: {}}
    total = 0
    for i, mod, ref, descriptor, replaces in workshop(profile, mods, root):
        records[f"{i}/{ref}"] = descriptor
        total += len(descriptor)
        if total > 4 * LIMIT:
            raise ValueError("oversized Workshop manifest")
        if i == 0 and str(FOLDER) not in replaces:
            raise ValueError("unrecognized TFR strategy layout")
        if i and any(p in {"common", str(FOLDER), str(TAGS)} for p in replaces):
            raise ValueError("another mod replaces TFR strategies or countries")
        for folder, table in tables.items():
            parent = mod / folder
            if parent.parent.is_symlink() or parent.is_symlink():
                raise ValueError("linked content directory")
            if not parent.exists():
                continue
            for path in parent.iterdir():
                if path.name.startswith("."):
                    continue
                if path.is_dir() or path.is_symlink():
                    raise ValueError("unsupported nested content")
                if path.suffix.lower() != ".txt":
                    continue
                if not re.fullmatch(r"[A-Za-z0-9_.-]+\.txt", path.name):
                    raise ValueError("unsupported Workshop filename")
                if path.name not in table and path.name.lower() in {x.lower() for x in table}:
                    raise ValueError("ambiguous case in Workshop filenames")
                data = read_file(path)
                total += len(data)
                if total > 4 * LIMIT or len(records) > 1024:
                    raise ValueError("Workshop rule inputs exceed the trial budget")
                records[f"{i}/{folder}/{path.name}"] = data
                table[path.name] = data
    tags = set()
    for data in tables[TAGS].values():
        tags.update(re.findall(rb'(?m)^([A-Z]{3})[ \t]*=[ \t]*"countries/', data))
    return tables[FOLDER], tags, digest(records)


def digest(files):
    sha = hashlib.sha256()
    for name, data in sorted(files.items()):
        sha.update(name.encode() + b"\0" + hashlib.sha256(data).digest())
    return sha.hexdigest()


def build(profile, mods, mode, root=DEFAULT_ROOT):
    source, tags, revision = sources(profile, mods, root)
    filtered, changes = eligibility.compile_filters(source, tags)
    if not filtered or mode not in MODES:
        raise ValueError("no applicable AI strategy experiment")
    original = {name: source[name] for name in filtered}
    output = filtered if mode == "indexed" else original
    if mode in ai_probe.MODES:
        output = ai_probe.instrument(source, changes, mode)
    details = {
        "mode": mode,
        "source_sha256": revision,
        "control_sha256": digest(original),
        "indexed_sha256": digest(filtered),
        "files": len(filtered),
        "rules": sum(len(edits) for edits in changes.values()),
        "layer_bytes": sum(map(len, output.values())),
    }
    if mode in ai_probe.MODES:
        details.update(files=len(output), rules=1)
    return source, output, details


def prepare(profile, mods, mode, root=DEFAULT_ROOT):
    _, output, details = build(profile, mods, mode, root)
    folder = profile / "mod/mac_test_clock" / FOLDER
    folder.mkdir()
    for name, raw in output.items():
        with (folder / name).open("xb") as f:
            f.write(raw)
    return details


def verify(profile, mods, before, root=DEFAULT_ROOT):
    source, expected, details = build(profile, mods, before["mode"], root)
    folder = profile / "mod/mac_test_clock" / FOLDER
    if (
        details != before
        or folder.is_symlink()
        or set(expected) != {path.name for path in folder.iterdir()}
        or any(read_file(folder / name) != raw for name, raw in expected.items())
    ):
        raise ValueError("AI source or generated layer changed during the trial")
    log = (profile / "logs/setup.log").read_text(errors="replace")
    loaded = re.findall(r"AI strategies loaded 'common/ai_strategy/([^']+)' #(\d+)", log)
    if len(loaded) != len(source) or {name for name, _ in loaded} != set(source):
        raise ValueError("incomplete or unexpected AI strategy loading")
    errors = (profile / "logs/error.log").read_text(errors="replace")
    warnings = sorted(
        line.split("]: ", 1)[-1]
        for line in errors.splitlines()
        if "common/ai_strategy/" in line.lower()
    )
    if before["mode"] in ai_probe.MODES:
        details["probe"] = ai_probe.count((profile / "logs/game.log").read_bytes())
    return dict(
        details,
        loaded_sha256=hashlib.sha256(json.dumps(loaded).encode()).hexdigest(),
        warnings=len(warnings),
        warnings_sha256=hashlib.sha256("\n".join(warnings).encode()).hexdigest(),
    )
