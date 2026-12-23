"""Recognize the common TF|2 cubemap LOD and grazing Fresnel sequence."""

import re

from disassemble_material_shaders import disassemble


def reflection_law(code):
    text = disassemble(code)
    if not re.search(r"^//\s*IndirectSpecularTextureCubeArray\s+.*\bt5\s+1\s*$", text, re.MULTILINE):
        return False
    rows = [
        line.strip().split(None, 1) for line in text.splitlines() if line.strip() and not line.lstrip().startswith("//")
    ]
    sequence = (
        "mul",
        "utof",
        "sample_l_indexable(texturecubearray)(float,float,float,float)",
        "add",
        "mul",
        "max",
        "add",
        "mul",
        "mul",
        "mul",
        "add",
        "mad",
        "mul",
    )
    for index in range(len(rows) - len(sequence) + 1):
        window = rows[index : index + len(sequence)]
        if tuple(row[0] for row in window) != sequence:
            continue
        args = [row[1].split(", ") for row in window]
        lod, roughness, scale = args[0]
        sample = args[2]
        gloss, negated_roughness, one = args[3]
        grazing, abs_nv, grazing_one = args[6]
        square = args[7][0]
        if (
            scale == "l(6.000000)"
            and sample[2:] == ["t5.xyzw", "s1", lod]
            and negated_roughness == f"-{roughness}"
            and one == "l(1.000000)"
            and args[4] == [gloss] * 3
            and re.fullmatch(r"r\d+\.[xyzw]", gloss)
            and args[5][-1] == gloss.split(".")[0] + "." + gloss[-1] * 4
            and abs_nv.startswith("-|")
            and abs_nv.endswith("|")
            and grazing_one == "l(1.000000)"
            and args[7] == [square, grazing, grazing]
            and args[8] == [square] * 3
            and args[9] == [grazing, grazing, square]
        ):
            return True
    return False


def recognizes_primary_pixel(path, info):
    stage = next((stage for stage in info["stages"] if stage["stage"] == "pixel"), None)
    if stage is None or not stage["entries"]:
        return False
    entry = stage["entries"][0]
    if entry["kind"] != "standard":
        return False
    at = entry["file_offset"]
    return reflection_law(path.read_bytes()[at : at + entry["bytes"]])
