"""Holds what the game measured against what the files of the map say."""

from __future__ import annotations

from typing import NamedTuple


class Expected(NamedTuple):
    result: str  # hit, none or solid
    fraction: float = 1.0
    normal: tuple = (0.0, 0.0, 0.0)
    gate: int = 0
    contents: int = 0
    surface: str = '-'
    placed: int = -1


class Row(NamedTuple):
    number: int
    source: str
    way: str
    entities: bool
    start: tuple
    end: tuple
    radius: float
    half: float
    mask: int
    answers: str  # every possible answer as written; read when it is compared

    @property
    def expected(self):
        return tuple(map(_expected, self.answers.split('|')))


def _vector(text):
    return tuple(map(float, text.split()))


def _expected(text):
    if text in ('none', 'solid'):
        return Expected(text)
    fraction, x, y, z, gate, contents, rest = text.split(' ', 6)
    surface, placed = rest.rsplit(' ', 1)
    return Expected('hit', float(fraction), (float(x), float(y), float(z)), int(gate), int(contents), surface, int(placed))


def read_table(path):
    rows = []
    for line in path.read_text(encoding='utf-8').splitlines():
        number, source, way, entities, start, end, size, mask, expected = line.split('\t')
        radius, half = _vector(size)
        rows.append(
            Row(int(number), source, way, entities == '1', _vector(start), _vector(end), radius, half, int(mask),
                expected)
        )  # fmt: skip
    return rows


def point(row, fraction):
    return tuple(a + (b - a) * fraction for a, b in zip(row.start, row.end))


def difference(row, one, got, allowed):
    """Words for how the measured answer differs from 1 possible answer; empty when it is that answer."""
    if one.result == 'solid':
        return '' if got.starts_solid else 'not solid at the start'
    if got.starts_solid:
        return 'solid at the start'
    hit = got.fraction < 1
    if one.result == 'none':
        return 'hits where nothing is' if hit else ''
    if not hit:
        return 'passes through'
    a, b = point(row, one.fraction), point(row, got.fraction)
    off = abs(sum((q - p) * n for p, q, n in zip(a, b, one.normal)))
    if off > allowed['distance']:
        return 'stops too early' if got.fraction < one.fraction else 'stops too late'
    if sum(p * q for p, q in zip(one.normal, got.normal)) < allowed['normal']:
        return 'other direction of the surface'
    if got.contents not in (one.contents, one.gate):
        return 'other contents'
    if one.surface.casefold() != got.surface.casefold():
        return 'other surface type'
    return ''


# What is worst when no possible answer fits: the closest one names the difference.
ORDER = ('other surface type', 'other contents', 'other direction of the surface', 'stops too late', 'stops too early',
         'hits where nothing is', 'passes through', 'not solid at the start', 'solid at the start')  # fmt: skip


def compare(rows, answers, allowed):
    """[(row, answer, what differs, closest possible answer)] of every trace with a difference."""
    out = []
    for row, got in zip(rows, answers):
        words = [(difference(row, one, got, allowed), one) for one in row.expected]
        if all(word for word, _ in words):
            out.append((row, got, *min(words, key=lambda w: ORDER.index(w[0]))))
    return out
