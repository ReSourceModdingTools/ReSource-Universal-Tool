"""Lit model VMTs as the Titanfall 2 materials that Respawn made from the same files, for the existing importer.

Titanfall 1 and Titanfall 2 light a surface from the same inputs. A VMT packs them in fewer textures: the colour of
$reflectiontint is the specular map and its alpha is the gloss map. The blocks are split and never encoded again, and
a texture that is not block compressed stays so.
"""

from functools import lru_cache
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PROFILE = 'vmt-lit-surface'
SHADERS = {'vertexlitgeneric', 'lightmappedgeneric'}
ENTITY_PROXY = 'entityidlightcolor'
# The engine's copy of the scene and how opaque each panel of the glass is. A surface that names both is a window.
SCENE_KEYS = ('$cockpitscreentexture', '$cockpitscreenmask')
BC1_SRGB, BC1, BC2_SRGB, BC3_SRGB, BC4, BC5 = 72, 71, 75, 78, 80, 83
RGBA8_SRGB, RG8, R8 = 29, 49, 61
# What the source game's conversion binds when a VMT names no map: black specular, gloss 28 of 255, a flat normal.
ROLES = {'0': 'albedoTexture', '1': 'normalTexture', '2': 'glossTexture', '3': 'specTexture', '4': 'emissiveTexture'}
DEFAULTS = {
    '1': (BC5, bytes.fromhex('8080000000000000') * 2),
    '2': (BC4, bytes.fromhex('1c1c000000000000')),
    '3': (BC1_SRGB, bytes(8)),
}
BLEND = {
    'opaque': ('0xF0138004', '0xF0138004', '0xF0138004', '0x138004'),
    'blend': ('0xF0138286', '0xF0138286', '0xF0008286', '0x138286'),
    'add': ('0xF0138086', '0x138286', '0xF0008286', '0x138086'),
}
OPAQUE_GLOSS = (BC4, bytes.fromhex('ffff000000000000'))


@lru_cache(maxsize=None)
def table():
    return json.loads((HERE / 'vmt-surface-shaders.json').read_text(encoding='utf-8'))


def _flag(values, key):
    text = values.get(key, '0').strip()
    try:
        return float(text) != 0
    except ValueError:
        raise ValueError(f'Invalid flag {key} {text!r}.') from None


def _color(values, key):
    text = values.get(key)
    if text is None:
        return (1.0, 1.0, 1.0)
    text = text.strip()
    scale = 255.0 if text.startswith('{') else 1.0
    color = [float(x) / scale for x in text.strip('[]{} ').split()]
    if len(color) == 1:
        color *= 3
    if len(color) != 3 or not all(math.isfinite(x) and x >= 0 for x in color):
        raise ValueError(f'Invalid color {key} {text!r}.')
    return tuple(color)


