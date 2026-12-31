"""Markdown tables of an engine reference, found by their heading. The row count a heading states is checked."""
from __future__ import annotations

import html
import json
import re
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402


class TableError(ValueError):
    pass


def cell(text: str) -> str:
    text = text.strip()
    if len(text) > 1 and text[0] == text[-1] == '`' and '`' not in text[1:-1]:
        return text[1:-1].replace('\\|', '|')
    return html.unescape(text.replace('\\|', '|'))


def codes(text: str) -> list[str]:
    return re.findall(r'`([^`]+)`', text)


class Reference:
    def __init__(self, path: Path):
        self.path = path
        self.lines = path.read_text('utf-8').splitlines()
        self.heads = [(i, line) for i, line in enumerate(self.lines) if re.match(r'#+ ', line)]

    def headings(self, pattern: str) -> list[tuple[int, re.Match]]:
        found = [(i, m) for i, line in self.heads if (m := re.match(pattern, line))]
        if not found:
            raise TableError(f'{self.path.name}: no heading matches {pattern}')
        return found

    def section(self, start: int) -> list[str]:
        end = next((i for i, _ in self.heads if i > start), len(self.lines))
        return self.lines[start + 1:end]

    def table(self, start: int, count: int | None = None) -> list[dict[str, str]]:
        """Rows below a heading, as raw cells by column name."""
        rows, seen = [], False
        for line in self.section(start):
            if line.startswith('|'):
                seen = True
                rows.append([c.strip() for c in re.split(r'(?<!\\)\|', line)[1:-1]])
            elif seen:
                break
        title = self.lines[start]
        if len(rows) < 2:
            raise TableError(f'line {start + 1}: no table below "{title}"')
        header, rows = rows[0], rows[2:]
        for row in rows:
            if len(row) != len(header):
                raise TableError(f'line {start + 1}: a row of "{title}" has {len(row)} cells, not {len(header)}: {row[0]}')
        if count is not None and len(rows) != count:
            raise TableError(f'line {start + 1}: "{title}" states {count} rows, the table has {len(rows)}')
        return [dict(zip(header, row)) for row in rows]


def write_table(path: Path, head: dict, key: str, rows: list[dict]) -> None:
    """One row per line, so two builds can be compared."""
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(head, ensure_ascii=False, indent=1)[:-2]
    body = ',\n'.join('  ' + json.dumps(row, ensure_ascii=False, separators=(',', ':')) for row in rows)
    temporary = path.with_name(path.name + '.tmp')
    temporary.write_text(f'{text},\n "{key}": [\n{body}\n ]\n}}\n', 'utf-8', newline='\n')
    rut_scratch.replace(temporary, path)
