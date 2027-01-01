"""Convert retail TF2 widgets through matching S3-native callback/layout adapters.

Callbacks are executable programs, not a version tag. This route uses a matching
S3 implementation and imports missing retail sprites without loading a TF2 DLL
in Apex. Widgets without a target implementation are reported as unsupported.
"""

import hashlib
import json
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
import package_listings

if (porting := str(Path(__file__).resolve().parents[3] / 'modules/RePort/porting')) not in sys.path:
    sys.path.append(porting)
from resource_model.concurrency import ProgramPool  # noqa: E402
from rui_atlas_port import build_atlas_recipe
from rui_pack import recompile_project
from rui_unpack import decompile_project, list_native_widgets

HOME = Path(__file__).resolve().parents[3]
DOTNET = HOME / 'build/dotnet/dotnet.exe'  # the .NET runtime RUT ships


def sprite_hash(name):
    from rui_image_layer import asset_path_guid

    guid = asset_path_guid(name.replace('\\', '/'))
    return f'{((guid >> 32) ^ guid) & 0xffffffff:08x}'


def sprite_source(catalog, name):
    """Release atlases may retain the runtime hash while omitting dev names."""
    return catalog.get(name) or catalog.get('hash32:' + sprite_hash(name))


def run_json(arguments):
    """Use the existing native exporter; keep failures visible to the caller."""
    result = subprocess.run(
        [str(x) for x in arguments],
        capture_output=True,
        text=True,
        errors='replace',
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if result.returncode:
        raise ValueError((result.stderr + result.stdout)[-4000:])
    return json.loads(result.stdout)


def atlas_catalog(packages, destination, failed=None):
    """Index exported sprite names once per package, in caller-specified order.

    A package that cannot be read is named, also in failed, a dict of {package: cause}, and the images of the others are there."""
    host = HOME / 'build/resource_universal.exe'
    packages = list(dict.fromkeys(Path(p).resolve(strict=True) for p in packages))

    def inventory(paths):
        return package_listings.assets(run_json([host, 'list', *paths, '--format', 'json']))

    unread = {}
    # Callback-only RUI packages legitimately contain no atlases.
    drawn = {row['package'] for row in package_listings.listed(host, packages, inventory, failed=unread) if row['type'] == 'uimg'}

    def export(package):
        key = hashlib.sha256(str(package).casefold().encode()).hexdigest()[:10]
        folder = destination / (package.stem + '_' + key)
        # ReSearch exports the original atlas DDS with each metadata document.
        try:
            run_json([host, 'export', package, '--all', '--type', 'uimg', '--out', folder])
        except (OSError, ValueError) as error:
            unread[package] = str(error)
        return [(p, json.loads(p.read_text(encoding='utf-8'))) for p in sorted(folder.rglob('*.json'))] if folder.exists() else []

    result = {}
    with ProgramPool(name='export') as pool:
        exported = list(pool.map(export, [p for p in packages if str(p) in drawn]))
    if packages and len(unread) == len(packages):
        raise ValueError('No package with images could be read: ' + '; '.join(f'{p}: {cause}' for p, cause in unread.items()))
    for package, cause in unread.items():
        print(f'Images not read: {package}: {cause}', file=sys.stderr)
    if failed is not None:
        failed.update(unread)
    for documents in exported:
        for metadata, data in documents:
            if data.get('type') != 'uimg':
                continue
            names = data['columns'].index('name')
            hashes = data['columns'].index('hash')
            for row in data['rows']:
                result.setdefault('hash32:' + row[hashes].lower().removeprefix('0x'), metadata)
                if row[names] and not row[names].startswith('0x'):
                    result.setdefault(row[names], metadata)
    return result


def argument_map(source, target):
    """Describe argument correspondences using retained name-pool positions.

    Native descriptor hashes are salted per widget cluster. Never copy source
    offsets or compare those hashes across titles. This map is advisory and does
    not rewrite a callback's storage contract.
    """
    mapped = []
    for row in source.get('argument_descriptors', []):
        if not row.get('kind'):
            continue
        matches = [
            other
            for other in target.get('argument_descriptors', [])
            if other.get('kind') == row['kind'] and other.get('name_offset') == row.get('name_offset')
        ]
        mapped.append(
            dict(
                name=row.get('name'),
                source_offset=row['offset'],
                target_offset=matches[0]['offset'] if len(matches) == 1 else None,
                type=row.get('type'),
                evidence='matching name-pool offset and type',
                applied=False,
            )
        )
    return mapped


@rut_job_log.tracked('interface')
def convert_retail(
    source,
    targets,
    output,
    *,
    assets=(),
    all_widgets=False,
    resources=(),
    target_resources=(),
    name='resource_retail_rui',
):
    """Build target-native widgets plus exact missing retail atlas dependencies.

    This is the counterpart-adapter route. It deliberately retains target-native
    layouts and callbacks, rather than pretending TF2 machine code or v30 byte
    offsets can execute unchanged in S3. Reports distinguish missing runtime
    inputs, missing resources and widgets requiring a new callback adapter.
    """
    source = Path(source).resolve(strict=True)
    targets = [Path(p).resolve(strict=True) for p in targets]
    output = Path(output).resolve()
    if output.exists():
        raise ValueError('Choose a new conversion output folder.')
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', name):
        raise ValueError('Package name must be an identifier.')
    if not targets:
        raise ValueError('Supply at least one S3 target package.')
    decoder = HOME / 'build/resource_universal.exe'
    source_widgets = {row['name']: row for row in list_native_widgets(source, decoder)}
    target_widgets = {}
    for package in targets:
        for row in list_native_widgets(package, decoder):
            target_widgets.setdefault(row['name'], package)
    selected = list(source_widgets) if all_widgets else list(dict.fromkeys(assets))
    if not selected:
        raise ValueError('Select --asset or --all.')
    unknown = set(selected) - source_widgets.keys()
    if unknown:
        raise ValueError('Widgets absent from retail source: ' + ', '.join(sorted(unknown)))
    output.mkdir(parents=True)
    paks = output / 'paks/Win64'
    paks.mkdir(parents=True)
    wanted = set()
    reports = []
    load_order = []
    for widget in selected:
        if not re.fullmatch(r'[A-Za-z0-9_]+', widget):
            raise ValueError('Widget name cannot be used as an output filename.')
        if widget not in target_widgets:
            reports.append(
                dict(name=widget, status='needs_callback_adapter', reason='No matching S3-native widget was supplied.')
            )
            continue
        source_project = decompile_project(source, output / 'projects/retail' / widget, asset=widget, decoder=decoder)
        target_project = decompile_project(
            target_widgets[widget], output / 'projects/s3' / widget, asset=widget, decoder=decoder
        )
        if source_project['native_version'] != 30 or target_project['native_version'] != 39:
            raise ValueError('Conversion requires retail v30 input and S3 v39 target.')
        bindings = target_project.get('preview_bindings', {})
        wanted.update(bindings.get('images', {}).values())
        warnings = []
        if bindings.get('unbound_images') or target_project.get('preview_binding_error'):
            warnings.append('Some image bindings could not be statically resolved.')
        callback = target_widgets[widget].with_suffix('.dll')
        if not callback.is_file():
            reports.append(dict(name=widget, status='missing_target_callback', callback=str(callback)))
            continue
        # The target module is installed with Apex. The converter emits no TF2
        # callback DLL and never attempts to run TF2 utility-table slots in S3.
        recompile_project(Path(target_project['project']), paks / (widget + '.rpak'))
        load_order.append(widget + '.rpak')
        reports.append(
            dict(
                name=widget,
                status='converted_with_target_adapter',
                route='ui/' + widget,
                source_version=30,
                target_version=39,
                target_package=str(target_widgets[widget]),
                target_callback=str(callback),
                source_layout_preserved=False,
                argument_map=argument_map(source_project, target_project),
                warnings=warnings,
            )
        )
    source_packages = [source, *resources]
    target_packages = [*targets, *target_resources]
    source_images = target_images = {}
    if wanted:
        # Source and target catalogs export into separate folders through independent processes.
        with ThreadPoolExecutor(max_workers=2) as pool:
            source_job = pool.submit(atlas_catalog, source_packages, output / 'resource_sources/retail')
            target_job = pool.submit(atlas_catalog, target_packages, output / 'resource_sources/s3')
            source_images, target_images = source_job.result(), target_job.result()
    missing = {image for image in wanted if not sprite_source(target_images, image)}
    unavailable = sorted(image for image in missing if not sprite_source(source_images, image))
    grouped = {}
    for image in sorted(missing - set(unavailable)):
        grouped.setdefault(sprite_source(source_images, image), []).append(image)
    managed_packer = (Path(__file__).resolve().parents[3] / 'modules/RePackage/repackage/bin/RePackage.Port.dll')

    def pack_atlas(index, metadata, images):
        atlas_name = f'{name}_images_{index}'
        recipe = build_atlas_recipe(
            metadata, output / 'atlas_builds' / str(index), atlas_name, {sprite_hash(image): image for image in images}
        )
        result = subprocess.run(
            [str(DOTNET), str(managed_packer), str(recipe)],
            capture_output=True,
            text=True,
            errors='replace',
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        if result.returncode:
            raise ValueError((result.stderr + result.stdout)[-4000:])
        filename = atlas_name + '.rpak'
        shutil.copyfile(recipe.parent / 'packed' / filename, paks / filename)
        return filename

    # Each atlas builds in its own folder; results keep the deterministic group order.
    groups = list(grouped.items())
    with ProgramPool(name='pack atlas') as pool:
        jobs = [pool.submit(pack_atlas, index, metadata, images) for index, (metadata, images) in enumerate(groups)]
        atlas_paks = [job.result() for job in jobs]
    imported = [image for _, images in groups for image in images]
    load_order = atlas_paks + load_order
    (paks / 'preload.rson').write_text(
        'Paks:\n[\n' + ''.join('    ' + item + '\n' for item in load_order) + ']\n', encoding='utf-8'
    )
    # Mod IDs prohibit digits, unlike filenames and identifiers used by assets.
    mod_id = ''.join(ch for ch in name if ch.isalpha() or ch == '_') or 'ResourceRetailRui'
    (output / 'mod.vdf').write_text(
        '"Mod"\n{\n' + f'    "id" "{mod_id}"\n    "name" "{name}"\n'
        '    "description" "Retail RUI target-native counterpart conversion"\n'
        '    "author" "ReSource"\n    "version" "1.0.0"\n}\n',
        encoding='utf-8',
    )
    report = dict(
        schema='resource-retail-rui-conversion-v1',
        mode='target-native-counterpart',
        widgets=reports,
        imported_images=imported,
        missing_images=unavailable,
        runtime_verified=False,
        load_order=load_order,
        limitations=[
            'Source-specific layout edits and TF2-only callback behavior require a target callback adapter.',
            'Dynamic image, text, font, nested-widget and render-target inputs can require additional resources '
            'or runtime data.',
            'Argument correspondence is reported, not used to rewrite callback offsets.',
        ],
    )
    report['valid'] = (
        bool(load_order)
        and not unavailable
        and all(row['status'] == 'converted_with_target_adapter' for row in reports)
    )
    (output / 'conversion.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    return report
