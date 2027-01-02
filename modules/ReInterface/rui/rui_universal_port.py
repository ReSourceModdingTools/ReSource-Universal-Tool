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
import rut_paths  # noqa: E402

rut_paths.bootstrap()
from universal_resources import program_jobs, python_jobs  # noqa: E402

from rui_adapter import write_adapter
from rui_atlas_port import build_atlas_recipe, compact_atlas_recipes, consolidate_atlas_recipes
from rui_consolidate import consolidate_packages
from rui_fonts import face_slots
from rui_native_layout import ARGUMENT_TYPES
from rui_pack import recompile_project
from rui_retail_bridge import adapter_widget, install_program
from rui_preview_bindings import text_images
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

IMAGE_ARGUMENT = ARGUMENT_TYPES.index('Image')


def retail_projects(source, selected, output, decoder):
    """(widget, project) of each. The package is decoded once for the whole batch, and its source is noted."""
    rows = []
    with open_native_package(source, decoder) as (package, flags):
        catalog = native_catalog(package)
        index = native_index(package, catalog)
        digest = hashlib.sha256(package.data).hexdigest()
        for widget in selected:
            sections, report = extract_native(package, widget, catalog, index)
            report.update(source=str(source), source_flags=flags, decoded_sha256=digest)
            rows.append((source, output / widget, sections, report))
    return list(zip(selected, python_jobs(_retail_project, rows)))


def _retail_project(row):
    from rui_preview_bindings import collect_preview_bindings

    source, folder, sections, report = row
    try:
        report['preview_bindings'] = collect_preview_bindings(source, sections, report)
    except Exception as error:
        report['preview_binding_error'] = str(error)
    return write_native_project(folder, sections, report)


def _target_project(row):
    control, folder, name, options = row
    return convert_layout(control, folder, name, **options)


def _packed_project(row):
    control, output, name, defaults = row
    return recompile_project(control, output, private_name=name, with_module=True, image_defaults=defaults)['guid']


def private_name(prefix, widget, guid, digest):
    """The name of a converted widget. digest is the SHA-256 of the decoded package, so every PC gets the same name."""
    return (prefix + '_' + widget)[:54] + '_' + hashlib.sha256((guid + digest).encode()).hexdigest()[:8]


@lru_cache(maxsize=1)  # every mod of a job asks the same package
def _widgets(source, state):
    with open_native_package(source, rut_paths.HOST) as (package, _):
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


NAME_POOL = 0xFFFF  # an atlas points at each image name with 16 bits


def _by_name_pool(manifests, folder):
    """Lists of UIMG recipes, each with no more image names than 1 atlas can hold. A recipe on the border is cut in 2."""
    lists, room = [[]], NAME_POOL
    for manifest in manifests:
        document = json.loads(Path(manifest).read_text())
        entry = document['files'][0]
        images, slices, start = entry['images'], entry.get('sliceDescriptors', []), 0
        cuts = []
        for at, image in enumerate(images):
            size = len(image['path'].encode()) + 1
            if size >= room and (at > start or lists[-1]):
                cuts.append((lists[-1], start, at))
                lists.append([])
                start, room = at, NAME_POOL
            room -= size
        cuts.append((lists[-1], start, len(images)))
        for target, first, last in cuts:
            if last - first == len(images):
                target.append(manifest)
            elif last > first:  # the images with slices come first, so both lists are cut at the same place
                part = {**entry, 'images': images[first:last], 'sliceDescriptors': slices[first:last]}
                part['unkCount'] = len(part['sliceDescriptors'])
                folder.mkdir(parents=True, exist_ok=True)
                path = folder / f'{Path(manifest).stem}_{len(list(folder.iterdir()))}.json'
                path.write_text(json.dumps({**document, 'files': [part]}))
                target.append(path)
    return lists