def inspect_surface(parsed):
    """The features, state and maps of a lit VMT."""
    values = parsed['values']
    if parsed['shader'] not in SHADERS or not values.get('$basetexture'):
        raise ValueError('Expected a lit model VMT with a base texture.')
    notes = []
    blend, decal = _flag(values, '$translucent'), _flag(values, '$decal')
    add, cutout = _flag(values, '$additive'), _flag(values, '$alphatest')
    entity = any(p['name'].casefold() == ENTITY_PROXY for p in parsed['proxies'])
    features = set()
    if add:
        features.add('add')
    elif blend:
        features.add('blend')
    elif cutout:
        features.add('cutout')
    if _flag(values, '$selfillum'):
        if values.get('$selfillummask'):
            features.add('emissive')
            if entity:
                features.add('entity')
        else:
            notes.append('$selfillum without $selfillummask is not drawn as a light.')
    if _flag(values, '$vertexcolor') or _flag(values, '$vertexalpha'):
        features.add('tint' if _flag(values, '$vertcoloristint') else 'vertex')
    if all(values.get(key) for key in SCENE_KEYS):
        # The glass shader draws the scene in place of the surface, so nothing else of the surface shows.
        features = {'scene'}
    shaders, wanted = table()['shaders'], set(features)
    known = {frozenset(key.split()): key for key in shaders}
    for optional in ('', *table()['optional']):
        wanted.discard(optional)
        if frozenset(wanted) in known:
            break
    else:
        raise ValueError('No lit shader has these features: ' + ', '.join(sorted(features)))
    if left := sorted(features - wanted):
        notes.append('No source shader combines all features of this material. Left out: ' + ', '.join(left) + '.')
    from port_vmt_live import plan_lit

    shown = {'$color'} | ({'$alpha'} if wanted & {'add', 'blend'} else set()) | ({'$selfillumtint'} if 'emissive' in wanted else set())
    live, said = plan_lit(parsed, shown if 'scene' not in wanted else set())
    notes += said
    if live:
        notes.append('These values follow the running game through the material plugin: ' + ', '.join(live['sinks'])
                     + ' (' + ', '.join(live['inputs']) + ').')
    unread = set()
    if values.get('$reflectiontint') and not _flag(values, '$reflectiontintcolor'):
        # Such a map packs masks in its channels. The source game's conversion binds its default maps instead.
        unread.add('$reflectiontint')
        notes.append('$reflectiontint is not declared as a color ($reflectiontintcolor), so the default specular is used.')
    transparent = bool(wanted & {'add', 'blend'})
    two_sided = _flag(values, '$nocull')
    glue = 0x56000020 | decal | transparent << 1 | add << 2 | ('cutout' in wanted) << 4 | two_sided << 7
    return {
        'shaders': shaders[known[frozenset(wanted)]],
        'features': sorted(wanted),
        'glueFlags': hex(glue),
        'blendStates': BLEND['add' if add else 'blend' if transparent else 'opaque'],
        'blendStateMask': '0x5' if transparent else '0x4',
        'depthStencilFlags': '0x7' if transparent or decal else '0x17',
        'rasterizerFlags': hex((2 if two_sided else 6) | (0x10 if decal else 0)),
        'color': _color(values, '$color'),
        'emissive': _color(values, '$selfillumtint') if 'emissive' in wanted else (0.0, 0.0, 0.0),
        'cutoff': float(values.get('$alphatestreference', '.5')) if 'cutout' in wanted else 0.0,
        'maps': {
            role: values[key]
            for role, key in (('color', '$basetexture'), ('normal', '$bumpmap'), ('specular', '$reflectiontint'),
                              ('emissive', '$selfillummask'))
            if values.get(key) and key not in unread and (role != 'emissive' or 'emissive' in wanted)
        },
        'alpha': bool(wanted & {'add', 'blend', 'cutout'}),
        'live': live,
        'warnings': notes,
    }


def _bc1_from_bc3(payload):
    """The color blocks of BC3 or BC2 as BC1. They always have 4 colors; BC1 has them only when the first endpoint is larger."""
    blocks = bytearray()
    for first, second, codes in struct.iter_unpack('<8xHHI', payload):
        if first < second:
            first, second, codes = second, first, codes ^ 0x55555555
        elif first == second:
            codes = 0
        blocks += struct.pack('<HHI', first, second, codes)
    return bytes(blocks)


def _bc4_from_bc3(payload):
    return b''.join(payload[at : at + 8] for at in range(0, len(payload), 16))


