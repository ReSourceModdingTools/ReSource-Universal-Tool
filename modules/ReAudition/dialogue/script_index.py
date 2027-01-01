"""What the installed game scripts define on each side: global functions, enums, constants and callbacks."""

from collections import namedtuple
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "foundation/scripts"))
from script_text import active_text, condition, strip_comments  # noqa: E402, F401

Param = namedtuple("Param", "type name default")
Function = namedtuple("Function", "name returns params file")
WORD = re.compile(r"[A-Za-z_]\w*")


def split_top(text, mark=","):
    """Split at a mark outside brackets and strings."""
    parts, depth, start, quote, at = [], 0, 0, False, 0
    while at < len(text):
        char = text[at]
        if quote:
            if char == "\\":
                at += 1
            elif char == '"':
                quote = False
        elif char == '"':
            quote = True
        elif char in "([{<":
            depth += 1
        elif char in ")]}>":
            depth -= 1
        elif char == mark and depth == 0:
            parts.append(text[start:at])
            start = at + 1
        at += 1
    parts.append(text[start:])
    return [part.strip() for part in parts if part.strip()]


def balanced(text, start):
    """Text inside the bracket that opens at start, and the position after it."""
    depth, quote, at = 0, False, start
    while at < len(text):
        char = text[at]
        if quote:
            if char == "\\":
                at += 1
            elif char == '"':
                quote = False
        elif char == '"':
            quote = True
        elif char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
            if not depth:
                return text[start + 1 : at], at + 1
        at += 1
    return None, len(text)


def parameters(text, definition=True):
    rows = []
    for part in split_top(text):
        pieces = split_top(part, "=")
        head, default = pieces[0], pieces[1] if len(pieces) > 1 else None
        match = re.fullmatch(r"(.*[\s>\])])([A-Za-z_]\w*)", head, re.S)
        if match:
            rows.append(Param(" ".join(match.group(1).split()), match.group(2), default))
        elif definition and WORD.fullmatch(head):
            rows.append(Param("var", head, default))
        else:
            rows.append(Param(" ".join(head.split()), "", default))
    return rows


def callback_type(text, types):
    """(return type, parameters) of a functionref type or a typedef of one, else None."""
    text = types.get(text.strip(), text.strip())
    match = re.match(r"(.*?)\bfunctionref\s*(?=\()", text, re.S)
    if not match:
        return None
    inner, _ = balanced(text, match.end())
    if inner is None:
        return None
    rows, used = [], set()
    for index, row in enumerate(parameters(inner, False)):
        name = row.name or "arg" + str(index + 1)
        while name in used:
            name += "_"
        used.add(name)
        rows.append(row._replace(name=name))
    return match.group(1).strip() or "void", rows


class ScriptIndex:
    """One side (SERVER or CLIENT) of the installed scripts."""

    def __init__(self, game, side, rules):
        root = Path(game) / rules["script_root"]
        listing = root / "scripts.rson"
        if not listing.is_file():
            raise ValueError(f"Game scripts not found: {listing}")
        self.root = root
        self.side, self.functions, self.enums, self.constants = side, {}, {}, {}
        self.types, self.called, self.words, self.texts = {}, set(), set(), {}
        flags = {**rules["script_flags"], side: True}
        files = []
        text = strip_comments(listing.read_text(encoding="utf-8", errors="replace"))
        for when, names in re.findall(r'When:\s*"([^"]*)"\s*Scripts:\s*\[([^\]]*)\]', text):
            if condition(when, flags):
                files += names.split()
        for name in dict.fromkeys(files):
            path = root / name
            if path.is_file():
                self._read(name, active_text(path.read_text(encoding="utf-8", errors="replace"), flags))

    def _read(self, name, text):
        self.texts[name] = text
        self.words.update(WORD.findall(text))
        self.called.update(re.findall(r"\b([A-Za-z_]\w*)\s*\(", text))
        exported = set(re.findall(r"^\s*global\s+function\s+(\w+)", text, re.M))
        for match in re.finditer(r"^[ \t]*([\w<>,\[\] \t]*?)\bfunction[ \t]+(\w+)[ \t]*(?=\()", text, re.M):
            if match.group(2) in exported:
                inner, _ = balanced(text, match.end())
                if inner is not None:
                    self.functions[match.group(2)] = Function(
                        match.group(2), match.group(1).strip() or "void", parameters(inner), name
                    )
        for match in re.finditer(r"\bglobal\s+enum\s+(\w+)\s*\{([^}]*)\}", text):
            self.enums[match.group(1)] = re.findall(r"^\s*(\w+)", match.group(2).replace(",", "\n"), re.M)
        for match in re.finditer(r"^\s*global\s+const\s+(?:\w+\s+)?(\w+)\s*=\s*([^\n]+)", text, re.M):
            self.constants[match.group(1)] = match.group(2).strip()
        for match in re.finditer(r"^\s*(?:global\s+)?typedef\s+(\w+)\s+([^\n]+)", text, re.M):
            self.types[match.group(1)] = match.group(2).strip()

    def callbacks(self):
        """Functions that take exactly 1 function without a return value: {name: (function, parameter, its parameters)}."""
        found = {}
        for name, function in self.functions.items():
            hooks = [(row, callback_type(row.type, self.types)) for row in function.params]
            hooks = [(row, kind) for row, kind in hooks if kind]
            if len(hooks) == 1 and hooks[0][1][0] == "void":
                found[name] = (function, hooks[0][0], hooks[0][1][1])
        return found

    def string_list(self, file, name):
        """The strings a script file assigns to a list, also in developer-only code, or None."""
        path = self.root / file
        text = strip_comments(path.read_text(encoding="utf-8", errors="replace")) if path.is_file() else ""
        match = re.search(rf"\b{re.escape(name)}\s*=\s*\[([^\]]*)\]", text)
        return re.findall(r'"([^"]*)"', match.group(1)) if match else None

    def string_arguments(self, function):
        """First-argument strings of every call to a function, for the names scripts register."""
        pattern = re.compile(rf'\b{re.escape(function)}\s*\(\s*"([^"]+)"')
        return {name for text in self.texts.values() for name in pattern.findall(text)}
