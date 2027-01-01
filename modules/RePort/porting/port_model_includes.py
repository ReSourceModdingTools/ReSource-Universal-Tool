"""Original native animation-library entrypoint and explicit legacy reuse reader.

No external animation converter is launched. Existing reuse validation remains
separate, read-only metadata logic with its original format attribution.
"""

from pathlib import Path
import hashlib
import json
import re
import shutil
import struct


def reuse_animation_library(source, destination, projects, emit=None):
    """Reuse an explicitly supplied converted project's hash-matched library.

    Preserves existing rig/clip routes, so batch models share the same GUIDs.
    Source identity, skeleton, clip names/count and repaired metadata are checked
    before copying; a matching receipt with broken assets is an error, not a hit.
    """
    import port_models as m

    source = Path(source).resolve()
    raw = m._read(source)
    digest = hashlib.sha256(raw).hexdigest()
    metadata = None
    for project in projects:
        project = Path(project).resolve(strict=True)
        report = json.loads(project.with_name('model-conversion.json').read_text())
        matches = [x for x in report.get('included_models', []) if x.get('sha256') == digest]
        if not matches:
            continue
        m._check(len(matches) == 1, 'Ambiguous reused animation library receipt')
        record = matches[0]
        original = Path(record['source']).resolve(strict=True)
        m._check(hashlib.sha256(m._read(original)).hexdigest() == digest, 'Reused animation source changed')
        metadata = m._source_metadata(raw)
        result = {
            'files': [],
            'entries': [],
            'rig_route': record.get('rig'),
            'warnings': [],
            'assets_dir': str(Path(destination) / 'assets'),
            'source_sha256': digest,
            'source_bones': metadata['bones'],
            'reused_from': str(project),
        }
        if not result['rig_route']:
            m._check(not metadata['sequences'], 'Reused clip library is missing its rig')
            return result
        manifest = json.loads(project.read_text())
        root = Path(manifest['assetsDir'])
        if not root.is_absolute():
            root = project.parent / root
        root = root.resolve(strict=True)
        rigs = [e for e in manifest['files'] if e['_type'] == 'arig' and e['_path'] == result['rig_route']]
        m._check(len(rigs) == 1, 'Missing/ambiguous reused animation rig')
        rig = rigs[0]
        order = rig['$sequences']
        m._check(
            len(order) == len(metadata['sequences']) and len(set(order)) == len(order),
            'Reused library clip count differs from original',
        )
        rig_file = m._safe_output(root, rig['_path']).with_suffix('.rrig')
        rig_bytes = m._read(rig_file)
        m._check(m._bone_names(rig_bytes, 184) == metadata['bones'], 'Reused library skeleton differs from original')
        rig_bytes = m._strip_rig_jiggle_metadata(rig_bytes)
        poses = m._int(rig_bytes, 308)
        for route in order:
            leaf = Path(route).stem.casefold()
            m._check(leaf in metadata['sequences'], 'Reused clip has no original counterpart')
            clip = m._safe_output(root, route)
            data = m._read(clip)
            repaired = m._repair_sequence(data, metadata['sequences'][leaf], poses)
            dest = m._safe_output(Path(result['assets_dir']), route)
            dest.parent.mkdir(parents=True, exist_ok=True)
            if repaired == data:
                shutil.copy2(clip, dest)
            else:
                dest.write_bytes(repaired)
                result['metadata_repairs'] = result.get('metadata_repairs', 0) + 1
            result['files'].append(str(dest))
            result['entries'].append({'_type': 'aseq', '_path': route})
        dest = m._safe_output(Path(result['assets_dir']), rig['_path']).with_suffix('.rrig')
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(rig_bytes)
        result['files'].append(str(dest))
        result['entries'].append(dict(rig))
        if emit:
            emit({'kind': 'log', 'message': f'Reused {len(order)} animation clips: {source.name}', 'verbose': False})
        return result
    return None


def library_folder(source, digest):
    """The folder of the files made from an animation file, the same for every port that needs it."""
    stem = re.sub('[^a-z0-9_]', '_', Path(source).stem.casefold()).strip('_') or 'library'
    return stem + '_' + digest[:8]