def _r8_from_bc2(width, height, mips, payload):
    """The explicit 4 bit alpha of BC2 as 8 bit texels."""
    texels, at = bytearray(), 0
    for level in range(mips):
        w, h = max(1, width >> level), max(1, height >> level)
        across = (w + 3) // 4
        for y in range(h):
            row = at + y // 4 * across * 16 + y % 4 * 2
            texels += bytes((payload[row + x // 4 * 16 + x % 4 // 2] >> x % 2 * 4 & 15) * 17 for x in range(w))
        at += across * ((h + 3) // 4) * 16
    return bytes(texels)


def _dds(width, height, mips, dxgi, payload):
    if texel := {RGBA8_SRGB: 4, RG8: 2, R8: 1}.get(dxgi):
        pitch, kind = width * texel, 0x8
    else:
        pitch, kind = max(1, (width + 3) // 4) * (8 if dxgi in (BC1, BC1_SRGB, BC4) else 16), 0x80000
    header = struct.pack('<7I', 124, 0x1007 | kind | (0x20000 if mips > 1 else 0), height, width, pitch, 0, mips)
    header += bytes(44) + struct.pack('<II4s5I', 32, 4, b'DX10', 0, 0, 0, 0, 0)
    header += struct.pack('<5I', 0x1000 | (0x400008 if mips > 1 else 0), 0, 0, 0, 0)
    return b'DDS ' + header + struct.pack('<5I', dxgi, 3, 0, 1, 0) + payload


def _image(path):
    """(width, height, mips, DXGI format, blocks or texels) of a VTF."""
    from import_spline_vmt import vtf_to_dds

    dds = vtf_to_dds(path.read_bytes())
    height, width = struct.unpack_from('<2I', dds, 12)
    mips, dxgi = struct.unpack_from('<I', dds, 28)[0], struct.unpack_from('<I', dds, 128)[0]
    return width, height, mips, dxgi, dds[148:]


def texture_references(parsed):
    """The textures that a lit VMT reads, or none for a material of another kind."""
    if parsed['shader'] not in SHADERS or not parsed['values'].get('$basetexture'):
        return []
    try:
        return list(inspect_surface(parsed)['maps'].values())
    except ValueError:  # The inspection of the material reports it.
        return []


def _made_from(profile, resolve):
    """{slot: what its DDS of _maps() is made from}: the kind of conversion and the original file."""
    kinds = {'0': ('color', 'color and alpha' if profile['alpha'] else 'color'), '1': ('normal', 'normal'),
             '2': ('specular', 'gloss'), '3': ('specular', 'color'), '4': ('emissive', 'color')}
    made = {slot: ('lit vtf', kind, resolve(profile['maps'][name]).read_bytes())
            for slot, (name, kind) in kinds.items() if profile['maps'].get(name)}
    return {slot: ('constant', dxgi, block) for slot, (dxgi, block) in DEFAULTS.items()} | made


def _maps(profile, resolve):
    """{slot: DDS file} as the source game's lit shaders bind them."""
    slots = {}

    def color(image, alpha):
        width, height, mips, dxgi, data = image
        if dxgi in (BC2_SRGB, BC3_SRGB) and not alpha:
            return _dds(width, height, mips, BC1_SRGB, _bc1_from_bc3(data))
        if dxgi == RGBA8_SRGB and not alpha:
            data = bytearray(data)
            data[3::4] = b'\xff' * (len(data) // 4)
            return _dds(width, height, mips, dxgi, bytes(data))
        return _dds(*image)

    slots['0'] = color(_image(resolve(profile['maps']['color'])), profile['alpha'])
    if name := profile['maps'].get('normal'):
        width, height, mips, dxgi, data = _image(resolve(name))
        if dxgi in (BC2_SRGB, BC3_SRGB):
            dxgi, data = BC1_SRGB, _bc1_from_bc3(data)
        elif dxgi == RGBA8_SRGB:  # The shader reads 2 channels and derives the 3rd.
            pairs = bytearray(len(data) // 2)
            pairs[::2], pairs[1::2] = data[::4], data[1::4]
            dxgi, data = RG8, bytes(pairs)
        slots['1'] = _dds(width, height, mips, BC1 if dxgi == BC1_SRGB else dxgi, data)
    if name := profile['maps'].get('specular'):
        image = _image(resolve(name))
        width, height, mips, dxgi, data = image
        if dxgi == BC3_SRGB:
            slots['2'] = _dds(width, height, mips, BC4, _bc4_from_bc3(data))
        elif dxgi == BC2_SRGB:
            slots['2'] = _dds(width, height, mips, R8, _r8_from_bc2(width, height, mips, data))
        elif dxgi == RGBA8_SRGB:
            slots['2'] = _dds(width, height, mips, R8, data[3::4])
        else:  # A texture without alpha is read as 1.
            slots['2'] = _dds(4, 4, 1, *OPAQUE_GLOSS)
        slots['3'] = color(image, False)
    if name := profile['maps'].get('emissive'):
        slots['4'] = color(_image(resolve(name)), False)
    for slot, (dxgi, block) in DEFAULTS.items():
        slots.setdefault(slot, _dds(4, 4, 1, dxgi, block))
    return dict(sorted(slots.items()))


def _constants(profile):
    values = {0: 1, 12: 1, 24: 1, 36: 1, 48: 1, 60: 1, 88: 1, 108: 1, 128: 1, 144: 10000, 152: profile['cutoff'],
              156: 1.778, 180: 0.9, 184: 10, 192: 1, 208: 1, 212: 0.03, 216: 0.03, 220: 0.03}
    values |= {96 + 4 * i: x for i, x in enumerate(profile['color'])}
    values |= {160 + 4 * i: x for i, x in enumerate(profile['emissive'])}
    data = bytearray(224)
    for offset, value in values.items():
        struct.pack_into('<f', data, offset, value)
    return bytes(data)


@lru_cache(maxsize=None)
def _source_shaders():
    """{shader set: its file} of the source game's lit shaders, read from its install.

    Every worker of a port asks for them, so the shared work cache has 1 of them read the package.
    """
    from porting_core import host_executable
    from batch_work_cache import cached_bytes
    from rut_scratch import TemporaryDirectory
    import rut_paths

    scripts = str(rut_paths.ROOT / 'app/scripts')
    if scripts not in sys.path:
        sys.path.append(scripts)
    import universal_tf2port as sources

    rule, profile = table(), sources.load_profile()
    game = sources.find_source(profile, rule['shader_source'])
    if game is None:
        raise ValueError(
            f'{profile["sources"][rule["shader_source"]]["label"]} is not installed. '
            'Its lit shaders are needed for this material.'
        )
    held = sources.Source(sources.Tools(), profile, rule['shader_source'], game)
    package, program = held.file(rule['shader_package']), host_executable()
    guids = sorted({guid for pair in rule['shaders'].values() for guid in pair if guid})

    def read():
        names = [f'shaderset/{guid}.rpak' for guid in guids]
        with TemporaryDirectory(prefix='rut-lit-shaders-') as folder:
            done = subprocess.run(
                [str(program), 'export', str(package), '--no-auto-dependencies',
                 *(part for name in names for part in ('--name-exact', name)), '--out', str(Path(folder) / 'export')],
                capture_output=True, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
            files = {guid: Path(folder) / f'export/shaderset/{guid}.msw' for guid in guids}
            lacking = [guid for guid, path in files.items() if not path.is_file()]
            if done.returncode or lacking:
                raise ValueError('The lit shaders of the source game were not read: '
                                 + (done.stderr.decode(errors='replace').strip()[-600:] if done.returncode else ', '.join(lacking)))
            data = [path.read_bytes() for path in files.values()]
        return struct.pack(f'<{len(data)}Q', *map(len, data)) + b''.join(data)

    made_from = [[str(path), path.stat().st_size, path.stat().st_mtime_ns] for path in (package, Path(program))]
    packed = cached_bytes('lit-shader-sets', {'files': made_from, 'sets': guids}, read)
    at, found = 8 * len(guids), {}
    for guid, size in zip(guids, struct.unpack_from(f'<{len(guids)}Q', packed)):
        found[guid] = packed[at : at + size]
        at += size
    return found


def lift(source, folder, source_root, draw_family):
    """Write the VMT as a Titanfall 2 material export. Returns (JSON file, profile)."""
    import port_materials

    source, folder = Path(source), Path(folder)
    parsed = port_materials.parse_vmt(port_materials.shown_text(source, source_root, 'surrogateescape'))
    profile = inspect_surface(parsed)
    family, shader = ('skn', 0) if draw_family == 'sknp' else ('fix', 1)
    guid = profile['shaders'][shader]
    if guid is None:
        raise ValueError('The source game has no shader for rigid models with these features: ' + ', '.join(profile['features']))
    from batch_work_cache import made_dds
    from private_names import digest

    def resolve(reference):
        return port_materials._texture_path(source, reference, source_root)

    images, made_from = _maps(profile, resolve), _made_from(profile, resolve)
    name = source.stem
    sets = folder / 'shaderset'
    sets.mkdir(parents=True)
    (sets / f'{guid}.msw').write_bytes(_source_shaders()[guid])
    textures = {}
    (folder / 'texture').mkdir()
    for slot, data in images.items():
        route = f'texture/0x{digest(*made_from[slot])[:16]}'
        path = (folder / route).with_suffix('.dds')
        if path.is_file() and path.read_bytes() != data:
            raise ValueError(f'2 different textures have the name {path.stem}.')
        path.write_bytes(data)
        made_dds(path, *made_from[slot])
        textures[slot] = route + '.rpak'
    width, height, *_ = struct.unpack_from('<2I', images['0'], 12)[::-1]
    none = dict.fromkeys(('$depthShadowMaterial', '$depthPrepassMaterial', '$depthVSMMaterial',
                          '$depthShadowTightMaterial', '$colpassMaterial', '$textureAnimation', 'snapshotMaterial'), '0x0')
    material = none | {
        'name': name, 'version': 12, 'width': width, 'height': height, 'depth': 0,
        'glueFlags': profile['glueFlags'], 'glueFlags2': '0x100000', 'blendStates': [*profile['blendStates'], *['0x0'] * 4],
        'blendStateMask': profile['blendStateMask'], 'depthStencilFlags': profile['depthStencilFlags'],
        'rasterizerFlags': profile['rasterizerFlags'], 'uberBufferFlags': '0x0', 'features': '0x40D33E8F',
        'samplers': '0x1D0300', 'surfaceProp': parsed['values'].get('$surfaceprop', 'default'), 'surfaceProp2': '',
        'shaderType': family, 'shaderSet': guid, '$textures': textures,
        '$textureTypes': {slot: ROLES[slot] for slot in textures},
    }
    path = folder / 'material' / f'{name}_{family}.json'
    path.parent.mkdir()
    path.write_text(json.dumps(material, indent=1), encoding='utf-8')
    path.with_suffix('.uber').write_bytes(_constants(profile))
    return path, profile


def _follow_game(destination, material_name, live):
    """Put the proxies into the constants of the converted material and of its passes that draw color. Returns what has no place."""
    import material_identity
    import port_vmt_live
    from convert_shader import inspect
    from material_creator import shader_uber_layouts

    notes, assets = [], destination / 'assets'
    for path in sorted((assets / 'material').rglob('*.json')):
        route = f'material/{path.relative_to(assets / "material").with_suffix(".rpak").as_posix()}'
        if material_identity.source_route(route) in material_identity.driven():
            continue  # the plugin has a row of its own for it
        material = json.loads(path.read_text(encoding='utf-8'))
        sets = assets / 'shaderset' / f'{material["shaderSet"]}.msw'
        if path.stem.startswith(f'{Path(material_name).name}_depth_') or not sets.is_file():
            continue
        fields = {}
        for _, _, used in shader_uber_layouts(sets, inspect(sets)):
            fields.update(used)
        placed, lacking = port_vmt_live.place(live, fields)
        if lacking:
            notes.append(f'{path.stem}: the shader has no constant for ' + ', '.join(lacking) + '.')
        if placed:
            buffer = path.with_suffix('.uber')
            buffer.write_bytes(port_vmt_live.attach(buffer.read_bytes(), placed))
    return notes


def convert_surface(source, destination, package_name, material_name, source_root, *, draw_family, policy='compatible',
                    normal_tangent_profile='packed'):
    from import_tf2_material import import_material
    from rut_scratch import TemporaryDirectory

    if draw_family not in ('sknp', 'rgdp', 'rgdc'):
        raise ValueError('Lit model materials require a skinned or rigid draw family.')
    with TemporaryDirectory(prefix='rut-lit-vmt-') as folder:
        path, profile = lift(source, Path(folder) / 'source', source_root, draw_family)
        manifest = import_material(
            path, Path(destination), package_name, material_name, policy=policy,
            target='rgdc' if draw_family == 'rgdc' else None, normal_tangent_profile=normal_tangent_profile,
        )
    if profile['live']:
        profile['warnings'] += _follow_game(Path(destination), material_name, profile['live'])
    receipt = {'route': PROFILE, 'source': str(source), 'features': profile['features'],
               'shader_set': profile['shaders'], 'draw_family': draw_family, 'warnings': profile['warnings']}
    (Path(destination) / 'material-conversion.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    return manifest
