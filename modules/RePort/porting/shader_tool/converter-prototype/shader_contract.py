"""Build a version-independent identity for the executable contents of an MSW."""

from hashlib import sha256
import json
import os
import struct

from inspect_msw import inspect


def programs(report, stage):
    for group in report['stages']:
        if group['stage'] == stage:
            for variant in group['variants']:
                if variant['kind'] == 'standard':
                    yield variant['abi']


def analyze(path):
    from shader_abi import inspect_shader_abi

    try:
        report = inspect_shader_abi(path)
    except (AssertionError, IndexError, struct.error) as error:
        raise ValueError(f'Invalid shader container {path}') from error
    for stage in report['stages']:
        entries = {item['index']: item for item in stage['variants']}
        for variant in entries.values():
            visited = set()
            while variant['kind'] == 'reference':
                index = variant['reference']
                if index in visited or index not in entries:
                    raise ValueError(f'Invalid {stage["stage"]} permutation reference in {path}')
                visited.add(index)
                variant = entries[index]
    if not any(programs(report, 'vertex')):
        raise ValueError(f'No executable vertex program in {path}')
    return report


def material_roles(report, slots):
    """Resolve actual resource names. Inactive permutations may omit a binding."""
    result = {}
    for stage in report['stages']:
        for program in programs(report, stage['stage']):
            for resource in program['resources']:
                if resource['kind'] != 2:
                    continue
                for slot in slots:
                    if resource['first'] <= int(slot) < resource['first'] + resource['count']:
                        name = resource['name']
                        if result.setdefault(slot, name) != name:
                            raise ValueError(f'Conflicting texture bindings at t{slot}')
    return result


def source_path(root, data, alias=None):
    from pathlib import Path

    root = Path(root).resolve()
    reference = data.get('shaderSet')
    if reference is None:
        slots = ', '.join(map(str, data.get('$textures') or ()))
        raise FileNotFoundError(f'Missing source shaderSet for texture slots [{slots}].')
    try:
        guid = int(str(reference), 0)
    except ValueError:
        # A named shader must resolve within the exported shader directory.
        relative = Path(str(reference).replace(chr(92), '/'))
        if relative.anchor or '..' in relative.parts or ':' in str(relative):
            raise ValueError('Unsafe shaderSet reference.')
        directory = (root / 'shaderset').resolve()
        if relative.parts and relative.parts[0].casefold() == 'shaderset':
            relative = Path(*relative.parts[1:])
        if not relative.name:
            raise ValueError('Empty shaderSet reference.')
        candidate = (directory / relative.with_suffix('.msw')).resolve()
        if directory.is_relative_to(root) and candidate.is_relative_to(directory) and candidate.is_file():
            return candidate
        raise FileNotFoundError(f'Missing source shaderSet {reference!r}.')
    if not 0 < guid < 1 << 64:
        raise ValueError('Source shaderSet GUID is outside its native field.')
    directory = root / 'shaderset'
    found = set()
    for name in dict.fromkeys(map(os.path.normcase, (f'0x{guid:016X}.msw', f'0x{guid:016x}.msw'))):
        path = directory / name
        if path.is_file() and (path := path.resolve()).is_relative_to(root):
            found.add(path)
    if not found and (root / '.port-reports' / 'source-evidence.json').is_file():
        from port_packages import load_source_evidence

        found = {
            Path(path)
            for path, meta in load_source_evidence(root).items()
            if meta.get('type') == 'shds'
            and int(str(meta.get('guid', 0)), 0) == guid
            and Path(path).suffix.casefold() == '.msw'
        }
    if not found:
        raise FileNotFoundError(f'Missing source shaderSet {guid:#018x}.')
    if len(found) != 1:
        raise ValueError(f'Expected one source shaderSet for {guid:#018x}, found {len(found)}.')
    return found.pop()


class MaterialInput(dict):
    """Keep reflection evidence separate from serialized material properties."""


def with_interface(root, data):
    if not data.get('shaderSet') or not data.get('$textures'):
        return data
    try:
        path = source_path(root, data)
    except FileNotFoundError:
        return data
    result = MaterialInput(data)
    result.interface = analyze(path)
    return result


def identified_layouts(data, matches):
    """Narrow layouts with equal slots and state to the source material's own shader.

    The shaderSet GUID is the hash of the shader's own name. Candidates stay
    unchanged when it names none of them, so a shader outside the known set is
    still decided by its reflected features.
    """
    matches = list(matches)
    if len(matches) < 2:
        return matches

    def layout(match):
        return match[0] if isinstance(match, tuple) else match

    source = guid_value(data.get('shaderSet'))
    found = [m for m in matches if source is not None and guid_value(layout(m).guid) == source]
    return found or matches


def identified_layout(data, matches):
    matches = identified_layouts(data, matches)
    return matches[0] if len(matches) == 1 else None


def used_fields(report):
    """Lowercase names of the constants that the pixel programs read."""
    return {
        f['name'].lower()
        for p in programs(report, 'pixel')
        for b in p['constant_buffers']
        for f in b['fields']
        if f['used']
    }


def surface_layout(data, matches):
    """The one opaque layout of a material. A shader that reads the alpha test threshold cuts, so it has none."""
    report = getattr(data, 'interface', None)
    if report:
        fields = used_fields(report)
        if 'c_alphatestreference' in fields:
            return None
        color = any(
            x['semantic'].upper() == 'COLOR' and x.get('index', 0) == 0 and x['used_mask']
            for v in programs(report, 'vertex')
            for x in v['inputs']
        )
        matches = [m for m in matches if m.vertex_color == color]
        if len(matches) > 1:
            edge = any('edge' in field for field in fields)
            matches = [m for m in matches if (b'RESOURCE_EMISSIVE_SCREEN_EDGE' in getattr(m, 'flags', b'')) == edge]
        # Entity tint and similar inputs reflect alike; the shader's name separates them.
        matches = identified_layouts(data, matches)
    return matches[0] if len(matches) == 1 else None


