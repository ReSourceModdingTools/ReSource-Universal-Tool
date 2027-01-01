"""Plan redundant source work before running conversion subprocesses.

This is a per-run source/dependency proof, not a persistent cache. Distinct named
model/rig/sequence/material/texture routes remain identities. Only repeated
conversion jobs for the same named route and exact dependency closure are
coalesced. Raw texture content bindings let transform caches reuse input work;
callers must still key transformed results by role/profile/transform options.
"""

from __future__ import annotations

import contextlib
import copy
import hashlib
import json
import os
from pathlib import Path
import re

import port_packages
from porting_core import material_route_key
from private_names import digest
from resource_model.companions import SUFFIXES

_MATERIAL_ACTIONS = {'Convert material', 'Convert hologram', 'Use target equivalent'}
_MATERIAL_LINKS = {
    '$depthShadowMaterial',
    '$depthPrepassMaterial',
    '$depthVSMMaterial',
    '$depthShadowTightMaterial',
    '$colpassMaterial',
}
_ZERO = {'', '0', '0x0', '0x0000000000000000'}
_HEX = re.compile(r'0x[0-9a-fA-F]{1,16}')


def _json_key(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=True, allow_nan=False)


def _route(raw):
    if not isinstance(raw, str) or not raw or '\0' in raw:
        raise ValueError('Invalid preflight dependency route.')
    value = raw.replace('\\', '/')
    if value.startswith('/') or ':' in value or any(p in {'..', '.'} for p in value.split('/')):
        raise ValueError('Unsafe preflight dependency route: ' + raw)
    return value


def _bounded(path, root):
    if path.is_symlink():
        raise ValueError('Preflight refuses symlinked sources.')
    path = path.resolve(strict=True)
    if not path.is_relative_to(root) or not path.is_file():
        raise ValueError('Preflight source leaves its selected root.')
    return path


