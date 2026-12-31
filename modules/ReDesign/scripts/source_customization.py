"""The camo palette, model and material tools behind the RePaint screen. Only RePaint uses this file; it goes when that
screen makes camos the way RePort does (port_camos.py).

Geometry is unchanged. Skin 0 stays the default; layer N maps through the returned sourceIndexToSkin. DDS alpha, mip
chains and native color IDs are retained.
"""

from pathlib import Path
import argparse, copy, json, struct, hashlib
from resource_model.identity import asset_guid
from resource_model.model import bind_default_sequence
from studio_skins import skin_names
from porting_core import material_route_key, shader_module


def build_palette(sources, destination):
    sources = list(map(Path, sources))
    if not 1 <= len(sources) <= 255:
        raise ValueError('Palette needs 1..255 source layers')
    dds = shader_module('dds_header')
    header = None
    profile = None
    payloads = []
    layers = []
    for index, path in enumerate(sources):
        data = path.read_bytes()
        info = dds.parse(data)
        if not info.single_2d:
            raise ValueError('Palette layer must be a noncube Texture2D')
        if info.format is None:
            raise ValueError('Palette layer has no DXGI storage format: ' + str(path))
        payload = data[info.offset :]
        current = (info.width, info.height, info.mips, info.format, info.alpha_mode, len(payload))
        if profile is not None and current != profile:
            raise ValueError('Mixed DDS profiles require separate palettes')
        profile = current
        if header is None:
            header = dds.dx10_header(data, array=len(sources))
        payloads.append(payload)
        layers.append(dict(sourceIndex=index, source=str(path), sha256=hashlib.sha256(payload).hexdigest()))
    destination = Path(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(header + b''.join(payloads))
    return dict(profile=profile, layers=layers, recompressed=False)


def material_variant(guid, index, shader_type, namespace="source_customization"):
    return (
        'material/'
        + namespace.strip('/')
        + '/camo/'
        + guid.lower().removeprefix('0x')
        + f'/layer_{index:03}_{shader_type}.rpak'
    )


def material_partial_name(route, shader_type):
    return material_route_key(route, ('.rpak',), fold=False).removesuffix('_' + shader_type)


def append_skin_families(
    data, material_metadata, *, layer_count, namespace="source_customization", default_payload=None, base_family=None
):
    if not 1 <= layer_count <= 255:
        raise ValueError('Palette needs 1..255 layers')
    if data[:4] != b'IDST' or struct.unpack_from('<i', data, 4)[0] != 54:
        raise RuntimeError('Expected retained native S3 RMDL54')
    if struct.unpack_from('<i', data, 80)[0] != len(data):
        raise RuntimeError('RMDL declared length differs')
    ntex, tex_at = struct.unpack_from('<2i', data, 208)
    refs, families, skin_at = struct.unpack_from('<3i', data, 224)
    type_at = struct.unpack_from('<i', data, 204)[0]
    if type_at <= 0 or type_at + ntex > len(data):
        raise RuntimeError('Source material type table is missing or truncated')
    source_types = list(data[type_at : type_at + ntex])
    if any(t >= 10 for t in source_types):
        raise RuntimeError('Source model contains an unsupported native material type')
    family = 1 if base_family is None else base_family
    if not (0 <= family < families and 0 < refs <= ntex <= 65535):
        raise RuntimeError('Source model has no admitted camo family')
    source_skins = list(struct.unpack_from('<' + 'H' * (refs * families), data, skin_at))
    names = skin_names(data)
    source_textures = []
    for i in range(ntex):
        at = tex_at + i * 12
        relative, guid = struct.unpack_from('<iQ', data, at)
        end = data.index(0, at + relative)
        name = data[at + relative : end].decode('utf-8')
        source_textures.append((name, guid))
    palette_materials = {}
    for i in range(refs):
        old_index = source_skins[family * refs + i]
        if base_family is None and source_skins[i] == old_index:
            continue
        guid = f'0x{source_textures[old_index][1]:016x}'
        if guid not in material_metadata:
            raise RuntimeError('Camo material metadata missing: ' + guid)
        if int(material_metadata[guid]['glueFlags'], 0) & 0x40000:
            palette_materials[old_index] = guid
    out = bytearray(bind_default_sequence(data, default_payload) if default_payload is not None else data)
    textures = source_textures[:]
    types = source_types[:]
    new_skins = source_skins[:]
    source_to_skin = {0: 0 if base_family is None else family}
    texture_lookup = {value: index for index, value in enumerate(textures)}
    for index in range(1, layer_count):
        row = source_skins[family * refs : (family + 1) * refs]
        replacements = {}
        for old_index, guid in palette_materials.items():
            shader_type = material_metadata[guid]['shaderType']
            route = material_variant(guid, index, shader_type, namespace)
            reference = (material_partial_name(route, shader_type), asset_guid(route))
            new_index = texture_lookup.get(reference)
            if new_index is None:
                new_index = len(textures)
                textures.append(reference)
                types.append(source_types[old_index])
                texture_lookup[reference] = new_index
            elif types[new_index] != source_types[old_index]:
                raise ValueError('Conflicting material types for a shared camo variant')
            replacements[old_index] = new_index
        row = [replacements.get(i, i) for i in row]
        source_to_skin[index] = len(new_skins) // refs
        new_skins.extend(row)
    if len(textures) > 65535 or len(new_skins) // refs > 65535:
        raise RuntimeError('Native material/skin reference capacity exceeded')
    while len(out) % 4:
        out.append(0)
    new_skin_at = len(out)
    out.extend(struct.pack('<' + 'H' * len(new_skins), *new_skins))
    while len(out) % 4:
        out.append(0)
    # The engine reads the skin names right after the skins, so they move with them.
    names += [f'skin{i}' for i in range(families, len(new_skins) // refs)]
    names_at = len(out)
    out.extend(bytes(4 * (len(names) - 1)))
    for i, name in enumerate(names[1:]):
        struct.pack_into('<i', out, names_at + 4 * i, len(out))
        out.extend(name.encode() + b'\0')
    while len(out) % 4:
        out.append(0)
    new_tex_at = len(out)
    out.extend(bytes(12 * len(textures)))
    for i, (name, guid) in enumerate(textures):
        at = new_tex_at + i * 12
        string_at = len(out)
        out.extend(name.encode() + b'\0')
        struct.pack_into('<iQ', out, at, string_at - at, guid)
    while len(out) % 4:
        out.append(0)
    new_type_at = len(out)
    out.extend(bytes(types))
    while len(out) % 4:
        out.append(0)
    struct.pack_into('<i', out, 204, new_type_at)
    struct.pack_into('<2i', out, 208, len(textures), new_tex_at)
    struct.pack_into('<i', out, 228, len(new_skins) // refs)
    struct.pack_into('<i', out, 232, new_skin_at)
    struct.pack_into('<i', out, 80, len(out))
    # Original skin rows are preserved exactly; every new row differs only at
    # explicit camo material references. Non-camo ghillie/detail meshes stay native.
    assert list(struct.unpack_from('<' + 'H' * len(source_skins), out, new_skin_at)) == source_skins
    assert skin_names(bytes(out)) == names
    assert list(out[new_type_at : new_type_at + ntex]) == source_types and len(types) == len(textures)
    for index in range(1, layer_count):
        row = list(struct.unpack_from('<' + 'H' * refs, out, new_skin_at + source_to_skin[index] * refs * 2))
        for ref, mat_index in enumerate(row):
            original = source_skins[family * refs + ref]
            if original not in palette_materials:
                assert mat_index == original
    return bytes(out), dict(
        originalSkinFamilies=families,
        sourceCamoSkinBase=families,
        sourceIndexToSkin=source_to_skin,
        paletteMaterials=list(palette_materials.values()),
        originalTextureCount=ntex,
        textureCount=len(textures),
    )


def color_passes(material, metadata):
    """The camo materials of `metadata` that this material names as its color pass, by GUID."""
    cp = material.get('$colpassMaterial', '0x0')
    names = cp.lower(), material_route_key(cp, ('.rpak',), fold=False)
    return {
        guid: meta
        for guid, meta in metadata.items()
        if (
            names[0] == guid.lower()
            or names[1] in (meta.get('name'), str(meta.get('name')) + '_' + meta.get('shaderType', ''))
        )
        and int(meta['glueFlags'], 0) & 0x40000
    }


def material_layer(
    metadata, uber, index, shader, palette_guid, *, namespace="source_customization", source_guid, colpass_metadata=None
):
    """Produce one private material and exact Uber prefix; preserve noncamo passes."""
    if (shader['layerOffset'], shader['uberBytes']) != (544, 560):
        raise ValueError('Unsupported native palette ABI')
    if not int(metadata['glueFlags'], 0) & 0x40000:
        raise ValueError('Material does not use native camo override')
    if len(uber) > 544:
        raise ValueError('Source Uber overlaps private palette layer')
    route = material_variant(source_guid, index, metadata['shaderType'], namespace)
    data = copy.deepcopy(metadata)
    data['name'] = material_partial_name(route, data['shaderType'])
    data['shaderSet'] = shader['shaderSet']
    data['glueFlags'] = hex(int(data['glueFlags'], 0) & ~0x40000)
    data.setdefault('$textures', {})[str(shader['textureSlot'])] = palette_guid
    data['textureSlotCount'] = max(int(data.get('textureSlotCount', 0)), max(map(int, data['$textures'])) + 1)
    matches = list(color_passes(data, colpass_metadata or {}).items())
    if len(matches) > 1:
        raise ValueError('Ambiguous source colpass')
    if matches:
        guid, meta = matches[0]
        data['$colpassMaterial'] = f"0x{asset_guid(material_variant(guid,index,meta['shaderType'],namespace)):016x}"
    for field in ('nativeHeaderHex', 'uber', 'uberPath'):
        data.pop(field, None)
    payload = bytearray(560)
    payload[: len(uber)] = uber
    struct.pack_into('<f', payload, 544, float(index))
    return route, data, bytes(payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    palette = sub.add_parser('palette')
    palette.add_argument('--source', metavar='FILE', action='append', required=True)
    palette.add_argument('--output', metavar='NEW_FILE.dds', required=True)
    model = sub.add_parser('model')
    model.add_argument('--source', metavar='FILE', required=True)
    model.add_argument('--metadata', metavar='FILE.json', required=True)
    model.add_argument('--layers', type=int, required=True)
    model.add_argument('--namespace', default='source_customization')
    model.add_argument('--output', metavar='NEW_FILE', required=True)
    material = sub.add_parser('material')
    material.add_argument('--metadata', metavar='FILE.json', required=True)
    material.add_argument('--uber', metavar='FILE.uber', required=True)
    material.add_argument('--shader', metavar='FILE.json', required=True)
    material.add_argument('--palette-guid', required=True)
    material.add_argument('--source-guid', required=True)
    material.add_argument('--layer', type=int, required=True)
    material.add_argument('--namespace', default='source_customization')
    material.add_argument('--colpass-metadata', metavar='FILE.json')
    material.add_argument('--output', metavar='NEW_FILE.json', required=True)
    args = parser.parse_args()
    if args.action == 'palette':
        report = build_palette(args.source, args.output)
    elif args.action == 'material':
        route, metadata, uber = material_layer(
            json.loads(Path(args.metadata).read_text()),
            Path(args.uber).read_bytes(),
            args.layer,
            json.loads(Path(args.shader).read_text()),
            args.palette_guid,
            namespace=args.namespace,
            source_guid=args.source_guid,
            colpass_metadata=json.loads(Path(args.colpass_metadata).read_text()) if args.colpass_metadata else None,
        )
        dest = Path(args.output)
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(json.dumps(metadata, indent=2))
        dest.with_suffix('.uber').write_bytes(uber)
        report = dict(route=route, layer=args.layer, uberBytes=len(uber))
        Path(str(args.output) + '.report.json').write_text(json.dumps(report, indent=2))
        return report
    else:
        data, report = append_skin_families(
            Path(args.source).read_bytes(),
            json.loads(Path(args.metadata).read_text()),
            layer_count=args.layers,
            namespace=args.namespace,
        )
        Path(args.output).parent.mkdir(parents=True, exist_ok=True)
        Path(args.output).write_bytes(data)
    Path(str(args.output) + '.json').write_text(json.dumps(report, indent=2))
    return report


if __name__ == '__main__':
    main()
