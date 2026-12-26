"""Original model metadata reader and relocatable Season 3 model writer."""

from dataclasses import dataclass, replace
import struct
from .geometry import (
    GeometryError,
    unpack,
    span,
    parse_vvd,
    parse_vtx,
    build_geometry,
    encode_vg,
    GeometryMesh,
    GeometryLod,
)
from .format_profiles import studio, studio_shift_from
from .source_skins import split_names


def string(data, start):
    if start < 0 or start >= len(data):
        raise GeometryError(f'String outside model at 0x{start:x}')
    end = data.find(b'\0', start)
    if end < 0:
        raise GeometryError('Unterminated model string')
    return data[start:end].decode('utf-8', 'surrogateescape')


@dataclass
class ModelMesh:
    material: int
    vertex_count: int
    vertex_offset: int
    mesh_id: int
    center: tuple
    lod_counts: tuple


@dataclass
class SubModel:
    name: str
    type: int
    radius: float
    vertex_count: int
    vertex_index: int
    tangent_index: int
    color_index: int
    uv2_index: int
    meshes: list


@dataclass
class BodyPart:
    name: str
    base: int
    models: list


@dataclass
class Model:
    version: int
    checksum: int
    name: str
    flags: int
    bone_count: int
    bodyparts: list
    materials: list
    material_dirs: list
    skins: list
    keyvalues: bytes
    local_animations: int
    local_sequences: int


def parse_model(data, *, source_profile=None):
    if data[:4] != b'IDST':
        raise GeometryError('Expected IDST model')
    version, checksum = unpack(data, 'iI', 4)
    if source_profile is not None and source_profile != 'apex8':
        raise GeometryError(f'Unknown explicit model source profile {source_profile!r}')
    if source_profile == 'apex8' and version != 54:
        raise GeometryError('Explicit Apex8 profile requires version54 input')
    native8 = version == 54 and source_profile == 'apex8'
    if version == 54 and not native8:
        raise GeometryError(
            'Version54 requires explicit source_profile="apex8"; file version does not identify the subversion'
        )
    if version not in (48, 49, 52, 53) and not native8:
        raise GeometryError(f'Model source version {version} is unsupported; expected 48, 49, 52 or 53')
    shift = 4 if version in (53, 54) else 0
    length = unpack(data, 'i', 76 + shift)[0]
    if length < (548 if native8 else 408) or length > len(data):
        raise GeometryError('Model declared length is outside input')
    flags, bones = unpack(data, 'Ii', 152 + shift)
    (
        texture_count,
        texture_offset,
        dir_count,
        dir_offset,
        skin_refs,
        skin_families,
        skin_offset,
        body_count,
        body_offset,
    ) = unpack(data, '9i', 204 + shift)
    # Source flex/mouth features have no faithful S3 counterpart. A flex descriptor is only a name: the meshes
    # that use one are refused below.
    unsupported = (
        ()
        if native8
        else ((268, 'flex controllers'), (276, 'flex rules'))
        + (((292, 'mouths'),) if version in (48, 49, 52) else ())
    )
    for offset, label in unsupported:
        count = unpack(data, 'i', offset + shift)[0]
        if count:
            raise GeometryError(
                f'Model contains {count} unsupported {label} at 0x{offset+shift:x}; '
                'S3 has no corresponding Source facial-controller tables. '
                'Bake authored deformation into supported skeletal animation/materials and recompile the source model'
            )
    materials = []
    for p in span(data, texture_offset, texture_count, 12 if native8 else studio('texture_stride', version)):
        relative = unpack(data, 'i', p)[0]
        materials.append(string(data, p + relative))
    dirs = [string(data, unpack(data, 'i', p)[0]) for p in span(data, dir_offset, dir_count, 4)]
    skin_values = [unpack(data, 'H', p)[0] for p in span(data, skin_offset, skin_refs * skin_families, 2)]
    if any(i >= texture_count for i in skin_values):
        raise GeometryError('Skin references material outside table')
    skins = [tuple(skin_values[i * skin_refs : (i + 1) * skin_refs]) for i in range(skin_families)]
    bodyparts = []
    for bp in span(data, body_offset, body_count, 16):
        no, nm, base, mo = unpack(data, '4i', bp)
        models = []
        for mp in span(data, bp + mo, nm, 136 if native8 else 148):
            name = bytes(data[mp : mp + 64]).split(b'\0', 1)[0].decode('utf-8', 'surrogateescape')
            typ, radius, nmesh, moff, nv, vi, ti, na, ao, ne, eo = unpack(data, 'if9i', mp + (68 if native8 else 64))
            if na and not native8:
                raise GeometryError(
                    f'Submodel {name!r} has {na} local attachments at 0x{mp+92:x}; '
                    'this local table layout/address base is unverified. '
                    'Move named attachment points to the model-wide attachment table and recompile'
                )
            if ne and not native8:
                raise GeometryError(
                    f'Submodel {name!r} has {ne} eyeballs at 0x{mp+100:x}; '
                    'S3 strips Source eyeball/controller records. '
                    'Bake eye orientation into supported bones/materials and recompile'
                )
            meshes = []
            for me in span(data, mp + moff, nmesh, 92 if native8 else 116):
                mat, _, count, offset, nflex, flex, mattyp, matparam, mid = unpack(data, '9i', me)
                if nflex:
                    raise GeometryError(
                        f'Mesh at 0x{me:x} contains {nflex} vertex flex records; '
                        'S3 strips Source vertex-flex tables. Bake deformation into skeletal animation before conversion'
                    )
                if mattyp or matparam:
                    raise GeometryError(
                        f'Mesh at 0x{me:x} uses Source material operations {mattyp}/{matparam}; '
                        'reauthor the material effect for a supported S3 shader before conversion'
                    )
                material_limit = skin_refs if skin_refs else texture_count
                if not 0 <= mat < material_limit:
                    raise GeometryError('Mesh material index outside model material slots')
                lods = unpack(data, '8i', me + 52)
                if min(lods) < 0 or lods[0] != count:
                    raise GeometryError('Invalid model mesh LOD vertex counts')
                meshes.append(ModelMesh(mat, count, offset, mid, unpack(data, '3f', me + 36), lods))
            col, uv = unpack(data, '2i', mp + (128 if native8 else 124)) if version in (52, 53, 54) else (0, 0)
            models.append(SubModel(name, typ, radius, nv, vi, ti, col, uv, meshes))
        bodyparts.append(BodyPart(string(data, bp + no), base, models))
    keyoff, keysize = unpack(data, '2i', 320 if native8 else 312 + shift)
    if keysize:
        span(data, keyoff, keysize, 1)
    kv = bytes(data[keyoff : keyoff + keysize]) if keysize else b''
    n_anim, _, n_seq = unpack(data, '3i', 180 + shift)
    if version in (53, 54):
        no = unpack(data, 'i', 12)[0]
        name = string(data, no) if no else bytes(data[16:80]).split(b'\0', 1)[0].decode('utf-8', 'surrogateescape')
    else:
        name = bytes(data[12:76]).split(b'\0', 1)[0].decode('utf-8', 'surrogateescape')
    return Model(version, checksum, name, flags, bones, bodyparts, materials, dirs, skins, kv, n_anim, n_seq)