class _Proof:
    def __init__(self, options, cancel):
        self.options = options
        self.cancel = cancel
        self.files = {}
        self.indices = {}
        self.evidence = {}
        self.texture_groups = {}
        self.shader_contracts = {}
        self.regenerated_proofs = {}
        self.pass_profiles = {}
        self.guid_index = {}
        self.documents = {}
        self.found = {}
        semantic = {
            key: options.get(key, default)
            for key, default in [
                ('target', 'apex-s3'),
                ('material_policy', 'compatible'),
                ('physics_mode', 'omit'),
                ('allow_external', False),
            ]
        }
        semantic['target_packages'] = [str(Path(p).resolve(strict=True)) for p in options.get('target_packages', [])]
        self.profile = hashlib.sha256(_json_key(semantic).encode()).hexdigest()

    def check(self):
        if self.cancel is not None and self.cancel.is_set():
            raise InterruptedError('Preflight source deduplication cancelled.')

    def digest(self, path):
        self.check()
        stat = path.stat()
        signature = (stat.st_size, stat.st_mtime_ns)
        old = self.files.get(path)
        if old is not None:
            if old['stat'] != signature:
                raise ValueError('Source changed during preflight: ' + str(path))
            return old['digest']
        value = port_packages._sha256(path)
        after = path.stat()
        if (after.st_size, after.st_mtime_ns) != signature:
            raise ValueError('Source changed during preflight: ' + str(path))
        self.files[path] = {'stat': signature, 'digest': value}
        return value

    def metadata(self, path):
        # Many materials share their passes. Callers only read the document.
        stat = path.stat()
        signature = (stat.st_size, stat.st_mtime_ns)
        if (known := self.documents.get(path)) and known[0] == signature:
            return known[1]
        value = json.loads(path.read_text(encoding='utf-8-sig'))
        if not isinstance(value, dict):
            raise ValueError('Preflight metadata must be an object.')
        self.documents[path] = signature, value
        return value

    def index(self, root):
        if root in self.indices:
            return self.indices[root]
        index = {}
        # Use directory metadata for discovery only. Each selected file is
        # still resolved and checked against its root before hashing.
        pending = [(root, '')]
        while pending:
            self.check()
            parent, prefix = pending.pop()
            with os.scandir(parent) as entries:
                for entry in entries:
                    if entry.is_symlink():
                        continue
                    route = prefix + entry.name
                    if entry.is_dir(follow_symlinks=False):
                        if entry.name != '.port-reports' and not getattr(entry, 'is_junction', lambda: False)():
                            pending.append((entry.path, route + '/'))
                        continue
                    index.setdefault(route.casefold(), []).append(Path(entry.path))
        self.indices[root] = index
        return index

    def receipt(self, path, root, digest=None):
        if root not in self.evidence:
            receipt = root / '.port-reports/source-evidence.json'
            records = {}
            if receipt.is_file():
                receipt = _bounded(receipt, root)
                doc = self.metadata(receipt)
                if doc.get('schema') != 'resource-port-source-evidence-v1' or not isinstance(doc.get('files'), dict):
                    raise ValueError('Unsupported preflight source-evidence schema.')
                records = doc['files']
            self.evidence[root] = records
        value = self.evidence[root].get(str(path))
        if value is None:
            return None
        if not isinstance(value, dict) or value.get('sha256') != (digest if digest is not None else self.digest(path)):
            raise ValueError('Source evidence is not bound to current source bytes.')
        return value

    def find(self, root, reference, kind):
        """The 1 file a reference names. The answer holds for the whole pass, like the index it comes from."""
        key = (root, reference, kind)
        if key not in self.found:
            self.found[key] = self._find(root, reference, kind)
        return self.found[key]

    def _find(self, root, reference, kind):
        raw = _route(reference)
        index = self.index(root)
        candidates = []
        if _HEX.fullmatch(raw):
            if kind == 'shader':
                routes = {'shaderset/0x' + raw[2:].zfill(16) + '.msw'}
            else:
                routes = set()
                # A GUID-only source reference is admitted only with exact bound
                # extraction evidence; no basename or guessed route fallback.
                self.receipt(root / '__not_a_source__', root)
                if root not in self.guid_index:
                    by_guid = {}
                    for filename, info in self.evidence[root].items():
                        if not isinstance(info, dict):
                            continue
                        value = info.get('guid')
                        try:
                            guid = int(value, 0) if isinstance(value, str) else int(value)
                        except (TypeError, ValueError):
                            continue
                        by_guid.setdefault((guid, info.get('type')), []).append(filename)
                    self.guid_index[root] = by_guid
                key = (int(raw, 16), 'txtr' if kind == 'texture' else 'matl')
                for filename in self.guid_index[root].get(key, ()):
                    p = Path(filename)
                    # Stale evidence for a removed file is a missing dependency, not a crash.
                    if p.is_absolute() and p.is_file() and p.resolve().is_relative_to(root):
                        candidates.append(_bounded(p, root))
        else:
            p = Path(raw)
            if kind == 'texture':
                if p.suffix.casefold() in {'.dds', '.vtf'}:
                    routes = {p.as_posix()}
                elif raw.casefold().startswith('texture/') or p.suffix.casefold() == '.rpak':
                    routes = {p.with_suffix('.dds').as_posix()}
                else:
                    routes = {
                        'materials/' + Path(material_route_key(raw, fold=False)).with_suffix('.vtf').as_posix(),
                        p.with_suffix('.vtf').as_posix(),
                    }
            elif kind == 'shader':
                routes = {p.with_suffix('.msw').as_posix()}
            else:
                if p.suffix.casefold() == '.vmt':
                    routes = {p.as_posix(), 'materials/' + Path(material_route_key(raw, fold=False)).as_posix()}
                elif raw.casefold().startswith('material/') or p.suffix.casefold() == '.rpak':
                    routes = {p.with_suffix('.json').as_posix()}
                else:
                    routes = {
                        'materials/' + Path(material_route_key(raw, fold=False)).with_suffix('.vmt').as_posix(),
                        p.with_suffix('.vmt').as_posix(),
                    }
        for route in routes:
            candidates.extend(index.get(route.casefold(), []))
        found = {_bounded(p, root) for p in candidates}
        if len(found) != 1:
            raise LookupError('Missing/ambiguous ' + kind + ' dependency: ' + reference)
        return next(iter(found))

    def record(self, path, root):
        digest = self.digest(path)
        return {'sha256': digest, 'evidence': self.receipt(path, root, digest)}

    def texture(self, path, root, *, files=None):
        # The owner has just authenticated this exact path. Share that proof
        # between the closure and the binding instead of statting it again.
        digest = self.files[path]['digest']
        metadata = path.with_suffix('.json')
        meta_digest = None
        if metadata.is_file():
            metadata = _bounded(metadata, root)
            if files is None:
                meta_digest = self.digest(metadata)
            else:
                record = self.record(metadata, root)
                meta_digest = record['sha256']
                files[metadata.relative_to(root).as_posix().casefold()] = record
        raw = {
            'sha256': digest,
            'bytes': self.files[path]['stat'][0],
            'format': path.suffix.casefold(),
            'metadata_sha256': meta_digest,
            'profile': self.profile,
        }
        key = hashlib.sha256(_json_key(raw).encode()).hexdigest()
        group = self.texture_groups.setdefault(key, {'key': key, **raw, 'sources': set()})
        group['sources'].add(str(path))
        return {
            'key': key,
            'path': str(path),
            'sha256': digest,
            'bytes': raw['bytes'],
            'format': raw['format'],
            'metadata_sha256': meta_digest,
        }

    def pass_profile(self, path, doc, root):
        if (path, root) not in self.pass_profiles:
            self.pass_profiles[path, root] = _regenerated_pass_profile(doc, root)
        return self.pass_profiles[path, root]

    def source_digest(self, path, root, *options):
        """What a material is made from: every file it names with its content, what is missing by its name, and the options."""
        from port_materials import parse_vmt, shown_vmt, vmt_material_references, vmt_references
        import port_vmt_live
        from resource_model.source_identity import identities

        identity = identities(root)
        files, missing, waiting, live = {}, set(), [path], []
        for file in waiting:
            route = file.relative_to(root).as_posix().casefold()
            if route in files:
                continue
            files[route] = identity(file, self.digest(file))
            if file.suffix.casefold() == '.vmt':
                text = file.read_text(encoding='utf-8-sig')
                named = [('texture', ref) for ref in vmt_references(text)] + [('material', ref) for ref in vmt_material_references(text)]
                if (shown := shown_vmt(file, root)) != file:
                    waiting.append(_bounded(shown, root))
                with contextlib.suppress(ValueError):  # the conversion names what it cannot read
                    live += port_vmt_live.identity(parse_vmt(text))
            elif file.suffix.casefold() == '.json':
                doc = self.metadata(file)
                named = [('texture', ref) for ref in (doc.get('$textures') or {}).values()]
                named += [('shader', doc.get('shaderSet')), *(('material', doc.get(field)) for field in sorted(_MATERIAL_LINKS))]
                uber = file.with_suffix('.uber')
                if uber.is_file():
                    waiting.append(_bounded(uber, root))
            else:
                continue
            for kind, ref in named:
                if str(ref or '').casefold() in _ZERO:
                    continue
                try:
                    waiting.append(self.find(root, str(ref), kind))
                except (LookupError, ValueError):
                    missing.add(f'{kind} {ref}'.casefold())
        return digest(files, sorted(missing), *options, *([{'live': live}] if live else []))

    def name_materials(self, rows):
        """Give the materials what makes their names their own (porting_core.own_material_name).

        keep_material_names: the caller named those that it asks for, and only the ones that models draw get a name here."""
        for row in rows:
            if (row.get('_drawn_by_model') or not self.options.get('keep_material_names')) and row.get('action') in _MATERIAL_ACTIONS:
                root = Path(row['_root']).resolve(strict=True)
                row['_material_source_digest'] = self.source_digest(
                    _bounded(Path(row['path']), root), root, self.options.get('material_policy', 'compatible'),
                    {key: row.get(key) for key in ('_material_geometry_target', '_vmt_vertex_color_stream')},
                    *(str(row[key]) for key in ('_target_name', '_target_guid', '_source_material', '_source_game') if row.get(key)))

    def closure(self, path, root, *, converted=False):
        files = {}
        textures = []
        visited = set()

        def add(p):
            # find() and the selected row have already checked these paths.
            files[p.relative_to(root).as_posix().casefold()] = self.record(p, root)
            return p

        def material(p):
            add(p)
            if p in visited:
                return
            visited.add(p)
            if p.suffix.casefold() == '.vmt':
                from port_materials import shown_vmt, vmt_references, vmt_material_references

                if (shown := shown_vmt(p, root)) != p:
                    material(shown)
                    return
                text = p.read_text(encoding='utf-8-sig')
                refs = vmt_references(text)
                linked = vmt_material_references(text)
                for ref in linked:
                    material(self.find(root, ref, 'material'))
            else:
                doc = self.metadata(p)
                refs = doc.get('$textures', {})
                if not isinstance(refs, dict):
                    raise ValueError('Preflight material textures must be a slot dictionary.')
                refs = list(refs.values())
                uber = doc.get('$uber')
                q = (
                    (root / Path(_route(uber))).with_suffix('.uber')
                    if isinstance(uber, str)
                    else p.with_suffix('.uber')
                )
                if not q.is_file():
                    raise LookupError('Missing material Uber companion.')
                add(_bounded(q, root))
                regenerated = self.pass_profile(p, doc, root) if converted and p == path else None
                if regenerated is not None:
                    add(regenerated['shader'])
                    self.regenerated_proofs[p] = {
                        'profile': regenerated['profile'],
                        'pass_fields': regenerated['pass_fields'],
                    }
                else:
                    shader = doc.get('shaderSet')
                    if shader and str(shader).casefold() not in _ZERO:
                        add(self.find(root, str(shader), 'shader'))
                    for field in _MATERIAL_LINKS:
                        value = doc.get(field)
                        if value and str(value).casefold() not in _ZERO:
                            material(self.find(root, str(value), 'material'))
                if doc.get('$textureAnimation') and str(doc['$textureAnimation']).casefold() not in _ZERO:
                    raise LookupError(
                        'Animated material asset references need a separately verified preflight closure.'
                    )
            for reference in refs:
                if str(reference).casefold() in _ZERO:
                    continue
                texture = add(self.find(root, str(reference), 'texture'))
                textures.append(self.texture(texture, root, files=files))

        material(path)
        return files, textures