def guid_value(value):
    if isinstance(value, int):
        return value
    try:
        return int(str(value), 16)
    except ValueError:
        return None


def material_shader(root, data, alias=None):
    path = source_path(root, data, alias)
    report = getattr(data, 'interface', None)
    if not report or report['source'] != str(path):
        report = analyze(path)
    slots = data.get('$textures') or {}
    roles = material_roles(report, slots)
    missing = {
        slot for slot in slots if slot not in roles and (data.get('$textureTypes') or {}).get(slot) != 'unavailable'
    }
    if missing:
        raise ValueError(f'{path.name} has no reflected texture at {sorted(missing)}')
    return path, report['shader_contract_digest']


def verified_shaderset(root, layout, data=None):
    if data is None:
        data = {'shaderSet': layout.guid}
    return material_shader(root, data, getattr(layout, 'shader', None))


def pass_features(report):
    vertices = list(programs(report, 'vertex'))
    pixels = list(programs(report, 'pixel'))
    inputs = {x['semantic'].upper() for v in vertices for x in v['inputs']}
    skin = any(x.startswith('BLEND') for x in inputs)
    color = any(x['semantic'].upper() == 'SV_TARGET' and x['mask'] for p in pixels for x in p['outputs'])
    alpha = any(x['semantic'].upper() == 'COLOR' and x['used_mask'] & 8 for p in pixels for x in p['inputs'])
    return skin, color, alpha


def standalone_plan(report):
    skin, color, _ = pass_features(report)
    vertices = list(programs(report, 'vertex'))
    pixels = list(programs(report, 'pixel'))
    inputs = {
        x['semantic'].upper()
        for v in vertices
        for x in v['inputs']
        if not (x['semantic'].upper() == 'COLOR' and x['index'] == 1 and x['component_type'] == 1)
    }

    def sampled(pixel):
        return [r for r in pixel['resources'] if r['kind'] == 2]

    def target(pixel):
        return (
            len(pixel['outputs']) == 1
            and pixel['outputs'][0]['semantic'].upper() == 'SV_TARGET'
            and pixel['outputs'][0]['index'] == 0
        )

    def variance_output(pixel):
        # The writer emits length(camera.xyz) times a float range scale.
        # Identify that interface independently of symbol spelling.
        return (
            target(pixel)
            and not sampled(pixel)
            and any(x['semantic'].upper() == 'TEXCOORD' and (x['used_mask'] & 7) == 7 for x in pixel['inputs'])
            and any(
                f['used'] and f['bytes'] >= 4 and f['type']['scalar_type'] == 3
                for b in pixel['constant_buffers']
                for f in b['fields']
            )
        )

    if 'POSITION' in inputs and not (inputs & {'NORMAL', 'TANGENT', 'COLOR'}):
        if not pixels or (color and all(variance_output(p) for p in pixels)):
            return 'depth', dict(skinned=skin, vsm=color)

    def textured_color(pixel):
        images = sampled(pixel)
        return (
            target(pixel)
            and len(images) == 1
            and images[0]['first'] == 0
            and images[0]['count'] == 1
            and images[0]['dimension'] in (4, 5)
            and any(x['semantic'].upper() == 'COLOR' and x['used_mask'] for x in pixel['inputs'])
            and any(x['semantic'].upper() == 'TEXCOORD' and x['used_mask'] & 3 == 3 for x in pixel['inputs'])
        )

    if color and not skin and all(textured_color(p) for p in pixels):
        return 'particle', {}
    return None


def shader_contract(path):
    wrapper = inspect(path)
    data = path.read_bytes()
    fields = ("pixel_textures", "vertex_textures", "samplers", "first_resource", "resources")
    contract = {key: wrapper[key] for key in fields}
    contract["stages"] = []
    for stage in wrapper["stages"]:
        layout = {"stage": stage["stage"], "features": stage["features_hex"], "slots": []}
        for entry in stage["entries"]:
            slot = {key: entry[key] for key in ("kind", "input_flags")}
            if entry["kind"] == "standard":
                start = entry["file_offset"]
                code = data[start : start + entry["bytes"]]
                slot["chunks"] = binding_chunks(code)
            elif entry["kind"] == "reference":
                slot["reference"] = entry["reference_index"]
            layout["slots"].append(slot)
        contract["stages"].append(layout)
    return contract


def binding_chunks(code):
    if len(code) < 32 or code[:4] != b"DXBC":
        raise ValueError("Expected a DXBC shader container")
    size, count = struct.unpack_from("<II", code, 24)
    table_end = 32 + 4 * count
    if size != len(code) or table_end > size:
        raise ValueError("Invalid DXBC chunk table")
    chunks = {}
    seen = set()
    for (at,) in struct.iter_unpack("<I", code[32:table_end]):
        if not table_end <= at <= size - 8:
            raise ValueError("Invalid DXBC chunk offset")
        name, length = struct.unpack_from("<4sI", code, at)
        end = at + 8 + length
        if end > size or name in seen:
            raise ValueError("Invalid or duplicate DXBC chunk")
        seen.add(name)
        if name not in (b"STAT", b"SDBG", b"SPDB", b"ILDB", b"ILDN", b"PRIV"):
            chunks[name] = sha256(code[at + 8 : end]).hexdigest()
    if len(chunks.keys() & {b"SHEX", b"SHDR"}) != 1:
        raise ValueError("Expected exactly one executable shader chunk")
    return {name.decode("ascii"): digest for name, digest in chunks.items()}


def contract_digest(contract):
    return sha256(json.dumps(contract, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