def embedded_companions(data):
    """Extract admitted v53 embedded geometry spans without filesystem side effects."""
    if unpack(data, 'i', 4)[0] != 53:
        return {}
    offsets = unpack(data, '4i', 0x1AC)
    sizes = unpack(data, '4i', 0x1BC)
    result = {}
    for name, off, size in zip(('vtx', 'vvd', 'vvc', 'physics'), offsets, sizes):
        if size:
            span(data, off, size, 1)
            result[name] = bytes(data[off : off + size])
    return result


def _align(out):
    out.extend(bytes(-len(out) % 4))


def resolve_material_replacements(model, lods, replacements):
    """Resolve representable VTX LOD replacements without altering geometry.

    S3 has a fixed material slot per mesh. A source mesh is representable when
    each skin selects the same effective material at every LOD where that mesh
    has triangles. Empty LODs do not constrain its effective material identity.
    Return a new model plus (new-name, original-material-index) material entries.
    """
    if not any(replacements):
        return model, []
    if len(replacements) != len(lods):
        raise GeometryError('Material replacement table count differs from LOD count')
    tables = []
    for level, entries in enumerate(replacements):
        table = {}
        for material, name in entries:
            if not 0 <= material < len(model.materials) or not name or '\0' in name:
                raise GeometryError(f'LOD {level}: invalid replacement material identity')
            if material in table:
                raise GeometryError(f'LOD {level}: duplicate replacement for material {material}')
            table[material] = name
        tables.append(table)
    skins = model.skins or [tuple(range(len(model.materials)))]
    revised_skins = [list(skin) for skin in skins]
    material_names = list(model.materials)
    additions = []
    replacement_ids = {}
    revised_bodies = []
    flat_mesh = 0
    for body in model.bodyparts:
        revised_models = []
        for submodel in body.models:
            revised_meshes = []
            for mesh in submodel.meshes:
                if any(mesh.material >= len(skin) for skin in skins):
                    raise GeometryError('Mesh material slot outside skin family')
                active = [i for i, lod in enumerate(lods) if lod.meshes[flat_mesh].indices]
                effective = []
                changed = False
                for skin_index, skin in enumerate(skins):
                    source_id = skin[mesh.material]
                    names = {tables[i].get(source_id, model.materials[source_id]) for i in active}
                    if len(names) > 1:
                        raise GeometryError(
                            f'Mesh {flat_mesh}, skin {skin_index}: visible LODs require different materials; S3 has one material per mesh'
                        )
                    name = next(iter(names), model.materials[source_id])
                    changed |= name != model.materials[source_id]
                    effective.append((source_id, name))
                if changed:
                    column = len(revised_skins[0])
                    for skin, (source_id, name) in zip(revised_skins, effective):
                        if name == model.materials[source_id]:
                            material = source_id
                        else:
                            # Keep distinct source ownership even if two names
                            # happen to resolve to the same replacement path.
                            key = (source_id, name)
                            if key not in replacement_ids:
                                replacement_ids[key] = len(material_names)
                                material_names.append(name)
                                additions.append((name, source_id))
                            material = replacement_ids[key]
                        skin.append(material)
                    revised_meshes.append(replace(mesh, material=column))
                else:
                    revised_meshes.append(mesh)
                flat_mesh += 1
            revised_models.append(replace(submodel, meshes=revised_meshes))
        revised_bodies.append(replace(body, models=revised_models))
    if len(material_names) > 65536 or len(revised_skins[0]) > 65536:
        raise GeometryError('Resolved material/skin table exceeds native uint16 capacity')
    return (
        replace(model, bodyparts=revised_bodies, materials=material_names, skins=[tuple(s) for s in revised_skins]),
        additions,
    )