def _regenerated_pass_profile(doc, root):
    """Use the same reflected source and pass generator as material import."""
    from porting_core import shader_module

    helper = shader_module('shader_contract')
    try:
        doc = helper.with_interface(root, doc)
    except (ValueError, KeyError, OSError):
        return None
    family = doc.get('shaderType')
    if family == 'skn':
        profile = 'opaque-skn'
        layout = shader_module('import_opaque_skn').choose_skin_layout(doc)
        if layout is None:
            profile = 'detail-skn'
            layout = shader_module('import_detail_skn').choose_detail_skn_layout(doc)
    elif family == 'fix':
        profile = 'opaque-fix'
        layout = shader_module('import_opaque_fix').select_fix_layout(doc)
    else:
        return None
    if layout is None:
        return None
    try:
        source, digest = helper.material_shader(root, doc, layout.shader)
    except (OSError, ValueError, KeyError):
        return None
    return {
        'profile': profile + ':' + digest,
        'shader': _bounded(source, root),
        'pass_fields': {field: doc.get(field) for field in sorted(_MATERIAL_LINKS | {'$textureAnimation'})},
    }


def _material_pass_profile(source):
    """(True, the profile of 1 material file), or (False, None) when the planning pass has to report its error."""
    path, root = source
    try:
        doc = json.loads(path.read_text(encoding='utf-8-sig'))
        return True, _regenerated_pass_profile(doc, root)
    except (AttributeError, KeyError, OSError, TypeError, ValueError):
        return False, None


