"""Recover exact integer and structured operations in Sandbags RGDP PS0 HLSL."""

import json
from pathlib import Path
import re
import subprocess
import sys

from check_untouched_roundtrip import FXC, ROOT, WORK, digest

sys.path.insert(0, str(WORK / 'same-base-flatline/hlsl-roundtrip/nonemissive'))
from repair_rt3 import repair as repair_rt3

STRUCTURED_LOAD = re.compile(
    r"^\s*ld_structured_indexable\(structured_buffer, stride=(4|128)\)"
    r"\(mixed,mixed,mixed,mixed\) (r\d+)\.([xyzw]+), ([^,]+), l\((\d+)\), t(62|72)\.([xyzw]{4})\n"
)


def replace_once(source, old, new):
    assert source.count(old) == 1, old
    return source.replace(old, new)


def repair_loads(source):
    source = replace_once(
        source,
        'StructuredBuffer<s_globalLights> s_globalLights : register(t62);',
        'struct LightRecord { uint4 words[8]; };\n' 'StructuredBuffer<LightRecord> s_globalLights : register(t62);',
    )
    source = replace_once(source, 'StructuredBuffer<g_cubemapSamples>', 'StructuredBuffer<float>')
    output = []
    counts = {62: 0, 72: 0}
    reads = {62: 0, 72: 0}
    rows = iter(source.splitlines(keepends=True))
    for line in rows:
        match = STRUCTURED_LOAD.match(line)
        if match is None:
            output.append(line)
            continue
        stride, register, write_mask, index, offset, slot, swizzle = match.groups()
        stride, slot, offset = int(stride), int(slot), int(offset)
        counts[slot] += 1
        for lane in write_mask:
            fake = next(rows)
            assert fake.strip() == f'{register}.{lane} = shadowmapSampler[]..swiz;'
            if slot == 72:
                assert (stride, index, offset) == (4, 'cb3[7].x', 0)
                expression = 'g_cubemapSamples[asuint(c_modelInst.cubemapID)]'
            else:
                assert stride == 128
                light_index = {'r13.w': 'weightedLightIndex', 'r8.w': 'unweightedLightIndex'}[index]
                word = offset // 4 + 'xyzw'.index(swizzle['xyzw'.index(lane)])
                assert 0 <= word < stride // 4
                expression = f'asfloat(s_globalLights[{light_index}].words[{word // 4}][{word % 4}])'
            output.append(f'{fake[:len(fake) - len(fake.lstrip())]}{register}.{lane} = {expression};\n')
            reads[slot] += 1
    assert counts == {62: 14, 72: 1} and reads == {62: 48, 72: 1}
    return ''.join(output)