def remesh_lod_materials(model, lods, replacements):
    """Represent changing LOD materials using fixed slots with empty inactive VG meshes.

    A slot is one source mesh plus its complete effective material vector over
    skins. Bodygroup model selection, triangle order and active streams stay intact.
    """
    source_count = sum(len(sub.meshes) for body in model.bodyparts for sub in body.models)
    if not lods or any(len(lod.meshes) != source_count for lod in lods):
        raise GeometryError('LOD material remeshing requires matching source mesh identities')
    if not any(replacements):
        return model, lods, [], {'union_remeshing': False, 'source_meshes': source_count, 'target_meshes': source_count}
    if len(replacements) != len(lods):
        raise GeometryError('Material replacement table count differs from LOD count')
    tables = []
    for level, entries in enumerate(replacements):
        table = {}
        for material, name in entries:
            if type(material) is not int or not 0 <= material < len(model.materials) or not name or '\0' in name:
                raise GeometryError(f'LOD {level}: invalid replacement material identity')
            if material in table:
                raise GeometryError(f'LOD {level}: duplicate replacement for material {material}')
            table[material] = name
        tables.append(table)
    skins = model.skins or [tuple(range(len(model.materials)))]
    if not skins or any(len(skin) != len(skins[0]) for skin in skins):
        raise GeometryError('Skin family material-slot counts disagree')
    plans = []
    flat = 0
    signature_cache = {}
    for body in model.bodyparts:
        for sub in body.models:
            for mesh in sub.meshes:
                if any(not 0 <= mesh.material < len(skin) for skin in skins):
                    raise GeometryError('Mesh material slot outside skin family')
                if mesh.material not in signature_cache:
                    ids = [skin[mesh.material] for skin in skins]
                    if any(not 0 <= identity < len(model.materials) for identity in ids):
                        raise GeometryError('Skin material outside source material table')
                    signature_cache[mesh.material] = (
                        [
                            tuple((identity, table.get(identity, model.materials[identity])) for identity in ids)
                            for table in tables
                        ],
                        tuple((identity, model.materials[identity]) for identity in ids),
                    )
                signatures, base_signature = signature_cache[mesh.material]
                variants = []
                for level, lod in enumerate(lods):
                    if lod.meshes[flat].indices and signatures[level] not in variants:
                        variants.append(signatures[level])
                if not variants:
                    variants = [base_signature]
                # Keep nondrawn vertex streams once, in the first variant. They do
                # not impose a visible material constraint but are not discarded.
                assignments = [
                    variants.index(signatures[level]) if lod.meshes[flat].indices else 0
                    for level, lod in enumerate(lods)
                ]
                plans.append((variants, assignments))
                flat += 1
    target_count = sum(len(variants) for variants, _ in plans)
    if target_count == source_count:
        resolved, additions = resolve_material_replacements(model, lods, replacements)
        return (
            resolved,
            lods,
            additions,
            {'union_remeshing': False, 'source_meshes': source_count, 'target_meshes': source_count},
        )
    if target_count * len(lods) > 65535:
        raise GeometryError('LOD material union exceeds target16-bit total mesh capacity')
    material_names = list(model.materials)
    additions = []
    material_ids = {}
    revised_skins = [list(skin) for skin in skins]
    columns = {tuple(skin[column] for skin in skins): column for column in range(len(skins[0]))}
    resolved_columns = {}

    def column_for(signature):
        if id(signature) in resolved_columns:
            return resolved_columns[id(signature)]
        values = []
        for source_id, name in signature:
            if name == model.materials[source_id]:
                identity = source_id
            else:
                key = (source_id, name)
                if key not in material_ids:
                    material_ids[key] = len(material_names)
                    material_names.append(name)
                    additions.append((name, source_id))
                identity = material_ids[key]
            values.append(identity)
        key = tuple(values)
        if key not in columns:
            columns[key] = len(revised_skins[0])
            for skin, value in zip(revised_skins, values):
                skin.append(value)
        resolved_columns[id(signature)] = columns[key]
        return columns[key]

    geometry = [[] for _ in lods]
    bodies = []
    mapping = []
    flat = target = 0
    for body in model.bodyparts:
        models = []
        for sub in body.models:
            meshes = []
            vertex_offset = 0
            for mesh in sub.meshes:
                variants, assignments = plans[flat]
                for variant, signature in enumerate(variants):
                    counts = tuple(
                        value if (assignments[level] if level < len(lods) else 0) == variant else 0
                        for level, value in enumerate(mesh.lod_counts)
                    )
                    column = (
                        mesh.material
                        if all(name == model.materials[source_id] for source_id, name in signature)
                        else column_for(signature)
                    )
                    meshes.append(
                        replace(
                            mesh,
                            material=column,
                            vertex_count=counts[0],
                            vertex_offset=vertex_offset,
                            mesh_id=target,
                            lod_counts=counts,
                        )
                    )
                    vertex_offset += counts[0]
                    active = []
                    for level, lod in enumerate(lods):
                        original = lod.meshes[flat]
                        if assignments[level] == variant:
                            geometry[level].append(
                                GeometryMesh(original.vertices, original.indices, original.source_path)
                            )
                            if original.indices:
                                active.append(level)
                        else:
                            geometry[level].append(GeometryMesh([], [], original.source_path))
                    mapping.append(
                        {
                            'source_mesh': flat,
                            'target_mesh': target,
                            'material_slot': column,
                            'source_path': list(lods[0].meshes[flat].source_path),
                            'visible_lods': active,
                        }
                    )
                    target += 1
                flat += 1
            models.append(replace(sub, meshes=meshes))
        bodies.append(replace(body, models=models))
    if len(material_names) > 65536 or len(revised_skins[0]) > 65536:
        raise GeometryError('LOD material union exceeds native uint16 material/skin capacity')
    revised = replace(model, bodyparts=bodies, materials=material_names, skins=[tuple(row) for row in revised_skins])
    remeshed = [GeometryLod(meshes, lod.switch_point) for meshes, lod in zip(geometry, lods)]
    return (
        revised,
        remeshed,
        additions,
        {
            'union_remeshing': True,
            'source_meshes': source_count,
            'target_meshes': target_count,
            'source_geometry_preserved_once_per_lod': True,
            'mapping': mapping,
            'runtime_validation': 'not performed',
        },
    )


