"""Source resource/config KeyValues parser, preserving conditions and comments."""

import re
from dataclasses import dataclass, field
from modules.ReInterface.rui.weapon_config import _tokens


@dataclass
class Entry:
    key: str
    value: str | None = None
    children: list = field(default_factory=list)
    condition: str = ""


def parse(text):
    # Source resources permit comments immediately after an unquoted value.
    # Preserve quoted paths/strings while removing both line and block comments.
    text = re.sub(
        r'"(?:\\.|[^"\\])*"|//[^\r\n]*|/\*[\s\S]*?\*/',
        lambda match: match.group(0) if match.group(0).startswith('"') else '',
        text,
    )
    tokens = list(_tokens(text))
    cursor = 0

    def take():
        nonlocal cursor
        if cursor >= len(tokens):
            raise ValueError("KeyValues text ends inside an entry")
        cursor += 1
        return tokens[cursor - 1]

    def block(nested=False):
        nonlocal cursor
        out = []
        while cursor < len(tokens):
            key = take()
            if not key.quoted and key.value == "}":
                if not nested:
                    raise ValueError("Unexpected closing brace near " + text[max(0, key.start - 160) : key.end])
                return out
            value = take()
            prefix_condition = ""
            if not value.quoted and value.value.startswith("["):
                begin = value.start
                while not value.value.endswith("]"):
                    value = take()
                prefix_condition = text[begin : value.end]
                value = take()
            if not value.quoted and value.value == "{":
                item = Entry(key.value, children=block(True))
            else:
                item = Entry(key.value, value.value)
            item.condition = prefix_condition
            if cursor < len(tokens) and not tokens[cursor].quoted and tokens[cursor].value.startswith("["):
                condition = take()
                begin = condition.start
                while not condition.value.endswith("]"):
                    condition = take()
                item.condition = text[begin : condition.end]
            out.append(item)
        if nested:
            raise ValueError("Unterminated block")
        return out

    return block()
