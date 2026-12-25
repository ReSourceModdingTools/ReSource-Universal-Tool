"""Menu layout files: read, inline the inherited properties, write."""

import copy
from dataclasses import dataclass, field
import re

from weapon_config import _tokens


@dataclass
class Entry:
    key: str
    value: str | None = None
    children: list = field(default_factory=list)
    condition: str = ''

    def get(self, key, default=None):
        return next((n.value for n in self.children if n.key.casefold() == key.casefold() and n.value is not None), default)

    def set(self, key, value):
        self.children = [n for n in self.children if n.key.casefold() != key.casefold()] + [Entry(key, str(value))]


def entry(key, **values):
    return Entry(key, children=[Entry(k, str(v)) for k, v in values.items()])


def parse(text):
    # A comment can follow an unquoted value directly, which the shared tokenizer reads as part of it.
    text = re.sub(
        r'"(?:\\.|[^"\\])*"|//[^\r\n]*|/\*[\s\S]*?\*/',
        lambda m: m[0] if m[0].startswith('"') else '',
        text,
    )
    tokens, at = list(_tokens(text)), 0

    def condition():
        nonlocal at
        if at >= len(tokens) or tokens[at].quoted or not tokens[at].value.startswith('['):
            return ''
        begin = tokens[at].start
        while not tokens[at].value.endswith(']'):
            at += 1
        at += 1
        return text[begin : tokens[at - 1].end]

    def block(nested=False):
        nonlocal at
        out = []
        while at < len(tokens):
            key = tokens[at]
            at += 1
            if not key.quoted and key.value == '}':
                if not nested:
                    raise ValueError(f'Unexpected closing brace near {text[max(0, key.start - 160):key.end]}')
                return out
            before = condition()
            value = tokens[at]
            at += 1
            opens = not value.quoted and value.value == '{'
            item = Entry(key.value, children=block(True)) if opens else Entry(key.value, value.value)
            item.condition = condition() or before
            out.append(item)
        if nested:
            raise ValueError('A block is not closed')
        return out

    return block()


def quote(text):
    return '"' + str(text).replace('\\', '\\\\').replace('"', '\\"') + '"'


def render(nodes, indent=0):
    lines, tab = [], '    ' * indent
    for node in nodes:
        condition = ' ' + node.condition if node.condition else ''
        if node.value is not None:
            lines.append(f'{tab}{quote(node.key)} {quote(node.value)}{condition}')
        else:
            inner = [render(node.children, indent + 1)] if node.children else []
            lines += [tab + quote(node.key), tab + '{', *inner, tab + '}' + condition]
    return '\n'.join(lines)


def descendants(nodes):
    for node in nodes:
        yield node
        yield from descendants(node.children)


class Scheme:
    """The property sets that layouts inherit from."""

    def __init__(self, text):
        self.sets = {}
        for node in descendants(parse(text)):
            if node.value is None:
                self.sets.setdefault(node.key.casefold(), node.children)

    def expand(self, nodes, stack=()):
        own = [copy.deepcopy(n) for n in nodes if n.key.casefold() != 'inheritproperties']
        keys, inherited = {n.key.casefold() for n in own}, []
        for node in nodes:
            if node.key.casefold() != 'inheritproperties':
                continue
            name = node.value.casefold()
            if name in stack:
                raise ValueError(f'The layout properties {name} inherit from themselves')
            if name not in self.sets:
                raise ValueError(f'The layout properties {name} are missing')
            inherited += [n for n in self.expand(self.sets[name], (*stack, name)) if n.key.casefold() not in keys]
        for node in own:
            if node.value is None:
                node.children = self.expand(node.children, stack)
        return inherited + own
