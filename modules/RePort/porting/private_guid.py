"""Privatize a decoded S3 RPAK graph through its GUID-use descriptors.

Every registered asset receives a private typed route. Only asset table IDs
and descriptor-addressed GUID fields are changed; arbitrary payload bytes are
never searched or replaced. Closure must exist in the supplied package set.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_pack_time  # noqa: E402
import rut_scratch  # noqa: E402


from pathlib import Path
import argparse, json, struct, hashlib, sys

TYPE_ROUTES = {
    'mdl_': ('mdl', '.rmdl'),
    'arig': ('animrig', '.rrig'),
    'aseq': ('animseq', '.rseq'),
    'matl': ('material', '.rpak'),
    'txtr': ('texture', '.rpak'),
    'shdr': ('shader', '.rpak'),
    'shds': ('shaderset', '.rpak'),
    'uimg': ('ui_image', '.rpak'),
    'ui\0\0': ('ui', '.rpak'),
    'efct': ('effect', '.rpak'),
    'dtbl': ('datatable', '.rpak'),
    'txls': ('texture_list', '.rpak'),
    'txan': ('texture_anim', '.rpak'),
}


def _imports(rut_root):
    for path in (rut_paths.folder('rui'), rut_paths.folder('porting')):
        if str(path) not in sys.path:
            sys.path.insert(0, str(path))
    from rui_unpack import RpakView
    from resource_model.identity import asset_guid

    return RpakView, asset_guid


def _descriptor_addresses(view):
    normal, optional, segments, pages, patches = view.read('5H', 72)
    pointers, assets, count = view.read('3I', 84)
    asset_table = 128 + normal + optional + segments * 16 + pages * 12 + pointers * 8
    table = asset_table + assets * 80
    addresses = []
    for index in range(count):
        page, offset = view.read('II', table + index * 8)
        if page >= len(view.pages):
            raise ValueError('GUID-use descriptor page outside package')
        base, size = view.pages[page]
        if offset + 8 > size:
            raise ValueError('GUID-use descriptor outside page')
        addresses.append(base + offset)
    return addresses


def _hints(manifests, asset_guid):
    hints = {}
    for path in manifests:
        data = json.loads(Path(path).read_text(encoding='utf-8-sig'))
        for row in data.get('files', []):
            route = row.get('_path')
            if not route:
                continue
            guid = int(row['$guid'], 0) if '$guid' in row else asset_guid(route)
            if guid in hints and hints[guid] != route:
                raise ValueError('Conflicting source route hint')
            hints[guid] = route
    return hints


def prepare_model_material_names(manifest, *, namespace, route_overrides=None):
    """Keep v54 Studio texture names coherent with the typed private MATL graph.

    Material GUID records remain source IDs until the descriptor-driven package
    rewrite. Only explicit texture-name relative offsets and file length change;
    geometry, physics, skin tables and all other model bytes stay in place.
    """
    from resource_model.identity import asset_guid

    document = json.loads(Path(manifest).read_text(encoding='utf-8-sig'))
    # RePackage resolves a relative assetsDir from the manifest folder; absolute paths are unchanged.
    root = Path(manifest).parent / document['assetsDir']
    overrides = route_overrides or {}
    materials = {}
    for row in document['files']:
        if row.get('_type') != 'matl':
            continue
        route = row['_path']
        identity = int(row['$guid'], 0) if '$guid' in row else asset_guid(route)
        private = overrides.get(identity, f'material/{namespace}/{identity:016x}/{Path(route).name}')
        if not private.startswith('material/' + namespace + '/') or not private.endswith('.rpak'):
            raise ValueError('Unsafe private material-name route')
        materials[identity] = private[len('material/') : -len('.rpak')]
    changed = []
    for row in document['files']:
        if row.get('_type') != 'mdl_':
            continue
        path = root / row['_path']
        raw = bytearray(path.read_bytes())
        if len(raw) < 548 or raw[:8] != b'IDST6\0\0\0':
            raise ValueError('Private model-name coherence requires native v54 Studio data')
        count, table = struct.unpack_from('<ii', raw, 208)
        if count < 0 or table < 0 or table + count * 12 > len(raw):
            raise ValueError('Studio texture table exceeds model')
        original = len(raw)
        rewritten = 0
        appended = {}  # One appended name per distinct private material.
        for i in range(count):
            record = table + i * 12
            relative, identity = struct.unpack_from('<iQ', raw, record)
            start = record + relative
            if start < 0 or start >= original:
                raise ValueError('Studio texture-name pointer exceeds model')
            end = raw.find(b'\0', start, original)
            if end < 0:
                raise ValueError('Unterminated Studio texture name')
            target = materials.get(identity)
            if target is None:
                raise ValueError(f'Studio material GUID 0x{identity:016x} lacks an authored private provider')
            encoded = target.encode('utf-8')
            if raw[start:end] == encoded:
                continue
            if encoded not in appended:
                appended[encoded] = len(raw)
                raw.extend(encoded + b'\0')
            struct.pack_into('<i', raw, record, appended[encoded] - record)
            rewritten += 1
        if rewritten:
            struct.pack_into('<i', raw, 80, len(raw))
            temporary = path.with_suffix(path.suffix + '.private-names.tmp')
            temporary.write_bytes(raw)
            rut_scratch.replace(temporary, path)
            changed.append({'model': row['_path'], 'materialNames': rewritten})
    return changed


def privatize(
    packages, destination, *, rut_root, namespace='resource/tf2/ordnance', manifests=(), route_overrides=None
):
    RpakView, asset_guid = _imports(rut_root)
    namespace = namespace.replace('\\', '/').strip('/')
    if not namespace or any(part in ('', '.', '..') for part in namespace.split('/')):
        raise ValueError('Invalid private namespace')
    paths = list(map(Path, packages))
    if len({p.name.lower() for p in paths}) != len(paths):
        raise ValueError('Package output basenames must be unique')
    blobs = [p.read_bytes() for p in paths]
    views = [RpakView(data) for data in blobs]
    if any(v.version != 8 for v in views):
        raise ValueError('Requires decoded S3 RPAK8')
    # Normalized retail7 is an analysis representation, not an emit profile.
    if any(data[:6] != b'RPak\x08\x00' for data in blobs):
        raise ValueError('Decode/rebuild to actual S3 RPAK8 before privatization')
    del blobs
    hints = _hints(manifests, asset_guid)
    registry = {}
    mapping = {}
    private_ids = set()
    overrides = {
        int(key, 0) if isinstance(key, str) else key: str(value).replace('\\', '/')
        for key, value in (route_overrides or {}).items()
    }
    for path, view in zip(paths, views):
        for guid, asset in view.assets.items():
            if guid in registry:
                raise ValueError(f'Duplicate registered source GUID 0x{guid:016x}; supply one physical asset owner')
            registry[guid] = (path, asset)
            if asset['type'] not in TYPE_ROUTES:
                raise ValueError('No typed route profile for ' + repr(asset['type']))
            prefix, extension = TYPE_ROUTES[asset['type']]
            source = hints.get(guid)
            basename = Path(source).name if source else f'{guid:016x}{extension}'
            route = overrides.get(guid, f'{prefix}/{namespace}/{guid:016x}/{basename}')
            if guid in overrides:
                parts = route.split('/')
                if (
                    route.startswith('/')
                    or ':' in route
                    or any(p in ('', '.', '..') for p in parts)
                    or not route.startswith(prefix + '/' + namespace + '/')
                    or not route.endswith(extension)
                ):
                    raise ValueError('Override must retain the typed private namespace: ' + route)
            private = asset_guid(route)
            # Authored family routes can already be private (e.g. particle
            # materials selected by name + shader suffix). Preserve that
            # explicit route rather than breaking runtime string lookup.
            if (private == guid and guid not in overrides) or private in private_ids:
                raise ValueError('Private asset identity collision')
            private_ids.add(private)
            mapping[guid] = dict(
                sourceGuid=f'0x{guid:016x}',
                privateGuid=f'0x{private:016x}',
                sourceRoute=source,
                privateRoute=route,
                type=asset['type'],
                package=str(path),
            )
    refs = []
    missing = set()
    nonassets = []
    # Parsed once; the write pass below reuses the same descriptor targets.
    descriptors = [_descriptor_addresses(view) for view in views]
    for path, view, addresses in zip(paths, views, descriptors):
        for address in addresses:
            guid = view.read('Q', address)[0]
            if guid == 0:
                nonassets.append(dict(package=str(path), offset=address, value=0))
                continue
            refs.append((path, address, guid))
            if guid not in mapping:
                missing.add(guid)
    if missing:
        raise ValueError(
            'Private graph is not closed; supply exported/cloned provider packages for: '
            + ', '.join(f'0x{g:016x}' for g in sorted(missing))
        )
    # No filesystem writes until the entire supplied graph is resolved.
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    written = []
    for path, view, addresses in zip(paths, views, descriptors):
        out = bytearray(view.data)
        rut_pack_time.renew(out)
        changed_refs = 0
        for guid, asset in view.assets.items():
            struct.pack_into('<Q', out, asset['entry'], int(mapping[guid]['privateGuid'], 0))
        for address in addresses:
            guid = view.read('Q', address)[0]
            if guid:
                struct.pack_into('<Q', out, address, int(mapping[guid]['privateGuid'], 0))
                changed_refs += 1
        target = destination / path.name
        if target.resolve() == path.resolve():
            raise ValueError('Private output must not overwrite source package')
        # Exact descriptor readback validates the rewritten graph, including
        # implicit shader assets that are absent from authored build manifests.
        rebuilt = RpakView(out)
        if set(rebuilt.assets) != {int(mapping[g]['privateGuid'], 0) for g in view.assets}:
            raise ValueError('Private asset table readback mismatch')
        for address in _descriptor_addresses(rebuilt):
            value = rebuilt.read('Q', address)[0]
            if value and value not in private_ids:
                raise ValueError('Private reference escaped closed graph')
        target.write_bytes(out)
        written.append(
            dict(
                source=str(path),
                output=str(target),
                assets=len(view.assets),
                guidReferences=changed_refs,
                sha256=hashlib.sha256(out).hexdigest(),
                streamingPathsPreserved=True,
            )
        )
    report = dict(
        schema='resource-private-guid-graph-v1',
        namespace=namespace,
        assetCount=len(mapping),
        referenceCount=len(refs),
        unresolvedExternalAssets=[],
        nonAssetReferences=nonassets,
        packages=written,
        assets=list(mapping.values()),
        method='asset table GUIDs + exact GUID-use descriptor targets only; no payload search',
        streaming=(
            'Physical STARPAK paths/offsets are unchanged; '
            'retain or copy the generated stream files with their exact encoded paths'
        ),
    )
    (destination / 'private-guid-map.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    return report


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--package', type=Path, action='append', required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--rut-root', type=Path, required=True)
    p.add_argument('--manifest', type=Path, action='append', default=[])
    p.add_argument('--namespace', default='resource/tf2/ordnance')
    a = p.parse_args(argv)
    print(
        json.dumps(
            privatize(a.package, a.output, rut_root=a.rut_root, namespace=a.namespace, manifests=a.manifest), indent=2
        )
    )


if __name__ == '__main__':
    main()
