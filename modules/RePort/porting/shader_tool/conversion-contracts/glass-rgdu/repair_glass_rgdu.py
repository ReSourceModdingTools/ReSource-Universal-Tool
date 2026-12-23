"""Recover native glass RGDU PS0 operations from the original DXBC listing."""

from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'sandbags-roundtrip'))
from repair_rgdp import STRUCTURED_LOAD, replace_once
from check_untouched_roundtrip import FXC


def repair_loads(source):
    source = replace_once(
        source,
        'StructuredBuffer<s_globalLights> s_globalLights : register(t62);',
        'struct LightRecord { uint4 words[8]; };\n' 'StructuredBuffer<LightRecord> s_globalLights : register(t62);',
    )
    source = replace_once(source, 'StructuredBuffer<g_cubemapSamples>', 'StructuredBuffer<float>')
    count, lanes = 0, 0
    output = []
    rows = iter(source.splitlines(keepends=True))
    for line in rows:
        match = STRUCTURED_LOAD.match(line)
        if match is None:
            output.append(line)
            continue
        stride, register, mask, index, offset, slot, swizzle = match.groups()
        count += 1
        for lane in mask:
            placeholder = next(rows)
            assert placeholder.strip() == f'{register}.{lane} = shadowmapSampler[]..swiz;'
            if slot == '72':
                assert (stride, index, offset) == ('4', 'cb3[7].x', '0')
                expression = 'g_cubemapSamples[asuint(c_modelInst.cubemapID)]'
            else:
                assert stride == '128' and slot == '62'
                light_index = {'r10.w': 'weightedLightIndex', 'r6.w': 'unweightedLightIndex'}[index]
                index_lane = 'xyzw'.index(lane)
                word = int(offset) // 4 + 'xyzw'.index(swizzle[index_lane])
                assert 0 <= word < 32
                expression = f'asfloat(s_globalLights[{light_index}].words[{word // 4}][{word % 4}])'
            indent = placeholder[: len(placeholder) - len(placeholder.lstrip())]
            output.append(f'{indent}{register}.{lane} = {expression};\n')
            lanes += 1
    assert (count, lanes) == (15, 49)
    return ''.join(output)


def repair_lights(source):
    source = replace_once(
        source,
        '''  r11.xz = (int2)c_modelInst.lighting.packedLightData.yz & int2(65535,65535);
  r11.yw = (uint2)c_modelInst.lighting.packedLightData.yz >> int2(16,16);
''',
        '',
    )
    source = replace_once(source, '  r6.w = c_csm.cascade3LogicData;\n', '')
    start = source.index('  r7.w = c_modelInst.lighting.packedLightData.x;')
    tail = '      r10.w = (int)r17.y | (int)r17.x;\n'
    end = source.index(tail, start) + len(tail)
    source = source[:start] + '''  uint packedWeights = c_modelInst.lighting.packedLightData.x;
  uint2 packedIndices = c_modelInst.lighting.packedLightData.yz;
  uint lightSlot = 0;
  while (packedWeights != 0u) {
    uint weight = packedWeights & 255u;
    if (weight != 0u) {
      r9.z = 0.00392156886 * float(weight);
      uint pair = lightSlot < 2u ? packedIndices.x : packedIndices.y;
      uint weightedLightIndex = (pair >> ((lightSlot & 1u) * 16u)) & 65535u;
''' + source[end:]
    source = replace_once(
        source, '    r7.w = (uint)r7.w >> 8;\n    r8.w = (int)r8.w + 1;', '    packedWeights >>= 8u;\n    ++lightSlot;'
    )
    source = replace_once(
        source,
        '''  r1.w = c_modelInst.lighting.packedLightData.w;
  while (true) {
    if (r1.w == 0) break;
    r6.w = (int)r1.w & 127;''',
        '''  uint packedUnweightedLights = c_modelInst.lighting.packedLightData.w;
  while (packedUnweightedLights != 0u) {
    uint unweightedLightIndex = packedUnweightedLights & 127u;''',
    )
    source = replace_once(source, '    r1.w = (uint)r1.w >> 8;', '    packedUnweightedLights >>= 8u;')
    source = replace_once(
        source,
        '''          r19.w = (int)r10.w + 2;
          r19.w = cmp((int)r6.w == (int)r19.w);''',
        '          r19.w = cmp((uint)c_csm.cascade3LogicData == weightedLightIndex + 2u);',
    )
    source = replace_once(source, '          if (r21.w == 0) {', '          if (asuint(r21.w) == 0u) {')
    source, count = re.subn(
        r'(r21|r19)\.xy = \(int2\)\1\.yy & int2\(1,2\);', r'\1.xy = asuint(\1.y) & uint2(1u, 2u);', source
    )
    assert count == 2
    return source