def _replacement_target(name, model, mapping):
    """Resolve a declared replacement identity without searching material folders."""
    if mapping is None:
        return name, name
    if not isinstance(mapping, dict):
        raise GeometryError('Replacement material map must be an object')
    lookup = {}
    for source, target in mapping.items():
        if not isinstance(source, str) or not isinstance(target, str) or not target or '\0' in target:
            raise GeometryError('Replacement material map requires nonempty named target paths')
        key = source.replace('\\', '/').casefold()
        if key in lookup:
            raise GeometryError('Duplicate normalized replacement material mapping')
        lookup[key] = (source, target)
    raw = name.replace('\\', '/')
    dirs = (
        list(dict.fromkeys(p.replace('\\', '/').rstrip('/') for p in model.material_dirs if p))
        if model.version in (48, 49, 52)
        else []
    )
    # A basename is insufficient when Source could search multiple directories.
    if raw.casefold() in lookup and ('/' in raw or len(dirs) <= 1):
        return lookup[raw.casefold()]
    candidates = [folder + '/' + raw.lstrip('/') for folder in dirs]
    matches = [lookup[c.casefold()] for c in candidates if c.casefold() in lookup]
    if len(matches) == 1:
        return matches[0]
    raise GeometryError(
        'Replacement material requires one explicit full source identity mapping: '
        + repr(name)
        + ('; candidates: ' + ', '.join(candidates) if candidates else '')
    )


