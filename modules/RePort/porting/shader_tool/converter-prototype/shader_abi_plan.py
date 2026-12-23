"""Original guarded ABI-map planning inside the existing shader tool.

Plans are evidence for a recipe, not rewritten bytecode or runtime admission.
Unknown semantics, ambiguous names, dynamic operands and split vector loads are
retained as blockers rather than assigned approximate replacements.
"""

import re
from pathlib import Path

from shader_abi import inspect_shader_abi
from convert_reflection import inspect
from disassemble_material_shaders import disassemble


def canonical(name):
    value = name.casefold()
    if value.startswith('c_'):
        value = value[2:]
    return value.replace('_', '')


def scalar_lanes(shape, prefix, at, work):
    """Expand reflected32-bit cbuffer types using HLSL array/matrix packing."""
    work[0] += 1
    if work[0] > 65536:
        raise ValueError('ABI scalar expansion exceeds bounded work.')
    elements = shape['elements']
    if elements:
        if elements > 4096:
            raise ValueError('ABI array exceeds 4096 elements.')
        single = dict(shape, elements=0)
        _, extent = scalar_lanes(single, prefix, 0, work)
        stride = (extent + 15) // 16 * 16
        values = []
        for i in range(elements):
            lanes, _ = scalar_lanes(single, f'{prefix}[{i}]', at + i * stride, work)
            values.extend(lanes)
        return values, stride * (elements - 1) + extent
    if shape['members']:
        values, extent = [], 0
        for member in shape['members']:
            lanes, size = scalar_lanes(
                member['type'], prefix + '.' + canonical(member['name']), at + member['offset'], work
            )
            values.extend(lanes)
            extent = max(extent, member['offset'] + size)
        return values, (extent + 15) // 16 * 16
    kind, rows, columns, layout = shape['scalar_type'], shape['rows'], shape['columns'], shape['shape']
    if kind not in (1, 2, 3, 19) or not 1 <= rows <= 4 or not 1 <= columns <= 4:
        raise ValueError('Only declared32-bit scalar/vector/matrix types are admitted.')
    if layout in (0, 1) and rows == 1:
        return [(f'{prefix}.{i}', at + i * 4, kind) for i in range(columns)], columns * 4
    if layout in (2, 3):
        values = []
        for row in range(rows):
            for col in range(columns):
                offset = row * 16 + col * 4 if layout == 2 else col * 16 + row * 4
                values.append((f'{prefix}.r{row}c{col}', at + offset, kind))
        return values, (rows if layout == 2 else columns) * 16
    raise ValueError('Unrecognized reflected constant type packing.')


def field_lanes(buffer, used_only=False):
    lanes, names, addresses, errors = [], set(), set(), []
    for field in buffer['fields']:
        if used_only and not field['used']:
            continue
        try:
            values, _ = scalar_lanes(field['type'], canonical(field['name']), field['offset'], [0])
            for name, offset, kind in values:
                if offset < field['offset'] or offset + 4 > field['offset'] + field['bytes']:
                    raise ValueError('Expanded scalar escapes its declared reflected field.')
                if name in names or offset in addresses:
                    raise ValueError('Ambiguous canonical field name or overlapping scalar lane.')
                names.add(name)
                addresses.add(offset)
                lanes.append((name, offset, kind))
        except ValueError as error:
            errors.append(dict(field=field['name'], reason=str(error)))
    return lanes, errors


def unique_names(rows):
    result = {}
    for row in rows:
        result.setdefault(canonical(row['name']), []).append(row)
    return result


def signature_key(row):
    return (
        row['semantic'].casefold(),
        row['index'],
        row['system_value'],
        row['component_type'],
        row['register'],
        row['mask'],
    )


