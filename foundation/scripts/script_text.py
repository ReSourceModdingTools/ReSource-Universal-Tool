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


_FUNCTION = re.compile(r'(?:[\w<>,:\[\] \t]*\s)?function\s+\w+\s*\(')


def globals_first(text, base):
    """The script with every global declaration that base lacks above the first function, as the compiler demands ("Global declarations
    must be before all other functions"). Edits and mods each put declarations and functions behind a line of their own, so together
    they can stand in the wrong order. What base has stays where it is, and so does text that is right.
    A declaration keeps the #if around it. One in an #else or #elseif branch stays, and the script check names it."""
    newline = "\r\n" if "\r\n" in text else "\n"
    lines, known = text.split(newline), {line.strip() for line in base.splitlines()}
    rows = [re.sub(r'"(?:\\.|[^"\\])*"', '""', row).strip() for row in strip_comments(text.replace("\r\n", "\n")).split("\n")]
    first, depth, inside, moved, at = None, 0, [], [], 0
    while at < len(rows):
        start, row = at, rows[at]
        at += 1
        if head := re.match(r"#\s*(if|elseif|else|endif)\b", row):
            if head[1] == "if":
                inside.append((start, row))
            elif inside and head[1] == "endif":
                inside.pop()
            elif inside:
                inside[-1] = inside[-1][0], None
            continue
        if not depth and re.match(r"global\s", row):
            if re.match(r"global\s+(struct|enum)\b", row):  # up to the end of its block
                while at < len(rows) and ("{" not in (block := "".join(rows[start:at])) or block.count("{") != block.count("}")):
                    at += 1
            if first is not None and lines[start].strip() not in known and all(condition for _, condition in inside):
                moved.append((start, at, [condition for _, condition in inside]))
            continue
        if not depth and first is None and _FUNCTION.match(row):
            first = inside[0][0] if inside else start
        depth = max(0, depth + row.count("{") - row.count("}"))
    if not moved:
        return text
    while first and lines[first - 1].lstrip().startswith("//"):  # the comment of that function stays with it
        first -= 1
    heads = [line for start, end, around in moved for line in (*around, *lines[start:end], *["#endif"] * len(around))]
    gone = {i for start, end, _ in moved for i in range(start, end)}
    return newline.join(lines[:first] + heads + [line for i, line in enumerate(lines[first:], first) if i not in gone])
