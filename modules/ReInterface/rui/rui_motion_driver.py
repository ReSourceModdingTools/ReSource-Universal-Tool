"""Package the previously verified titleText-slot layout as a native Squirrel command input."""

import json
import re
import struct
from pathlib import Path

from rui_pack import recompile_project
from rui_unpack import write_native_project


def build_driver(work, owner):
    from rui_image_layer import asset_path_guid, compile_callback

    name = owner + '_control'
    guid = asset_path_guid(f'ui/{name}.rpak')
    # This is the original standalone text layout's verified cluster. The
    # controller callback suppresses the draw after forwarding the command.
    default_size, instance_size, input_offset = 88, 96, 40
    defaults = bytearray(default_size) + b'\0'
    struct.pack_into('<2fII', defaults, 0, 0.0, 1.0, 29, 0x4E6E6B28)
    struct.pack_into('<4f', defaults, 72, 0.5, 0.34, 34.0, 0.5)
    styles = [0] * 34
    styles[13:18] = [4, 4, 4, 4, 32]
    styles[20], styles[22], styles[27], styles[28] = 4, 8, 80, 4
    slots = bytearray(64)
    struct.pack_into('<BBHHH', slots, 8, 1, 0, input_offset, 0, 0x88AE)
    sections = {
        'header': bytearray(104),
        'name': name.encode() + b'\0',
        'defaults': defaults,
        'transform_bytes': struct.pack('<BB5H', 6, 1, 0, 72, 76, 84, 84),
        'styles': struct.pack('<34H', *styles),
        'render_jobs': struct.pack('<3H4B6H', 0, 3, 0, 0, 0, 0, 0, 88, 12, 0, 36, 0, 0),
        'cluster': struct.pack('<HHBB6H', 0, 8, 38, 0, 0, default_size, instance_size, 1, 0, 1),
        'argument_slots': slots,
    }
    header = sections['header']
    struct.pack_into('<4f', header, 24, 1920.0, 1080.0, 1 / 1920.0, 1 / 1080.0)
    struct.pack_into('<8H', header, 64, 8, 0, instance_size, default_size, 1, 4, 1, 1)

    locations, relocations = {}, []
    fields = {
        'name': 0,
        'defaults': 8,
        'transform_bytes': 16,
        'styles': 80,
        'render_jobs': 88,
        'cluster': 48,
        'argument_slots': 56,
    }
    cursor = 0
    for section, field in fields.items():
        locations[section] = dict(page=1, offset=cursor)
        struct.pack_into('<II', header, field, 1, cursor)
        relocations.append(dict(source_page=0, source_offset=field, target_page=1, target_offset=cursor))
        cursor += len(sections[section])
    start = locations['defaults']['offset']
    struct.pack_into('<II', defaults, input_offset, 1, start + default_size)
    relocations.append(
        dict(source_page=1, source_offset=start + input_offset, target_page=1, target_offset=start + default_size)
    )
    asset = struct.pack(
        '<QQIIiiqqHHIIIHHIB3x4s', guid, 0, 0, 0, -1, 0, -1, -1, 2, 1, 0, 0, 0, 0, 0, 104, 39, b'ui\0\0'
    )
    project = dict(
        name=name,
        guid=f'0x{guid:016X}',
        project_format='classic-rui-v39',
        native_version=39,
        package_version=8,
        with_callback_module=True,
        header_location=dict(page=0, offset=0),
        section_locations=locations,
        relocations=relocations,
        layout=dict(width=1920.0, height=1080.0),
        native_package=dict(
            asset_entry_hex=asset.hex(),
            page_descriptors={
                '0': dict(segment_flags=64, segment_alignment=16, page_alignment=16),
                '1': dict(segment_flags=65, segment_alignment=32, page_alignment=8),
            },
        ),
    )
    draft = work / 'controller'
    manifest = write_native_project(draft, sections, project)
    rpak = work / (name + '.rpak')
    recompile_project(Path(manifest['project']), rpak, with_module=True)
    callback_source = draft / 'callback.cpp'
    template = (Path(__file__).resolve().parents[3] / 'plugins/rui_motion_driver/rui_motion_driver.cpp').read_text(encoding='utf-8-sig')
    callback_source.write_text(
        template.replace('RUI_CONTROL_EXPORT', name).replace('RUI_OWNER', owner), encoding='utf-8'
    )
    compile_callback(draft, callback_source, draft / (name + '.dll'))
    (draft / (name + '.dll')).replace(rpak.with_suffix('.dll'))
    return rpak


def write_script(bundle, owner, controller, layers, arguments=None):
    arguments = arguments or {}
    route = 'ui/' + owner
    prefix = 'ResourceRuiTimeline_' + owner.removeprefix('rs_img_')
    # The prefix becomes Squirrel function names, so it must be a complete identifier.
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*[A-Za-z0-9]', prefix):
        raise ValueError('Invalid native animation name.')
    if not layers or any(type(layer) is not int for layer in layers):
        raise ValueError('Choose at least one integer animation layer.')
    scripts = bundle / 'scripts' / 'vscripts'
    scripts.mkdir(parents=True, exist_ok=True)
    name = owner + '_timeline.gnut'
    template = Path(__file__).with_name('rui_motion_script.gnut').read_text(encoding='utf-8-sig')
    layer_check = ' || '.join(f'layer == {index}' for index in layers)
    script = (
        template.replace('RUI_LIVE_LAYERS', layer_check)
        .replace('RUI_SCRIPT', prefix)
        .replace('RUI_WIDGET', route)
        .replace('RUI_CONTROLLER', 'ui/' + controller)
        .replace('RUI_ARGUMENT_NAMES', '[' + ', '.join(json.dumps(argument) for argument in arguments) + ']')
        .replace('RUI_ARGUMENT_DEFAULTS', '[' + ', '.join(f'{float(v):.6f}' for v in arguments.values()) + ']')
    )
    (scripts / name).write_text(script, encoding='utf-8')
    (scripts / 'scripts.rson').write_text(f'When: "CLIENT"\nScripts:\n[\n    {name}\n]\n', encoding='ascii')
    actions = {
        'Create': '',
        'Set layer pose': f'{layers[0]}, 0.30, 0.35, 0.25, 0.15, 30.0, 0.80',
        'Clear layer override': str(layers[0]),
        'Play': '',
        'Pause': '',
        'Seek to 1 second': '1.0',
        'Destroy': '',
    }
    functions = ('Create', 'Set', 'Clear', 'Play', 'Pause', 'Seek', 'Destroy')
    commands = {
        label: f'script_client {prefix}_{function}({args})'
        for (label, args), function in zip(actions.items(), functions)
    }
    for argument, default in arguments.items():
        commands[f'Set argument {argument}'] = (
            f'script_client {prefix}_SetArg({json.dumps(argument)}, {float(default):g})'
        )
    return dict(
        script=f'scripts/vscripts/{name}',
        prefix=prefix,
        commands=commands,
        arguments=arguments,
        position_units='normalized canvas',
        rotation_units='degrees',
        opacity_range=[0, 1],
    )
