"""Preserve retail UIMG v10 sprites when rebuilding an S3 atlas package.

Logical image size, trimming anchors and atlas UVs are separate fields. Keeping
them separate preserves the geometry of heavily cropped reticle images.
The original eight-float auxiliary records preserve sliced border geometry.
"""

import json
import shutil
import struct
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
from rut_numbers import native_float  # noqa: E402


def _slice_prefix(pairs):
    # UIMG v10 associates row N with image N for the sliced image prefix.
    # Filtering or merging must move the row and its image together.
    ordered = [pair for pair in pairs if pair[1] is not None]
    ordered += [pair for pair in pairs if pair[1] is None]
    return [image for image, _ in ordered], [row for _, row in ordered if row is not None]


def _atlas_note(manifest, *_, **__):
    page = json.loads(manifest.read_text())['files'][0]
    return f"{len(page['images'])} images, 1 page, " + rut_job_log.dds(manifest.parent / Path(page['atlas']).with_suffix('.dds'))


@rut_job_log.tracked('atlas', name=2, note=_atlas_note)
def build_atlas_recipe(metadata, output, name, wanted=None, *, image_aliases=None):
    """Write a RePackage recipe from ReSearch UIMG JSON and its exported DDS.

    ``wanted`` selects exact image names or short hashes. No pixel decoding or
    resampling occurs. The original atlas remains resident in the new package.
    """
    metadata = Path(metadata).resolve(strict=True)
    output = Path(output).resolve()
    if output.exists():
        raise ValueError(f'Choose a new atlas output folder: {output}')
    document = json.loads(metadata.read_text(encoding='utf-8-sig'))
    if document.get('type') != 'uimg':
        raise ValueError('Expected exported UIMG metadata.')
    columns = document['columns']
    if 'flags' not in columns:
        raise ValueError(
            'Atlas export lacks native sprite flags; re-export through the current '
            'Resource ReSearch instead of reusing this stale cache.'
        )
    aliases = wanted if isinstance(wanted, dict) else {}
    wanted = None if wanted is None else set(wanted)
    if "slice_descriptors" not in document:
        raise ValueError(
            "Atlas export lacks its original slice table; re-export it through the current Resource ReSearch."
        )
    source_slices = document["slice_descriptors"]
    if len(source_slices) > len(document['rows']) or any(len(row) != 8 for row in source_slices):
        raise ValueError("UIMG slice descriptors must be eight-float records associated with the image prefix.")
    rows = [
        dict(zip(columns, row), _slice=source_slices[index] if index < len(source_slices) else None)
        for index, row in enumerate(document['rows'])
    ]
    rows = [row for row in rows if wanted is None or row['name'] in wanted or row['hash'] in wanted]
    if not rows:
        raise ValueError('No requested sprites occur in this atlas.')
    source = metadata.with_suffix('.atlas.dds')
    with source.open('rb') as stream:
        header = stream.read(128)
    if header[:4] != b'DDS ' or len(header) != 128:
        raise ValueError('Expected the matching exported atlas DDS.')
    images = []
    for row in rows:
        path = row['name']
        if not path or path.startswith('0x'):
            path = aliases.get(row['hash'])
            if not path:
                raise ValueError(f"Sprite {row['hash']} needs its original resource name.")
            from rui_retail_converter import sprite_hash

            if sprite_hash(path) != row['hash'].lower().removeprefix('0x'):
                raise ValueError('The supplied sprite name does not match its stored hash.')
        path = (image_aliases or {}).get(path, path)
        image = dict(
            path=path,
            posX=0,
            posY=0,
            width=int(row['width']),
            height=int(row['height']),
            uvRect=[float(row[key]) for key in ('u', 'v', 'size_u', 'size_v')],
            flags=int(row['flags']),
        )
        if not 0 <= image['flags'] <= 255:
            raise ValueError('Native sprite flags must fit their serialized byte.')
        # ReSearch exports the native crop/anchor/ratio values without changing
        # their sign conventions. RePackage uses those same serialized fields.
        for field, column in (
            ('cropInsetLeft', 'crop_left'),
            ('cropInsetTop', 'crop_top'),
            ('endAnchorX', 'anchor_end_x'),
            ('endAnchorY', 'anchor_end_y'),
            ('startAnchorX', 'anchor_start_x'),
            ('startAnchorY', 'anchor_start_y'),
            ('scaleRatioX', 'ratio_x'),
            ('scaleRatioY', 'ratio_y'),
        ):
            image[field] = native_float(row[column])
        if not 0 < image['width'] <= 65535 or not 0 < image['height'] <= 65535:
            raise ValueError('Logical sprite dimensions must fit the native 16-bit fields.')
        images.append((image, row['_slice']))
    images, slices = _slice_prefix(images)
    route = f'texture/atlases/{name}'
    texture = output / (route + '.dds')
    texture.parent.mkdir(parents=True)
    shutil.copyfile(source, texture)
    recipe = dict(
        name=name,
        version=8,
        keepDevOnly=True,
        assetsDir=str(output),
        outputDir=str(output / 'packed'),
        files=[
            dict(
                _type='uimg',
                _path=f'ui_image/atlases/{name}.rpak',
                atlas=route + '.rpak',
                unkCount=len(slices),
                sliceDescriptors=slices,
                images=images,
            )
        ],
    )
    manifest = output / 'build.json'
    manifest.write_text(json.dumps(recipe, indent=2) + '\n')
    return manifest