def append_model_sections(out, model, material_guids, material_types=None, material_names=None, *, skin_names=None):
    """Append metadata sections to an independently generated v54 skeleton seed."""
    if len(out) < 548:
        raise GeometryError('Target skeleton seed is shorter than v54 header')
    if len(material_guids) != len(model.materials):
        raise GeometryError('One explicit native GUID is required per material')
    names = model.materials if material_names is None else material_names
    types = material_types if material_types is not None else [1 if model.flags & 0x10 else 4] * len(names)
    if len(names) != len(material_guids) or len(types) != len(names) or any(t not in range(16) for t in types):
        raise GeometryError('Material names/types/GUID lengths or values mismatch')
    named_families = max(0, len(model.skins) - 1)
    keyvalues = model.keyvalues
    if skin_names is None:
        named, keyvalues = split_names(model.keyvalues)
        skin_names = [named.get(i, f'skin{i}') for i in range(1, len(model.skins))]
    if not isinstance(skin_names, (list, tuple)) or len(skin_names) != named_families:
        raise GeometryError('Skin names require exactly skin-family-count minus1 labels; family0 is implicit')
    if any(not isinstance(label, str) or not label.isascii() or '\0' in label or len(label) > 4096 for label in skin_names):
        raise GeometryError('Explicit skin-family names require bounded ASCII NUL-free strings')

    def patch(offset, *values):
        struct.pack_into('<' + 'i' * len(values), out, offset, *values)

    def text(value, record, field):
        start = len(out)
        out.extend(value.encode('utf-8', 'surrogateescape') + b'\0')
        patch(record + field, start - record)

    _align(out)
    patch(236, len(model.bodyparts), len(out))
    body_records = len(out)
    out.extend(bytes(16 * len(model.bodyparts)))
    all_mesh_offsets = []
    for bi, body in enumerate(model.bodyparts):
        bp = body_records + 16 * bi
        patch(bp + 4, len(body.models), body.base, len(out) - bp)
        model_records = len(out)
        out.extend(bytes(136 * len(body.models)))
        for mi, sub in enumerate(body.models):
            mp = model_records + 136 * mi
            encoded = sub.name.encode('utf-8', 'surrogateescape')
            if len(encoded) > 63:
                raise GeometryError('Submodel name exceeds native 63-byte limit')
            out[mp : mp + len(encoded)] = encoded
            struct.pack_into('<if', out, mp + 68, sub.type, sub.radius)
            patch(mp + 76, len(sub.meshes), len(out) - mp, sub.vertex_count, sub.vertex_index, sub.tangent_index)
            patch(mp + 128, sub.color_index, sub.uv2_index)
            mesh_records = len(out)
            out.extend(bytes(92 * len(sub.meshes)))
            for ki, mesh in enumerate(sub.meshes):
                me = mesh_records + 92 * ki
                all_mesh_offsets.append(me)
                patch(me, mesh.material, mp - me, mesh.vertex_count, mesh.vertex_offset)
                patch(me + 32, mesh.mesh_id)
                struct.pack_into('<3f', out, me + 36, *mesh.center)
                patch(me + 52, *mesh.lod_counts)
        text(body.name, bp, 0)
        _align(out)
    patch(272, all_mesh_offsets[0] if all_mesh_offsets else 0)
    patch(208, len(names), len(out))
    texture_records = len(out)
    out.extend(bytes(12 * len(names)))
    for i, (name, guid) in enumerate(zip(names, material_guids)):
        if not 0 <= guid <= 0xFFFFFFFFFFFFFFFF:
            raise GeometryError('Material GUID outside uint64 range')
        record = texture_records + 12 * i
        struct.pack_into('<Q', out, record + 4, guid)
        text(name, record, 0)
    _align(out)
    patch(204, len(out))
    out.extend(bytes(types))
    _align(out)
    patch(216, len(model.material_dirs), len(out))
    dirs = len(out)
    out.extend(bytes(4 * len(model.material_dirs)))
    for i, name in enumerate(model.material_dirs):
        patch(dirs + 4 * i, len(out))
        out.extend(name.encode('utf-8', 'surrogateescape') + b'\0')
    _align(out)
    refs = len(model.skins[0]) if model.skins else 0
    patch(224, refs, len(model.skins), len(out))
    for skin in model.skins:
        if len(skin) != refs:
            raise GeometryError('Unequal skin-family widths')
        out.extend(struct.pack('<' + 'H' * refs, *skin))
    _align(out)
    # Target skin family names are native file-relative offsets following the table.
    skin_name_table = len(out)
    out.extend(bytes(4 * named_families))
    for i in range(1, len(model.skins)):
        text(skin_names[i - 1], 0, skin_name_table + 4 * (i - 1))
    _align(out)
    if keyvalues:
        patch(320, len(out), len(keyvalues))
        out.extend(keyvalues)
        _align(out)
    patch(80, len(out))
    return out


