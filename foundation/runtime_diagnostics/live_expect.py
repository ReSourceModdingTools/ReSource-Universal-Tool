"""Values out of printed lines, and whether they are what somebody expected."""

from __future__ import annotations

import operator
import re

# key=value as people print it: a quoted text, a vector or 1 word.
FIELD = re.compile(r'(?<![\w.])([A-Za-z_][\w.]*)\s?=\s?("[^"]*"|<[^>]*>|\([^)]*\)|[^\s,;]+)')
EXPECT = re.compile(r'\s*([A-Za-z_][\w.]*)\s*(==|!=|<=|>=|=|<|>)\s*(.*?)\s*')
# How a value is compared; the last 4 need numbers.
HOW = {'=': operator.eq, '==': operator.eq, '!=': operator.ne, '<': operator.lt, '<=': operator.le, '>': operator.gt, '>=': operator.ge}
RANGE = re.compile(r'(-?[\d.]+)\.\.(-?[\d.]+)')


def typed(text):
    """The value a printed text stands for: number, true or false, vector or text."""
    text = text.strip()
    if text[:1] == '"' and text[-1:] == '"' and len(text) > 1:
        return text[1:-1]
    if text[:1] in '<(' and text[-1:] in '>)' and len(text) > 1:
        parts = [typed(part) for part in re.split(r'[,\s]+', text[1:-1].strip())]
        return parts if all(isinstance(part, (int, float)) for part in parts) else text
    if text.lower() in ('true', 'false'):
        return text.lower() == 'true'
    for kind in (int, float):
        try:
            return kind(text)
        except ValueError:
            pass
    return text


def fields(text):
    return {key: typed(value) for key, value in FIELD.findall(text)}


def known_values(rows, value=None):
    """Every printed or returned value by its name; the last one printed counts."""
    out = {}
    for one in rows:
        out |= fields(one['text'])
    if value is not None:
        out['value'] = value
        if isinstance(value, dict):
            out |= value
    return out


def check(expected, rows, values, convar):
    """[{expect, met, real}] for lines and values. convar: reads a console variable by name, None when there is none."""
    return [_check(text, rows, values, convar) for text in expected]


def _check(text, rows, values, convar):
    match = EXPECT.fullmatch(text)
    if not match:
        found = next((one['text'] for one in rows if text.casefold() in one['text'].casefold()), None)
        return dict(expect=text, met=found is not None, real=found)
    name, how, wanted = match.groups()
    if name in values:
        real = values[name]
    else:
        printed = convar(name)
        if printed is None:
            return dict(expect=text, met=False, real=None, why=f'Nothing printed {name}, and it is not a console variable')
        real = typed(printed)
    if limits := RANGE.fullmatch(wanted):
        low, high = map(float, limits.groups())
        inside = _number(real) and low <= real <= high
        return dict(expect=text, met=inside if how in ('=', '==') else how == '!=' and not inside, real=real)
    return dict(expect=text, met=_compare(real, how, typed(wanted)), real=real)


def _number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def _compare(real, how, wanted):
    # The game prints a switch as 0 or 1.
    if isinstance(real, bool) != isinstance(wanted, bool):
        real, wanted = (int(v) if isinstance(v, bool) else v for v in (real, wanted))
    if HOW[how] not in (operator.eq, operator.ne) and not (_number(real) and _number(wanted)):
        return False
    return HOW[how](real, wanted)
