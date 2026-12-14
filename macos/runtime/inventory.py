"""Read aggregate counts from a private HOI4 1.20.2 text autosave in one pass."""

import re

COUNTRY = re.compile(rb"\t([A-Z0-9]{3})=\{")
UNITS = {b"\t\t\tdivision={": 0, b"\t\t\t\t\tship={": 1}
AIR = {b"\t\t\tair_wings={": 2}
WAR = b"\t\t\t\t\twar_relation={"
KINDS = ("divisions", "ships", "wings")


def party(lines, role):
    data = next(lines, b"").strip()
    match = re.fullmatch(role + rb'="([A-Z0-9]{3})"', data)
    if not match:
        raise ValueError("unknown war relation")
    return match[1].decode("ascii")


def bounded_lines(stream):
    while True:
        data = stream.readline(1 << 20)
        if not data:
            return
        if len(data) == 1 << 20:
            raise ValueError("unexpected save line length")
        yield data


def read(path):
    if path.is_symlink() or not path.is_file():
        raise ValueError("expected a regular autosave")
    table = {}
    belligerents = set()
    section = tag = None
    with path.open("rb") as stream:
        lines = bounded_lines(stream)
        if next(lines, b"").strip() != b"HOI4txt":
            raise ValueError("need a HOI4 text save")
        for line in lines:
            if line.startswith(b"\t\t"):
                if tag is None:
                    continue
                key = line.rstrip()
                idx = section.get(key)
                if idx is not None:
                    table[tag][idx] += 1
                elif section is UNITS and key == WAR:
                    first, second = party(lines, b"first"), party(lines, b"second")
                    if first == second or tag not in (first, second):
                        raise ValueError("inconsistent saved war relation")
                    belligerents.update([first, second])
            elif line.startswith(b"\t"):
                match = COUNTRY.fullmatch(line.rstrip())
                if section and match:
                    tag = match[1].decode("ascii")
                    table.setdefault(tag, [0, 0, 0])
                elif line.rstrip() == b"\t}":
                    tag = None
            elif line.startswith(b"countries={"):
                if section is not None:
                    raise ValueError("duplicate countries section")
                section = UNITS
                tag = None
            elif line.startswith(b"strategic_air={"):
                if section is not UNITS:
                    raise ValueError("unexpected air section")
                section = AIR
                tag = None
    if section is not AIR or not table or not belligerents.issubset(table):
        raise ValueError("missing unit or war data")

    def counts(tags):
        return {key: sum(table[t][i] for t in tags) for i, key in enumerate(KINDS)}

    return dict(
        world=counts(table), at_war=counts(belligerents), countries_at_war=sorted(belligerents)
    )
