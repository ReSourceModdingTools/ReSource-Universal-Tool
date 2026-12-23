"""Lossless reader for the engine's line formats (selector files, schedule file, behaviors.txt).

A document is a list of lines. Each line keeps its original bytes; an edit replaces, inserts or removes whole
lines, so everything that is not edited is written back byte for byte.
"""

from dataclasses import dataclass, field
from pathlib import Path
import re

BOM = b"\xef\xbb\xbf"


@dataclass
class Line:
    raw: str  # with its own line ending
    number: int = 0  # 1-based line in the file that was read; 0 for a new line
    words: list = field(default_factory=list)

    @property
    def ending(self):
        return self.raw[len(self.raw.rstrip("\r\n")) :]


class LineText:
    def __init__(self, text, comment, bom=False):
        self.comment, self.bom = comment, bom
        self.lines = [self.line(raw, number) for number, raw in enumerate(re.findall(r"[^\n]*\n|[^\n]+", text), 1)]
        self.newline = "\r\n" if "\r\n" in text else "\n"

    @classmethod
    def read(cls, path, comment):
        data = Path(path).read_bytes()
        bom = data.startswith(BOM)
        return cls((data[len(BOM) :] if bom else data).decode("utf-8", "surrogateescape"), comment, bom)

    def line(self, raw, number=0):
        return Line(raw, number, raw.split(self.comment, 1)[0].split())

    @property
    def text(self):
        return "".join(line.raw for line in self.lines)

    def data(self):
        return (BOM if self.bom else b"") + self.text.encode("utf-8", "surrogateescape")

    def replace_words(self, index, text):
        """New statement on a line; indentation, trailing comment and line ending stay."""
        line = self.lines[index]
        body = line.raw[: len(line.raw) - len(line.ending)]
        code = body.split(self.comment, 1)[0]
        indent = code[: len(code) - len(code.lstrip())]
        tail = body[len(code.rstrip()) :]
        self.lines[index] = self.line(indent + text + tail + line.ending, line.number)

    def insert(self, index, text):
        if index and not self.lines[index - 1].ending:
            previous = self.lines[index - 1]
            self.lines[index - 1] = self.line(previous.raw + self.newline, previous.number)
        self.lines.insert(index, self.line(text + self.newline))

    def remove(self, index):
        del self.lines[index]

    def move(self, source, target):
        """Moves a line so that it ends up before the line now at target."""
        line = self.lines.pop(source)
        if source < target:
            target -= 1
        if not line.ending:
            line = self.line(line.raw + self.newline, line.number)
        self.lines.insert(target, line)
        for index in range(len(self.lines) - 1):
            if not self.lines[index].ending:
                self.lines[index] = self.line(self.lines[index].raw + self.newline, self.lines[index].number)

    def indent(self, index):
        raw = self.lines[index].raw
        return raw[: len(raw) - len(raw.lstrip(" \t"))]
