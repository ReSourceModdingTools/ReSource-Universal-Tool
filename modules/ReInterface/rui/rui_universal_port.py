"""General v30-to-v39 layout conversion with original retail callback programs."""

import hashlib
import json
import re
import shutil
import subprocess
from pathlib import Path

from rui_atlas_port import build_atlas_recipe
from rui_pack import recompile_project
from rui_retail_bridge import build_bridge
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
    compile_adapters=True,
):
    """Convert by format and ABI, without a counterpart-name lookup or widget list."""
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
    output.mkdir(parents=True)
    paks = output / 'paks/Win64'
    paks.mkdir(parents=True)
    wanted = set(additional_images)
    widgets = []
    widget_paks = []
    for widget, retail in retail_projects(source, selected, output / 'projects/retail', decoder):
        if not re.fullmatch(r'[A-Za-z0-9_]+', widget):
            raise ValueError('Retail callback export is not a supported C identifier.')
        fingerprint = hashlib.sha256((retail['guid'] + str(source)).encode()).hexdigest()[:8]
        private_name = (name + '_' + widget)[:54] + '_' + fingerprint
        converted = convert_layout(Path(retail['project']), output / 'projects/s3' / widget, private_name)
        report = recompile_project(
            Path(converted['project']), paks / (private_name + '.rpak'), private_name=private_name, with_module=True
        )
        bridge = None  # Compile once below, after imported sprite ownership is known.
        bindings = retail.get('preview_bindings', {})
        wanted.update(bindings.get('images', {}).values())
        wanted.update(bindings.get('image_dependencies', []))
        widget_paks.append(private_name + '.rpak')
        widgets.append(
            dict(
                source_name=widget,
                name=private_name,
                route='ui/' + private_name,
                guid=report['guid'],
                source_layout_preserved=True,
                source_instance_bytes=converted['retail_conversion']['source_instance_bytes'],
                target_instance_bytes=converted['counts']['instance_bytes'],
                job_offsets=converted['retail_conversion']['job_offsets'],
                callback=bridge,
                argument_hash_changes=converted['retail_conversion']['argument_hash_changes'],
                dynamic_image_inputs=bindings.get('unbound_images', []),
                binding_warning=retail.get('preview_binding_error'),
            )
        )
    source_images = atlas_catalog([source, *resources], output / 'resource_sources/retail') if wanted else {}
    target_images = atlas_catalog([*targets, *target_resources], output / 'resource_sources/s3') if wanted else {}
    missing = {image for image in wanted if not sprite_source(target_images, image)}
    unavailable = sorted(image for image in missing if not sprite_source(source_images, image))
    image_aliases = {image: name + '/' + image for image in sorted(missing - set(unavailable))}
    # Keep imported sprite identities private even when no target installation
    # was supplied. Other mods may already import any of these source images.
    for widget in widgets:
        control = output / 'projects/s3' / widget['source_name'] / 'control.json'
        project = json.loads(control.read_text())
        widget['callback'] = build_bridge(
            project,
            source_dll,
            output / 'callback_builds' / widget['source_name'],
            paks,
            image_aliases=image_aliases,
            compile_adapter=compile_adapters,
        )
    grouped = {}
    for image in sorted(missing - set(unavailable)):
        grouped.setdefault(sprite_source(source_images, image), []).append(image)
    atlas_paks = []
    imported = []
    repackage_dll = HOME / 'modules/RePackage/repackage/bin/RePackage.Port.dll'
    repackage = (
        [str(DOTNET), str(repackage_dll)]
        if repackage_dll.exists()
        else [str(HOME / 'modules/RePackage/repackage/bin/RePackage.exe')]
    )
    for index, (metadata, images) in enumerate(grouped.items()):
        atlas_name = f'{name}_images_{index}'
        recipe = build_atlas_recipe(
            metadata,
            output / 'atlas_builds' / str(index),
            atlas_name,
            {sprite_hash(image): image for image in images},
            image_aliases=image_aliases,
        )
        packed = subprocess.run(
            [*repackage, str(recipe)],
            capture_output=True,
            text=True,
            timeout=120,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        if packed.returncode:
            raise ValueError((packed.stderr + packed.stdout)[-4000:])
        leaf = atlas_name + '.rpak'
        shutil.copyfile(recipe.parent / 'packed' / leaf, paks / leaf)
        atlas_paks.append(leaf)
        imported.extend(images)
    load_order = atlas_paks + widget_paks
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
        imported_images=imported,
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
