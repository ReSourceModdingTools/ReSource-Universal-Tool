"""Schema conversion of classic retail v30 data into classic S3 v39 data.

Widget offsets remain unchanged for the retail callback. New target-only
constants live after the source instance, outside all source-owned fields.
"""

from copy import deepcopy
from dataclasses import replace
import json
from pathlib import Path
import struct

from rui_native_layout import job_stream, transform_groups, encode_transform_program, describe_layout
from rui_pack import Section, _sections
from rui_unpack import write_native_project
from rui_argument_hash import convert_argument_tables, argument_hash
from rui_image_layer import asset_path_guid

# Semantic opcode permutation between the two native interpreters. Operand
# widths are equal, so all callback transform-end byte offsets remain valid.
TRANSFORM_V30_TO_V39 = (0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 7)


def convert_layout(control, output, private_name, *, target_arguments=None, target_style_arguments=None, faces=None):
    """Produce a relocation-complete v39 editor project from one v30 project.

    faces {font face of the source game: its place in the target game}, see rui_fonts.face_slots.
    """
    control = Path(control).resolve(strict=True)
    original = json.loads(control.read_text(encoding='utf-8-sig'))
    if original.get('native_version') != 30:
        raise ValueError('Expected a retail classic-v30 project.')
    if not private_name.isascii() or not private_name.replace('_', '').isalnum():
        raise ValueError('Converted callback name must be an ASCII identifier.')
    sections = _sections(original, control.parent)
    old_sections = dict(sections)
    header = bytearray(sections['header'].data)
    instance_size = struct.unpack_from('<H', header, 68)[0]
    defaults_size = struct.unpack_from('<H', header, 70)[0]
    constant_base = (instance_size + 3) & ~3
    zero, one = constant_base, constant_base + 4
    if one + 4 > 65535:
        raise ValueError('Source instance has no room for target style constants.')
    style_count = struct.unpack_from('<H', header, 72)[0]
    source_styles = sections['styles'].data if 'styles' in sections else b''
    defaults = bytearray(
        sections['defaults'].data[:defaults_size].ljust(constant_base, b'\0') + struct.pack('<2f', 0, 1)
    )
    font_slots = {}
    for index in range(style_count):
        (kind,) = struct.unpack_from('<H', source_styles, index * 52)
        if kind == 0:
            (face,) = struct.unpack_from('<H', source_styles, index * 52 + 30)
            if face not in font_slots:
                font_slots[face] = len(defaults)
                defaults.extend(struct.pack('<H', (faces or {}).get(face, face)))
    added_arguments = []
    names = bytearray(sections['argument_names'].data if 'argument_names' in sections else b'')
    for name, (kind, payload) in (target_arguments or {}).items():
        if kind not in (5, 6) or len(payload) != (4 if kind == 5 else 8):
            raise ValueError('Target compatibility arguments support Float and Float2.')
        defaults.extend(bytes(-len(defaults) % 4))
        at = len(defaults)
        defaults.extend(payload)
        name_at = len(names)
        names.extend(name.encode('ascii') + b'\0')
        added_arguments.append((name, kind, at, name_at))
    if 'argument_names' in sections:
        sections['argument_names'] = replace(sections['argument_names'], data=bytes(names))
    elif added_arguments:
        raise ValueError('Adding compatibility arguments requires a source argument table.')
    defaults.extend(bytes(-len(defaults) % 4))
    if len(defaults) > 65535:
        raise ValueError('Converted font selectors exceed the native instance limit.')
    # Literal strings after the copied default bytes remain asset-owned storage.
    # Move that tail after the new copied block, and rebase pointers into it.
    source_literal_tail = sections['defaults'].data[defaults_size:]
    copied_default_size = len(defaults)
    sections['defaults'] = replace(sections['defaults'], data=bytes(defaults) + source_literal_tail)
    struct.pack_into('<2H', header, 68, len(defaults), len(defaults))
    argument_offsets = {name: at for name, kind, at, name_at in added_arguments}
    style_argument_words = {'blend': 17, 'premul': 18}
    styles = []
    for index in range(style_count):
        words = list(struct.unpack_from('<26H', source_styles, index * 52))
        # Retail words 13 and 14 are blend and premultiply,
        # which S3 reads at words 17 and 18. The retail text shader
        # reads neither, S3's applies both, so text takes the neutral values.
        blend, premul = (one, zero) if words[0] == 0 else words[13:15]
        # S3 adds tint, hue, saturation, brightness and, at the end, character
        # spacing. Each needs a selector to its neutral value, not to byte 0.
        target = words[:13] + [one] * 4 + [blend, premul, zero, one, zero] + words[15:] + [zero]
        if words[0] == 0:
            # Retail embeds a font-face ID directly. S3 reads that ID through
            # a selector into widget data, like its other style properties.
            target[22] = font_slots[words[15]]
        # Match the target renderer's blend contract through an explicit input,
        # independently of source-owned callback data and image payload bytes.
        for field, argument in (target_style_arguments or {}).get(index, {}).items():
            if field not in style_argument_words or argument not in argument_offsets:
                raise ValueError('Style compatibility override needs an authored Float argument.')
            target[style_argument_words[field]] = argument_offsets[argument]
        styles.append(target)
    if 'styles' in sections:
        sections['styles'] = replace(sections['styles'], data=b''.join(struct.pack('<34H', *s) for s in styles))

    count = struct.unpack_from('<H', header, 76)[0]
    source_jobs = job_stream(sections['render_jobs'].data if 'render_jobs' in sections else b'', count, retail=True)
    if not source_jobs['valid']:
        raise ValueError(str(source_jobs['errors']))
    jobs = bytearray()
    offsets = []
    for source in source_jobs['jobs']:
        words = source['words']
        offsets.append((source['offset'], len(jobs)))
        if source['type'] == 0:
            target = words[:2] + [0] + words[2:6] + [zero] + words[6:]
        elif source['type'] == 1:
            # Native S3 loadout_button_large supplies a zero-valued instance
            # selector at this added word; it is not a literal rendering mode.
            target = words[:2] + [0] + words[2:19] + [zero] + words[19:]
        elif source['type'] == 2:
            target = words[:2] + [0] + words[2:]
        else:
            raise ValueError('Unknown retail render-job family.')
        jobs.extend(struct.pack('<' + str(len(target)) + 'H', *target))
    if 'render_jobs' in sections:
        sections['render_jobs'] = replace(sections['render_jobs'], data=bytes(jobs))
    offsets.append((source_jobs['bytes_consumed'], len(jobs)))

    if 'transform_bytes' in sections:
        groups, tail = transform_groups(sections['transform_bytes'].data, retail=True)
        if tail is not None:
            raise ValueError(f'Undecoded retail transform data at byte {tail}.')
        for group in groups:
            group['opcode'] = TRANSFORM_V30_TO_V39[group['opcode']]
        transformed = encode_transform_program(groups)
        if len(transformed) != len(sections['transform_bytes'].data):
            raise ValueError('Transform byte boundaries changed unexpectedly.')
        sections['transform_bytes'] = replace(sections['transform_bytes'], data=transformed)
    sections['name'] = replace(sections['name'], data=private_name.encode() + b'\0')

    slot_count, cluster_count = struct.unpack_from('<H', header, 64)[0], struct.unpack_from('<H', header, 78)[0]
    converted_slots, hash_changes = b'', []
    if slot_count:
        converted_slots, converted_clusters, hash_changes = convert_argument_tables(
            sections['argument_slots'].data[: slot_count * 8],
            sections['cluster'].data,
            sections['argument_names'].data if 'argument_names' in sections else b'',
            cluster_count,
            extra_arguments=added_arguments,
        )
        sections['argument_slots'] = replace(sections['argument_slots'], data=converted_slots)
        sections['cluster'] = replace(sections['cluster'], data=converted_clusters)
        struct.pack_into('<H', header, 64, len(converted_slots) // 8)
    sections['header'] = replace(sections['header'], data=bytes(header))
    locations = {}
    page_ends = {}
    for key, section in sorted(sections.items(), key=lambda pair: (pair[1].page, pair[1].offset)):
        # Native project sections partition their page without implicit gaps.
        # The packer aligns pages; field selectors remain relative to widget data.
        start = page_ends.get(section.page, 0)
        locations[key] = (section.page, start)
        page_ends[section.page] = start + len(section.data)

    def translate(page, offset, width):
        for key, section in old_sections.items():
            local = offset - section.offset
            if page == section.page and 0 <= local <= len(section.data) - width:
                if key == 'defaults' and local >= defaults_size:
                    local = copied_default_size + local - defaults_size
                if key == 'name' and local:
                    raise ValueError('An internal pointer references the middle of the widget name.')
                if local + width > len(sections[key].data):
                    raise ValueError('An internal pointer exceeds a converted section.')
                new_page, start = locations[key]
                return key, new_page, start + local, local
        raise ValueError('Relocation escapes the extracted widget sections.')

    relocations = []
    blocks = {key: bytearray(section.data) for key, section in sections.items()}
    for row in original['relocations']:
        key, page, at, local = translate(row['source_page'], row['source_offset'], 8)
        _, target_page, target_at, _ = translate(row['target_page'], row['target_offset'], 1)
        struct.pack_into('<II', blocks[key], local, target_page, target_at)
        relocations.append(dict(source_page=page, source_offset=at, target_page=target_page, target_offset=target_at))

    report = deepcopy(original)
    report.update(
        name=private_name,
        native_version=39,
        package_version=8,
        project_format='classic-rui-v39',
        source_flags=1,
        relocations=relocations,
    )
    target_guid = asset_path_guid('ui/' + private_name + '.rpak')
    report['guid'] = f'0x{target_guid:016X}'
    report['header_location'] = dict(zip(('page', 'offset'), locations['header']))
    report['section_locations'] = {
        key: dict(zip(('page', 'offset'), value)) for key, value in locations.items() if key != 'header'
    }
    for descriptor in report['native_package']['page_descriptors'].values():
        descriptor['segment_flags'] &= ~128  # Retain retail development strings as ordinary S3 data.
    asset_entry = bytearray.fromhex(report['native_package']['asset_entry_hex'])
    asset_entry[72] = 39
    struct.pack_into('<Q', asset_entry, 0, target_guid)
    struct.pack_into('<II', asset_entry, 16, *locations['header'])
    report['native_package']['asset_entry_hex'] = asset_entry.hex()
    report['layout']['style_words'] = styles
    target_jobs = job_stream(bytes(jobs), count)
    if not target_jobs['valid']:
        raise ValueError(str(target_jobs['errors']))
    report['render_jobs'] = target_jobs
    report['layout']['job_records'] = [
        bytes(jobs)[r['offset'] : r['offset'] + r['size']].hex() for r in target_jobs['jobs']
    ]
    report['counts']['instance_bytes'] = len(defaults)
    report['counts']['defaults_bytes'] = len(defaults)
    report['counts']['arguments'] = len(converted_slots) // 8
    report['argument_descriptors'] = [
        dict(slot=i, kind=kind, flags=flags, offset=offset, name_offset=name_at, hash=f'{fingerprint:04x}')
        for i, (kind, flags, offset, name_at, fingerprint) in enumerate(struct.iter_unpack('<BBHHH', converted_slots))
    ]
    report.pop('preview_bindings', None)
    report.pop('preview_binding_error', None)
    # All source instance selectors and curve payloads remain unchanged. The
    # bridge translates utility slots and text-job byte offsets at runtime.
    report['retail_conversion'] = dict(
        source_name=original['name'],
        source_guid=original['guid'],
        source_instance_bytes=instance_size,
        job_offsets=offsets,
        zero_offset=zero,
        one_offset=one,
        source_layout_preserved=True,
        argument_hash_changes=hash_changes,
    )
    final_blocks = {key: bytes(value) for key, value in blocks.items()}
    describe_layout(final_blocks, report)
    return write_native_project(Path(output), final_blocks, report)
