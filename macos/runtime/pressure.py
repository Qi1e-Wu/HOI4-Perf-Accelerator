"""Opt-in TFR load fixture for a newly generated private monthly autosave."""

from collections import defaultdict
import json
from pathlib import Path
import re

import inventory
from ai_overlay import DEFAULT_ROOT, TFR, read_file

# These tags and conflicts describe the test fixture, not a predicted campaign.
TAGS = "JAP PAK RAJ PRC SWE KOR CHI FIN MEX AFG CAR LBA SOM YEM HRL SHB TAL AAS HOU CPC".split()
PAIRS = [("JAP", "KOR"), ("PRC", "CHI"), ("RAJ", "PAK"), ("SWE", "FIN"), ("MEX", "SWE")]
FLEETS = (500, 750, 1000)
OBS = "[?num_divisions] [?num_ships] [?num_deployed_planes]"
SCRIPT = Path("common/on_actions/zz_trial_units.txt")


def load(units, tag, key):
    path = units / f"{tag}_{key}.txt"
    return re.sub(r"#[^\r\n]*", "", read_file(path).decode("utf-8-sig"))


def literal(name):
    # Preserve references to local model/template names only. Reject macros,
    # escaped content, newlines and script delimiters.
    if not re.fullmatch(r"[\w .'/()-]{1,128}", name):
        raise ValueError("unsupported TFR unit name")
    return f'"{name}"'


def land(units, tag):
    kind = "2020_nsb" if (units / f"{tag}_2020_nsb.txt").exists() else "2020"
    text = load(units, tag, kind)
    templates = []
    for body in re.findall(r"\bdivision\s*=\s*\{([^{}]+)\}", text):
        place = re.search(r"\blocation\s*=\s*([0-9]{1,6})\b", body)
        model = re.search(r'\bdivision_template\s*=\s*"([^"\n]+)"', body)
        if place and model:
            templates.append((place[1], literal(model[1])))
    if not templates:
        raise ValueError(f"missing TFR division reference for {tag}")
    for i in range(125):
        where, template = templates[i % len(templates)]
        yield (
            f'division = {{ name = "Trial {tag} {i}" location = {where} '
            f"division_template = {template} start_experience_factor = 0.3 }}\n"
        )


def sea(units, tag, count):
    text = load(units, tag, "2000_naval_mtg")
    base = re.search(r"\bnaval_base\s*=\s*([0-9]{1,6})\b", text)
    for line in text.splitlines():
        if not re.match(r"\s*ship\s*=", line):
            continue
        keys = re.search(
            r"\bdefinition\s*=\s*(\w{1,96})\s+equipment\s*=\s*\{\s*(\w{1,96})\s*=", line
        )
        model = re.search(r'version_name\s*=\s*"([^"\n]+)"', line)
        if keys and model and base:
            break
    else:
        raise ValueError(f"missing TFR fleet reference for {tag}")
    yield (
        f'fleet = {{ name = "Trial" naval_base = {base[1]} '
        f'task_force = {{ name = "Trial" location = {base[1]}\n'
    )
    variant = literal(model[1])
    for i in range(count):
        yield (
            f'ship = {{ name = "Trial {tag} {i}" definition = {keys[1]} '
            f"equipment = {{ {keys[2]} = {{ amount = 1 owner = {tag} version_name = {variant} }} }} }}\n"
        )
    yield "} }\n"


def usable_base(states, tag, station):
    # The scenario file can refer to a state without an air base. Restrict this
    # fixture to locally corroborated references, then still check deployment.
    if states.is_symlink() or not states.is_dir():
        raise ValueError("missing local TFR state definitions")
    matches = list(states.glob(station + "-*.txt"))
    if len(matches) != 1:
        return False
    text = re.sub(r"#[^\r\n]*", "", read_file(matches[0]).decode("utf-8-sig"))
    return bool(
        re.search(r"(?m)^[ \t]*id\s*=\s*" + re.escape(station) + r"\b", text)
        and re.search(r"(?m)^[ \t]*owner\s*=\s*" + re.escape(tag) + r"\b", text)
        and re.search(r"(?m)^[ \t]*air_base\s*=\s*[1-9][0-9]*\b", text)
    )


def air(units, tag):
    text = load(units, tag, "2020_air_bba")
    models = re.findall(
        r"\b([0-9]{1,6})\s*=\s*\{\s*(small_plane_airframe_\w{1,48})\s*=\s*\{"
        r'[^{}]*?version_name\s*=\s*"([^"\n]+)"',
        text,
    )
    available = {
        station
        for station in {row[0] for row in models}
        if usable_base(units.parent / "states", tag, station)
    }
    models = [row for row in models if row[0] in available]
    if not models:
        raise ValueError(f"missing TFR air reference for {tag}")
    entries = defaultdict(list)
    for i in range(200):
        station, key, variant = models[i % len(models)]
        entries[station].append(
            f'{key} = {{ owner = "{tag}" amount = 100 version_name = {literal(variant)} }}\n'
        )
    yield "air_wings = {\n"
    for station, group in entries.items():
        yield f"{station} = {{\n"
        yield from group
        yield "}\n"
    yield "}\n"


