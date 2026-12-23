"""Original bounded source/target texture comparison for porting jobs.

Native providers are decoded by the bundled ReSearch. Comparisons cache actual
decoded-image content, never a package timestamp or an assertion of render parity.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
from hashlib import sha256
import json
import struct
import zlib
import shutil
from collections import Counter

VERSION = 'resource-texture-comparison-v1'


def _json(path):
    p = Path(path).resolve(strict=True)
    return json.loads(p.read_text(encoding='utf-8-sig'))


def _rgba(path):
    p = Path(path).resolve(strict=True)
    data = p.read_bytes()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('Expected native decoded PNG')
    at, packed, header = 8, bytearray(), None
    while at < len(data):
        if at + 12 > len(data):
            raise ValueError('Truncated PNG chunk')
        size = struct.unpack_from('>I', data, at)[0]
        kind = data[at + 4 : at + 8]
        if at + 12 + size > len(data):
            raise ValueError('PNG chunk exceeds bounded input')
        body = data[at + 8 : at + 8 + size]
        if zlib.crc32(kind + body) & 0xFFFFFFFF != struct.unpack_from('>I', data, at + 8 + size)[0]:
            raise ValueError('PNG chunk CRC differs')
        if kind == b'IHDR':
            header = struct.unpack('>IIBBBBB', body)
        elif kind == b'IDAT':
            packed.extend(body)
        elif kind == b'IEND':
            break
        at += size + 12
    if header is None:
        raise ValueError('PNG has no image header')
    width, height, bits, color, compression, filtering, interlace = header
    channels = {0: 1, 2: 3, 4: 2, 6: 4}.get(color)
    if not width or not height or bits != 8 or not channels or compression or filtering or interlace:
        raise ValueError('Native PNG comparison supports noninterlaced 8-bit gray/RGB/RGBA')
    stride = width * channels
    expected = height * (stride + 1)
    from porting_core import fits_in_memory

    if not fits_in_memory(expected, 2):
        raise ValueError('Decoded PNG does not fit in available memory')
    decoder = zlib.decompressobj()
    raw = decoder.decompress(packed, expected + 1)
    if len(raw) != expected or not decoder.eof or decoder.unused_data or decoder.unconsumed_tail:
        raise ValueError('PNG decoded extent differs from dimensions')
    pixels, previous = bytearray(width * height * 4), bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        mode = raw[start]
        if mode > 4:
            raise ValueError('Unsupported PNG row filter')
        row = bytearray(raw[start + 1 : start + 1 + stride])
        if mode == 2:
            row = bytearray((value + above) & 255 for value, above in zip(row, previous))
        elif mode:
            for x in range(stride):
                left = row[x - channels] if x >= channels else 0
                above = previous[x]
                if mode == 1:
                    value = left
                elif mode == 3:
                    value = (left + above) >> 1
                else:
                    upper = previous[x - channels] if x >= channels else 0
                    prediction = left + above - upper
                    distances = (abs(prediction - left), abs(prediction - above), abs(prediction - upper))
                    value = (left, above, upper)[distances.index(min(distances))]
                row[x] = (row[x] + value) & 255
        # Expand one whole row with strided slices instead of per-pixel copies.
        out = memoryview(pixels)[y * width * 4 : (y + 1) * width * 4]
        if color == 6:
            out[:] = row
        else:
            for lane in range(3):
                out[lane::4] = row[(0 if color in (0, 4) else lane) :: channels]
            out[3::4] = row[1::2] if color == 4 else b'\xff' * width
        previous = row
    return width, height, bytes(pixels)


def _metadata(path):
    if not path:
        return None
    data = _json(path)
    # GUID/name differ deliberately during isolation; all texture storage facts remain.
    return {
        k: data.get(k)
        for k in (
            'width',
            'height',
            'depth',
            'mips',
            'layers',
            'faces',
            'dxgiFormat',
            'cube',
            'volume',
            'srgb',
            'resourceFlags',
            'usageFlags',
            'streamLayout',
        )
    }


def _image_hash(path):
    p = Path(path).resolve(strict=True)
    digest = sha256()
    with p.open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def _guid(value):
    guid = str(value).lower().removeprefix('0x')
    if not guid or len(guid) > 16 or any(c not in '0123456789abcdef' for c in guid):
        raise ValueError('Expected a nonzero native texture GUID')
    if not int(guid, 16):
        raise ValueError('Zero texture GUID')
    return f'{int(guid,16):016x}'


def _export_batch(package, guids, directory, emit, cancel):
    import port_packages as packages

    guids = tuple(guids)
    selected = set(guids)
    if not guids or len(selected) != len(guids):
        raise ValueError('Native texture provider batch requires unique GUIDs')
    report = directory / 'export.json'
    directory.mkdir(parents=True, exist_ok=False)
    from porting_core import host_executable

    host = host_executable()
    selection = [item for guid in guids for item in ('--guid', guid)]
    # This native PNG route really uses D3D11 to decode texture subresources.
    # HLSL compilation elsewhere remains CPU work and takes no GPU lease.
    import universal_resources

    with universal_resources.gpu_phase(cancel=cancel):
        from research_argv import command

        args = [
            str(host),
            'export',
            str(Path(package).resolve(strict=True)),
            *selection,
            '--texture-format',
            'png',
            '--mip',
            '0',
            '--layer',
            '0',
            '--face',
            '0',
            '--slice',
            '0',
            '--out',
            str(directory / 'decoded'),
            '--report',
            str(report),
        ]
        packages.run_external(
            command(args, directory / 'export.argv.json'), directory, directory / 'export.log', emit, cancel
        )
    result = _json(report)
    assets = result.get('assets', [])
    if not result.get('passed') or len(assets) != len(guids):
        raise ValueError('Native texture provider export failed')
    root = directory / 'decoded'
    exported = {}
    for asset in assets:
        guid = _guid(asset.get('guid', ''))
        if guid not in selected or guid in exported or asset.get('type') != 'txtr' or asset.get('skipped'):
            raise ValueError('Native texture batch has missing/duplicate/unselected GUID ownership')
        names = asset.get('generated_files', [])
        png = [root / n for n in names if n.endswith('_layer0_face0_mip0_slice0.png')]
        metadata = [root / n for n in names if n.endswith('.json')]
        if (
            len(png) != 1
            or len(metadata) != 1
            or any(not p.resolve().is_relative_to(root.resolve()) for p in png + metadata)
        ):
            raise ValueError('Native texture export has ambiguous image ownership')
        exported[guid] = dict(png=str(png[0]), metadata=str(metadata[0]))
    return exported


def mappings(request):
    rows = list(request.get('mappings', []))
    if request.get('isolation_receipt'):
        isolation = _json(request['isolation_receipt'])
        source = _json(request['source_export_receipt'])
        target_package = request.get('target_package')
        if not target_package:
            files = [r for r in isolation.get('files', []) if r['path'].lower().endswith('.rpak')]
            if len(files) != 1:
                raise ValueError('Isolation receipt requires one explicit target package')
            target_package = str(Path(request['isolation_receipt']).resolve().parent / files[0]['path'])
        originals = {int(r['guid'], 16): r for r in source.get('assets', []) if r.get('type') == 'txtr'}
        for identity in isolation.get('identities', []):
            if identity.get('type') != 'txtr':
                continue
            asset = originals.get(int(identity['source_guid'], 16))
            if asset:
                rows.append(
                    dict(
                        name=identity['source_name'],
                        source=dict(package=asset['package'], guid=asset['guid']),
                        target=dict(package=target_package, guid=identity['private_guid']),
                    )
                )
            else:
                rows.append(
                    dict(name=identity['source_name'], error='No original texture provider in source export receipt')
                )
    if not rows:
        raise ValueError('Texture comparison requires at least one mapped texture')
    return rows


def _remove_export(directory, output):
    if directory.exists():
        if not directory.resolve().is_relative_to(output) or directory.is_symlink():
            raise ValueError('Provider cleanup left owned output')
        if any(
            p.is_symlink() or getattr(p.lstat(), 'st_file_attributes', 0) & 0x400
            for p in (directory, *directory.rglob('*'))
        ):
            raise ValueError('Linked provider cleanup refused')
        shutil.rmtree(directory)


def compare_batch(request, output, cache, emit=None, cancel=None):
    directories = []
    try:
        return _compare_batch(request, output, cache, emit, cancel, directories)
    except BaseException:
        if not request.get('keep_exports', False):
            for directory in directories:
                try:
                    _remove_export(directory, Path(output).resolve())
                except (OSError, ValueError) as error:
                    import port_packages as packages

                    packages._emit(emit, 'Owned texture export cleanup: ' + str(error))
        raise


def _compare_batch(request, output, cache, emit, cancel, directories):
    import porting_core as core

    output, cache = Path(output).resolve(), Path(cache).resolve()
    output.mkdir(parents=True, exist_ok=False)
    cache.mkdir(parents=True, exist_ok=True)
    implementation = sha256(Path(__file__).read_bytes()).hexdigest()
    rows = mappings(request)

    def provider(endpoint):
        if (
            not isinstance(endpoint, dict)
            or 'png' in endpoint
            or not endpoint.get('package')
            or not endpoint.get('guid')
        ):
            return None
        return (str(Path(endpoint['package']).resolve()), _guid(endpoint['guid']))

    remaining = Counter(
        key for row in rows for side in ('source', 'target') if (key := provider(row.get(side))) is not None
    )
    # A provider opens once unless the caller explicitly requests smaller
    # batches for temporary storage.
    batch_size = request.get('native_batch_size', max(1, len(remaining)))
    if type(batch_size) is not int or batch_size < 1:
        raise ValueError('Native texture batch size must be 1 or more')
    providers = {}
    for key in remaining:
        providers.setdefault(key[0], []).append(key)
    batches, batch_for = [], {}
    for package, keys in providers.items():
        for at in range(0, len(keys), batch_size):
            members = tuple(keys[at : at + batch_size])
            ordinal = len(batches)
            batches.append((package, members))
            for key in members:
                batch_for[key] = ordinal
    results, exports, owned, failures, started = [], {}, {}, {}, set()
    uses = [sum(remaining[key] for key in members) for _, members in batches]
    exported_count = 0
    for index, row in enumerate(rows):
        core.check_cancel(cancel)
        result = dict(name=row.get('name', str(index)), status='failed', cache_hit=False)
        try:
            if row.get('error'):
                raise ValueError(row['error'])
            endpoints = []
            for side in ('source', 'target'):
                endpoint = row[side]
                if 'png' not in endpoint:
                    key = provider(endpoint)
                    ordinal = batch_for[key]
                    if ordinal not in started:
                        started.add(ordinal)
                        package, members = batches[ordinal]
                        directory = output / ('provider_batch_' + str(ordinal))
                        directories.append(directory)
                        owned[ordinal] = directory
                        try:
                            decoded = _export_batch(
                                package, [member[1] for member in members], directory, emit, cancel
                            )
                            for member in members:
                                exports[member] = decoded[member[1]]
                            exported_count += len(decoded)
                        except (ValueError, OSError, RuntimeError) as error:
                            log = directory / 'export.log'
                            detail = ''
                            if log.is_file():
                                with log.open('rb') as stream:
                                    stream.seek(max(0, log.stat().st_size - 4096))
                                    detail = stream.read(4096).decode('utf-8', errors='replace').strip()
                            for member in members:
                                failures[member] = str(error) + (' — ' + detail if detail else '')
                    if key in failures:
                        raise ValueError(failures[key])
                    endpoint = exports[key]
                endpoints.append(endpoint)
            source_meta, target_meta = (_metadata(e.get('metadata')) for e in endpoints)
            hashes = [_image_hash(e['png']) for e in endpoints]
            key = sha256(
                json.dumps([VERSION, implementation, hashes, source_meta, target_meta], sort_keys=True).encode()
            ).hexdigest()
            cached = cache / (key + '.json')
            if cached.is_file():
                comparison = _json(cached)
                if comparison.get('schema') != VERSION or comparison.get('cache_key') != key:
                    raise ValueError('Texture comparison cache identity differs')
                result['cache_hit'] = True
            else:
                decoded = [_rgba(e['png']) for e in endpoints]
                dimensions_equal = decoded[0][:2] == decoded[1][:2]
                a, b = decoded[0][2], decoded[1][2]
                changed = alpha_changed = None
                if dimensions_equal:
                    # One 32-bit compare per RGBA pixel.
                    pixels_a, pixels_b = memoryview(a).cast('I'), memoryview(b).cast('I')
                    changed = sum(x != y for x, y in zip(pixels_a, pixels_b))
                    alpha_changed = sum(x != y for x, y in zip(a[3::4], b[3::4])) if changed else 0
                planes = [p[2][3::4] for p in decoded]
                alpha = [
                    dict(min=min(plane), max=max(plane), nonopaque=len(plane) - plane.count(255)) for plane in planes
                ]
                comparison = dict(
                    schema=VERSION,
                    cache_key=key,
                    source_content_sha256=hashes[0],
                    comparison_implementation_sha256=implementation,
                    target_content_sha256=hashes[1],
                    source_rgba_sha256=sha256(a).hexdigest(),
                    target_rgba_sha256=sha256(b).hexdigest(),
                    source_dimensions=list(decoded[0][:2]),
                    target_dimensions=list(decoded[1][:2]),
                    rgba_pixels_changed=changed,
                    alpha_pixels_changed=alpha_changed,
                    alpha=alpha,
                    metadata_equal=source_meta == target_meta,
                    source_metadata=source_meta,
                    target_metadata=target_meta,
                    status=(
                        'unchanged' if dimensions_equal and changed == 0 and source_meta == target_meta else 'changed'
                    ),
                )
                with cached.open('x', encoding='utf-8') as stream:
                    json.dump(comparison, stream, indent=2)
            result.update(comparison)
        except (ValueError, OSError, RuntimeError, zlib.error, KeyError) as error:
            result['error'] = str(error)
        finally:
            for side in ('source', 'target'):
                key = provider(row.get(side))
                if key is None:
                    continue
                ordinal = batch_for[key]
                uses[ordinal] -= 1
                directory = owned.get(ordinal)
                members = batches[ordinal][1]
                if uses[ordinal] or directory is None or request.get('keep_exports', False):
                    continue
                try:
                    # Delete only this run's generated provider directory, after
                    # its last use. Caller-supplied PNGs are never owned here.
                    _remove_export(directory, output)
                except (OSError, ValueError) as error:
                    result['cleanup_warning'] = str(error)
                for member in members:
                    exports.pop(member, None)
                    failures.pop(member, None)
                owned.pop(ordinal, None)
        results.append(result)
    counts = {name: sum(r['status'] == name for r in results) for name in ('unchanged', 'changed', 'failed')}
    report = dict(
        schema=VERSION,
        rows=results,
        summary=counts,
        cache_hits=sum(r['cache_hit'] for r in results),
        native_provider_batches=len(started),
        native_provider_count=len(providers),
        native_batch_size=batch_size,
        native_unique_endpoints=len(remaining),
        native_exported_textures=exported_count,
        native_endpoint_exports_attempted=sum(len(batches[n][1]) for n in started),
        native_provider_opens_saved=sum(len(batches[n][1]) - 1 for n in started),
        runtime_render_validation=False,
        scope=(
            'Native mip0 decoded RGBA/alpha and storage metadata; '
            'no shader execution or residency equivalence claim'
        ),
    )
    (output / 'texture-comparison.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    return report