def repair_lights(source):
    source = replace_once(
        source,
        '''  r10.xz = (int2)c_modelInst.lighting.packedLightData.yz & int2(65535,65535);
  r10.yw = (uint2)c_modelInst.lighting.packedLightData.yz >> int2(16,16);
''',
        '',
    )
    source = replace_once(source, '  r8.w = c_csm.cascade3LogicData;\n', '')
    start = source.index('  r9.x = c_modelInst.lighting.packedLightData.x;')
    final = '      r13.w = (int)r16.y | (int)r16.x;\n'
    end = source.index(final, start) + len(final)
    source = source[:start] + '''  uint packedWeights = c_modelInst.lighting.packedLightData.x;
  uint2 packedIndices = c_modelInst.lighting.packedLightData.yz;
  uint lightSlot = 0;
  while (packedWeights != 0u) {
    uint weight = packedWeights & 255u;
    if (weight != 0u) {
      r12.w = 0.00392156886 * float(weight);
      uint indexPair = lightSlot < 2u ? packedIndices.x : packedIndices.y;
      uint weightedLightIndex = (indexPair >> ((lightSlot & 1u) * 16u)) & 65535u;
''' + source[end:]
    source = replace_once(
        source,
        '    r9.x = (uint)r9.x >> 8;\n    r11.w = (int)r11.w + 1;',
        '    packedWeights >>= 8u;\n    ++lightSlot;',
    )
    source = replace_once(
        source,
        '''  r0.w = c_modelInst.lighting.packedLightData.w;
  while (true) {
    if (r0.w == 0) break;
    r8.w = (int)r0.w & 127;''',
        '''  uint packedUnweightedLights = c_modelInst.lighting.packedLightData.w;
  while (packedUnweightedLights != 0u) {
    uint unweightedLightIndex = packedUnweightedLights & 127u;''',
    )
    source = replace_once(source, '    r0.w = (uint)r0.w >> 8;', '    packedUnweightedLights >>= 8u;')
    source = replace_once(
        source,
        '''          r20.y = (int)r13.w + 2;
          r20.y = cmp((int)r8.w == (int)r20.y);''',
        '          r20.y = cmp((uint)c_csm.cascade3LogicData == weightedLightIndex + 2u);',
    )
    source = replace_once(source, '          if (r21.w == 0) {', '          if (asuint(r21.w) == 0u) {')
    source = replace_once(source, 'r20.yz = (int2)r20.yy & int2(1,2);', 'r20.yz = asuint(r20.y) & uint2(1u, 2u);')
    return replace_once(source, 'r18.xy = (int2)r18.yy & int2(1,2);', 'r18.xy = asuint(r18.y) & uint2(1u, 2u);')


def repair(source):
    source = repair_lights(repair_loads(source))
    assert 'shadowmapSampler[]..swiz' not in source and 'ld_structured_indexable' not in source
    source = replace_once(source, '(uint9)c_modelInst.cubemapID', '(uint)c_modelInst.cubemapID')
    source = replace_once(source, '(int17)c_csm.cascade3LogicData', '(int)c_csm.cascade3LogicData')
    for lane in 'xyz':
        source = replace_once(
            source,
            f'r1.{lane} = (int)c_separateIndirectDiffuse ? r1.{lane} : 0; '
            f'r3.{lane} = (int)c_separateIndirectDiffuse ? 0 : r1.{lane};',
            f'r3.{lane} = c_separateIndirectDiffuse ? 0 : r1.{lane}; '
            f'r1.{lane} = c_separateIndirectDiffuse ? r1.{lane} : 0;',
        )
    source = replace_once(
        source,
        '  r0.y = (int)r0.y & 0xffff8000;\n' '  o1.y = (int)r0.y | c_tsaaResponsiveFlag;',
        '  o1.y = asfloat((asuint(r0.y) & 0xffff8000u) | c_tsaaResponsiveFlag);',
    )
    return repair_rt3(source)


def main():
    original = ROOT / 'sandbags-rgdp-ps0.hlsl'
    repaired = ROOT / 'sandbags-rgdp-ps0-repaired.hlsl'
    output = repaired.with_suffix('.dxbc')
    native = ROOT / 'sandbags-rgdp-ps0.dxbc'
    repaired.write_text(repair(original.read_text(encoding='utf-8')), encoding='utf-8')
    command = [str(FXC), '/nologo', '/T', 'ps_5_0', '/E', 'main', '/Fo', output.name, repaired.name]
    compiler = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    (ROOT / 'compile-repaired.log').write_text(compiler.stdout + compiler.stderr, encoding='utf-8')
    compiler.check_returncode()
    evidence = dict(
        compiled=True,
        compiler_sha256=digest(FXC),
        native_dxbc_sha256=digest(native),
        original_hlsl_sha256=digest(original),
        repaired_hlsl_sha256=digest(repaired),
        repaired_dxbc_sha256=digest(output),
        generator_sha256=digest(Path(__file__)),
        invocation=command[1:],
        repaired_dxbc_bytes=output.stat().st_size,
        render_output_parity='requires WARP comparison',
    )
    (ROOT / 'repaired-roundtrip-results.json').write_text(json.dumps(evidence, indent=2) + '\n', encoding="utf-8")
    print(json.dumps(evidence, indent=2))


if __name__ == '__main__':
    main()