def consolidate_atlas_recipes(manifests, output, namespace):
    """Share identical DDS sheets across imports without changing sprite metadata.

    This reduces native atlas-object demand, separately from image-entry demand.
    Names remain unchanged; conflicting definitions are rejected.
    Returns packable manifests and the superseded package names.
    """
    import hashlib
    import copy

    output = Path(output).resolve()
    groups = {}
    replaced = []
    for filename in manifests:
        filename = Path(filename).resolve(strict=True)
        document = json.loads(filename.read_text(encoding='utf-8-sig'))
        entries = document.get('files', [])
        if len(entries) != 1 or entries[0].get('_type') != 'uimg':
            raise ValueError('Consolidation expects one UIMG recipe per manifest.')
        entry = entries[0]
        sheet = Path(document['assetsDir']) / Path(entry['atlas']).with_suffix('.dds')
        digest = hashlib.sha256(sheet.read_bytes()).hexdigest()
        group = groups.setdefault(digest, dict(sheet=sheet, entry=entry, images={}))
        slices = entry.get('sliceDescriptors', [])
        if len(slices) > len(entry['images']):
            raise ValueError('Atlas slice prefix exceeds its image count.')
        for index, image in enumerate(entry['images']):
            name = image['path']
            pair = (image, slices[index] if index < len(slices) else None)
            previous = group['images'].get(name)
            if previous is not None and previous != pair:
                raise ValueError('Conflicting sprite metadata for ' + name)
            group['images'][name] = pair
        replaced.append(document['name'] + '.rpak')
    results = []
    names = []
    for index, group in enumerate(groups.values()):
        name = f'{namespace}_{index}'
        folder = output / 'atlas_builds' / str(index)
        texture = folder / 'texture' / 'atlases' / (name + '.dds')
        texture.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(group['sheet'], texture)
        entry = copy.deepcopy(group['entry'])
        images, slices = _slice_prefix(list(group['images'].values()))
        entry.update(
            _path=f'ui_image/atlases/{name}.rpak',
            atlas=f'texture/atlases/{name}.rpak',
            images=images,
            sliceDescriptors=slices,
            unkCount=len(slices),
        )
        document = dict(
            name=name,
            version=8,
            keepDevOnly=True,
            assetsDir=str(folder),
            outputDir=str(output / 'paks' / 'Win64'),
            files=[entry],
        )
        manifest = folder / 'build.json'
        manifest.write_text(json.dumps(document, indent=2) + '\n')
        results.append(manifest)
        names.append(name + '.rpak')
    return dict(
        manifests=[str(path) for path in results],
        replaced_packages=list(dict.fromkeys(replaced)),
        load_order=names,
        input_atlases=len(replaced),
        output_atlases=len(results),
        sprites=sum(len(group['images']) for group in groups.values()),
    )


# D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION: largest 2D texture side the runtime accepts.
D3D11_TEXTURE2D_MAX_SIDE = 16384
# BC7 compresses 4x4 texel blocks; crops and gutters stay block aligned.
BC7_BLOCK = 4


