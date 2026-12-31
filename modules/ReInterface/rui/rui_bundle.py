"""Assemble a Season 3 UI package and its non-stock runtime files."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import filecmp
import json
import re
import shutil
import struct
import subprocess
from pathlib import Path, PureWindowsPath

from rui_pack import recompile_project, rui_version, RPAK_PROFILE
from rut_scratch import TemporaryDirectory

HOME = Path(__file__).resolve().parents[3]


def run_tool(args, cwd=None):
    result = subprocess.run(
        [str(x) for x in args],
        cwd=cwd,
        capture_output=True,
        text=True,
        errors='replace',
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if result.returncode:
        raise ValueError(f'{Path(args[0]).name} failed: {(result.stderr + result.stdout)[-5000:]}')


def copy_unique(source, destination):
    with source.open('rb') as reader, destination.open('xb') as writer:
        shutil.copyfileobj(reader, writer)


def stage_package(source, target, callback=None):
    with source.open('rb') as stream:
        header = stream.read(8)
        layout = (
            RPAK_PROFILE['header_layouts'].get(str(struct.unpack_from('<H', header, 4)[0]))
            if len(header) == 8
            else None
        )
        if header[:4] != b'RPak' or layout is None:
            raise ValueError(f'Expected an RPak of a profiled container version: {source}')
        header += stream.read(layout['size'] - len(header))
        if len(header) != layout['size']:
            raise ValueError(f'Truncated RPak header: {source}')
        flags = struct.unpack_from('<H', header, 6)[0]
        mandatory, optional = (*(struct.unpack_from('<H', header, at)[0] for at in layout['stream_name_sizes']), 0)[:2]
        paths = stream.read(mandatory + optional)
    if not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*[.]rpak', source.name, re.IGNORECASE):
        raise ValueError(f'Use a simple filename for Season 3 preload: {source.name}')
    dll = callback or source.with_suffix('.dll')
    if flags & 1 and not dll.is_file():
        raise ValueError(f'{source.name} requires its callback DLL. Select it or place it beside the RPAK.')
    if callback and not flags & 1:
        raise ValueError(f'{source.name} has no callback module flag.')
    if len(paths) != mandatory + optional:
        raise ValueError(f'Truncated stream file table: {source}')
    for entry in paths.split(b'\0'):
        if not entry:
            continue
        name = PureWindowsPath(entry.decode('utf-8')).name
        if Path(name).suffix.lower() not in ('.starpak', '.optstarpak'):
            raise ValueError(f'Invalid stream filename in {source.name}: {name}')
        stream_file = source.parent / name
        destination = target / name
        if destination.exists():
            if not filecmp.cmp(stream_file, destination, shallow=False):
                raise ValueError(f'Conflicting stream dependency: {name}')
        else:
            copy_unique(stream_file, destination)
    copy_unique(source, target / source.name)
    if flags & 1:
        copy_unique(dll, target / source.with_suffix('.dll').name)


def own_pictures(source, project, image_defaults=None):
    """The packages of the user's own pictures that the image inputs name. Saving the project packed them beside it."""
    used = (project.get('image_defaults', {}) if image_defaults is None else image_defaults).values()
    packages = []
    for name, file in project.get('own_pictures', {}).items():
        if name in used:
            package = source.parent / file
            if package.suffix.lower() != '.rpak' or not package.is_file():
                raise ValueError(f'The package of your picture is missing: {package}. Choose the picture again and save.')
            packages.append(package.resolve())
    return packages


def copy_own_pictures(source, output, image_defaults=None):
    """Put the packages of the user's own pictures beside a compiled RUI. Returns their names."""
    project = json.loads(Path(source).read_text(encoding='utf-8-sig'))
    packages = own_pictures(Path(source).resolve(), project, image_defaults)
    for package in packages:
        shutil.copyfile(package, Path(output) / package.name)
    return [package.name for package in packages]