def repair(source):
    source = repair_lights(repair_loads(source))
    assert set(re.findall(r'\bv0\.([xyzw]+)', source)) == {'xy'}
    source = replace_once(source, 'float4 v0 : TEXCOORD0', 'float2 v0 : TEXCOORD0')
    source = replace_once(source, 'c_modelInst.c_modelInst.diffuseModulation.w', 'c_modelInst.diffuseModulation.w')
    source = replace_once(source, 'r6.y = max(1.19209304e-07, r6.y);', 'r6.y = max(asfloat(0x34000001u), r6.y);')
    source = replace_once(source, '(uint9)c_modelInst.cubemapID', '(uint)c_modelInst.cubemapID')
    source = replace_once(source, '(int17)c_csm.cascade3LogicData', '(int)c_csm.cascade3LogicData')
    for lane in 'xyz':
        source = replace_once(
            source,
            f'r3.{lane} = (int)c_separateIndirectDiffuse ? r3.{lane} : 0; '
            f'r4.{lane} = (int)c_separateIndirectDiffuse ? 0 : r3.{lane};',
            f'r4.{lane} = c_separateIndirectDiffuse ? 0 : r3.{lane}; '
            f'r3.{lane} = c_separateIndirectDiffuse ? r3.{lane} : 0;',
        )
    source = replace_once(
        source,
        '''  r0.z = min(0x0000ffff, (uint)r0.w);
  bitmask.z = ((~(-1 << 16)) << 16) & 0xffffffff;  r0.z = (((uint)c_materialID << 16) & bitmask.z) | ((uint)r0.z & ~bitmask.z);
  o3.x = r0.x ? r0.z : 0;''',
        '''  uint textureMipWord = min(65535u, (uint)r0.w);
  uint materialWord = ((uint)c_materialID & 65535u) << 16u;
  o3.x = r0.x != 0 ? materialWord | textureMipWord : 0u;''',
    )
    source = replace_once(
        source,
        '''  r0.x = (int)r3.y & 0xffff8000;
  r3.z = (int)r0.x | c_tsaaResponsiveFlag;''',
        '  r3.z = asfloat((asuint(r3.y) & 0xffff8000u) | c_tsaaResponsiveFlag);',
    )
    assert 'shadowmapSampler[]..swiz' not in source and 'ld_structured_indexable' not in source
    return source


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def main():
    native = ROOT / 'native-ps0.dxbc'
    original = ROOT / 'native-ps0.hlsl'
    baseline = ROOT / 'repaired-ps0.hlsl'
    shader = baseline.with_suffix('.dxbc')
    baseline.write_text(repair(original.read_text(encoding='utf-8')), encoding='utf-8')
    arguments = [str(FXC), '/nologo', '/T', 'ps_5_0', '/E', 'main', '/Fo', shader.name, baseline.name]
    result = subprocess.run(arguments, cwd=ROOT, capture_output=True, text=True)
    (ROOT / 'compile-repaired.log').write_text(result.stdout + result.stderr, encoding='utf-8')
    result.check_returncode()
    report = dict(
        compiled=True,
        native_sha256=digest(native),
        original_hlsl_sha256=digest(original),
        baseline_hlsl_sha256=digest(baseline),
        baseline_sha256=digest(shader),
        baseline_bytes=shader.stat().st_size,
        fxc_sha256=digest(FXC),
        command=arguments[1:],
        render_parity='pending WARP comparison',
    )
    (ROOT / 'repaired-ps0-results.json').write_text(json.dumps(report, indent=2) + '\n', encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