def count_wars(phase):
    return (
        "every_country = { limit = { has_war = yes } "
        f'log = "MAC_COUNTRY {phase} [THIS.GetTag]" }}'
    )


def prepare(profile, ships, root=DEFAULT_ROOT):
    order = json.loads((profile / "dlc_load.json").read_text())["enabled_mods"]
    if (
        ships not in FLEETS
        or not order
        or order[0] != f"mod/ugc_{TFR}.mod"
        or order[-1] != "mod/mac_test_clock.mod"
    ):
        raise ValueError("expected a TFR trial with a 500, 750 or 1000 ship fixture")
    src = root / TFR / "history/units"
    if any(path.is_symlink() for path in (src, src.parent, src.parent.parent)):
        raise ValueError("unexpected linked TFR content")
    mod = profile / "mod/mac_test_clock"
    leaf = mod / "history/units"
    leaf.mkdir(parents=True)
    # Only the private seed profile has this effect. Run once during the day
    # before the monthly save so the AI has little time to alter the fixture.
    script = [
        "on_actions = { on_daily_USA = { effect = { if = {",
        "limit = { date > 2020.1.31 date < 2020.2.1 }",
    ]
    for i, tag in enumerate(TAGS):
        name = f"MAC_TEST_UNIT_{tag}"
        with (leaf / f"{name}.txt").open("x", encoding="utf-8-sig") as f:
            f.write("units = {\n")
            f.writelines(land(src, tag))
            if i < 5:
                f.writelines(sea(src, tag, ships // 5))
            f.write("}\n")
            if i < 5:
                f.writelines(air(src, tag))
        script.append(
            f'{tag} = {{ log = "MAC_LOAD before {tag} {OBS}" '
            f'load_oob = "{name}" log = "MAC_LOAD after {tag} {OBS}" }}'
        )
    script.append(count_wars("before"))
    for left, right in PAIRS:
        script.append(
            f"{left} = {{ declare_war_on = {{ target = {right} type = annex_everything }} }}"
        )
    script.extend([count_wars("after"), "} } } }"])
    with (mod / SCRIPT).open("x", encoding="utf-8") as f:
        f.write("\n".join(script) + "\n")


def check_creation(log, ships):
    """Validate the actual increments independently for each country."""
    pattern = re.compile(
        r"^\[\d+:\d+:\d+\]\[(\d+\.\d+\.\d+\.\d+)\]: MAC_LOAD "
        r"(before|after) ([A-Z]{3}) (\d+) (\d+) (\d+)\r?$",
        re.M,
    )
    records = pattern.findall(log)
    if (
        ships not in FLEETS
        or len(records) != 2 * len(TAGS)
        or len({entry[0] for entry in records}) != 1
        or not re.fullmatch(r"2020\.0?1\.31\.0?8", records[0][0])
    ):
        raise ValueError("missing or repeated unit deployment")
    for idx, tag in enumerate(TAGS):
        a, b = records[2 * idx : 2 * idx + 2]
        extra = [int(y) - int(x) for x, y in zip(a[3:], b[3:])]
        expected = [125, ships // 5, 20000] if idx < 5 else [125, 0, 0]
        if a[1:3] != ("before", tag) or b[1:3] != ("after", tag) or extra != expected:
            raise ValueError(f"unexpected {tag} unit counts or sequence")
    wars = {}
    for phase in ("before", "after"):
        tags = re.findall(
            r"^\[\d+:\d+:\d+\]\["
            + re.escape(records[0][0])
            + r"\]: MAC_COUNTRY "
            + phase
            + r" ([A-Z0-9]{3})\r?$",
            log,
            re.M,
        )
        if not tags or len(tags) != len(set(tags)):
            raise ValueError("missing or repeated country observations")
        wars[phase] = sorted(tags)
    return dict(
        created_at=records[0][0],
        added_divisions=2500,
        added_ships=ships,
        added_planes=100000,
        requested_wings=1000,
        war_before=wars["before"],
        war_after=wars["after"],
    )


def verify(profile, ships, saved):
    logs = profile / "logs"
    errors = (logs / "error.log").read_text(errors="replace").lower()
    if any(mark in errors for mark in ("mac_test_unit_", "zz_trial_units.txt")):
        raise ValueError("engine rejected a load fixture entry")
    result = check_creation((logs / "game.log").read_text(errors="replace"), ships)
    snapshot = inventory.read(saved)
    target = sorted(TAGS)
    return dict(
        result,
        save=snapshot,
        same_20_at_save=result["war_after"] == target == snapshot["countries_at_war"],
    )