def _prewarm_pass_profiles(proof, rows, roots):
    """Reflect the shaders of the materials to convert on every core. The planning pass uses the results in row order."""
    from resource_model.concurrency import spread

    sources = {}
    for row in rows:
        try:
            root = roots[row['_root']]
            path = _bounded(Path(row['path']), root)
        except (KeyError, OSError, ValueError):
            continue  # The planning pass reports the same failure in row order.
        if row.get('action') in _MATERIAL_ACTIONS and path.suffix.casefold() != '.vmt':
            sources[path, root] = None
    for source, (known, profile) in zip(sources, spread(_material_pass_profile, list(sources)) or ()):
        proof.check()
        if known:
            proof.pass_profiles[source] = profile


_MODEL_COMPANION_SUFFIXES = ('.vg', '.rson', *SUFFIXES, '.skins')


def _prewarm_digests(proof, rows, roots, cancel):
    """Hash every row's source (and model companions) concurrently into the
    proof's digest cache. The sequential planning pass then reuses them and
    still performs every boundary and change check itself."""
    from porting_core import _ordered_io

    paths = {}
    for row in rows:
        try:
            raw_root = row['_root']
            if raw_root not in roots:
                roots[raw_root] = Path(raw_root).resolve(strict=True)
            root = roots[raw_root]
            path = _bounded(Path(row['path']), root)
            paths[path] = None
            if row.get('action') == 'Convert model' or row.get('_type') in {'mdl_', 'arig', 'aseq'}:
                for suffix in _MODEL_COMPANION_SUFFIXES:
                    companion = path.with_suffix(suffix)
                    if companion.is_file():
                        paths[_bounded(companion, root)] = None
        except (KeyError, OSError, ValueError):
            continue  # The planning pass reports the same failure in row order.
    for _ in _ordered_io(proof.digest, list(paths), cancel=cancel):
        pass


