"""Apply the verified local-light and RT3 integer repairs to the emissive PS0."""

import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'nonemissive'))
from repair_direct_light import replace_once
from repair_rt3 import repair as repair_rt3


def _require(condition, message):
    # Explicit check (asserts vanish under python -O) so a mismatched shader never writes output.
    if not condition:
        raise SystemExit('repair_emissive: ' + message)


def repair_lights(source):
    source = replace_once(
        source,
        '''  r12.xz = (int2)c_modelInst.lighting.packedLightData.yz & int2(65535,65535);
  r12.yw = (uint2)c_modelInst.lighting.packedLightData.yz >> int2(16,16);
''',
        '',
    )
    start = source.index('  r8.w = c_modelInst.lighting.packedLightData.x;')
    tail = '      r11.w = (int)r18.y | (int)r18.x;\n'
    end = source.index(tail, start) + len(tail)
    source = source[:start] + '''  uint packedWeights = c_modelInst.lighting.packedLightData.x;
  uint2 packedIndices = c_modelInst.lighting.packedLightData.yz;
  uint lightSlot = 0;
  while (packedWeights != 0u) {
    uint weight = packedWeights & 255u;
    if (weight != 0u) {
      r10.z = 0.00392156886 * float(weight);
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
    for register, index, count in (('r11.w', 'weightedLightIndex', 30), ('r7.w', 'unweightedLightIndex', 18)):
        expression = f's_globalLights[asuint({register})]'
        _require(source.count(expression) == count, f'{expression} occurs {source.count(expression)} times')
        source = source.replace(expression, f's_globalLights[{index}]')
    source = replace_once(
        source,
        '''          r20.w = (int)r11.w + 2;
          r20.w = cmp((int)r7.w == (int)r20.w);''',
        '          r20.w = cmp((uint)c_csm.cascade3LogicData == weightedLightIndex + 2u);',
    )
    source = replace_once(source, '          if (r22.w == 0) {', '          if (asuint(r22.w) == 0u) {')
    source, count = re.subn(
        r'(r22|r20)\.xy = \(int2\)\1\.yy & int2\(1,2\);', r'\1.xy = asuint(\1.y) & uint2(1u, 2u);', source
    )
    _require(count == 2, 'expected 2 packed light-flag extractions')
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    orig = args.source.read_text(encoding='utf-8')
    # The restored sight relies on leaving the native emissive binding and sample intact.
    emissive_lines = [line for line in orig.splitlines() if 'emissiveTexture' in line]
    _require(any('register(t4)' in line for line in emissive_lines), 'native emissive binding t4 missing')
    _require(any('.Sample(' in line for line in emissive_lines), 'native emissive sample missing')
    result = repair_rt3(repair_lights(orig))
    _require(
        emissive_lines == [line for line in result.splitlines() if 'emissiveTexture' in line],
        'repair changed the emissive binding or sample',
    )
    args.output.write_text(result, encoding='utf-8')


if __name__ == '__main__':
    main()
