"""General v30-to-v39 layout conversion with original retail callback programs."""

from functools import lru_cache
import hashlib
import json
import os
import re
import struct
import subprocess
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402

from rui_adapter import write_adapter
from rui_atlas_port import build_atlas_recipe, compact_atlas_recipes, consolidate_atlas_recipes
from rui_consolidate import consolidate_packages
from rui_fonts import face_slots
from rui_pack import recompile_project
from rui_retail_bridge import adapter_widget, install_program
from rui_retail_converter import DOTNET, HOME, atlas_catalog, sprite_hash, sprite_source
from rui_retail_layout import convert_layout
from rui_unpack import (
    list_native_widgets,
    open_native_package,
    native_catalog,
    native_index,
    extract_native,
    write_native_project,
)


def retail_projects(source, selected, output, decoder):
    """Decode the package once for the whole batch and retain source evidence."""
    from rui_preview_bindings import collect_preview_bindings

    with open_native_package(source, decoder) as (package, flags):
        catalog = native_catalog(package)
        index = native_index(package, catalog)
        digest = hashlib.sha256(package.data).hexdigest()
        for widget in selected:
            sections, report = extract_native(package, widget, catalog, index)
            report.update(source=str(source), source_flags=flags, decoded_sha256=digest)
            try:
                report['preview_bindings'] = collect_preview_bindings(source, sections, report)
            except Exception as error:
                report['preview_binding_error'] = str(error)
            yield widget, write_native_project(output / widget, sections, report)


def private_name(prefix, widget, guid, digest):
    """The name of a converted widget. digest is the SHA-256 of the decoded package, so every PC gets the same name."""
    return (prefix + '_' + widget)[:54] + '_' + hashlib.sha256((guid + digest).encode()).hexdigest()[:8]


@lru_cache(maxsize=1)  # every mod of a job asks the same package
def _widgets(source, state):
    with open_native_package(source, HOME / 'build/resource_universal.exe') as (package, _):
        digest = hashlib.sha256(package.data).hexdigest()
        return digest, {widget: f'0x{guid:016X}' for guid, widget in native_catalog(package).items()}


def widget_names(source, assets, name):
    """{widget: converted name} without converting anything."""
    source = Path(source).resolve(strict=True)
    stat = os.stat(source)
    digest, guids = _widgets(source, (stat.st_size, stat.st_mtime_ns))
    if missing := set(assets) - guids.keys():
        raise ValueError('Not in ' + Path(source).name + ': ' + ', '.join(sorted(missing)))
    return {widget: private_name(name, widget, guids[widget], digest) for widget in assets}


