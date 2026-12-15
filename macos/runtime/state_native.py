"""Translate the approved literal subset to the local C++ state compiler."""

from pathlib import Path
import subprocess


class Program:
    def __init__(self, states):
        self.states = sorted(states)
        self.aliases = {}
        self.rows = []
        self.total = 0

    def _row(self, kind, values):
        self.total += len(values)
        if self.total > 1 << 18 or len(self.rows) >= 1024 or not values:
            raise ValueError("state compiler program exceeds limits")
        self.rows.append(f"{kind} {len(values)} " + " ".join(map(str, values)))
        return -len(self.rows)

    def _terms(self, index, terms):
        # Called only after Selectors.resolve proved each branch is a literal
        # or a closed named disjunction. Preserve alias sharing and duplicates.
        values = []
        for term in terms:
            if term.key == b"state":
                values.append(int(term.value))
                continue
            if term.key not in self.aliases:
                nested = index.definitions[term.key].value[0].value
                self.aliases[term.key] = self._row("A", self._terms(index, nested))
            values.append(self.aliases[term.key])
        return values

    def trigger(self, index, terms):
        self._row("T", self._terms(index, terms))

    def compile(self, compiler, triggers, decisions):
        # No executable or path is ever resolved from a Workshop file.
        path = Path(compiler).resolve(strict=True)
        rows = list(self.rows) + [f"D 1 {e.states[0]}" for e in decisions]
        program = "\n".join(
            [f"{len(self.states)} {len(rows)}", " ".join(map(str, self.states)), *rows]
        )
        try:
            result = subprocess.run(
                [str(path)], input=program.encode("ascii"), capture_output=True, timeout=15
            )
        except subprocess.TimeoutExpired as error:
            raise ValueError("state compiler timed out") from error
        if result.returncode:
            raise ValueError("state compiler rejected the map")
        edits = [*triggers, *decisions]
        parts = result.stdout.split(b"\n")
        if len(parts) != len(edits) + 1 or parts[-1]:
            raise ValueError("incomplete state compiler output")
        # No partial publication, including if a different binary is supplied.
        for edit, text in zip(edits, parts):
            if edit.replacement() != text:
                raise ValueError("native state rule differs from reference")
        return dict(zip(edits, parts))