def build_bundle(
    source,
    output,
    *,
    dependency=(),
    callback=None,
    images=(),
    image_defaults=None,
    anchor_job=-1,
    opacity=0.45,
    canvas=False,
    style_profile="textured",
    placed_layers=None,
    animate_first=False,
    private_name=None,
    callback_source=None,
):
    source = source.resolve(strict=True)
    project = json.loads(source.read_text(encoding='utf-8-sig')) if source.suffix.lower() == '.json' else {}
    from rui_image_layer import split_layer_draft

    draft_arguments = {}
    if isinstance(placed_layers, dict):
        placed_layers, draft_arguments = split_layer_draft(placed_layers)
    if placed_layers is None and not images:
        placed_layers, draft_arguments = split_layer_draft(
            dict(layers=project.get('image_layers', []), arguments=project.get('image_arguments', {}))
        )
    # A compiled .rpak source has no project; its version is read when it is staged.
    if project and rui_version(project.get('native_version'))['legacy_widget'] and (
        placed_layers or images or (private_name and not callback_source)
    ):
        raise ValueError('Retail projects need native v30 jobs and an authored callback for a private widget name.')
    if placed_layers is not None and not isinstance(placed_layers, list):
        raise ValueError('Native image layers must be a JSON array.')
    if images and placed_layers:
        raise ValueError('Choose canvas layers or individual image arguments for this bundle.')
    if animate_first and not placed_layers:
        raise ValueError("The live-motion prototype needs a saved positioned image project.")
    if private_name and (not project or images or placed_layers):
        raise ValueError('Private cloning requires a native project without extra image layers.')
    if callback_source and (not project or images or placed_layers or callback):
        raise ValueError('Authored callbacks require a native project and a single callback source.')
    output = output.resolve()
    if output.exists():
        raise ValueError('Choose a new UI bundle folder.')
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.rui-build-', dir=output.parent) as temp:
        work = Path(temp)
        result = work / 'bundle'
        target = result / 'paks' / 'Win64'
        target.mkdir(parents=True)
        load_order = []
        chosen = [path.resolve(strict=True) for path in dependency]
        for path in dict.fromkeys([*own_pictures(source, project, image_defaults), *chosen]):
            stage_package(path, target)
            load_order.append(path.name)
        report = {}
        if images or placed_layers:
            if source.suffix.lower() != '.json':
                raise ValueError('Adding image layers requires a decompiled native control.json.')
            from rui_image_layer import build_image_layers

            source, atlas, report, donor, donor_dll = build_image_layers(
                source,
                [p.resolve(strict=True) for p in images],
                work,
                image_defaults,
                anchor_job=anchor_job,
                opacity=opacity,
                callback=callback,
                canvas=canvas,
                style_profile=style_profile,
                placed_layers=(
                    dict(layers=placed_layers, arguments=draft_arguments)
                    if draft_arguments and placed_layers
                    else placed_layers
                ),
                animate_first=animate_first,
            )
            callback = None
            if donor and donor.name not in load_order:
                stage_package(donor, target, donor_dll)
                load_order.append(donor.name)
            stage_package(atlas, target)
            load_order.append(atlas.name)
        elif callback_source:
            from rui_callback_source import IDENTIFIER, build_callback

            name = private_name or project.get('name', '')
            if not IDENTIFIER.fullmatch(name):
                raise ValueError('Choose an identifier for the native callback export.')
            if private_name and name.casefold() == project.get('name', '').casefold():
                raise ValueError('Choose a distinct name for the private widget.')
            source_rpak = work / (name + '.rpak')
            report = recompile_project(
                source,
                source_rpak,
                image_defaults=image_defaults,
                with_module=True,
                private_name=private_name,
                authored_callback=True,
            )
            report['callback_exports'] = build_callback(
                callback_source,
                work,
                source_rpak.with_suffix('.dll'),
                name,
                report['transform_program_bytes'],
                project['native_version'],
            )
            report['weapon_ui_route'] = f'ui/{name}'
            source = source_rpak
        elif private_name:
            from rui_image_layer import callback_owner, compile_callback

            name = project.get('name', '')
            if (
                not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]{0,62}', private_name)
                or private_name.casefold() == name.casefold()
            ):
                raise ValueError('Choose a distinct identifier for the private widget.')
            if not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*', name):
                raise ValueError('The source callback name is invalid.')
            module, donor, donor_dll = callback_owner(project, callback)
            if not re.fullmatch(r'[A-Za-z0-9_.-]+[.]dll', module, re.IGNORECASE):
                raise ValueError('The source callback module name is invalid.')
            from native_analysis import Image

            origin = project.get('source')
            verified_dll = donor_dll or (Path(origin).with_name(module) if origin else None)
            if (
                not verified_dll
                or not verified_dll.is_file()
                or not any(
                    item['name'] == name and not item['forwarder']
                    for item in Image(verified_dll).inventory()['exports']
                )
            ):
                raise ValueError('Locate the layout’s original RPAK and matching native callback DLL.')
            if donor and donor.name not in load_order:
                stage_package(donor, target, donor_dll)
                load_order.append(donor.name)
            source_rpak = work / (private_name + '.rpak')
            report = recompile_project(
                source, source_rpak, image_defaults=image_defaults, with_module=True, private_name=private_name
            )
            wrapper = work / 'rui_private.cpp'
            wrapper.write_text(
                '#define WIN32_LEAN_AND_MEAN\n#include <windows.h>\n'
                'using Callback = void (*)(void*, void*, void*, char*);\n'
                'static void forward(const char* exportName, void* api, void* globals, void* instance, char* data) {\n'
                f'    const HMODULE module = GetModuleHandleW(L"{module}");\n'
                '    if (module) if (const auto fn = reinterpret_cast<Callback>(GetProcAddress(module, exportName)))\n'
                '        fn(api, globals, instance, data);\n}\n'
                + ''.join(
                    f'extern "C" __declspec(dllexport) void {private_name}{suffix}'
                    '(void* api, void* globals, void* instance, char* data) {\n'
                    f'    forward("{name}{suffix}", api, globals, instance, data);\n}}\n'
                    for suffix in ('', '__hidden')
                ),
                encoding='ascii',
            )
            compile_callback(work, wrapper, source_rpak.with_suffix('.dll'))
            report.update(callback_owner=module, weapon_ui_route=f'ui/{private_name}')
            source, callback = source_rpak, None
        elif source.suffix.lower() == '.json':
            name = project.get('name', '')
            if not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*', name):
                raise ValueError('The project must contain a valid RPAK filename in its asset name.')
            if callback is None and source.with_name(name + '.dll').is_file():
                callback = source.with_name(name + '.dll')
            if project.get('source_flags', 0) & 1 and callback is None:
                source_package = project.get('source')
                if isinstance(source_package, str):
                    auto_callback = Path(source_package).with_suffix('.dll')
                    if auto_callback.is_file():
                        callback = auto_callback
                if callback is None:
                    raise ValueError('This project came from a module-enabled RPAK. Select its callback DLL.')
            source_rpak = work / (name + '.rpak')
            report = recompile_project(
                source, source_rpak, image_defaults=image_defaults, with_module=callback is not None
            )
            source = source_rpak
        elif source.suffix.lower() != '.rpak':
            raise ValueError('Select a native control.json or a compiled Season 3 RPAK.')
        if callback:
            callback = callback.resolve(strict=True)
        stage_package(source, target, callback)
        load_order.append(source.name)
        if report.get('motion_layers'):
            from rui_motion_driver import build_driver, write_script

            controller = build_driver(work, source.stem)
            stage_package(controller, target)
            load_order.append(controller.name)
            report['squirrel'] = write_script(
                result, source.stem, controller.stem, report['motion_layers'], report.get('motion_arguments')
            )
        if project.get('script_placement') or private_name:
            from rui_script import generate

            placement = dict(project.get('script_placement', {}))
            if report.get('weapon_ui_route'):
                placement['asset'] = report['weapon_ui_route']
            script = generate(
                dict(
                    project,
                    name=source.stem if report.get('weapon_ui_route') else project['name'],
                    script_placement=placement,
                )
            )
            (result / 'rui_placement.gnut').write_text(script, encoding='utf-8')
            report['placement_script'] = 'rui_placement.gnut'
        (target / 'preload.rson').write_text(
            'Paks:\n[\n' + ''.join(f'    {name}\n' for name in load_order) + ']\n', encoding='ascii'
        )
        receipt = {key: value for key, value in report.items() if key != 'output'}
        receipt.update(
            output=str(output),
            load_order=load_order,
            files=sorted(p.name for p in target.iterdir()),
            runtime='Requires stock Season 3 UI resources. Merge preload.rson into your mod if it already has one.',
        )
        (result / 'ui-bundle.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
        result.rename(output)
    return receipt