def convert_model(
    data,
    *,
    vtx=None,
    vvd=None,
    vvc=None,
    name=None,
    material_guids=None,
    material_types=None,
    material_names=None,
    allow_physics_omission=False,
    allow_animation_omission=False,
    collision_mapping=None,
    detach_physics=False,
    replacement_material_map=None,
    normal_tangent_profile="packed",
):
    """Return (RMDL,VG,report). Omission of animations or physics is opt-in.

    Caller may hand animations to the combined converter separately, then opt in
    to leaving those source descriptors out of the geometry-only model output.
    """
    from .rigs import seed_model54

    model = parse_model(data)
    from .panels import parse_panels53, append_panels54

    panels = parse_panels53(data, model.bone_count) if model.version == 53 else []
    embedded = embedded_companions(data)
    if embedded.get('physics') and not (allow_physics_omission or detach_physics):
        raise GeometryError('Embedded physics needs a physics converter or explicit omission')
    if (model.local_animations or model.local_sequences) and not allow_animation_omission:
        raise GeometryError('Model animations require separate animation conversion or explicit omission')
    if material_guids is None:
        from .identity import material_guid

        # Material search directories remain separate in the output. Resolve the
        # common single-directory source case; ambiguous sets need caller mapping.
        if model.version in (48, 49, 52) and len([p for p in model.material_dirs if p]) > 1:
            raise GeometryError('Multiple Source material directories require explicit material GUID mapping')
        selected = []
        for material in model.materials:
            folder = next((p for p in model.material_dirs if p), '') if model.version in (48, 49, 52) else ''
            selected.append((folder.rstrip('/\\') + '/' + material.lstrip('/\\')) if folder else material)
        material_guids = [material_guid(p) for p in selected]
        if material_names is None:
            material_names = selected
    vtx = vtx if vtx is not None else embedded.get('vtx')
    vvd = vvd if vvd is not None else embedded.get('vvd')
    vvc = vvc if vvc is not None else embedded.get('vvc')
    if vtx is None or vvd is None:
        raise GeometryError('Model conversion requires VTX and VVD geometry companions')
    from .concurrency import resolve_execution

    geometry_admission = resolve_execution(1, 'serial', 1, len(data) + len(vtx) + len(vvd) + len(vvc or b''))
    vertices = parse_vvd(
        vvd, model.checksum, vvc, colors=bool(model.flags & 0x1000000), uv2=bool(model.flags & 0x2000000)
    )
    topology = parse_vtx(vtx, model.checksum, source_version=model.version)
    # Geometry can be built independently of material replacement names. Resolve
    # those names below before emitting any output; unrepresentable changes fail.
    lods = build_geometry(model, vertices, replace(topology, material_replacements=[]))
    source_material_count = len(model.materials)
    model, lods, added_materials, material_lod_report = remesh_lod_materials(
        model, lods, topology.material_replacements
    )
    replacement_additions = []
    if added_materials:
        from .identity import material_guid

        material_guids = list(material_guids)
        effective_names = (
            list(material_names) if material_names is not None else list(model.materials[:source_material_count])
        )
        effective_types = (
            list(material_types)
            if material_types is not None
            else [1 if model.flags & 0x10 else 4] * source_material_count
        )
        for material, source_id in added_materials:
            # VTX stores the replacement material identity, independently of
            # the MDL search-directory table; retain that exact identity.
            source_identity, resolved = _replacement_target(material, model, replacement_material_map)
            material_guids.append(material_guid(resolved))
            effective_names.append(resolved)
            effective_types.append(effective_types[source_id])
            replacement_additions.append(
                {
                    'source_material_index': source_id,
                    'source_replacement_identity': source_identity,
                    'source_replacement_name': material,
                    'effective_target_name': resolved,
                    'target_material_index': len(effective_names) - 1,
                }
            )
        material_names, material_types = effective_names, effective_types
    collision = None
    pertri = None
    combined_collision = False
    seed_source = data
    if collision_mapping is not None:
        if not isinstance(collision_mapping, dict):
            raise GeometryError('Collision mapping must be an explicit JSON object')
        if model.version not in (52, 53):
            raise GeometryError('Explicit model collision conversion requires Source52 or Source53')
        from .collision import parse_source53_collision

        collision = parse_source53_collision(data, position_tolerance=collision_mapping.get('position_tolerance', 0.0))
        if (
            collision_mapping.get('profile') == 'source53-collision-to-s3'
            and collision_mapping.get('semantics') == 'target-native-query'
        ):
            from .collision_bvh2 import parse_source_bvh2, decode_source_bvh2

            pertri = decode_source_bvh2(parse_source_bvh2(data))
            if pertri.present and not pertri.triangles:
                raise GeometryError(
                    'Empty active BVH2 geometry requires a separately verified native empty-query category'
                )
            if not collision.sections and not pertri.present:
                raise GeometryError('Collision mapping was supplied to a source without referenced collision geometry')
            combined_collision = True
        elif (
            collision_mapping.get('profile') == 'stock-type8-convex'
            and collision_mapping.get('semantics') == 'convex-volumes'
        ):
            if not collision.sections:
                raise GeometryError('Collision mapping was supplied to a source without referenced convex collision')
        else:
            raise GeometryError(
                'Model conversion requires explicit convex-volumes or target-native-query collision policy'
            )
        # Only remove the old references in the temporary seed. The parsed
        # complete collision IR is bound below before any result is returned.
        # Legacy convex-only policy keeps the separate per-triangle guard.
        # Complete IR is decoded first, and mandatory binding below must
        # succeed before returning any output. Original input is untouched.
        from .collision import clear_collision_references, source_tree_fields

        seed_source = clear_collision_references(data)
        if not combined_collision and (fields := source_tree_fields(data)) is not None:
            seed_source[fields : fields + 16] = data[fields : fields + 16]
    elif model.version in (52, 53):
        from .collision_bvh2 import without_unreachable_tree

        seed_source = without_unreachable_tree(data)
    collision_omitted = False
    if allow_physics_omission and collision_mapping is None and model.version in (52, 53):
        from .collision import omit_source_collision, source_tree_fields

        fields = source_tree_fields(data)
        collision_omitted = (fields is not None and any(unpack(data, '3i', fields + 4))) or (
            model.version == 53 and any(unpack(data, '2i', 460))
        )
        seed_source = omit_source_collision(seed_source)
    out = seed_model54(seed_source, model.version, name=name)
    if isinstance(out, tuple):
        out = out[0]
    # Source's FLEXES_CONVERTED bit shares its numeric value with the target's
    # extra-weight encoding bit. This route emits the three-influence layout.
    struct.pack_into('<I', out, 156, unpack(out, 'I', 156)[0] & ~0x4000)
    append_model_sections(out, model, material_guids, material_types, material_names)
    append_panels54(out, panels)
    append_reference_sequence(out, model.bone_count)
    density_report = {}
    # The shaders of a skinned model read packed positions, whatever version the model came from. draw_check compares them.
    # Skinned is what is not static, as for its materials: a skinned model can have 1 bone.
    packed_positions = not model.flags & 0x10 and normal_tangent_profile != "float32"
    vg = encode_vg(
        lods,
        model.bone_count,
        native_skin=True,
        packed_positions=packed_positions,
        density_report=density_report,
        normal_tangent_profile=normal_tangent_profile,
    )
    if model.flags & 0x10:
        vg += bytes(-len(vg) % 4096)
    from .geometry_validation import validate_vg

    vg_validation = validate_vg(
        vg,
        model.bone_count,
        resident_padding=bool(model.flags & 0x10),
        native_skin=True,
        packed_positions=packed_positions,
        normal_tangent_profile=normal_tangent_profile,
    )
    frame_preservation = None
    if normal_tangent_profile == 'float32':
        import hashlib
        from .geometry import matching_face_normals

        source_frame = hashlib.sha256()
        substitutions = 0
        for lod in lods:
            for mesh in lod.meshes:
                repairs = matching_face_normals(mesh.vertices, mesh.indices) if model.bone_count == 1 else {}
                substitutions += len(repairs)
                for i, vertex in enumerate(mesh.vertices):
                    source_frame.update(struct.pack('<3f4f', *repairs.get(i, vertex.normal), *vertex.tangent))
        source_frame_hash = source_frame.hexdigest()
        if source_frame_hash != vg_validation['float_frame_sha256']:
            raise GeometryError('Independent float normal/tangent preservation hash disagrees with source')
        frame_preservation = {
            'source_emitted_frame_sha256': source_frame_hash,
            'decoded_target_frame_sha256': vg_validation['float_frame_sha256'],
            'zero_normal_vertices': vg_validation['zero_normal_vertices'],
            'source_float32_fields_preserved': substitutions == 0,
            'normal_substitutions': substitutions,
            'runtime_gpu_parity_verified': False,
        }
    report = {
        'source_version': model.version,
        'target': 'RMDL54-v10/VG1',
        'lods': len(lods),
        'meshes': len(lods[0].meshes),
        'vertices_per_lod': [sum(len(m.vertices) for m in lod.meshes) for lod in lods],
        'indices_per_lod': [sum(len(m.indices) for m in lod.meshes) for lod in lods],
        'position_encoding': 's3-packed-21-21-22' if packed_positions else 'float32',
        'normal_tangent_encoding': (
            'native float32 normal3+tangent4' if normal_tangent_profile == 'float32' else 'native quantized 32-bit'
        ),
        'normal_tangent_profile': normal_tangent_profile,
        'normal_tangent_preservation': frame_preservation,
        'weight_encoding': 'native 15-bit GPU extra-weight indirection + original float legacy table',
        'native_gpu_skin': True,
        'materials': names if (names := material_names) is not None else model.materials,
        'physics_omitted': bool(embedded.get('physics')),
        'source_animation_descriptors_omitted': model.local_animations,
        'source_sequence_descriptors_omitted': model.local_sequences,
        'static_resident_padding': bool(model.flags & 0x10),
        'texture_streaming_metadata': density_report,
        'warnings': [
            'Texture-streaming density uses an original conservative UV0 area-gradient estimate across LODs; native compiler bit identity and runtime mip residency are not verified.'
        ],
    }
    report['ui_panels'] = len(panels)
    report['resolved_lod_material_replacements'] = len(added_materials)
    report['lod_material_mapping'] = material_lod_report
    report['lod_material_mapping']['source_replacements'] = [
        {'lod': level, 'source_material_index': identity, 'source_replacement_identity': replacement}
        for level, entries in enumerate(topology.material_replacements)
        for identity, replacement in entries
    ]
    report['lod_material_mapping']['material_additions'] = replacement_additions
    report['lod_material_mapping']['effective_target_materials'] = (
        list(material_names) if material_names is not None else list(model.materials)
    )
    report['geometry_resource_admission'] = geometry_admission
    report['geometry_validation'] = vg_validation
    report['embedded_collision_omitted'] = collision_omitted
    if collision_omitted:
        report['warnings'].append(
            'Embedded collision omitted by explicit physics omission. Provide a surface catalog to translate collision.'
        )
    if collision is not None:
        from .bvh import bind_source_collision, bind_model_collision

        if combined_collision:
            out, collision_report = bind_model_collision(out, collision, pertri, mapping=collision_mapping)
        else:
            out, collision_report = bind_source_collision(out, collision, mapping=collision_mapping)
        report['collision_conversion'] = collision_report
        if collision_report.get('warnings'):
            report['warnings'].extend(collision_report['warnings'])
    return bytes(out), vg, report


