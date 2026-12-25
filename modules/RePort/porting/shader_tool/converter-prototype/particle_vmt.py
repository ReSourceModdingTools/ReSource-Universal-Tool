"""Read flat legacy VMTs used by TF|2 particle materials."""

import math
from pathlib import PurePosixPath
import re

TOKEN = re.compile(r'//[^\r\n]*|"([^"\r\n]*)"|([{}])|([^\s{}"]+)')

# "srgb?$alpha" is read only where the condition holds. TF|2 runs on DirectX 11, in HDR, with sRGB-correct blending.
CONDITIONS = {"srgb": True, "hdr": True, "ldr": False, "lowfill": False, "360": False}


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
        condition, conditional, name = key.casefold().rpartition("?")
        key = name if conditional else key.casefold()
        if conditional:
            wanted = CONDITIONS.get(condition.removeprefix("!"))
            if wanted is None:
                raise ValueError(f"Unsupported VMT condition: {condition}.")
            if wanted == condition.startswith("!"):
                continue
            values.pop(key, None)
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


def texture_transform(value):
    """(the 2 rows of the matrix, offset) of a "center x y scale x y rotate degrees translate x y" setting."""
    words = value.split()
    if len(words) != 11 or [words[i].casefold() for i in (0, 3, 6, 8)] != ["center", "scale", "rotate", "translate"]:
        raise ValueError("Expected center, scale, rotate and translate in a texture transform.")
    cx, cy, sx, sy, angle, tx, ty = (float(words[i]) for i in (1, 2, 4, 5, 7, 9, 10))
    if not all(map(math.isfinite, (cx, cy, sx, sy, angle, tx, ty))):
        raise ValueError("A texture transform needs finite numbers.")
    cos, sin = math.cos(math.radians(angle)), math.sin(math.radians(angle))
    rows = (cos * sx, -sin * sy, sin * sx, cos * sy)
    return rows, (cx + tx - rows[0] * cx - rows[1] * cy, cy + ty - rows[2] * cx - rows[3] * cy)


def card_channels(color_from_alpha, alpha_only, ramp):
    """{switch: on} for the shader of a card or strip: which channel of its texture holds what the material reads.

    An A8 texture (alpha_only) has data only in alpha, and is kept as R8: its data is in red, and alpha reads as 1.
    A colour ramp takes its intensity from red.
    """
    return {
        "COLOR_FROM_ALPHA": color_from_alpha and not (alpha_only and ramp),
        "ALPHA_IN_RED": alpha_only and not ramp,
    }


# What only a strip has. The renderer of a card reads none of it.
STRIP_SETTINGS = ("$splinetype", "$orientation", "$alphatrailfade", "$radiustrailfade")


def drawn_as(parsed, particle_type):
    """The parsed SpriteCard or Refract as a trail or rope (ptcs) or any other renderer (ptcu) draws it. None: as the material says."""
    reference, values = parsed
    strip = values.get("$splinetype", "0") != "0"
    if particle_type == "ptcu" and strip:
        values = {key: value for key, value in values.items() if key not in STRIP_SETTINGS}
    elif particle_type == "ptcs" and not strip:
        values = values | {"$splinetype": "1"}
    return reference, values


def parse_spritecard(vmt):
    values = read_spritecard(vmt)
    return base_texture_reference(values.pop("$basetexture", "")), values
