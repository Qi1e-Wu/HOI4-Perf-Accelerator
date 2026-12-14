"""Conservative reader for named Clausewitz assignment blocks in local game rules.

Keep original byte offsets. Unknown syntax aborts the experiment. This deliberately does not implement scripted macros or mixed lists.
"""

from dataclasses import dataclass
import re

TOKEN = re.compile(
    rb'\s+|\#[^\r\n]*|"(?:[^"\\\r\n]|\\[^\r\n])*"|[{}]|[!<>]=|[=<>]|[a-zA-Z0-9_.:@-]+'
)


@dataclass(frozen=True)
class Entry:
    key: bytes
    op: bytes
    value: object
    offset: int
    end: int

    def named(self, key):
        return tuple(e for e in self.value if e.key == key) if isinstance(self.value, tuple) else ()


def tokens(data):
    pos = 3 if data.startswith(b"\xef\xbb\xbf") else 0
    while pos < len(data):
        token = TOKEN.match(data, pos)
        if not token:
            raise ValueError("unsupported token")
        value = token[0]
        if not value.isspace() and not value.startswith(b"#"):
            yield value, pos
        pos = token.end()


def parse(data, *, decisions=False):
    """Return an ordered tree with duplicates, rejecting ambiguous files."""
    it = iter(tokens(data))
    operators = (b"=", b"<", b">", b"!=", b"<=", b">=")

    def block(depth, key=None):
        if depth > 64:
            raise ValueError("deeply nested rule")
        if key == b"states" or (
            decisions and key and key.lower() in (b"targets", b"resources", b"remove_ideas")
        ):
            # Lists cannot contain assignments or supply predicates to the index.
            allowed = rb"[0-9]+" if key == b"states" else rb"[A-Za-z0-9_]+"
            for item, at in it:
                if item == b"}":
                    return (), at + 1
                if not re.fullmatch(allowed, item):
                    raise ValueError("unsupported literal list")
            raise ValueError("unterminated literal list")
        items = []
        for name, pos in it:
            if name == b"}" and depth:
                return tuple(items), pos + 1
            if not re.fullmatch(rb"[A-Za-z0-9_.:@-]+", name):
                raise ValueError("invalid rule name")
            op, _ = next(it, (None, 0))
            value, start = next(it, (None, 0))
            if op not in operators or value is None or value == b"}" or value in operators:
                raise ValueError("invalid assignment")
            if value == b"{":
                if op != b"=":
                    raise ValueError("invalid block operator")
                value, end = block(depth + 1, name)
            else:
                end = start + len(value)
            items.append(Entry(name, op, value, pos, end))
        if depth:
            raise ValueError("unterminated block")
        return tuple(items), len(data)

    return block(0)[0]