def bind_default_sequence(model, payload):
    """Restore source sequence zero as the studio model's native initial pose.

    Geometry-only output seeds a rest reference for standalone validity. A full
    animation bundle must replace that seed with the converted source default;
    native dynamic props begin at model sequence zero before any script plays.
    RSEQ internal references are relative and remain valid when embedded.
    """
    out = bytearray(model)
    _align(out)
    struct.pack_into('<2i', out, 192, 1, len(out))
    out.extend(payload)
    _align(out)
    struct.pack_into('<i', out, 80, len(out))
    return bytes(out)


def append_reference_sequence(out, bone_count):
    """Add a native rest-pose sequence using the project's original RSEQ writer."""
    from .animations import Sequence, Animation, write_rseq

    scalars = {16: -1, 68: 1, 72: 1, 76: -1, 80: -1, 104: 0.2, 108: 0.2}
    # Sequence bounding box fields mirror model movement hull bounds.
    for offset, value in zip(range(32, 56, 4), unpack(out, '6f', 108)):
        scalars[offset] = value
    flags_size = (((bone_count + 1) // 2) + 1) & ~1
    payload = write_rseq(
        Sequence(
            'ref',
            scalars=scalars,
            weights=[1.0] * bone_count,
            animations=[Animation('@ref', 30.0, 0x20000, 1, [bytes(flags_size)])],
            blends=[0],
        )
    )
    _align(out)
    struct.pack_into('<2i', out, 192, 1, len(out))
    out.extend(payload)
    _align(out)
    struct.pack_into('<i', out, 80, len(out))


def convert_rmdl8(data, *, vtx, vvd, vvc=None, vvw=None):
    """Explicit Apex RMDL54 subversion8 -> S3 geometry profile.

    The admitted model metadata layout is unchanged between these profiles.
    Preserve every RMDL byte, including animations and unknown admitted metadata,
    and independently rebuild its external geometry as VG1. This function never
    infers a profile from the ambiguous v54 file-version field.
    """
    if len(data) < 548:
        raise GeometryError('Apex8 model is shorter than the admitted 548-byte header')
    if unpack(data, 'i', 4)[0] != 54:
        raise GeometryError('Explicit Apex8 input requires IDST version54')
    if vtx is None or vvd is None:
        raise GeometryError('Explicit Apex8 conversion requires external VTX and VVD')
    from .concurrency import resolve_execution

    resolve_execution(1, 'serial', 1, len(data) + len(vtx) + len(vvd) + len(vvc or b'') + len(vvw or b''))
    model = parse_model(data, source_profile='apex8')
    packed = bool(model.flags & 0x4000)
    vertices = parse_vvd(
        vvd,
        model.checksum,
        vvc,
        colors=bool(model.flags & 0x1000000),
        uv2=bool(model.flags & 0x2000000),
        packed_weights=packed,
        vvw=vvw,
    )
    topology = parse_vtx(vtx, model.checksum, source_version=54)
    # Metadata stays byte-identical, so incompatible material overrides cannot
    # be solved by rewriting the RMDL's material or skin tables in this route.
    lods = build_geometry(model, vertices, topology)
    density_report = {}
    vg = encode_vg(lods, model.bone_count, extended_weights=packed, density_report=density_report)
    if model.flags & 0x10:
        vg += bytes(-len(vg) % 4096)
    from .geometry_validation import validate_vg

    vg_validation = validate_vg(
        vg, model.bone_count, resident_padding=bool(model.flags & 0x10), extended_weights=packed
    )
    return (
        bytes(data),
        vg,
        {
            'source_profile': 'apex8',
            'source_version': 54,
            'target': 'RMDL54-v10/VG1',
            'model_preserved_byte_for_byte': True,
            'source_animation_descriptors_omitted': 0,
            'geometry_validation': vg_validation,
            'source_sequence_descriptors_omitted': 0,
            'physics_omitted': False,
            'lods': len(lods),
            'meshes': len(lods[0].meshes),
            'vertices_per_lod': [sum(len(m.vertices) for m in lod.meshes) for lod in lods],
            'indices_per_lod': [sum(len(m.indices) for m in lod.meshes) for lod in lods],
            'maximum_influences': max((len(v.bones) for v in vertices.vertices), default=0),
            'weight_encoding': 'native packed extended' if packed else 'native quantized 3-influence',
            'position_encoding': 'float32',
            'normal_tangent_encoding': 'native quantized 32-bit',
            'materials': model.materials,
            'static_resident_padding': bool(model.flags & 0x10),
            'preserved_ui_panels': unpack(data, 'i', 300)[0],
            'texture_streaming_metadata': density_report,
            'warnings': [
                'Texture-streaming density uses an original conservative UV0 area-gradient estimate across LODs; native compiler bit identity and runtime mip residency are not verified.'
            ],
        },
    )