@rut_job_log.tracked('atlas pack', name=2, note=lambda r, *a, **k: f'{len(r)} packages')
def pack_atlases(recipes, output, name):
    """Pack UIMG recipes into as few atlases as their formats allow. Returns the packages in load order."""
    paks, manifests, groups = output / 'paks/Win64', [], {}
    for manifest in map(Path, consolidate_atlas_recipes(recipes, output / 'atlas_shared', name + '_shared')['manifests']):
        document = json.loads(manifest.read_text())
        sheet = (Path(document['assetsDir']) / document['files'][0]['atlas']).with_suffix('.dds')
        with sheet.open('rb') as stream:
            head = stream.read(148)
        bc7 = head[84:88] == b'DX10' and struct.unpack_from('<I', head, 128)[0] in (98, 99)
        groups.setdefault(head[128:132] if bc7 else manifest, []).append(manifest)
    for key, group in groups.items():
        if isinstance(key, bytes):
            try:
                folder = output / 'atlas_packed' / str(len(manifests))
                manifests += compact_atlas_recipes(group, folder, f'{name}_images_{len(manifests)}')['manifests']
                continue
            except ValueError:  # too large for 1 texture, or an unusual sheet: keep the sheets as they are
                pass
        manifests += group
    tool = HOME / 'modules/RePackage/repackage/bin/RePackage.Port.dll'
    command = [DOTNET, tool] if tool.exists() else [tool.with_name('RePackage.exe')]
    names = []
    for index, manifest in enumerate(map(Path, manifests)):
        document = json.loads(manifest.read_text())
        document.update(name=f'{name}_images_{index}', outputDir=str(paks))
        document['files'][0]['_path'] = f'ui_image/atlases/{name}_images_{index}.rpak'
        manifest.write_text(json.dumps(document))
        packed = subprocess.run(
            [str(part) for part in (*command, manifest)], capture_output=True, text=True, errors='replace',
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        names.append(document['name'] + '.rpak')
        if packed.returncode or not (paks / names[-1]).is_file():
            raise ValueError((packed.stderr + packed.stdout)[-4000:] or 'The atlas could not be packed.')
    return names


def text_images(program):
    """The images that the format texts of a callback program name: %$rui/image%."""
    return {name.decode() for name in re.findall(rb'%\$([!-$&-~]+)%', Path(program).read_bytes())}


@rut_job_log.tracked('interface')
def convert_universal(
    source,
    output,
    *,
    assets=(),
    all_widgets=False,
    resources=(),
    targets=(),
    target_resources=(),
    name='resource_retail_rui',
    callback=None,
    additional_images=(),
    layout_options=None,
    also_named=None,
    more_widgets=(),
    more_atlases=(),
    source_images=None,
    target_images=None,
    faces=None,
):
    """Convert by format and ABI, without a counterpart-name lookup or widget list.

    layout_options {widget: keyword arguments of convert_layout} adds compatibility inputs.
    also_named {widget: names} gives a widget more names, for mods that were made with another name of it.
    more_widgets [(package, adapter_widget row)] and more_atlases [UIMG recipe] go into the same packages.
    source_images is atlas_catalog([source, *resources]) and target_images atlas_catalog([*targets, *target_resources])
    when the caller already made them.
    faces is rui_fonts.face_slots(source, the ui packages of the target). Without it the targets that have fonts decide.
    """
    source = Path(source).resolve(strict=True)
    output = Path(output).resolve()
    if output.exists():
        raise ValueError('Choose a new conversion output folder.')
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]{0,30}', name):
        raise ValueError('Choose an identifier prefix of at most 31 characters.')
    decoder = HOME / 'build/resource_universal.exe'
    catalog = {row['name']: row for row in list_native_widgets(source, decoder)}
    selected = list(catalog) if all_widgets else list(dict.fromkeys(assets))
    if not selected or set(selected) - catalog.keys():
        raise ValueError('Select retail widget names with --asset or use --all.')
    source_dll = Path(callback).resolve(strict=True) if callback else source.with_suffix('.dll')
    if not source_dll.is_file():
        raise ValueError('Locate the matching retail callback DLL with --callback.')
    # Validate every input before creating the output folder so a rejected run leaves nothing behind.
    if any(not isinstance(image, str) or not image or "\0" in image for image in additional_images):
        raise ValueError('Additional image inputs must be exact nonempty resource names.')
    if faces is None:
        faces = face_slots(source, targets) if targets else {}
    output.mkdir(parents=True)
    paks = output / 'paks/Win64'
    paks.mkdir(parents=True)
    (output / 'widgets').mkdir()
    wanted = set(additional_images)
    widgets = []
    widget_paks = []
    projects = []
    for widget, retail in retail_projects(source, selected, output / 'projects/retail', decoder):
        if not re.fullmatch(r'[A-Za-z0-9_]+', widget):
            raise ValueError('Retail callback export is not a supported C identifier.')
        own_name = private_name(name, widget, retail['guid'], retail['decoded_sha256'])
        names = list(dict.fromkeys([own_name, *(also_named or {}).get(widget, ())]))
        for index, each in enumerate(names):
            project = convert_layout(
                Path(retail['project']), output / 'projects/s3' / widget / str(index), each, faces=faces, **(layout_options or {}).get(widget, {})
            )
            packed = recompile_project(Path(project['project']), output / 'widgets' / (each + '.rpak'), private_name=each, with_module=True)
            widget_paks.append(output / 'widgets' / (each + '.rpak'))
            projects.append(project)
            if not index:
                converted, report = project, packed
        bindings = retail.get('preview_bindings', {})
        wanted.update(bindings.get('images', {}).values())
        wanted.update(bindings.get('image_dependencies', []))
        widgets.append(
            dict(
                source_name=widget,
                name=own_name,
                other_names=names[1:],
                route='ui/' + own_name,
                guid=report['guid'],
                source_layout_preserved=True,
                source_instance_bytes=converted['retail_conversion']['source_instance_bytes'],
                target_instance_bytes=converted['counts']['instance_bytes'],
                job_offsets=converted['retail_conversion']['job_offsets'],
                argument_hash_changes=converted['retail_conversion']['argument_hash_changes'],
                dynamic_image_inputs=bindings.get('unbound_images', []),
                binding_warning=retail.get('preview_binding_error'),
            )
        )
    if source_images is None:
        source_images = atlas_catalog([source, *resources], output / 'resource_sources/retail') if wanted else {}
    if target_images is None:
        target_images = atlas_catalog([*targets, *target_resources], output / 'resource_sources/s3') if wanted else {}
    # A text that the widget code builds names its images itself (%$rui/image%): those keep their own name, so the target's own one stays.
    in_text = text_images(source_dll)
    # Any other image of the target game with the same name can be another picture, so it only stands in when the source has none.
    ours = sorted(image for image in wanted if sprite_source(source_images, image) and not (image in in_text and sprite_source(target_images, image)))
    unavailable = sorted(image for image in wanted - set(ours) if not sprite_source(target_images, image))
    image_aliases = {image: image if image in in_text else name + '/' + image for image in ours}
    # Imported sprite identities stay private even when no target installation
    # was supplied. Other mods may already import any of these source images.
    program = install_program(source_dll, paks)
    rows = [adapter_widget(project, program, image_aliases=image_aliases) for project in projects]
    consolidate_packages([*widget_paks, *(pak for pak, _ in more_widgets)], paks / f'{name}_widgets.rpak')
    adapter = write_adapter(paks / f'{name}_widgets.dll', [*rows, *(row for _, row in more_widgets)])
    grouped = {}
    for image in ours:
        grouped.setdefault(sprite_source(source_images, image), []).append(image)
    recipes = [
        build_atlas_recipe(
            metadata,
            output / 'atlas_builds' / str(index),
            f'{name}_source_{index}',
            {sprite_hash(image): image for image in images},
            image_aliases=image_aliases,
        )
        for index, (metadata, images) in enumerate(grouped.items())
    ]
    recipes += more_atlases
    load_order = (pack_atlases(recipes, output, name) if recipes else []) + [f'{name}_widgets.rpak']
    (paks / 'preload.rson').write_text('Paks:\n[\n' + ''.join('    ' + p + '\n' for p in load_order) + ']\n')
    mod_id = ''.join(ch for ch in name if ch.isalpha() or ch == '_') or 'ResourceRetailRui'
    (output / 'mod.vdf').write_text(
        '"Mod"\n{\n' + f'    "id" "{mod_id}"\n    "name" "{name}"\n'
        '    "description" "Converted retail RUI layouts and callback compatibility bridge"\n'
        '    "author" "ReSource"\n    "version" "1.0.0"\n}\n'
    )
    report = dict(
        schema='resource-retail-rui-conversion-v2',
        mode='universal-v30-v39-bridge',
        valid=not unavailable,
        runtime_verified=False,
        widgets=widgets,
        imported_images=sorted(image_aliases),
        adapter=adapter,
        program=program['module'],
        missing_images=unavailable,
        load_order=load_order,
        target_counterpart_required=False,
        image_aliases=image_aliases,
        limitations=[
            'Runtime uses the classic S3 utility-table profile; other Apex revisions require their own ABI profile.',
            'Dynamic image/text/font inputs still require caller-supplied values and resources.',
            'Cross-title font registry and direct instance-prefix accesses require runtime verification.',
        ],
    )
    (output / 'conversion.json').write_text(json.dumps(report, indent=2) + '\n')
    return report
