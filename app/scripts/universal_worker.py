"""Shared automation boundary for the original ReSource tools.

The desktop UI is C++/ImGui. This worker reuses the existing Python backends
and ReMDL CLI without importing or launching their old GUIs.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_job_log  # noqa: E402
import target_games  # noqa: E402


import rut_paths
from pathlib import Path
import argparse
import contextlib
import importlib.util
import json
import os
import re
import runpy
import subprocess
import sys

HOME = Path(__file__).resolve().parents[2]
HOST = rut_paths.HOST
PACKER = (Path(__file__).resolve().parents[2] / 'modules/RePackage/repackage/bin/RePackage.exe')


def configure_paths():
    for directory in ('porting', 'packing', 'rui'):
        sys.path.insert(0, str(rut_paths.folder(directory)))
    import research_adapter

    research_adapter.install(HOST)


SETTINGS_DEFAULTS = (Path(__file__).resolve().parents[2] / 'foundation/profiles/universal-settings-defaults.json')


RENAMED_ENV_PREFIX = ('RSE_', 'RSR_')  # kRenamed


def current_env_name(name):
    """Diagnostic switches were renamed with the rsr namespace; settings files keep both spellings."""
    legacy, current = RENAMED_ENV_PREFIX
    return current + name[len(legacy) :] if name.startswith(legacy) else name


def env_value(name, default=None):
    """Read an environment switch by its current name, falling back to the name it had before the rename."""
    legacy, current = RENAMED_ENV_PREFIX
    value = os.environ.get(name)
    if value is None and name.startswith(current):
        value = os.environ.get(legacy + name[len(current) :])
    return default if value is None else value


def remdl_executable():
    """Bundled ReMDL CLI; a build made before the rename still has the legacy executable name."""
    current = (Path(__file__).resolve().parents[2] / 'modules/ReMDL/studio/bin/remdl.exe')
    legacy = (Path(__file__).resolve().parents[2] / 'modules/ReMDL/studio/bin/studiomdl.exe')  # kRenamed
    return legacy if not current.exists() and legacy.exists() else current


def settings():
    """universal-settings.json (RUT_SETTINGS) layered over foundation/profiles/universal-settings-defaults.json.

    Same layering as the C++ store (rsr::runtime_setting / rsr::env_setting): a null default
    means unset, a user value overrides, and "environment" switches merge per name.
    """
    merged = {}
    if SETTINGS_DEFAULTS.exists():
        defaults = json.loads(SETTINGS_DEFAULTS.read_text(encoding='utf-8-sig'))
        merged = {
            key: entry['default']
            for key, entry in defaults.get('settings', {}).items()
            if isinstance(entry, dict) and entry.get('default') is not None
        }
        environment = {key: value for key, value in defaults.get('environment', {}).items() if value is not None}
        if environment:
            merged['environment'] = environment
    path = Path(os.environ.get('RUT_SETTINGS', (rut_paths.WORKSPACE / 'universal-settings.json')))
    if not path.exists():
        return merged
    if path.stat().st_size > 1024 * 1024:
        raise ValueError('Universal settings exceed 1 MiB.')
    user = json.loads(path.read_text(encoding='utf-8-sig'))
    for key, value in user.items():
        if key == 'environment' and isinstance(value, dict):
            environment = {**merged.get('environment', {}), **{current_env_name(k): v for k, v in value.items()}}
            merged['environment'] = {k: v for k, v in environment.items() if v is not None}
        elif value is None:
            merged.pop(key, None)
        else:
            merged[key] = value
    return merged


def load_script(path, name):
    sys.path.insert(0, str(path.parent))
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


class Captured(BaseException):
    pass


def capture_parser(entry):
    result = []
    previous = argparse.ArgumentParser.parse_args

    def capture(parser, *args, **kwargs):
        result.append(parser)
        raise Captured()

    argparse.ArgumentParser.parse_args = capture
    try:
        with contextlib.redirect_stdout(sys.stderr):
            entry()
    except Captured:
        pass
    finally:
        argparse.ArgumentParser.parse_args = previous
    if not result:
        raise ValueError('Backend did not expose its command parser.')
    return result[0]


def path_kind(metavar):
    """Kind and file types of a path, from the way a command line names its value:
    FILE or FILE.json|FILE.vpk, FOLDER or DIR, NEW_FILE.json for a file it makes, PATH for a file or a folder.
    Any other name is a plain value: PATH.mdl, for example, is a name inside the game."""
    if not isinstance(metavar, str):
        return 'value', []
    if metavar in ('FOLDER', 'DIR', 'PATH'):
        return 'path' if metavar == 'PATH' else 'folder', []
    names = [name.partition('.') for name in metavar.split('|')]
    for kind, word in (('file', 'FILE'), ('save', 'NEW_FILE')):
        if all(name == word for name, _, _ in names):
            return kind, [extension for _, _, extension in names if extension]
    return 'value', []


def field(action):
    if action.dest in ('help', 'rsx', argparse.SUPPRESS):
        return None
    default = action.default
    if not isinstance(default, (str, int, float, bool, type(None))):
        default = None
    options = list(action.option_strings)
    name = action.dest.replace('_', ' ').capitalize()
    kind, extensions = path_kind(action.metavar)
    return dict(
        key=action.dest,
        label=name,
        options=options,
        required=bool(action.required or (not options and action.nargs not in ('*', '?'))),
        positional=not options,
        help=action.help or name,
        kind='boolean' if action.nargs == 0 else 'choice' if action.choices else kind,
        extensions=extensions,
        choices=[str(x) for x in action.choices] if action.choices else [],
        multiple=action.nargs in ('*', '+')
        or isinstance(action.nargs, int)
        and action.nargs > 1
        or isinstance(action, argparse._AppendAction),
        repeat=isinstance(action, argparse._AppendAction),
        file=kind == 'file',
        group_size=action.nargs if isinstance(action.nargs, int) else 1,
        default=default,
    )


def parser_actions(parser, prefix=None):
    prefix = prefix or []
    actions = []
    sub = next((a for a in parser._actions if isinstance(a, argparse._SubParsersAction)), None)
    if sub:
        for name, child in sub.choices.items():
            actions.extend(parser_actions(child, prefix + [name]))
        return actions
    fields = [field(a) for a in parser._actions]
    return [
        dict(
            id=' '.join(prefix) or 'run',
            label=' '.join(prefix).replace('-', ' ').title() or 'Convert',
            command=prefix,
            description=parser.description
            or ('Configure ' + (' '.join(prefix) or 'conversion') + ' options, then run the action.'),
            fields=[x for x in fields if x],
        )
    ]


def studio_input(args):
    """Position of the input file in a ReMDL command line, or None: the first argument that no option takes."""
    # A release has no C# source; its catalog holds the same options.
    source = (rut_paths.ROOT / 'modules/ReMDL/studio/source').is_dir()
    actions = studio_actions() if source else next(x['actions'] for x in catalog()['tools'] if x['id'] == 'studio')
    fields = [field for action in actions for field in action['fields']]
    takes_value = {option for field in fields if field['kind'] != 'boolean' for option in field['options']}
    index = 0 if args[0] == '--target' else 1
    while index < len(args) and args[index] != '--':
        if not args[index].startswith('-'):
            return index
        index += 2 if args[index] in takes_value else 1
    return None


def studio_actions():
    """Reuse the existing StudioGUI profile definitions as the action catalog."""
    text = (rut_paths.ROOT / 'modules/ReMDL/studio/source/StudioGui/Profiles.cs').read_text(encoding='utf-8-sig')
    definitions = re.findall(r'new\((.*?)\)\s*[,\n]', text, flags=re.S)
    program = (rut_paths.ROOT / 'modules/ReMDL/studio/source/Program.cs').read_text(encoding='utf-8-sig')
    accepted = {}
    for match in re.finditer(r'((?:"[\w-]+"\s*(?:or\s*)?)+)\s*=>\s*\[(.*?)\]', program, re.S):
        names = re.findall(r'"([\w-]+)"', match[1])
        flags = re.findall(r'"(--[\w-]+)"', match[2])
        for name in names:
            accepted[name] = flags
    reference = (rut_paths.ROOT / 'modules/ReMDL/studio/source/StudioGui/CliReference.cs').read_text(encoding='utf-8-sig')
    # A text is 1 literal, or several joined with + over the lines of the source.
    text_part = r'"(?:[^"\\]|\\.)*"'
    joined = rf'({text_part}(?:\s*\+\s*{text_part})*)'
    references = [
        (flag, *(''.join(map(json.loads, re.findall(text_part, part))) for part in parts))
        for flag, *parts in re.findall(rf'\["(--[\w-]+)"\]\s*=\s*new\({joined},\s*{joined}\)', reference)
    ]
    help_by_flag = {flag: help_text for flag, _, help_text in references}
    # Enumerated values come from the CLI reference usage itself ("--flag a|b|c");
    # uppercase placeholders ("FILE.smd|FILE.dmx") are value fields, not choices.
    choices_by_flag = {}
    for flag, usage, _ in references:
        parts = usage.split(None, 1)
        values = parts[1].split('|') if len(parts) == 2 and parts[0] == flag else []
        if len(values) > 1 and all(re.fullmatch(r'[a-z0-9][a-z0-9_-]*', x) for x in values):
            choices_by_flag[flag] = values
    # What a value is on disk; a file named for its use (HULL.smd) is written like FILE.smd.
    paths = {
        flag: path_kind(re.sub(r'(?<![\w.])(?!PATH\b)\w+(?=\.\w)', 'FILE', usage.partition(' ')[2]))
        for flag, usage, _ in references
    }
    # Letter words such as BVH are written the way the reference writes them.
    capitals = set(re.findall(r'\b[A-Z]{2,}\b', ' '.join(help_by_flag.values())))

    def words(flag):
        text = ' '.join(word.upper() if word.upper() in capitals else word for word in flag[2:].split('-'))
        return text[0].upper() + text[1:]

    result = []
    # An option whose usage names no value is an on/off switch.
    toggles = {flag for flag, usage, _ in references if usage == flag}
    for definition in definitions:
        strings = re.findall(r'"(?:[^"\\]|\\.)*"', definition)
        if len(strings) < 5:
            continue
        group, label, command, pattern, summary = [json.loads(x) for x in strings[:5]]
        if command == 'custom':
            continue
        flags = accepted.get(command, [])
        fields = []
        for flag in flags:
            choices = choices_by_flag.get(flag, [])
            path, extensions = paths.get(flag, ('value', []))
            fields.append(
                dict(
                    key=flag[2:],
                    label=words(flag),
                    options=[flag],
                    required=flag == '--out',
                    positional=False,
                    help=help_by_flag.get(flag, f'{label}: {flag}. See the ReMDL CLI reference for this field.'),
                    kind='boolean' if flag in toggles else 'choice' if choices else path,
                    extensions=extensions,
                    choices=choices,
                    multiple=False,
                    repeat=False,
                    file=path == 'file',
                    default=None,
                )
            )
            if flag == '--target':
                # Per-target labels and native outputs are data (modules/ReMDL/studio/target-profiles.json).
                profile = json.loads((rut_paths.ROOT / 'modules/ReMDL/studio/target-profiles.json').read_text(encoding='utf-8'))
                fields[-1].update(
                    targets=profile['targets'], outputChoices=profile['outputs'], defaultTarget=profile['defaultTarget']
                )
        fields.append(
            dict(
                key='input',
                label='Input file',
                options=[],
                required=True,
                positional=True,
                help=f'{summary} Accepted input: {pattern}',
                kind='file',
                extensions=re.findall(r'\*\.(\w+)', pattern),
                choices=[],
                multiple=False,
                repeat=False,
                default=None,
            )
        )
        result.append(
            dict(id=command, label=f'{group} / {label}', command=[command], description=summary, fields=fields)
        )
    import universal_studio_native

    native = parser_actions(universal_studio_native.parser())[0]
    native.update(
        id='normalize-animation', label='Models / Normalize native animations', command=['normalize-animation']
    )
    result.append(native)
    import universal_studio_physics

    for command, (parser, _) in universal_studio_physics.COMMANDS.items():
        own = parser_actions(parser())[0]
        own.update(id=command, label=f'Physics / {command}', command=[command])
        result.append(own)
    # The window's words are data (modules/ReMDL/studio/option-words.json); the command line's text goes to CLI help.
    named = json.loads((rut_paths.ROOT / 'modules/ReMDL/studio/option-words.json').read_text(encoding='utf-8'))
    for action in result:
        own = named['commands'].get(action['id'], {})
        action['description'] = own.get('description', action.get('description', ''))
        for field in action['fields']:
            if not field['options']:
                continue
            field['reference'] = field['help']
            option = field['options'][0].removeprefix('--')
            text = {**named['fields'].get(option, {}), **own.get('fields', {}).get(option, {})}
            field['label'] = text.get('label', field['label'])
            field['help'] = text.get('help', field['help'])
            if choices := text.get('choices'):
                field['choice_labels'] = choices
    return result


def organize_model_fields(actions):
    """UI metadata only; retain every parser option and its command-line semantics."""
    sections = [
        (
            'Profiles & output identity',
            'Choose source and target formats and the output asset identity.',
            'asset_name source_profile input_season target_season modern_rig_season',
        ),
        (
            'Projects & batch conversion',
            'Configure dependency-first projects, input libraries and output routing.',
            'project plan modern_model_batch additional_source library_map output_map',
        ),
        (
            'Skeletons & sequence ownership',
            'Bind matching rigs, sequence files and explicit ownership contracts.',
            'bones rig_only native_rig_profile native_rig_rson native_asset_manifest native_sequence_root native_sequence_map rig_contract_asset_version external_model_contract rig_sequence_order external_rig_contract rig_sequence_root rig_sequence_map allow_unresolved_rig_sequences rig_position_error rig_angle_error animation_data rest_rig',
        ),
        (
            'Animation & sampling',
            'Control section sampling, datapoints, events and hierarchy baking.',
            'external adapt_slide datapoint_basis compression_error event_policy window_settings datapoint_mode section_mode datapoint_profile datapoint_tail datapoint_movement hierarchy_mode hierarchy_position_error hierarchy_angle_error',
        ),
        (
            'Geometry & materials',
            'Configure geometry streams, skin weights and material identity mapping.',
            'material_map model_vg convert_geometry bone_remap mesh_metadata metadata_source metadata_profile geometry_weight_profile',
        ),
        (
            'Physics & collision',
            'Choose preservation, conversion and explicit collision mappings.',
            'omit_physics native_physics collision_map collision_maps collision_tolerance convert_physics physics_units physics_basis preserve_compatible_physics',
        ),
        (
            'Surface mapping & caches',
            'Provide source and target surface definitions or portable caches.',
            'surface_manifest surface_cache source_surface_manifest source_surface_cache cache_surfaces refresh_cache resolve_tf2_surface_ids',
        ),
        (
            'Validation & inspection',
            'Inspect native contracts or verify published bundles and source hashes.',
            'validate verify_sources inspect_rig_contract inspect_model_contract inspect_physics inspect_surface_cache inspect',
        ),
        (
            'Performance & project cache',
            'Choose parallel workers, execution backend and verified project cache.',
            'workers executor cache_dir',
        ),
    ]
    mapping = {key: name for name, _, keys in sections for key in keys.split()}
    labels = {
        'bones': 'Skeleton bone count',
        'external': 'External animation section',
        'plan': 'Inspect project plan without converting',
        'project': 'Run dependency-first project',
        'model_vg': 'Matching VG geometry file',
        'native_rig_rson': 'Native rig dependency RSON',
        'native_asset_manifest': 'Native asset manifest',
        'cache_dir': 'Verified project cache directory',
    }
    for action in actions:
        action['field_sections'] = [dict(label=name, description=help_text) for name, help_text, _ in sections]
        for field in action['fields']:
            key = field['key']
            field['section'] = (
                'Inputs and output'
                if key in ('source', 'output', 'source_profile', 'input_season', 'target_season')
                else mapping.get(key, 'Other options')
            )
            if key in labels:
                field['label'] = labels[key]
            if key == 'source_profile':
                field['label'] = 'Source version'
                field['choice_labels'] = {
                    'source': 'Source studio / TF|2',
                    'apex8': 'Apex Legends (R5) - RMDL v8',
                    'apex10': 'Apex Legends (R5) - RMDL v10',
                    'apex12.1': 'Apex Legends (R5) - RMDL v12.1',
                }
            elif key == 'target_season':
                field['label'] = 'Target version'
                field['choice_labels'] = {
                    '3': 'Apex Legends (R5) - Season 3',
                    '21': 'Apex Legends (R5) - Season 21 (animations / rigs)',
                }
            elif key == 'input_season':
                field['label'] = 'Source animation season'
                field['kind'] = 'choice'
                field['choices'] = [str(n) for n in (3, *range(7, 29))]
                field['choice_labels'] = {str(n): 'Apex Legends (R5) - Season ' + str(n) for n in (3, *range(7, 29))}
                field['help'] += '; required for loose RSEQ files, leave default for studio models.'
        if any(field['section'] == 'Other options' for field in action['fields']):
            action['field_sections'].append(dict(label='Other options', description='Additional backend options.'))


def game_display_name(text):
    """Canonical display spelling; never applied to command IDs or stored values."""
    import re

    text = re.sub(r'\b(?:Titanfall 2(?: \(R2\))?|TF\|2|TF2)\b(?: \(R2\))?', 'TF|2', text)
    text = re.sub(
        r'\bApex(?: Legends)?(?: \(R5\))?(?: (?:Season |S)(\d+))?',
        lambda m: 'Apex Legends (R5)' + (' - Season ' + m[1] if m[1] else ''),
        text,
    )
    return text


def shader_design_parser():
    """Catalog description of the native shader designer CLI (modules/ReShader/shader_composer.cpp)."""
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='action', required=True)
    commands.add_parser('features', description='List the shader features in the designer library.')
    commands.add_parser('families', description='List the shader families in the designer library.')
    compose = commands.add_parser('compose', description='Compose HLSL and the Uber layout from a shader design.')
    compose.add_argument('source', metavar='FILE.json', type=Path, help='resource-shader-design-v1 JSON')
    compose.add_argument('-o', '--output', metavar='FOLDER', type=Path, required=True, help='New output folder')
    compose.add_argument('--reference-abi', metavar='FILE.json', type=Path, help='shader-native abi JSON of the reference shaderset')
    return parser


def catalog_places():
    """Where a person does each catalog task, or why only the command line has it (catalog_places.json)."""
    data = json.loads(Path(__file__).with_name('catalog_places.json').read_text(encoding='utf-8'))
    rows = {}
    for key in ('places', 'commandLineOnly'):
        for entry in data[key]:
            for task in entry['tasks']:
                if task in rows:
                    raise ValueError(f'catalog_places.json names {task} twice')
                rows[task] = (
                    {'module': entry['module'], 'place': entry['place']}
                    if key == 'places'
                    else {'commandLineOnly': entry['reason']}
                )
    return rows


def catalog():
    # The binary distribution ships the catalog generated from StudioGUI at build time.
    if not (rut_paths.ROOT / 'modules/ReMDL/studio/source').is_dir():
        path = (rut_paths.ROOT / 'build/catalog.json')
        if path.is_file():
            data = json.loads(path.read_text(encoding='utf-8'))
            if data.get('schema') == 'resource-universal-catalog-v1':
                return data
        raise ValueError('Missing or invalid catalog.json. Extract the complete RUT release.')
    configure_paths()
    import porting_cli

    model = load_script((rut_paths.ROOT / 'modules/RePort/porting/resource_model/__main__.py'), 'resource_model.__main__')
    rui = load_script((rut_paths.ROOT / 'modules/ReInterface/rui/main.py'), 'rut_rui_cli')
    shader = (rut_paths.ROOT / 'modules/RePort/porting/shader_tool/converter-prototype/convert_shader.py')
    material = (rut_paths.ROOT / 'modules/RePort/porting/shader_tool/converter-prototype/material_cli.py')
    groups = [
        dict(id='porting', label='Asset Porting', actions=parser_actions(porting_cli.parser())),
        dict(id='studio', label='ReMDL', actions=studio_actions()),
        dict(
            id='models',
            label='Model conversion',
            actions=parser_actions(capture_parser(lambda: model.main([]))),
        ),
        dict(id='rui', label='RUI Native Tools', actions=parser_actions(capture_parser(rui.main))),
    ]
    organize_model_fields(groups[2]['actions'])
    for key, label, path in [('shaders', 'Shader conversion', shader), ('materials', 'Material conversion', material)]:
        try:
            sys.path.insert(0, str(path.parent))
            parser = capture_parser(lambda: runpy.run_path(str(path), run_name='__main__'))
            groups.append(dict(id=key, label=label, actions=parser_actions(parser)))
        except (Exception, SystemExit) as error:
            groups.append(dict(id=key, label=label, actions=[], error=str(error)))
    groups.append(
        dict(
            id='material-buffer',
            label='Uber Buffer Editor',
            actions=parser_actions(capture_parser(lambda: material_buffer([]))),
        )
    )
    groups.append(
        dict(id='packing', label='Asset Packing', actions=parser_actions(capture_parser(lambda: packing([]))))
    )
    # The GUI addresses the groups above by position.
    groups.append(dict(id='shader-design', label='Shader design', actions=parser_actions(shader_design_parser())))
    import camo_mod

    groups.append(dict(id='camos', label='Camos', actions=parser_actions(capture_parser(camo_mod.main))))

    # Tasks without a form of their own: a module runs them from the open item, or only the command line does.
    import pcf_pipeline, source_bloom, source_customization, source_exposure, universal_maps
    from formats.menu_scene_lighting.main import build_parser as menu_lighting_parser
    from foundation.runtime_diagnostics.runtime_diagnostics import build_parser as runtime_parser
    from model_collision_cli import parser as model_collision_parser
    from modules.ReBuild.collision_check.collision_cli import parser as collision_parser
    from modules.ReBuild.map_soak.soak_cli import parser as soak_parser

    auxiliary = [
        dict(id=key, label=label, actions=parser_actions(parser))
        for key, label, parser in [
            ('menu-lighting', 'Menu Scene Lighting', menu_lighting_parser()),
            ('runtime-diagnostics', 'RSGD / RSCPUD & Engine Capacity', runtime_parser()),
            ('map-soak', 'Map Soak Test', soak_parser()),
            ('map-collision', 'Map Collision Check', collision_parser()),
            ('model-collision', 'Model Collision Check', model_collision_parser()),
            ('source-bloom', 'Source Bloom Shader', capture_parser(lambda: source_bloom.main([]))),
            ('source-exposure', 'Source Exposure Shaders', capture_parser(lambda: source_exposure.main([]))),
            ('source-customization', 'Source Camo & Materials', capture_parser(source_customization.main)),
            ('particles', 'Particle Pipeline', pcf_pipeline.parser()),
            ('maps', 'Map Pipeline', universal_maps.parser()),
        ]
    ]
    places = catalog_places()
    for group in groups + auxiliary:
        for action in group['actions']:
            action.update(places.get(f"{group['id']}/{action['id']}", {}))
    for group in groups + auxiliary:
        group['label'] = game_display_name(group['label'])
        for action in group['actions']:
            for key in ('label', 'description'):
                if key in action:
                    action[key] = game_display_name(action[key])
            for field in action['fields']:
                for key in ('label', 'help'):
                    if key in field:
                        field[key] = game_display_name(field[key])
    import universal_project

    return dict(
        schema='resource-universal-catalog-v1',
        tools=groups,
        auxiliaryTools=auxiliary,
        referenceKinds=sorted(universal_project.REFERENCES),
    )


def with_dependencies(args):
    config = settings()
    # A restored workflow must not reintroduce an external reader override.
    result = []
    skip = False
    for value in args:
        if skip:
            skip = False
            continue
        if value == '--rsx':
            skip = True
        elif not value.startswith('--rsx='):
            result.append(value)
    options = {value.split('=', 1)[0] for value in result}
    import porting_cli

    command = args[0] if args else ''
    child = porting_cli.parser()._subparsers._group_actions[0].choices.get(command)
    admitted = {option for action in child._actions for option in action.option_strings} if child else set()
    values = dict(config.get('dependencies', {}))
    packer = values.pop('repackage', '')
    legacy = values.pop('repak', '')
    if not packer and legacy and Path(legacy).name.casefold().startswith('repackage'):
        packer = legacy
    if packer or PACKER.is_file():
        values['repak'] = packer or str(PACKER)
    values['rsx'] = str(HOST)
    for name, value in values.items():
        flag = '--' + name
        if value and flag in admitted and flag not in options:
            result.extend([flag, str(value)])
    return result


def packing(args):
    # Use the same current module as the GUI, not the legacy porting duplicate.
    manifest_core = load_script((rut_paths.ROOT / 'modules/RePackage/packing/manifest_core.py'), 'rut_packing_manifest')
    parser = argparse.ArgumentParser(description='Original Asset Packing Tool backend')
    parser.add_argument('action', choices=['new', 'add', 'open', 'save', 'discover', 'validate', 'build'])
    parser.add_argument('--state', metavar='NEW_FILE.json', required=True, type=Path)
    parser.add_argument('--request', metavar='FILE.json', type=Path)
    opts = parser.parse_args(args)
    if opts.state.exists() and opts.state.stat().st_size > 32 * 1024 * 1024:
        raise ValueError('Packing state exceeds 32 MiB.')
    state = json.loads(opts.state.read_text(encoding='utf-8-sig')) if opts.state.exists() else manifest_core.initial()
    request = json.loads(opts.request.read_text(encoding='utf-8-sig')) if opts.request else {}
    request['action'] = opts.action
    state = manifest_core.run(state, request)
    opts.state.parent.mkdir(parents=True, exist_ok=True)
    opts.state.write_text(json.dumps(state, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(state, ensure_ascii=True))
    return 1 if opts.action in ('validate', 'build') and state.get('errors') else 0


def rui_project(args):
    import rui_project as api
    from dataclasses import asdict

    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=['new', 'inspect', 'validate', 'preview'])
    parser.add_argument('--input', type=Path)
    parser.add_argument('--output', metavar='NEW_FILE.json', type=Path)
    parser.add_argument('--values', metavar='FILE.json', type=Path, help='Original widget editor argument preview overrides')
    opts = parser.parse_args(args)
    project = api.new_project() if opts.action == 'new' else api.load_project(opts.input)
    api.validate_project(project)
    if opts.output:
        opts.output.parent.mkdir(parents=True, exist_ok=True)
        api.save_project(project, opts.output)
    report = dict(format=api.PROJECT_FORMAT, version=api.PROJECT_VERSION, **asdict(project))
    if opts.action == 'preview':
        values = api.argument_values(project)
        if opts.values:
            overrides = json.loads(opts.values.read_text(encoding='utf-8-sig'))
            known = {argument.name: argument for argument in project.arguments}
            for name, value in overrides.items():
                if name not in known:
                    raise ValueError('Unknown preview argument: ' + name)
                values[name] = api.argument_value_from_text(known[name].kind, str(value))
        import rui_expression as motion

        report['preview_layers'] = [
            dict(
                **asdict(layer),
                bounds=list(api.layer_bounds(layer, project.width, project.height)),
                rendered_text=api.format_text(layer.text, values) if layer.kind == 'text' else '',
                motion=api.layer_motion(layer, values),
                bindings_text=motion.bindings_text(layer.bindings),
                animations_text=motion.animations_text(layer.animations),
            )
            for layer in project.layers
        ]
    print(json.dumps(report, allow_nan=False))
    return 0


def material_buffer(args):
    """Expose our existing reflected Uber editor without starting its Tk window."""
    directory = (rut_paths.ROOT / 'modules/RePort/porting/shader_tool/converter-prototype')
    sys.path.insert(0, str(directory))
    from uber_editor import read_schema, decode_field, encode_field

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('shader', metavar='FILE.msw', type=Path, help='S3 shaderset exposing the material buffer layout')
    parser.add_argument('--buffer', metavar='FILE.uber', type=Path, help='Existing Uber buffer; omitted creates a zero-filled buffer')
    parser.add_argument('--values', metavar='FILE.json', type=Path, help='JSON object mapping reflected field names to edited values')
    parser.add_argument('--output', metavar='NEW_FILE.uber', type=Path, help='Fresh output Uber buffer')
    opts = parser.parse_args(args)
    size, fields = read_schema(opts.shader)
    data = bytearray(opts.buffer.read_bytes()) if opts.buffer else bytearray((size + 15) // 16 * 16)
    if not data or len(data) % 16:
        raise ValueError('Uber buffer must be nonempty and aligned to 16 bytes.')
    if opts.values:
        values = json.loads(opts.values.read_text(encoding='utf-8-sig'))
        known = {row[0]: row for row in fields}
        for name, value in values.items():
            if name not in known:
                raise ValueError('Unknown reflected field: ' + name)
            encode_field(data, known[name], str(value))
    report = dict(
        bytes=len(data),
        fields=[
            dict(name=f[0], offset=f[1], length=f[2], value=decode_field(data, f), editable=f[-1] is not None)
            for f in fields
        ],
    )
    if opts.output:
        with opts.output.open('xb') as output:
            output.write(data)
        report['output'] = str(opts.output)
    print(json.dumps(report))
    return 0


def run_research(host, args, *, stderr=None):
    if not args or args[0] not in {
        'export',
        'inspect',
        'list',
        'validate',
        'efct-export',
        'material-report',
        'efct-report',
    }:
        raise ValueError('Choose a supported bundled ReSearch action')
    # PNG export uses the native D3D texture decoder; ordinary DDS/list and
    # validation routes stay CPU-only. This is actual backend selection.
    png = (
        args[0] == 'export'
        and '--texture-format' in args
        and args.index('--texture-format') + 1 < len(args)
        and args[args.index('--texture-format') + 1] == 'png'
    )
    import universal_resources

    phase = universal_resources.gpu_phase() if png else contextlib.nullcontext()
    from modules.RePort.porting.research_argv import command
    import tempfile
    import rut_scratch

    with phase, rut_scratch.TemporaryDirectory() as work:
        argv = [str(host), *args]
        if args[0] in ('export', 'list'):
            argv = command(argv, Path(work) / 'retriever.argv.json')
        # Forward bounded chunks through the existing observer so native
        # validation JSON is available to the shared successful-job cache.
        with subprocess.Popen(
            argv,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            text=True,
            encoding='utf-8',
            errors='replace',
            stderr=stderr,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        ) as child:
            for chunk in iter(lambda: child.stdout.read(8192), ''):
                sys.stdout.write(chunk)
                sys.stdout.flush()
            return child.wait()


def _dispatch(tool, args, project_path=None):
    if tool == 'menu-lighting':
        from formats.menu_scene_lighting.main import main

        return main(args)
    if tool == 'runtime-diagnostics':
        from foundation.runtime_diagnostics.runtime_diagnostics import main

        return main(args)
    if tool == 'model-collision':
        from model_collision_cli import main

        return main(args)
    if tool == 'map-collision':
        from modules.ReBuild.collision_check.collision_cli import main

        return main(args)
    if tool == 'map-soak':
        from modules.ReBuild.map_soak.soak_cli import main

        return main(args)
    if tool == 'source-exposure':
        from source_exposure import main

        return main(args)
    if tool == 'source-bloom':
        from source_bloom import main

        return main(args)
    if tool == 'camos':
        import camo_mod

        print(json.dumps(camo_mod.main(args), indent=2))
        return 0
    if tool == 'source-customization':
        from source_customization import main

        sys.argv = ['source_customization', *args]
        result = main()
        if isinstance(result, dict):
            print(json.dumps(result, indent=2))
            return 0
        return result

    if tool == 'audio':
        cli = (rut_paths.ROOT / 'modules/ReAudition/audio_authoring/ReAuditionCLI.exe')
        if not cli.is_file():
            raise ValueError('The bundled ReAudition module is missing.')
        return rut_job_log.call([str(cli), *args], stdin=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
    if tool == 'maps':
        import universal_maps

        return universal_maps.main(args, HOST)
    if tool == 'native-analysis':
        if args and args[0] == 'dxcap-open':
            import native_dxcap_report

            return native_dxcap_report.open_capture(args[1:])
        if args and args[0] == 'dxcap-report':
            import native_dxcap_report

            return native_dxcap_report.main(args[1:])
        if args and args[0] == 'dxcap-capture':
            import native_dxcap_capture

            return native_dxcap_capture.main(args[1:])
        if args and args[0] == 'renderdoc-report-script':
            import native_renderdoc_report

            return native_renderdoc_report.main(args[1:])
        if args and args[0] == 'nsight-report':
            import native_nsight_report

            return native_nsight_report.main(args[1:])
        if args and args[0] == 'nsight':
            import native_nsight

            return native_nsight.main(args[1:])
        if args and args[0] == 'renderdoc-capture':
            import native_renderdoc_capture

            return native_renderdoc_capture.main(args[1:])
        if args and args[0] == 'perf-gpu-capture':
            import native_perf_gpu_capture

            return native_perf_gpu_capture.main(args[1:])
        if args and args[0] == 'perf-gpu':
            import native_perf_gpu

            return native_perf_gpu.main(args[1:])
        if args and args[0] == 'bsp-collision':
            import map_native_bsp_collision

            return map_native_bsp_collision.main(args[1:])
        import native_analysis

        return native_analysis.main(args)
    if tool == 'pipeline':
        import universal_pipeline

        return universal_pipeline.main(args, HOST, project=project_path)
    if tool == 'retriever':
        return run_research(HOST, args)
    if tool == 'catalog':
        print(json.dumps(catalog(), ensure_ascii=True))
        return 0
    if tool == 'particles':
        from pcf_pipeline import main as particles

        return particles(args)
    if tool == 'native-audit':
        from native_feature_audit import main as native_audit

        return native_audit(args)
    if tool == 'conversion-batch':
        import universal_batch

        return universal_batch.main(args, HOST, project_path=project_path)
    if tool == 'efct-edit':
        # Native EFCT editor CLI (efct-new / efct-pack / efct-unpack / efct-templates).
        if not args:
            args = ['efct-templates']
        return rut_job_log.call(
            [str(HOST), *args],
            stdin=subprocess.DEVNULL,
            stdout=sys.stdout,
            stderr=sys.stderr,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
    if tool in ('atlas', 'shader-design'):
        # The native CLI owns the implementation; omit --project to avoid
        # recursively observing this same dispatch in the native host.
        return rut_job_log.call(
            [str(HOST), tool, *args],
            stdin=subprocess.DEVNULL,
            stdout=sys.stdout,
            stderr=sys.stderr,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
    if tool == 'packing':
        if args and args[0] == 'revise-native':
            import universal_package_revision

            return universal_package_revision.main(args[1:])
        if args and args[0] == 'window-settings':
            path = rut_paths.ROOT / 'formats/scripts/anim_window_settings.py'
            return load_script(path, 'rut_anim_window_settings').main(args[1:])
        if args and args[0] == 'item-flavors':
            path = rut_paths.ROOT / 'formats/scripts/item_flavors.py'
            return load_script(path, 'rut_item_flavors').main(args[1:])
        return packing(args)
    if tool == 'shader-native':
        from universal_shader_worker import main as shader_native

        return shader_native(args, host=HOST)
    if tool == 'rui-project':
        return rui_project(args)
    if tool == 'sequence':
        import universal_redirect

        return universal_redirect.main(args)
    if tool == 'interact':
        import universal_reconnect

        return universal_reconnect.main(args)
    if tool == 'material-buffer':
        return material_buffer(args)
    if tool == 'studio':
        exe = remdl_executable()
        working = None
        for option in ('--universal-cli', '--universal-working'):
            if option in args:
                index = args.index(option)
                if index + 1 >= len(args):
                    raise ValueError('Missing value after ' + option)
                path = Path(args[index + 1]).resolve()
                if option == '--universal-cli':
                    exe = path
                else:
                    if not path.is_dir():
                        raise ValueError('ReMDL working folder does not exist: ' + str(path))
                    working = path
                del args[index : index + 2]
        if args and args[0] == 'normalize-animation':
            import universal_studio_native

            with contextlib.chdir(working or '.'):
                return universal_studio_native.main(args[1:])
        import universal_studio_physics

        if args and args[0] in universal_studio_physics.COMMANDS:
            with contextlib.chdir(working or '.'):
                return universal_studio_physics.COMMANDS[args[0]][1](args[1:])
        index = studio_input(args) if args else None
        if index is not None and working is None:
            source = Path(args[index]).expanduser()
            if source.is_file():
                source = source.resolve()
                args[index] = str(source)
                working = source.parent
        if not exe.is_file():
            raise ValueError('The ReMDL program is missing from ' + str(exe.parent) + '. Install RUT again.')
        from universal_studio_artifacts import run_studio

        if args[:1] == ['decompile'] and index is not None:
            import universal_studio_source

            if kind := universal_studio_source.described(Path(working or '.', args[index])):
                return universal_studio_source.decompile(
                    lambda arguments, folder: run_studio(exe, arguments, working=folder), args, index, kind, working
                )
        from universal_studio_surfaces import with_list

        return run_studio(exe, with_list(args), working=working)
    if tool == 'porting':
        import porting_cli

        sys.argv = ['porting_cli.py', *with_dependencies(args)]
        return porting_cli.main()
    if tool == 'models':
        from resource_model.__main__ import main as convert

        return convert(args)
    paths = {
        'shaders': (rut_paths.ROOT / 'modules/RePort/porting/shader_tool/converter-prototype/convert_shader.py'),
        'materials': (rut_paths.ROOT / 'modules/RePort/porting/shader_tool/converter-prototype/material_cli.py'),
        'rui': (rut_paths.ROOT / 'modules/ReInterface/rui/main.py'),
    }
    if tool not in paths:
        raise ValueError('Unknown Universal Tool module: ' + tool)
    if (
        tool == 'rui'
        and args
        and args[0] in ('list', 'decompile', 'decompile-batch', 'validate-batch')
        and '--decoder' not in args
    ):
        args += ['--decoder', str(HOST)]
        os.environ['RUT_RUI_DECODE'] = '1'
    sys.argv = [str(paths[tool]), *args]
    sys.path.insert(0, str(paths[tool].parent))
    runpy.run_path(str(paths[tool]), run_name='__main__')
    return 0


def main(argv=None):
    global HOST
    args = list(sys.argv[1:] if argv is None else argv)
    if args[:1] == ['--worker-argv'] and len(args) == 2:  # a request that is too long for a Windows command line
        args = json.loads(Path(args[1]).read_text(encoding='utf-8'))
    project_path = None
    # These globals must precede the module. Backend --project options (for
    # example model dependency-first conversion) retain their own semantics.
    # --game before the command: the game it works for, as a name or a folder, the same for every command.
    queued = False
    while args and (args[0] in ('--host', '--project', '--queued', '--game') or args[0].startswith(('--project=', '--game='))):
        option = args.pop(0)
        if option.startswith('--game'):
            if '=' not in option and not args:
                raise ValueError('Missing value after ' + option)
            target_games.use(option.split('=', 1)[1] if '=' in option else args.pop(0))
            continue
        if option == '--queued':  # A run the user started in the window. The window's own requests come without it.
            queued = True
            continue
        if option.startswith('--project='):
            project_path = Path(option.split('=', 1)[1]).expanduser().resolve()
            continue
        if not args:
            raise ValueError('Missing value after ' + option)
        value = args.pop(0)
        if option == '--host':
            HOST = Path(value).resolve()
        else:
            project_path = Path(value).expanduser().resolve()
    if args[:1] == ['jobs']:
        # Status and logs of running and earlier jobs; only reads them.
        return rut_job_log.main(args[1:])
    configure_paths()
    rut_paths.HOST = HOST
    os.environ['RESOURCE_RESEARCH_HOST'] = str(HOST)
    if not args or args[0] in ('--help', 'help'):
        print('Before a command: --game <folder or ' + ', '.join(g['id'] for g in target_games.targets()) + '>, else the game chosen in RUT.')
        print(
            'ReSource Universal Tool: jobs | cleanup | project | pipeline | maps | audio | native-analysis | research | catalog | porting | studio | models | shaders | materials | packing | rui | rui-project | sequence | interact | atlas | shader-design | native-audit | particles | menu-lighting | runtime-diagnostics | plugins | source-bloom | source-exposure | source-customization | camos | model-collision'
        )
        return 0
    tool, args = args[0], args[1:]
    tool = {'research': 'retriever', 'reconnect': 'interact'}.get(tool, tool)  # renamed modules, stable ids
    if tool != 'runtime-diagnostics':  # its --game is a profile; it reads the names of games by itself
        args = target_games.expand(args)
    with rut_job_log.job(tool, args, listed=queued) as job:
        job['code'] = _run(tool, args, project_path)
    return job['code']


def _run(tool, args, project_path):
    if tool == 'studio' and args[:1] == ['preview-source']:
        # Transient viewport builds must never register scratch assets in a project.
        # --animation: rig and sequences only, for animation SMD/DMX files without geometry.
        animation = args[1:2] == ['--animation']
        if animation:
            args = args[:1] + args[2:]
        if len(args) != 3:
            raise ValueError('Expected preview directory and model source')
        import tempfile

        folder, source = (Path(arg).resolve() for arg in args[1:])
        if (
            folder.parent != Path(tempfile.gettempdir()).resolve()
            or not folder.name.startswith('rut-remdl-')
            or not folder.is_dir()
            or any(folder.iterdir())
        ):
            raise ValueError('Expected an empty private ReMDL preview directory')
        native = animation and source.suffix.lower() in ('.mdl', '.rmdl')
        if not source.is_file() or not native and source.suffix.lower() not in ('.qc', '.smd', '.dmx'):
            raise ValueError('Select a QC, SMD or DMX source')
        from universal_studio_artifacts import run_studio
        from universal_studio_surfaces import with_list

        if native:
            # An MDL or RMDL can hold its sequences itself. The viewport plays RSEQ, so they take the way of a port.
            code = run_studio(
                remdl_executable(),
                ['decompile', '--no-collision', '--no-bvh', '--out', str(folder / 'source'), str(source)],
            )
            if code:
                return code
            source = next((folder / 'source').glob('*.qc'))
            if not any(line.lstrip().startswith('$sequence') for line in source.open(encoding='utf-8')):
                return 0

        return run_studio(
            remdl_executable(),
            # The companions let the viewport play the source's SMD/DMX sequences; a $staticprop has none.
            with_list([
                'compile',
                '--target',
                'apex-s3',
                *(['--outputs', 'rrig,rseq'] if animation else ['--animation-assets']),
                '--out',
                str(folder),
                str(source),
            ]),
            working=source.parent,
        )
    if tool == 'cleanup':
        from universal_cleanup import main as cleanup

        return cleanup(args)
    if '--stage-cache' in args:
        index = args.index('--stage-cache')
        if index + 1 >= len(args) or args[index + 1] not in ('auto', 'off', 'refresh'):
            raise ValueError('--stage-cache requires auto, off or refresh')
        os.environ['RESOURCE_STAGE_CACHE'] = args[index + 1]
        del args[index : index + 2]
    if tool == 'maps' and args[:1] in (['convert-installed'], ['convert-tf2']) and '--help' in args:
        # CLI help needs neither a project cache nor a resource lease.
        import universal_maps

        return universal_maps.parser().parse_args([args[0], '--help'])
    if project_path is None:
        # Match the desktop's selected project for ordinary CLI jobs as well.
        configured = os.environ.get('RESOURCE_UNIVERSAL_PROJECT') or settings().get('projectFile')
        project_path = Path(configured or rut_paths.WORKSPACE / 'projects/default.resource-project.json').expanduser().resolve()
    if tool == 'sequence' and args and args[0] in ('new', 'inspect', 'validate', 'preview-data', 'schema'):
        # Sequence editor reads and previews produce no project artifacts.
        import universal_redirect

        return universal_redirect.main(args)
    if tool == 'plugins':
        # RePlug: native plugins of the game install, journaled there; no project artifacts.
        import universal_replug

        return universal_replug.main(args)
    if tool == 'resync':
        # Network definitions; reads the game and writes only the output folder.
        import universal_resync

        return universal_resync.main(args)
    if tool == 'prop-data':
        # Prop settings in $keyvalues; writes only the output QC.
        import model_prop_data

        return model_prop_data.main(args)
    if tool == 'plugin-scaffold':
        # New plugin projects and their build; writes only the project folder.
        import plugin_scaffold

        return plugin_scaffold.main(args)
    if tool == 'script-scaffold':
        # New menus and HUD elements in a mod; writes only the mod folder.
        import script_scaffold

        return script_scaffold.main(args)
    if tool == 'tf2port':
        # Needed TF|2 content of a mod, ported from the player's own install into a separate local mod.
        import universal_tf2port

        return universal_tf2port.main(args)
    if tool == 'bundled':
        # Mods that come with RUT: makes what they need from the user's own games, installs through RePlug and ReDeploy.
        import rut_reads

        rut_reads.start()  # a made mod is kept with what it used of RUT
        import universal_bundled_mods

        return universal_bundled_mods.main(args)
    if tool == 'mods':
        # Mod browser: finds mods on the web, installs them through ReDeploy and publishes the user's own.
        import universal_mod_browser

        return universal_mod_browser.main(args)
    if tool == 'redeploy':
        # Installed mod manager: reads the game install, journals its own mods.vdf edits; no project artifacts.
        import universal_redeploy

        return universal_redeploy.main(args)
    if tool == 'interact' and args and args[0] in ('new', 'generate', 'validate', 'import-map'):
        # ReConnect drafts, previews and map imports only touch the user's document.
        import universal_reconnect

        return universal_reconnect.main(args)
    if tool == 'relocalize':
        # ReLocalize reads sources and writes only new output paths; no project artifacts.
        import universal_relocalize

        return universal_relocalize.main(args)
    if tool == 'ai-data':
        # NPC settings, selectors and schedules: writes only to the --output mod folder.
        from modules.ReBuild.ai_authoring.ai_cli import main as ai_data_main

        return ai_data_main(args)
    if tool == 'dialogue':
        # Dialogue tables, conversations and battle chatter triggers: writes only to new output paths.
        from modules.ReAudition.dialogue.dialogue_cli import main as dialogue_main

        return dialogue_main(args)
    if tool == 'rearmory':
        # ReArmory weapon editor: writes only its projects and new output paths, never a game install or installed mod.
        from modules.ReArmory.rearmory.rearmory_cli import main as rearmory_main

        return rearmory_main(args)
    if tool == 'rui-project' and args and args[0] in ('new', 'inspect', 'preview'):
        # Interactive editor previews read a scratch draft and produce no
        # project artifacts, so skip job recording and shared-project saves.
        return rui_project(args)
    if tool == 'native-analysis':
        import native_analysis

        if native_analysis.lease_free(args):
            # Evidence queries and the BSP lump directory only read their inputs: no project
            # artifacts, no resource lease, so they answer while an analysis job is running.
            return _dispatch(tool, args)
    if tool == 'project':
        import universal_project

        if project_path is not None and '--file' not in args:
            args = ['--file', str(project_path), *args]
        return universal_project.main(args)
    import universal_project
    import universal_resources
    import universal_cleanup

    observed_args = list(args)
    with universal_project.project_context(project_path) as selected_project, universal_resources.dispatch(
        tool, args
    ), universal_cleanup.session(project_path, tool, args) as retention:

        def completed(code):
            retention['success'] = code in (None, 0)
            return code

        map_collision_codec = tool == 'native-analysis' and args[:1] == ['bsp-collision']
        # Installation is a side effect over an already published package, not
        # a cacheable asset producer. Do not resolve its conversion ancestry.
        direct_map_install = tool == 'maps' and args[:1] == ['install-published']
        # These preview requests return transient state on stdout. They neither
        # produce project artifacts nor depend on the stage ledger.
        direct_rui_preview = tool == 'rui' and args[:1] in (['preview-bindings'], ['preview-live'])
        # Retail conversion owns a complete staged bundle, including inline UIMG
        # recipes. Do not reinterpret those recipes as loose-file project jobs.
        direct_rui_conversion = tool == 'rui' and args[:1] == ['convert-retail']
        # These assembly operations consume explicit completed package graphs
        # and route maps. Their own typed readers validate those inputs; an
        # earlier conversion ledger must not reinterpret a manifest hint as a
        # request to rerun its original asset producer.
        direct_asset_assembly = tool == 'porting' and args[:1] == ['privatize']
        # A caller that keeps the output only while it works (the TF|2 mod porter) says so:
        # files that are deleted right after do not belong in the user's project history.
        recorded = os.environ.get('RESOURCE_PROJECT_RECORD') != 'off'
        if (
            selected_project is not None
            and recorded
            and tool
            not in (
                'menu-lighting',
                'runtime-diagnostics',
                'map-soak',
                'map-collision',
                'model-collision',
                'source-bloom',
                'source-exposure',
                'source-customization',
                'camos',
            )
            and not (
                (tool == 'maps' and args[:1] == ['convert-installed'])
                or direct_map_install
                or direct_rui_preview
                or direct_rui_conversion
                or direct_asset_assembly
            )
            and (tool not in ('catalog', 'pipeline', 'native-analysis') or map_collision_codec)
        ):
            from universal_project_hooks import invoke

            return completed(
                invoke(selected_project, tool, observed_args, lambda: _dispatch(tool, args, selected_project))
            )
        return completed(_dispatch(tool, args, selected_project))


if __name__ == '__main__':
    # The window reads UTF-8. A Python older than 3.15 writes a pipe in the Windows code page and stops at other letters.
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding='utf-8', errors='replace')
    try:
        raise SystemExit(main())
    except (OSError, ValueError, RuntimeError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(2)