def convert_animation_library(
    source, destination, dependencies, namespace, emit=None, cancel=None, *, workers=1, backend=None, notes=()
):
    """Convert an animation file, and the animation files it uses, with original native writers."""
    from resource_model.bundle import asset_path, publish_bundle
    from resource_model.rig_bundle import convert_rig_bundle
    from resource_model.rigs import parse_skeleton
    from resource_model.animations import model_sequence_names
    from resource_model.source_identity import source_identity
    from resource_model.source_project import resolve_libraries

    source = Path(source).resolve(strict=True)
    destination = Path(destination).absolute()
    asset_path(namespace)
    if not namespace.startswith('ports/'):
        raise ValueError('Animation library namespace must start with ports/')
    if destination.exists():
        raise ValueError('Choose a new animation library destination')
    if cancel is not None and cancel.is_set():
        raise InterruptedError('Cancelled before library conversion')
    # A file can hold clips, name other files that hold them, or both. Each file with clips becomes its own rig.
    rows, outputs, rigs, digests = [], {}, [], {}
    for file in dict.fromkeys((source, *resolve_libraries(source, absent=[]).values())):
        original = file.read_bytes()
        digests[file] = hashlib.sha256(original).hexdigest()
        if not model_sequence_names(original):
            continue
        folder = namespace if file == source else 'ports/' + library_folder(file, source_identity(file, digests[file]))
        rig = 'animrig/' + folder + '/rig/' + file.stem + '.rrig'
        if rig in rigs:
            continue
        rigs.append(rig)
        written, receipt = convert_rig_bundle(file, asset_name=rig, workers=workers, backend=backend)
        written.pop('conversion.json', None)
        outputs.update(written)
        rows += [{'_type': 'aseq', '_path': row['path']} for row in receipt['sequences']]
        rows.append(
            {'_type': 'arig', '_path': receipt['rig'], '$sequences': receipt['packaging_contract']['rig']['$sequences']}
        )
    if not rigs:
        raise ValueError(f'{source.name} has no animations, and none of the animation files it uses was found.')
    digest = digests[source]
    skeleton = parse_skeleton(source.read_bytes())
    assets = destination / 'assets'
    result = {
        'files': [str(assets / name) for name in outputs],
        'entries': rows,
        'rig_route': rigs[0],
        'assets_dir': str(assets),
        'manifest': str(destination / 'build.json'),
        'source_sha256': digest,
        'source_bones': [
            (bone.name.decode('utf8', 'surrogateescape'), struct.unpack_from('<i', bone.target_record, 4)[0])
            for bone in skeleton.bones
        ],
        'warnings': list(notes),
        'material_references': [],
        'static_geometry': None,
        'viewmodel_illumination_center': None,
        'physics': {'mode': 'not-applicable', 'source_bytes': 0, 'output_bytes': 0, 'collision_preserved': False},
        'included_models': [],
        'animation_adaptations': [],
        'target_version': 'Apex Season 3 rig v4 / sequence v7',
        'validated': True,
        'converter': 'original-in-process',
        'runtime_validation': 'not performed',
    }
    build = {
        'name': 'library_' + digest[:12],
        'version': 8,
        'assetsDir': str(assets),
        'outputDir': str(destination / 'output'),
        'keepDevOnly': True,
        'files': rows,
    }
    payloads = {'assets/' + name: raw for name, raw in outputs.items()}
    payloads['build.json'] = (json.dumps(build, indent=2) + '\n').encode()
    payloads['model-conversion.json'] = (json.dumps(result, indent=2) + '\n').encode()
    if any(hashlib.sha256(file.read_bytes()).hexdigest() != digest for file, digest in digests.items()):
        raise ValueError('Original library changed during conversion')
    if cancel is not None and cancel.is_set():
        raise InterruptedError('Cancelled before library publication')
    publish_bundle(payloads, destination)
    if emit:
        emit(
            {
                'kind': 'log',
                'message': 'Converted library using original native writers; no converter executable launched',
                'verbose': False,
            }
        )
    return result
