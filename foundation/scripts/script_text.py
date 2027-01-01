"""Reading game scripts as 1 side sees them: without comments and without the #if branches of the others."""

import re

_CODE = re.compile(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', re.S)


def strip_comments(text):
    """Text without comments; strings and line numbers stay."""
    return _CODE.sub(lambda m: m.group() if m.group()[0] == '"' else "\n" * m.group().count("\n") or " ", text)


def condition(text, flags):
    """An #if or When expression with the given names true and every other name false."""
    words = re.findall(r"&&|\|\||!|\(|\)|\w+|\S", text)
    out = []
    for word in words:
        if word in ("&&", "||", "!"):
            out.append({"&&": " and ", "||": " or ", "!": " not "}[word])
        elif word in "()":
            out.append(word)
        elif re.fullmatch(r"\w+", word):
            out.append(str(bool(flags.get(word))))
        else:
            return False
    try:
        # Only True, False, and, or, not and brackets can be in the text here.
        return bool(eval("".join(out), {"__builtins__": {}}))
    except (SyntaxError, TypeError):
        return False


def active_text(text, flags):
    """Comment-free text with the lines of inactive #if branches emptied."""
    stack, out = [], []
    for line in strip_comments(text).split("\n"):
        head = re.match(r"\s*#\s*(if|elseif|else|endif)\b(.*)", line)
        if not head:
            out.append(line if all(row[0] for row in stack) else "")
            continue
        out.append("")
        kind, rest = head.groups()
        if kind == "if":
            on = condition(rest, flags)
            stack.append([on, on])
        elif stack and kind == "endif":
            stack.pop()
        elif stack:
            on = not stack[-1][1] and (kind == "else" or condition(rest, flags))
            stack[-1] = [on, stack[-1][1] or on]
    return "\n".join(out)