def plan_variant(source, target, target_vertex, code, aliases, preserve_material):
    blockers, resource_map, lane_map = [], [], []
    resources = unique_names(target['resources'])
    for row in source['resources']:
        if row['kind'] == 0:
            continue
        name = canonical(aliases.get('resources', {}).get(row['name'], row['name']))
        found = resources.get(name, [])
        if len(found) != 1:
            blockers.append(dict(kind='resource_unmapped_or_ambiguous', name=row['name']))
            continue
        other = found[0]
        if any(row[k] != other[k] for k in ('kind', 'return_type', 'dimension', 'samples', 'count')):
            blockers.append(dict(kind='resource_type_or_array_changed', name=row['name']))
            continue
        resource_map.append(
            dict(name=row['name'], kind=row['kind'], source=row['first'], target=other['first'], count=row['count'])
        )

    buffers = unique_names(target['constant_buffers'])
    mapped_addresses = {}
    for buffer in source['constant_buffers']:
        # Structured-buffer element reflection is not an engine cbuffer.
        if not buffer['registers']:
            found = buffers.get(canonical(buffer['name']), [])
            if len(found) != 1 or buffer['bytes'] != found[0]['bytes'] or buffer['fields'] != found[0]['fields']:
                blockers.append(
                    dict(
                        kind='structured_element_abi_changed',
                        name=buffer['name'],
                        source_bytes=buffer['bytes'],
                        target_bytes=found[0]['bytes'] if len(found) == 1 else None,
                    )
                )
            continue
        if len(buffer['registers']) != 1 or buffer['registers'][0]['count'] != 1:
            blockers.append(dict(kind='cbuffer_register_array_unhandled', name=buffer['name']))
            continue
        register = buffer['registers'][0]['first']
        values, errors = field_lanes(buffer, True)
        blockers.extend(dict(kind='source_field_layout', buffer=buffer['name'], **e) for e in errors)
        if register == 0 and preserve_material:
            for name, offset, kind in values:
                mapped_addresses[(register, offset)] = (register, offset)
                lane_map.append(
                    dict(
                        buffer=buffer['name'],
                        field=name,
                        scalar_type=kind,
                        source_register=register,
                        source_offset=offset,
                        target_register=register,
                        target_offset=offset,
                        preserved_material=True,
                    )
                )
            continue
        name = canonical(aliases.get('buffers', {}).get(buffer['name'], buffer['name']))
        found = buffers.get(name, [])
        if len(found) != 1 or len(found[0]['registers']) != 1 or found[0]['registers'][0]['count'] != 1:
            blockers.append(dict(kind='cbuffer_unmapped_or_ambiguous', name=buffer['name']))
            continue
        other = found[0]
        other_register = other['registers'][0]['first']
        target_values, errors = field_lanes(other)
        blockers.extend(dict(kind='target_field_layout', buffer=other['name'], **e) for e in errors)
        fields = {}
        for field, offset, kind in target_values:
            fields.setdefault(field, []).append((offset, kind))
        for field, offset, kind in values:
            translated = canonical(aliases.get('fields', {}).get(buffer['name'] + '.' + field, field))
            matches = fields.get(translated, [])
            if len(matches) != 1 or matches[0][1] != kind:
                blockers.append(dict(kind='used_scalar_unmapped_or_type_changed', buffer=buffer['name'], field=field))
                continue
            to, _ = matches[0]
            mapped_addresses[(register, offset)] = (other_register, to)
            lane_map.append(
                dict(
                    buffer=buffer['name'],
                    field=field,
                    scalar_type=kind,
                    source_register=register,
                    source_offset=offset,
                    target_register=other_register,
                    target_offset=to,
                )
            )

    source_outputs = {signature_key(x) for x in source['outputs']}
    target_outputs = {signature_key(x) for x in target['outputs']}
    if source_outputs != target_outputs:
        blockers.append(
            dict(kind='pixel_output_mrt_contract_changed', source=source['outputs'], target=target['outputs'])
        )
    vertex_outputs = {signature_key(x) for x in target_vertex['outputs']}
    missing = [x for x in source['inputs'] if signature_key(x) not in vertex_outputs]
    if missing:
        blockers.append(dict(kind='target_vertex_does_not_supply_pixel_inputs', inputs=missing))

    loads = []
    for line in disassemble(code).splitlines():
        if not line.strip() or line.lstrip().startswith(('//', 'dcl_')):
            continue
        for match in re.finditer(r'\bcb(\d+)\[([^\]]+)\](?:\.([xyzw]{1,4}))?', line):
            register, index, swizzle = int(match[1]), match[2], match[3] or 'xyzw'
            if not index.isdecimal():
                blockers.append(dict(kind='dynamic_cbuffer_operand_requires_affine_recipe', operand=match[0]))
                continue
            addresses = [(register, int(index) * 16 + 'xyzw'.index(c) * 4) for c in swizzle]
            mapped = [mapped_addresses.get(x) for x in addresses]
            if any(x is None for x in mapped):
                blockers.append(dict(kind='instruction_reads_unmapped_lane', operand=match[0]))
                continue
            vector = {(r, at // 16) for r, at in mapped}
            if len(vector) != 1:
                blockers.append(dict(kind='vector_load_needs_temporary_assembly', operand=match[0], mapped=mapped))
                continue
            loads.append(
                dict(
                    source=match[0],
                    target_register=mapped[0][0],
                    target_vector=mapped[0][1] // 16,
                    target_swizzle=''.join('xyzw'[(at % 16) // 4] for _, at in mapped),
                )
            )
    # Retain exact unique diagnostics without flooding one row per repeated load.
    unique = {repr(x): x for x in blockers}
    return dict(
        resource_map=resource_map,
        scalar_lane_map=lane_map,
        operand_load_map=loads,
        blockers=list(unique.values()),
        mapping_complete=not unique,
    )


def plan_shader_abi(source_path, target_path, *, permutation_map=None, aliases=None, preserve_material_buffer=True):
    source_path, target_path = Path(source_path), Path(target_path)
    source = inspect_shader_abi(source_path)
    target = inspect_shader_abi(target_path)
    source_layout, target_layout = inspect(source_path), inspect(target_path)
    source_data = source_path.read_bytes()

    def stage(report, name):
        matches = [x for x in report['stages'] if x['stage'] == name]
        if len(matches) != 1:
            raise ValueError('ABI plan requires one declared pixel and vertex stage.')
        return matches[0]

    def resolved(rows, index):
        seen = set()
        while index not in seen and 0 <= index < len(rows):
            seen.add(index)
            row = rows[index]
            if row['kind'] == 'standard':
                return row['abi']
            if row['kind'] != 'reference':
                break
            index = row['reference']
        raise ValueError('Requested ABI permutation is empty or cyclic.')

    ps, target_ps, target_vs = stage(source, 'pixel'), stage(target, 'pixel'), stage(target, 'vertex')
    source_records = stage(source_layout, 'pixel')
    source_slots = source_records['entries']
    target_records = stage(target_layout, 'pixel')
    target_vertex = resolved(target_vs['variants'], 0)
    declared = permutation_map or {}
    variants = []
    for row in ps['variants']:
        if row['kind'] != 'standard':
            continue
        index = row['index']
        chosen = declared.get(str(index))
        if chosen is None and source_records['features_hex'] == target_records['features_hex']:
            matches = [
                x['index']
                for x in target_records['entries']
                if x['kind'] == 'standard' and x['input_flags'] == source_slots[index]['input_flags']
            ]
            if len(matches) == 1:
                chosen = matches[0]
        if chosen is None:
            variants.append(
                dict(
                    source_index=index,
                    mapping_complete=False,
                    blockers=[dict(kind='target_permutation_requires_explicit_mapping')],
                )
            )
            continue
        if type(chosen) is not int:
            raise ValueError('Declared target pixel permutation must be an integer.')
        entry = source_slots[index]
        start, end = entry['file_offset'], entry['file_offset'] + entry['bytes']
        if not 0 <= start <= end <= len(source_data):
            raise ValueError('Source pixel permutation bytecode lies outside the shader file.')
        code = source_data[start:end]
        planned = plan_variant(
            row['abi'],
            resolved(target_ps['variants'], chosen),
            target_vertex,
            code,
            aliases or {},
            preserve_material_buffer,
        )
        variants.append(dict(source_index=index, target_index=chosen, **planned))
    return dict(
        schema='resource-shader-abi-plan-v1',
        source_sha256=source['source_sha256'],
        target_sha256=target['source_sha256'],
        variants=variants,
        mapping_complete=bool(variants) and all(x['mapping_complete'] for x in variants),
        execution_ready=False,
        target_compatible=False,
        execution_blocker=(
            'Existing HLSL recipe backend requires a proved lowering recipe; this ABI plan does not rewrite or execute '
            'native shader operands.'
        ),
    )