def compact_atlas_recipes(manifests, output, namespace, *, max_side=D3D11_TEXTURE2D_MAX_SIDE, gutter=BC7_BLOCK):
    """Repack selected BC7 sprite blocks without decoding or recompressing pixels.

    Logical dimensions, trimming and slice records remain untouched. Only UVs
    move. Original neighboring source blocks provide the filtering gutter.
    """
    import copy
    import hashlib
    import math

    output = Path(output).resolve()
    sheets = {}
    sprites = {}
    crops = {}
    replaced = []
    for filename in manifests:
        doc = json.loads(Path(filename).read_text(encoding='utf-8-sig'))
        (entry,) = doc['files']
        if entry.get('_type') != 'uimg':
            raise ValueError('Compaction requires UIMG atlas recipes.')
        source = Path(doc['assetsDir']) / Path(entry['atlas']).with_suffix('.dds')
        payload = source.read_bytes()
        if len(payload) < 148 or payload[:4] != b'DDS ' or payload[84:88] != b'DX10':
            raise ValueError('Lossless sprite compaction requires DX10 BC7 DDS input.')
        height, width = struct.unpack_from('<II', payload, 12)
        dxgi, dimension, misc, array, _ = struct.unpack_from('<5I', payload, 128)
        if dxgi not in (98, 99) or dimension != 3 or misc or array != 1:
            raise ValueError('Compaction supports ordinary BC7 2D atlases only.')
        if width % 4 or height % 4 or len(payload) < 148 + width * height:
            raise ValueError('BC7 atlas blocks are incomplete.')
        digest = hashlib.sha256(payload).hexdigest()
        sheets.setdefault(digest, (payload, width, height, dxgi))
        slices = entry.get('sliceDescriptors', [])
        for index, image in enumerate(entry['images']):
            u, v, uw, vh = image['uvRect']
            x, y, w, h = u * width, v * height, uw * width, vh * height
            left = max(0, int(math.floor((x - gutter) / 4)) * 4)
            top = max(0, int(math.floor((y - gutter) / 4)) * 4)
            right = min(width, int(math.ceil((x + w + gutter) / 4)) * 4)
            bottom = min(height, int(math.ceil((y + h + gutter) / 4)) * 4)
            if right <= left or bottom <= top:
                raise ValueError('Sprite has an empty source rectangle.')
            key = (digest, left, top, right - left, bottom - top)
            crops.setdefault(key, dict(key=key, width=right - left, height=bottom - top))
            record = (image, slices[index] if index < len(slices) else None, key, (x - left, y - top, w, h))
            old = sprites.get(image['path'])
            if old is not None and old != record:
                raise ValueError('Conflicting source sprite: ' + image['path'])
            sprites[image['path']] = record
        replaced.append(doc['name'] + '.rpak')
    if len({s[3] for s in sheets.values()}) != 1:
        raise ValueError('Separate linear and sRGB sheets before compaction.')
    ordered = sorted(crops.values(), key=lambda c: (-c['height'], -c['width'], c['key']))
    candidates = []
    minimum_width = max((c['width'] for c in ordered), default=4)
    for width in range((minimum_width + 3) // 4 * 4, int(max_side) // 4 * 4 + 1, 4):
        if width > max_side or any(c['width'] > width for c in ordered):
            continue
        x = y = row_h = 0
        positions = {}
        for crop in ordered:
            if x + crop['width'] > width:
                y += row_h
                x = row_h = 0
            positions[crop['key']] = (x, y)
            x += crop['width']
            row_h = max(row_h, crop['height'])
        height = y + row_h
        if 0 < height <= max_side:
            candidates.append((width * height, width, height, positions))
    if not candidates:
        raise ValueError('Selected sprite blocks exceed the configured single-atlas budget.')
    _, width, height, positions = min(candidates, key=lambda x: x[:3])
    result = bytearray(width * height)
    for crop in ordered:
        digest, left, top, cw, ch = crop['key']
        payload, source_w, _, _ = sheets[digest]
        dest_x, dest_y = positions[crop['key']]
        source_pitch = source_w // 4 * 16
        dest_pitch = width // 4 * 16
        for row in range(ch // 4):
            start = 148 + (top // 4 + row) * source_pitch + left // 4 * 16
            target = (dest_y // 4 + row) * dest_pitch + dest_x // 4 * 16
            result[target : target + cw // 4 * 16] = payload[start : start + cw // 4 * 16]
    header = bytearray(next(iter(sheets.values()))[0][:148])
    struct.pack_into('<II', header, 12, height, width)
    struct.pack_into('<I', header, 20, len(result))
    struct.pack_into('<I', header, 28, 1)
    struct.pack_into('<I', header, 108, 0x1000)
    header[112:128] = bytes(16)
    route = 'texture/atlases/' + namespace
    texture = output / (route + '.dds')
    texture.parent.mkdir(parents=True, exist_ok=True)
    texture.write_bytes(header + result)
    pairs = []
    for image, sliced, key, rect in sprites.values():
        image = copy.deepcopy(image)
        dx, dy = positions[key]
        x, y, w, h = rect
        image['posX'] = image['posY'] = 0
        image['uvRect'] = [(dx + x) / width, (dy + y) / height, w / width, h / height]
        pairs.append((image, sliced))
    images, slices = _slice_prefix(pairs)
    entry = dict(
        _type='uimg',
        _path='ui_image/atlases/' + namespace + '.rpak',
        atlas=route + '.rpak',
        images=images,
        unkCount=len(slices),
        sliceDescriptors=slices,
    )
    doc = dict(
        name=namespace,
        version=8,
        keepDevOnly=True,
        assetsDir=str(output),
        outputDir=str(output / 'paks/Win64'),
        files=[entry],
    )
    manifest = output / 'build.json'
    manifest.write_text(json.dumps(doc, indent=2) + '\n')
    return dict(
        manifests=[str(manifest)],
        replaced_packages=list(dict.fromkeys(replaced)),
        load_order=[namespace + '.rpak'],
        input_atlases=len(replaced),
        output_atlases=1,
        sprites=len(images),
        width=width,
        height=height,
        method='lossless BC7 source-block crops with original source gutters',
    )