def deduplicate_conversion_rows(rows, options=None, *, cancel=None):
    """Plan exact repeated named-source jobs before conversion execution.

    Source trees and input rows are untouched. Returned rows carry raw original
    texture-content bindings/cache keys. Those keys do not authorize dropping
    distinct texture routes or reusing transformed bytes with different roles.
    Incomplete dependency closures are retained, never guessed/coalesced.
    """
    if not isinstance(rows, list):
        raise ValueError('Invalid preflight conversion rows.')
    options = options or {}
    copied = copy.deepcopy(rows)
    report = {
        'schema': 'resource-preconversion-dedup-v1',
        'input_rows': len(rows),
        'output_rows': len(rows),
        'conversion_jobs_removed': 0,
        'duplicate_rows': [],
        'texture_dependency_bindings': 0,
        'unique_texture_contents': 0,
        'texture_source_aliases': [],
        'source_texture_aliases': 0,
        'estimated_source_texture_bytes_reusable': 0,
        'skips': [],
        'scope': 'Per-run source proof. Raw texture keys require transform role/profile/options in any '
            'converted-result cache.',
    }
    if not options.get('deduplicate', True):
        report['enabled'] = False
        _Proof(options, cancel).name_materials(copied)
        return copied, report
    report['enabled'] = True
    proof = _Proof(options, cancel)
    keepers = []
    seen = {}
    roots = {}
    _prewarm_digests(proof, copied, roots, cancel)
    _prewarm_pass_profiles(proof, copied, roots)
    proof.name_materials(copied)
    for row in copied:
        proof.check()
        raw_root = row['_root']
        if raw_root not in roots:
            roots[raw_root] = Path(raw_root).resolve(strict=True)
        root = roots[raw_root]
        path = _bounded(Path(row['path']), root)
        logical = path.relative_to(root).as_posix().casefold()
        action = row.get('action')
        # Model conversion can consume included animation libraries not yet
        # described by a standalone row. Coalesce repeated same-file selections
        # only, never infer closure-equivalence across separate model roots.
        identity = (
            logical,
            action,
            row.get('_type'),
            row.get('source_version'),
            row.get('target_version'),
            row.get('_material_geometry_target'),
            row.get('_material_frame_encoding', 'packed'),
            row.get('_material_vertex_color'),
        )
        files = {logical: proof.record(path, root)}
        textures = []
        complete = True
        if action in _MATERIAL_ACTIONS or (row.get('_type') == 'matl' and path.suffix.casefold() == '.json'):
            try:
                files, textures = proof.closure(path, root, converted=action in _MATERIAL_ACTIONS)
            except LookupError as exc:
                complete = False
                report['skips'].append(
                    {'source': str(path), 'reason': 'unproven-dependency-closure', 'detail': str(exc)}
                )
        elif path.suffix.casefold() in {'.dds', '.vtf'}:
            # Bind the metadata companion into the fingerprint too: equal pixels
            # with different texture metadata are not the same conversion job.
            textures = [proof.texture(path, root, files=files)]
        elif action == 'Convert model' or row.get('_type') in {'mdl_', 'arig', 'aseq'}:
            identity += (str(path),)
            for suffix in _MODEL_COMPANION_SUFFIXES:
                companion = path.with_suffix(suffix)
                if companion.is_file():
                    files[companion.relative_to(root).as_posix().casefold()] = proof.record(
                        _bounded(companion, root), root
                    )
        if path in proof.regenerated_proofs:
            row['_preflight_regenerated_pass_contract'] = proof.regenerated_proofs[path]
        if textures:
            row['_preflight_texture_bindings'] = textures
            report['texture_dependency_bindings'] += len(textures)
            if path.suffix.casefold() in {'.dds', '.vtf'}:
                row['_preflight_texture_content_key'] = textures[0]['key']
        fingerprint = hashlib.sha256(
            _json_key(
                {'source_files': files, 'profile': proof.profile, 'source_guid': row.get('_source_guid')}
            ).encode()
        ).hexdigest()
        row['_preflight_source_key'] = fingerprint
        if not complete:
            row['_incomplete_closure'] = True
            keepers.append(row)
            continue
        previous = seen.get(identity)
        if previous is not None:
            canonical, old_fingerprint = previous
            if old_fingerprint != fingerprint:
                raise ValueError('Conflicting pre-conversion source identity or dependency closure: ' + logical)
            report['duplicate_rows'].append(
                {
                    'from_id': row.get('id'),
                    'to_id': canonical.get('id'),
                    'from_source': str(path),
                    'to_source': canonical['path'],
                    'logical_route': logical,
                    'action': action,
                }
            )
            if action != 'Companion':
                report['conversion_jobs_removed'] += 1
            continue
        seen[identity] = (row, fingerprint)
        keepers.append(row)
    for key, group in sorted(proof.texture_groups.items()):
        sources = sorted(group['sources'], key=lambda p: (p.casefold(), p))
        canonical = sources[0]
        for source in sources[1:]:
            report['texture_source_aliases'].append(
                {
                    'key': key,
                    'from_source': source,
                    'canonical_source': canonical,
                    'sha256': group['sha256'],
                    'bytes': group['bytes'],
                    'format': group['format'],
                    'metadata_sha256': group['metadata_sha256'],
                }
            )
            report['source_texture_aliases'] += 1
            report['estimated_source_texture_bytes_reusable'] += group['bytes']
    report['regenerated_pass_closures'] = [
        {'source': str(path), **record}
        for path, record in sorted(proof.regenerated_proofs.items(), key=lambda p: str(p[0]).casefold())
    ]
    report['unique_texture_contents'] = len(proof.texture_groups)
    report['output_rows'] = len(keepers)
    return keepers, report
