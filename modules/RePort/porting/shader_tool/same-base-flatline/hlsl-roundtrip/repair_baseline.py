"""Restore native structured reads in a separate decompiler baseline, with no shader edits."""

from pathlib import Path
import argparse
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('directory', nargs='?', type=Path, default=Path(__file__).resolve().parent)
parser.add_argument('--nonemissive', action='store_true')
args = parser.parse_args()
root = args.directory
original = root / "apex-ps0.hlsl"
source = original.read_text(encoding="utf-8")
source = source.replace(
    "StructuredBuffer<s_globalLights> s_globalLights : register(t62);",
    "struct LightRecord { uint4 words[8]; };\nStructuredBuffer<LightRecord> s_globalLights : register(t62);",
).replace("StructuredBuffer<g_cubemapSamples>", "StructuredBuffer<float>")
load = re.compile(
    r"^( *)ld_structured_indexable\(structured_buffer, stride=(4|128)\)"
    r"\(mixed,mixed,mixed,mixed\) (r\d+)\.([xyzw]+), ([^,]+), l\((\d+)\), t(62|72)\.([xyzw]{4})\n"
)
changed = 0
output = []
rows = iter(source.splitlines(keepends=True))
for line in rows:
    match = load.match(line)
    if not match:
        output.append(line)
        continue
    indent, stride, dest, write, index, offset, slot, swizzle = match.groups()
    offset = int(offset)
    for lane in write:
        fake = next(rows)
        assert fake.strip() == f"{dest}.{lane} = shadowmapSampler[]..swiz;"
        if slot == "72":
            assert stride == "4" and index == "cb3[7].x" and offset == 0
            value = "g_cubemapSamples[asuint(c_modelInst.cubemapID)]"
        else:
            assert stride == "128" and re.fullmatch(r"r\d+\.[xyzw]", index)
            word = offset // 4 + "xyzw".index(swizzle["xyzw".index(lane)])
            value = f"asfloat(s_globalLights[asuint({index})].words[{word // 4}][{word % 4}])"
        output.append(f"{indent}{dest}.{lane} = {value};\n")
    changed += 1
assert changed == 15
reconstructed = "".join(output)
reconstructed = reconstructed.replace("(uint9)c_modelInst.cubemapID", "(uint)c_modelInst.cubemapID")
reconstructed = reconstructed.replace("(int17)c_csm.cascade3LogicData", "(int)c_csm.cascade3LogicData")
swap_register = 'r4' if args.nonemissive else 'r5'
for lane in "xyz":
    old = (
        f"r1.{lane} = (int)c_separateIndirectDiffuse ? r1.{lane} : 0; "
        f"{swap_register}.{lane} = (int)c_separateIndirectDiffuse ? 0 : r1.{lane};"
    )
    new = (
        f"{swap_register}.{lane} = c_separateIndirectDiffuse ? 0 : r1.{lane}; "
        f"r1.{lane} = c_separateIndirectDiffuse ? r1.{lane} : 0;"
    )
    assert reconstructed.count(old) == 1
    reconstructed = reconstructed.replace(old, new)
old = "r0.y = (int)r0.y & 0xffff8000;\n  o1.y = (int)r0.y | c_tsaaResponsiveFlag;"
new = "o1.y = asfloat((asuint(r0.y) & 0xffff8000u) | asuint(c_tsaaResponsiveFlag));"
assert reconstructed.count(old) == 1
reconstructed = reconstructed.replace(old, new)
(root / "apex-ps0-baseline.hlsl").write_text(reconstructed, encoding="utf-8")
