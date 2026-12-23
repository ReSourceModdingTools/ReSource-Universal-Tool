"""Restore DXBC integer semantics in the two native non-emissive light loops."""

import argparse
from pathlib import Path
import re


def replace_once(source, old, new):
    assert source.count(old) == 1, old
    return source.replace(old, new)


def repair(source):
    source = replace_once(
        source,
        '''  r11.xz = (int2)c_modelInst.lighting.packedLightData.yz & int2(65535,65535);
  r11.yw = (uint2)c_modelInst.lighting.packedLightData.yz >> int2(16,16);
''',
        '',
    )
    start = source.index('  r8.w = c_modelInst.lighting.packedLightData.x;')
    tail = '      r12.w = (int)r17.y | (int)r17.x;\n'
    end = source.index(tail, start) + len(tail)
    source = source[:start] + '''  uint packedWeights = c_modelInst.lighting.packedLightData.x;
  uint2 packedIndices = c_modelInst.lighting.packedLightData.yz;
  uint lightSlot = 0;
  while (packedWeights != 0u) {
    uint weight = packedWeights & 255u;
    if (weight != 0u) {
      r10.w = 0.00392156886 * float(weight);
      uint pair = lightSlot < 2u ? packedIndices.x : packedIndices.y;
      uint weightedLightIndex = (pair >> ((lightSlot & 1u) * 16u)) & 65535u;
''' + source[end:]
    source = replace_once(
        source, '    r8.w = (uint)r8.w >> 8;\n    r9.w = (int)r9.w + 1;', '    packedWeights >>= 8u;\n    ++lightSlot;'
    )
    source = replace_once(
        source,
        '''  r0.w = c_modelInst.lighting.packedLightData.w;
  while (true) {
    if (r0.w == 0) break;
    r7.w = (int)r0.w & 127;
''',
        '''  uint packedUnweightedLights = c_modelInst.lighting.packedLightData.w;
  while (packedUnweightedLights != 0u) {
    uint unweightedLightIndex = packedUnweightedLights & 127u;
''',
    )
    source = replace_once(source, '    r0.w = (uint)r0.w >> 8;', '    packedUnweightedLights >>= 8u;')
    for register, index, count in (('r12.w', 'weightedLightIndex', 30), ('r7.w', 'unweightedLightIndex', 18)):
        expression = f's_globalLights[asuint({register})]'
        assert source.count(expression) == count
        source = source.replace(expression, f's_globalLights[{index}]')
    source = replace_once(
        source,
        '''          r20.w = (int)r12.w + 2;
          r20.w = cmp((int)r7.w == (int)r20.w);''',
        '          r20.w = cmp((uint)c_csm.cascade3LogicData == weightedLightIndex + 2u);',
    )
    source = replace_once(source, '          if (r21.w == 0) {', '          if (asuint(r21.w) == 0u) {')
    source, count = re.subn(
        r'(r21|r19)\.xy = \(int2\)\1\.yy & int2\(1,2\);', r'\1.xy = asuint(\1.y) & uint2(1u, 2u);', source
    )
    assert count == 2
    return source


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(repair(args.source.read_text(encoding="utf-8")), encoding='utf-8')
