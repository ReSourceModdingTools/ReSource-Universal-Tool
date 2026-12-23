"""Read flat legacy VMTs used by TF|2 particle materials."""

from pathlib import PurePosixPath
import re

TOKEN = re.compile(r'//[^\r\n]*|"([^"\r\n]*)"|([{}])|([^\s{}"]+)')


def read_particle_vmt(vmt):
    source = vmt.read_text(encoding="utf-8-sig")
    tokens = []
    offset = 0
    for match in TOKEN.finditer(source):
        if source[offset : match.start()].strip():
            raise ValueError("Malformed particle VMT.")
        offset = match.end()
        if match.lastindex is not None:
            tokens.append(match[match.lastindex])
    if (
        source[offset:].strip()
        or len(tokens) < 3
        or tokens[0] in ("{", "}")
        or tokens[1] != "{"
        or tokens[-1] != "}"
        or (len(tokens) - 3) % 2
    ):
        raise ValueError("Expected a flat particle VMT block.")
    values = {}
    for key, value in zip(tokens[2:-1:2], tokens[3:-1:2]):
        key = key.casefold()
        if not key.strip() or key in ("{", "}") or key in values or value in ("{", "}"):
            raise ValueError("Expected unique VMT keys without nested blocks.")
        values[key] = value
    return tokens[0].casefold(), values


def read_spritecard(vmt):
    shader, values = read_particle_vmt(vmt)
    if shader != "spritecard":
        raise ValueError(f"The particle VMT shader {shader!r} has no verified SpriteCard conversion.")
    return values


def base_texture_reference(value):
    reference = value.replace("\\", "/")
    if not re.fullmatch(r"[a-z0-9_/-]+(?:\.tga|\.vtf)?", reference, flags=re.IGNORECASE):
        raise ValueError("Expected a VMT texture path relative to the materials directory.")
    path = PurePosixPath(reference)
    if path.is_absolute() or not path.parts:
        raise ValueError("Expected a VMT texture path relative to the materials directory.")
    return path.with_suffix(".vtf")


def parse_spritecard(vmt):
    values = read_spritecard(vmt)
    return base_texture_reference(values.pop("$basetexture", "")), values
