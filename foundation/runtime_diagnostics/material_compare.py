"""Compare what a graphics capture bound per draw with what the packages say: shaders, constant buffer, textures, samplers, states."""

from collections import Counter, defaultdict
import json
from pathlib import Path
import struct

# Layouts: The Book, materials-shaders-3.2 (DX states) and 3.7 (samplers).
WRAP, CLAMP, LESS, NEVER = 1, 3, 2, 1
FILTERS = {0: 0x94, 1: 0x00, 2: 0x14, 3: 0x15}
ANISOTROPIC = 0x55


def number(value):
    return int(value, 16) if isinstance(value, str) else int(value)


def blend_target(word):
    """D3D11_RENDER_TARGET_BLEND_DESC of 1 stored blend word; a switched off blend keeps only its write mask."""
    on = word >> 1 & 1
    mask = word >> 28 & 15
    if not on:
        return (0, mask)
    at = lambda shift, bits: (word >> shift & (1 << bits) - 1) + 1
    return (1, mask, at(2, 5), at(7, 5), at(12, 3), at(15, 5), at(20, 5), at(25, 3))


def captured_blend(raw):
    _, independent, *rest = struct.unpack('<ii' + '7iB3x' * 8, raw)
    targets = []
    for i in range(8):
        on, src, dst, op, src_a, dst_a, op_a, mask = rest[(i if independent else 0) * 8 :][:8]
        targets.append((1, mask, src, dst, op, src_a, dst_a, op_a) if on else (0, mask))
    return targets


def sampler(selector):
    index = selector & 7
    return (
        FILTERS.get(index, ANISOTROPIC),
        WRAP if selector & 8 else CLAMP,
        WRAP if selector & 16 else CLAMP,
        CLAMP,
        NEVER if index else LESS,
    )


def captured_sampler(raw):
    kind, u, v, w, _bias, _aniso, comparison = struct.unpack_from('<4ifIi', raw)
    return kind, u, v, w, comparison


class Capture:
    def __init__(self, folder):
        self.folder = Path(folder)
        lines = lambda name: (json.loads(x) for x in (self.folder / name).open(encoding='utf-8') if x.strip())
        self.resources = {r['id']: r for r in lines('resources.jsonl')}
        self.draws = [e for e in lines('events.jsonl') if e.get('phase') == 'before']
        self.manifest = json.loads((self.folder / 'manifest.json').read_text(encoding='utf-8'))

    def bytes(self, name):
        path = self.folder / name
        return (path if path.is_file() else self.folder / 'payloads' / name).read_bytes()

    def constants(self, stage, slot):
        """The bytes a stage sees in 1 constant buffer slot, or None."""
        for c in stage['constantBuffers']:
            if c['slot'] == slot:
                r = self.resources.get(c['resource'], {})
                if 'file' not in r:
                    return None
                data = self.bytes(r['file'])[c['firstConstant'] * 16 :]
                return data[: c['constantCount'] * 16] if c['constantCount'] else data
        return None


def shader(stage):
    return (stage.get('shader') or {}).get('sha256', '')


def check(capture, draw, material, textures=None):
    """Which parts of the draw are as the package says: {part: None when equal, else what was expected and found}."""
    j, pixel = material['j'], draw['stages']['PS']
    out = {}
    found = capture.constants(pixel, 0)
    want = material['uber']
    if want:
        differ = [i for i in range(0, len(want), 4) if found is None or found[i : i + 4] != want[i : i + 4]]
        out['buffer'] = f'{len(differ)} of {len(want) // 4} values, first at byte {differ[0]}' if differ else None
    om = draw['outputMerger']
    if 'blendDescriptorHex' in om:
        real = captured_blend(bytes.fromhex(om['blendDescriptorHex']))
        bad = [
            (t['slot'], blend_target(number(j['blendStates'][t['slot']])), real[t['slot']])
            for t in om['targets']
            if blend_target(number(j['blendStates'][t['slot']])) != real[t['slot']]
        ]
        out['blend'] = f'target, package, game: {bad}' if bad else None
    if 'depthStencilDescriptorHex' in om:
        flags = number(j['depthStencilFlags'])
        want_depth = (flags & 1, flags >> 4 & 1, (flags >> 1 & 7) + 1 if flags & 1 else 8)
        real_depth = (int(om['depthEnable'] and (om['depthComparison'] != 8 or flags & 1)), om['depthWrite'], om['depthComparison'])
        out['depth'] = None if want_depth == real_depth else f'package {want_depth}, game {real_depth}'
    if 'cull' in draw['rasterizer']:
        flags = number(j['rasterizerFlags'])
        want_raster = (3 - (flags & 1), flags >> 1 & 3 or 1)
        real_raster = (draw['rasterizer']['fill'], draw['rasterizer']['cull'])
        out['raster'] = None if want_raster == real_raster else f'package {want_raster}, game {real_raster}'
    count = (material['set'] or {}).get('samplers')
    if count:
        selectors = struct.pack('<I', number(j['samplers']))
        real = {s['slot']: captured_sampler(bytes.fromhex(s['descriptorHex'])) for s in pixel['samplers']}
        bad = [(i, sampler(selectors[i]), real.get(i)) for i in range(min(count, 4)) if sampler(selectors[i]) != real.get(i)]
        out['samplers'] = f'slot, package, game: {bad}' if bad else None
    if textures is not None:
        bound, bad = {r['slot']: r for r in pixel['resources']}, []
        for slot, guid in j['$textures'].items():
            if not number(guid):
                continue
            r = capture.resources.get(bound.get(int(slot), {}).get('resource'))
            why = textures(guid, r, capture)
            if why:
                bad.append(f'slot {slot} {guid}: {why}')
        out['textures'] = '; '.join(bad) or None
    return out


def compare(capture, materials, textures=None):
    """[(draw, material, parts)] for every draw whose 2 shaders are those of a shader set of the packages, and the rest counted."""
    sets = defaultdict(list)
    for m in materials:
        hashes = {'pixel': set(), 'vertex': set()}
        for s in (m['set'] or {'stages': []})['stages']:
            hashes.setdefault(s['stage'], set()).update(e['bytecode_sha256'] for e in s['entries'] if e['kind'] == 'standard')
        for p in hashes['pixel']:
            sets[p].append((hashes['vertex'], m))
    rows, rest = [], Counter()
    for draw in capture.draws:
        known = sets.get(shader(draw['stages']['PS']))
        if not known:
            rest['pixel shader of no package'] += 1
            continue
        vertex = shader(draw['stages']['VS'])
        fits = [m for v, m in known if vertex in v] or [m for _, m in known]
        seen, best = set(), None
        for m in fits:
            key = (m['uber'], json.dumps(m['j'], sort_keys=True))
            if key in seen:
                continue
            seen.add(key)
            parts = check(capture, draw, m)
            score = (parts.get('buffer') is None, -sum(v is not None for v in parts.values()))
            if best is None or score > best[0]:
                best = (score, m, parts)
                if not any(parts.values()) and textures is None:
                    break
        parts = check(capture, draw, best[1], textures) if textures else best[2]
        if not any(vertex in v for v, _ in known):
            parts['vertex shader'] = f'{vertex[:12]} is not in the shader set'
        rows.append((draw, best[1], parts))
    return rows, rest