@rut_job_log.tracked('atlas pack', name=2, note=lambda r, *a, **k: f'{len(r)} packages')
def pack_pictures(pictures, output, name):
    """The paks with these pictures, {image name: (width, height, RGBA pixels)}, on 1 sheet.

    The pixels go in as they are. A style with premultiplied 1, such as the one for the icon of the Titan meter, takes the color
    as already multiplied by alpha (in linear light): straight alpha shows there as a solid shape with hard edges.
    """
    edge = 4  # the empty border that keeps a picture apart from the next one
    side = max(width for width, _, _ in pictures.values()) + 2 * edge
    sheet, images = bytearray(side * edge * 4), []
    for path, (width, height, pixels) in pictures.items():
        images.append(dict(path=path, posX=edge, posY=len(sheet) // (side * 4), width=width, height=height))
        for row in range(height):
            sheet += bytes(edge * 4) + pixels[row * width * 4 : (row + 1) * width * 4] + bytes((side - edge - width) * 4)
        sheet += bytes(side * edge * 4)
    header = struct.pack('<4s7I44x2I4s20x5I', b'DDS ', 124, 0x100F, len(sheet) // (side * 4), side, side * 4, 0, 1, 32, 4, b'DX10', 0x1000, 0, 0, 0, 0)
    header += struct.pack('<5I', 29, 3, 0, 1, 0)  # RGBA8 sRGB, 2D
    return [output / 'paks/Win64' / pak for pak in pack_atlases([_sheet_recipe(header + sheet, images, output, name)], output, name)]


def _sheet_recipe(sheet, images, output, name):
    """The UIMG recipe of 1 DDS with these images."""
    output, atlas = Path(output), Path(f'texture/atlases/{name}')
    (output / atlas).parent.mkdir(parents=True, exist_ok=True)
    (output / atlas.with_suffix('.dds')).write_bytes(sheet)
    entry = dict(_type='uimg', _path=f'ui_image/atlases/{name}.rpak', atlas=f'{atlas.as_posix()}.rpak', unkCount=0, images=images)
    recipe = output / f'{name}_pictures.json'
    recipe.write_text(json.dumps(dict(name=name, version=8, keepDevOnly=True, assetsDir=str(output), files=[entry])), encoding='utf-8')
    return recipe


@rut_job_log.tracked('atlas pack', name=2, note=lambda r, *a, **k: f'{len(r)} packages')
def pack_sheets(sheets, output, name, seen={}):
    """The paks with these pictures, {image name: DDS}, each with its own sheet, so that it can also repeat.
    seen: {image name: how much of its height is the picture, from the top}, all of it for the others."""
    recipes = []
    for at, (path, sheet) in enumerate(sheets.items()):
        height, width = struct.unpack_from('<2I', sheet, 12)
        recipes.append(_sheet_recipe(sheet, [dict(path=path, posX=0, posY=0, width=width, height=max(1, round(height * seen.get(path, 1))))], output, f'{name}_{at}'))
    return [Path(output) / 'paks/Win64' / pak for pak in pack_atlases(recipes, Path(output), name)]


def pack_atlases(recipes, output, name):
    """Pack UIMG recipes into as few atlases as their formats allow. Returns the packages in load order."""
    paks, manifests, groups, sheets = output / 'paks/Win64', [], {}, {}
    for manifest in map(Path, consolidate_atlas_recipes(recipes, output / 'atlas_shared', name + '_shared')['manifests']):
        document = json.loads(manifest.read_text())
        for image in document['files'][0]['images']:
            if sheets.setdefault(sprite_hash(image['path']), manifest) != manifest:
                raise ValueError(f'2 different pictures are named {image["path"]}. The game needs 1 atlas for each name.')
        sheet = (Path(document['assetsDir']) / document['files'][0]['atlas']).with_suffix('.dds')
        with sheet.open('rb') as stream:
            head = stream.read(148)
        bc7 = head[84:88] == b'DX10' and struct.unpack_from('<I', head, 128)[0] in (98, 99)
        groups.setdefault(head[128:132] if bc7 else manifest, []).append(manifest)
    parts = [(key, part) for key, group in groups.items()
             for part in (_by_name_pool(group, output / 'atlas_names') if isinstance(key, bytes) else [group])]
    for key, group in parts:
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

    def pack(job):
        index, manifest = job
        document = json.loads(manifest.read_text())
        document.update(name=f'{name}_images_{index}', outputDir=str(paks))
        document['files'][0]['_path'] = f'ui_image/atlases/{name}_images_{index}.rpak'
        manifest.write_text(json.dumps(document))
        packed = subprocess.run(
            [str(part) for part in (*command, manifest)], capture_output=True, text=True, errors='replace',
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        pak = document['name'] + '.rpak'
        if packed.returncode or not (paks / pak).is_file():
            raise ValueError((packed.stderr + packed.stdout)[-4000:] or 'The atlas could not be packed.')
        return pak

    with program_jobs('pack atlas') as pool:
        return list(pool.map(pack, enumerate(map(Path, manifests))))


def default_images(project):
    """[(value offset, argument, image)] of the image arguments that have an image before a script sets one."""
    return [
        (row['offset'], row.get('name'), row['default'])
        for row in project.get('argument_descriptors', []) if row.get('kind') == IMAGE_ARGUMENT and row.get('default')
    ]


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
    text_names=(),
    on_mesh=(),
):
    """Convert by format and ABI, without a counterpart-name lookup or widget list.

    layout_options {widget: keyword arguments of convert_layout} adds compatibility inputs.
    also_named {widget: names} gives a widget more names, for mods that were made with another name of it.
    more_widgets [(package, adapter_widget row)] and more_atlases [UIMG recipe] go into the same packages.
    source_images is atlas_catalog([source, *resources]) and target_images atlas_catalog([*targets, *target_resources])
    when the caller already made them.
    faces is rui_fonts.face_slots(source, the ui packages of the target). Without it the targets that have fonts decide.
    text_names are the images that a package loaded beside this one holds for texts (rui_text_images). This one then keeps its own under private names.
    on_mesh are the widgets that a model shows (rui_retail_bridge.mesh_widgets): their colours are light in the scene.
    """
    source = Path(source).resolve(strict=True)
    output = Path(output).resolve()
    if output.exists():
        raise ValueError('Choose a new conversion output folder.')
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]{0,30}', name):
        raise ValueError('Choose an identifier prefix of at most 31 characters.')
    decoder = rut_paths.HOST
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
    wanted, in_text = set(additional_images), set()
    widgets = []
    originals, layouts = [], []
    for widget, retail in retail_projects(source, selected, output / 'projects/retail', decoder):
        if not re.fullmatch(r'[A-Za-z0-9_]+', widget):
            raise ValueError('Retail callback export is not a supported C identifier.')
        own_name = private_name(name, widget, retail['guid'], retail['decoded_sha256'])
        names = list(dict.fromkeys([own_name, *(also_named or {}).get(widget, ())]))
        originals.append((widget, retail, own_name, names, len(layouts)))
        options = {'faces': faces, **(layout_options or {}).get(widget, {})}
        layouts += [(Path(retail['project']), output / 'projects/s3' / widget / str(index), each, options) for index, each in enumerate(names)]
    projects = python_jobs(_target_project, layouts)
    for widget, retail, own_name, names, first in originals:
        converted = projects[first]
        bindings = retail.get('preview_bindings', {})
        wanted.update(bindings.get('images', {}).values())
        wanted.update(bindings.get('image_dependencies', []))
        wanted.update(image for _, _, image in default_images(converted))
        in_text.update(bindings.get('text_images', []))
        widgets.append(
            dict(
                source_name=widget,
                name=own_name,
                other_names=names[1:],
                route='ui/' + own_name,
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
    # An image of the target game with the same name can be another picture, so it only stands in when the source has none.
    ours = sorted(image for image in wanted if sprite_source(source_images, image))
    unavailable = sorted(image for image in wanted - set(ours) if not sprite_source(target_images, image))
    # The game looks up the images that a text names (%$rui/image%) without the adapter, so those the target lacks keep their name.
    in_text = (in_text | text_images(Path(source_dll).read_bytes())) - set(text_names)
    image_aliases = {
        image: image if image in in_text and not sprite_source(target_images, image) else name + '/' + image for image in ours
    }
    # The game itself looks up the default of an image argument, without the adapter: it needs the new name.
    blank_defaults = {}
    packages = []
    for project in projects:
        renamed = {}
        for offset, argument, image in default_images(project):
            if image in image_aliases:
                renamed[str(offset)] = image_aliases[image]
            elif not sprite_source(target_images, image):  # an unknown name draws the picture for errors, an empty one draws nothing
                renamed[str(offset)] = ''
                blank_defaults.setdefault(image, set()).add(f'{project["retail_conversion"]["source_name"]}.{argument}')
        each = project['name']
        packages.append((Path(project['project']), output / 'widgets' / (each + '.rpak'), each, renamed))
    widget_paks = [row[1] for row in packages]
    guids = dict(zip((row[2] for row in packages), python_jobs(_packed_project, packages)))
    for row in widgets:
        row['guid'] = guids[row['name']]
    # Imported sprite identities stay private even when no target installation
    # was supplied. Other mods may already import any of these source images.
    program = install_program(source_dll, paks)
    rows = [adapter_widget(project, program, image_aliases=image_aliases, in_scene=project['retail_conversion']['source_name'] in on_mesh) for project in projects]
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
        blank_defaults={image: sorted(places) for image, places in sorted(blank_defaults.items())},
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
