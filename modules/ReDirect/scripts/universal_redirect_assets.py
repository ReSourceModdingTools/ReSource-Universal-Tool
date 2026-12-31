"""Actor model and animation sources for sequence preview.

Everything comes from game data through existing RUT readers:
- NPC settings: the game's aisettings index (registry `actor_models.aisettings`),
  parsed with the shared Source KeyValues reader.
- Packages: the `R locate` asset locator (names and GUIDs) and `R list` (asset
  dependencies), following the registry `animation_sources.chain` of asset types
  from a model to its animation sequences.
Nothing is guessed: every unresolved item names the exact missing field or asset.

Display contract: every result a person sees carries `code` (stable, for the UI) and `message` (plain words, no
paths, GUIDs, file names or internal names). Technical specifics go to `detail` (job log / tooltip only).
Animations carry `label` (readable name derived from the model's own sequence names) and `group` (readable source).
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


import json
import os
import subprocess
from pathlib import Path, PurePosixPath

import universal_redirect_evidence as evidence_api

GAME_ROOT_ENV = 'RESOURCE_SEQUENCE_GAME_ROOT'


def game_roots(given=()):
    roots = [Path(p) for p in given or ()]
    if not roots and os.environ.get(GAME_ROOT_ENV):
        roots = [Path(p) for p in os.environ[GAME_ROOT_ENV].split(os.pathsep) if p]
    return roots


# ---------------------------------------------------------------- readable names


def _tokens(name):
    """Words of an asset/sequence name: file stem split at _ - . space and lower/upper case changes."""
    stem = PurePosixPath(str(name).replace('\\', '/')).stem if '/' in str(name) or '\\' in str(name) else str(name)
    words, word = [], ''
    for ch in stem:
        if ch in '_-. ':
            words.append(word)
            word = ''
        elif word and ch.isupper() and word[-1].islower():
            words.append(word)
            word = ch
        else:
            word += ch
    words.append(word)
    return [w.lower() for w in words if w]


def readable(words):
    text = ' '.join(words)
    return text[:1].upper() + text[1:]


def shared_prefix(token_lists):
    """Leading words every name shares, kept short enough that each name keeps at least 1 word of its own."""
    if len(token_lists) < 2:
        return 0
    n = min(len(t) for t in token_lists) - 1
    for i in range(max(n, 0)):
        if len({t[i] for t in token_lists}) != 1:
            return i
    return max(n, 0)


def readable_labels(names):
    """name -> readable label for 1 set of sibling names (e.g. every animation of 1 model): words they all share
    at the front (the model or rig name repeated in each) are dropped, the rest become plain words."""
    tokens = {n: _tokens(n) or [str(n)] for n in names}
    cut = shared_prefix(list(tokens.values()))
    return {n: readable(t[cut:]) for n, t in tokens.items()}


def readable_activity(activity):
    """Engine activity names are ACT_<WORDS> by the Source activity naming convention; the words are the label."""
    words = _tokens(activity or '')
    return readable(words[1:] if len(words) > 1 and words[0] == 'act' else words)


# ---------------------------------------------------------------- NPC settings


def _kv_parse(text):
    home = str(rut_paths.ROOT / 'foundation/scripts')
    import sys

    if home not in sys.path:
        sys.path.insert(0, home)
    from formats.resource_kv.resource_kv import parse

    return parse(text)


def load_settings(rule, roots):
    """Settings name -> {name, block, file, scalars, conditional}. Later roots override earlier ones."""
    found, folders = {}, []
    for root in roots:
        for sub in rule['search']:
            folder = (root / sub / rule['folder']) if sub else (root / rule['folder'])
            index = folder / rule['index']
            if not index.is_file():
                continue
            folders.append(str(folder))
            for node in _kv_parse(index.read_text(encoding='utf-8-sig', errors='replace')):
                for entry in node.children:
                    if entry.key != rule['import_key'] or not entry.value:
                        continue
                    path = folder / entry.value
                    if not path.is_file():
                        continue
                    block = next(
                        (n for n in _kv_parse(path.read_text(encoding='utf-8-sig', errors='replace')) if n.children),
                        None,
                    )
                    if block is None:
                        continue
                    scalars = {c.key: c.value for c in block.children if c.value is not None and not c.condition}
                    conditional = [
                        {'key': c.key, 'value': c.value, 'condition': c.condition}
                        for c in block.children
                        if c.value is not None and c.condition
                    ]
                    found[PurePosixPath(entry.value).stem] = {
                        'name': PurePosixPath(entry.value).stem,
                        'block': block.key,
                        'file': str(path),
                        'scalars': scalars,
                        'conditional': conditional,
                    }
    return found, folders


def settings_summary(rule, settings):
    return [
        {
            'name': s['name'],
            'base_class': s['scalars'].get(rule['class_key']),
            'model': s['scalars'].get(rule['model_key']),
            'model_variants': {
                k[len(rule['model_key']) + 1 :]: v
                for k, v in s['scalars'].items()
                if k.startswith(rule['model_key'] + '_')
            },
            'file': s['file'],
        }
        for s in sorted(settings.values(), key=lambda s: s['name'])
    ]


def resolve_actor_model(actor, rules, settings, folders):
    """Ordered registry sources; the first that yields a model wins. Missing lists the exact fields."""
    missing = []
    for source in rules['sources']:
        if source['kind'] == 'field':
            if actor.get(source['field']):
                return {'status': 'resolved', 'model': actor[source['field']], 'source': 'actor.' + source['field']}
            missing.append('actor.' + source['field'])
            continue
        rule = rules[source['kind']]
        name = actor.get(source['field']) or actor.get(source['default'])
        how = (
            'actor.' + source['field']
            if actor.get(source['field'])
            else f'actor.{source["default"]} (settings named after it)'
        )
        candidates = sorted(
            s['name'] for s in settings.values() if s['scalars'].get(rule['class_key']) == actor.get('classname')
        )
        if not folders:
            missing.append(
                f'{source["kind"]} index ({rule["folder"]}/{rule["index"]}): no game root given (--game-root or {GAME_ROOT_ENV})'
            )
            continue
        row = settings.get(name)
        if row is None:
            missing.append(
                f'{source["kind"]} "{name}" from {how} not in {rule["folder"]}/{rule["index"]}; set actor.{source["field"]}'
                + (' to one of ' + ', '.join(candidates) if candidates else '')
            )
            continue
        model = row['scalars'].get(rule['model_key'])
        detail = {
            'name': row['name'],
            'file': row['file'],
            'base_class': row['scalars'].get(rule['class_key']),
            'from': how,
            'model_variants': {
                k[len(rule['model_key']) + 1 :]: v
                for k, v in row['scalars'].items()
                if k.startswith(rule['model_key'] + '_')
            },
        }
        if model:
            return {'status': 'resolved', 'model': model, 'source': source['kind'], 'settings': detail}
        missing.append(f'{rule["model_key"]} in {source["kind"]} "{name}" ({row["file"]})')
    no_root = not folders and any(s['kind'] != 'field' for s in rules['sources'])
    return {
        'status': 'missing',
        'code': 'no_game_folder' if no_root else 'no_model',
        'message': 'Set the game folder in Settings.' if no_root else 'No model.',
        'model': None,
        'source': None,
        'missing': missing,  # technical detail: exact fields/files, for the job log only
        'candidates': sorted(
            s['name']
            for s in settings.values()
            if s['scalars'].get(rules['aisettings']['class_key']) == actor.get('classname')
        ),
    }


# ---------------------------------------------------------------- packages


def _guid(value):
    return str(value).lower().removeprefix('0x').rjust(16, '0')


def _run_json(command):
    done = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', errors='replace')
    if done.returncode:
        raise RuntimeError((done.stderr or done.stdout).strip()[-2000:])
    text = done.stdout
    return json.loads(text[text.index('{') :])


# Windows CreateProcess caps a command line at 32767 characters; queries are split into commands that fit.
COMMAND_LINE_LIMIT = 32767


def _batches(command, flag, values):
    """`command` + `flag value` pairs, split so every command fits the OS command-line limit."""
    base = len(subprocess.list2cmdline(command))
    batch, size = [], base
    for value in values:
        extra = len(flag) + len(value) + 4
        if batch and size + extra > COMMAND_LINE_LIMIT:
            yield batch
            batch, size = [], base
        batch += [flag, value]
        size += extra
    if batch:
        yield batch


class _Lookups:
    """Answers of the native host (locate in the index, dependencies of a package asset), kept on disk beside the
    host and reused while the file they came from is unchanged (its size and write time are part of every key).
    Every host call reads a whole index or package (seconds each), so a scene edit asks only what is new."""

    def __init__(self):
        self.path, self.rows, self.dirty = None, {}, False

    def open(self, host):
        path = Path(host).parent / 'sequence-lookups.cache.json'
        if path != self.path:
            self.path, self.rows, self.dirty = path, {}, False
            try:
                self.rows = json.loads(path.read_text(encoding='utf-8'))
            except (OSError, ValueError):
                self.rows = {}
        return self

    @staticmethod
    def stamp(file):
        try:
            st = os.stat(file)
            return f'{file}|{st.st_size}|{st.st_mtime_ns}'
        except OSError:
            return f'{file}|missing'

    def get(self, key):
        row = self.rows.get(key)
        return row['value'] if isinstance(row, dict) else None

    def put(self, file, key, value):
        self.rows[key] = {'file': file, 'value': value}
        self.dirty = True

    def save(self):
        if not self.dirty or self.path is None:
            return
        # answers from files that changed since can never be asked again (the stamp leads every key): dropped
        stamps = {}
        live = {}
        for key, row in self.rows.items():
            file = row.get('file') if isinstance(row, dict) else None
            if file is None:
                continue
            if file not in stamps:
                stamps[file] = self.stamp(file)
            if key.startswith(stamps[file] + '#'):
                live[key] = row
        self.rows, self.dirty = live, False
        temp = self.path.with_suffix('.tmp')
        try:
            temp.write_text(json.dumps(live), encoding='utf-8')
            rut_scratch.replace(temp, self.path, patience=2)
        except OSError:
            pass


_LOOKUPS = _Lookups()


def _locate(cache, host, *, names=(), guids=()):
    memo = _LOOKUPS.open(host)
    source = memo.stamp(str(cache))
    command = [str(host), 'locate', '--cache', str(cache)]
    out = {}
    for flag, values in (('--name-exact', sorted(set(names))), ('--guid', sorted(set(guids)))):
        ask = []
        for value in values:
            key = (value if flag == '--name-exact' else _guid(value))
            hit = memo.get(f'{source}#{flag}#{key}')
            if hit is None:
                ask.append(value)
            else:
                out[key] = hit
        for batch in _batches(command, flag, ask):
            for row in _run_json(command + batch).get('queries', []):
                key = row['query'] if flag == '--name-exact' else _guid(row['query'])
                out[key] = [dict(c, guid=_guid(c['guid'])) for c in row.get('candidates', [])]
                memo.put(str(cache), f'{source}#{flag}#{key}', out[key])
    memo.save()
    return out


def _preload_names(index, rule):
    """Package file names a preload index lists under its list key (RSON: `Key: [ a.rpak "b.rpak" ]`, // comments)."""
    text = '\n'.join(
        line.split('//', 1)[0] for line in index.read_text(encoding='utf-8', errors='replace').splitlines()
    )
    at = text.find(rule['list_key'])
    start = text.find('[', at) if at >= 0 else -1
    end = text.find(']', start) if start >= 0 else -1
    if end < 0:
        return set()
    return {token.strip('"\',').lower() for token in text[start + 1 : end].split() if token.strip('"\',')}


def order_candidates(candidates, rule):
    """Same asset in several packages: the copies the game loads first (registry `actor_models.package_preference`),
    then locator order. A folder with a preload index loads only what it lists; a folder without one is engine-loaded.
    """
    if not rule or len(candidates) < 2:
        return list(candidates)
    listed = {}

    def rank(candidate):
        package = Path(candidate['package'])
        index = package.parent / rule['preload_index']
        if index not in listed:
            listed[index] = _preload_names(index, rule) if index.is_file() else None
        names = listed[index]
        return 0 if names is None or package.name.lower() in names else 1

    return [c for _, _, c in sorted((rank(c), i, c) for i, c in enumerate(candidates))]


def _dependencies(assets, host):
    memo = _LOOKUPS.open(host)
    by_package = {}
    for asset in assets:
        by_package.setdefault(asset['package'], set()).add(asset['guid'])
    deps = {}
    for package, guids in by_package.items():
        source = memo.stamp(str(package))
        ask = []
        for guid in sorted(guids):
            hit = memo.get(f'{source}#deps#{_guid(guid)}')
            if hit is None:
                ask.append(guid)
            else:
                deps[_guid(guid)] = hit
        command = [str(host), 'list', package, '--format', 'json']
        for batch in _batches(command, '--guid', ask):
            for row in _run_json(command + batch).get('assets', []):
                deps[_guid(row['guid'])] = [_guid(d) for d in row.get('dependencies', [])]
                memo.put(str(package), f'{source}#deps#{_guid(row["guid"])}', deps[_guid(row['guid'])])
    memo.save()
    return deps


def _prefetch(cache, host, expand_types, *, assets=(), names=()):
    """Names, assets and their dependency closure in 1 native call (`locate --expand-types`): the locator loads once
    and each package opens once, instead of 1 call per lookup round. Every copy of a named asset is expanded, so
    whichever copy the caller ranks first is answered. Fills the lookup memo the per-round queries read; skipped when
    everything is memoized. A host without the option leaves the per-round path."""
    memo = _LOOKUPS.open(host)
    source = memo.stamp(str(cache))
    ask = [a for a in assets if memo.get(f'{memo.stamp(str(a["package"]))}#deps#{_guid(a["guid"])}') is None]
    ask_names = sorted({n for n in names if memo.get(f'{source}#--name-exact#{n}') is None})
    if not (ask or ask_names) or not expand_types:
        return
    command = [str(host), 'locate', *sorted({str(a['package']) for a in ask}), '--cache', str(cache)]
    command += ['--expand-types', ','.join(expand_types)]
    batches = [b for b in _batches(command, '--guid', sorted({a['guid'] for a in ask}))]
    batches += [b for b in _batches(command, '--name-exact', ask_names)]
    for batch in batches:
        try:
            found = _run_json(command + batch)
        except (OSError, RuntimeError, ValueError):
            return
        if 'dependencies' not in found:
            return
        for row in found.get('queries', []):
            cands = [dict(c, guid=_guid(c['guid'])) for c in row.get('candidates', [])]
            if '--name-exact' in batch and row['query'] in ask_names:
                memo.put(str(cache), f'{source}#--name-exact#{row["query"]}', cands)
            else:
                memo.put(str(cache), f'{source}#--guid#{_guid(row["query"])}', cands)
        for row in found['dependencies']:
            memo.put(
                str(row['package']),
                f'{memo.stamp(str(row["package"]))}#deps#{_guid(row["guid"])}',
                [_guid(d) for d in row.get('dependencies', [])],
            )
    memo.save()


class PackageIndex:
    """Model name -> package asset, and model -> sequences through the registry asset-type chain."""

    def __init__(self, cache=None, host=None):
        self.host = Path(host) if host else evidence_api.host_executable()
        self.cache = Path(cache) if cache else self.host.parent / 'resource-assets.cache'
        if not self.host.is_file():
            self.status = {
                'status': 'unavailable',
                'code': 'no_host',
                'reason': 'Reinstall RUT.',
                'detail': 'RUT native host not found: ' + str(self.host),
            }
        else:
            self.status = {'status': 'ok', 'code': 'ok', 'cache': str(self.cache)}

    @property
    def ok(self):
        return self.status['status'] == 'ok'

    def models(self, names, chain=()):
        """With the animation chain, the models' sequence closure is read in the same native call."""
        if chain:
            _prefetch(self.cache, self.host, list(chain[:-1]), names=names)
        found = _locate(self.cache, self.host, names=names)
        return {name: found.get(name, []) for name in names}

    def sequences(self, model_assets, chain):
        """Model guid -> {chain: [{type, assets}], sequences: {stem: asset}} following dependencies.

        Assets of the last chain type are collected at every depth, so sequences a model lists itself are found as
        well as those of its rigs. Each sequence carries `label` (readable, unique within the model) and `group`
        (readable name of what supplies it: the model itself or a rig)."""
        if chain:
            _prefetch(self.cache, self.host, list(chain[:-1]), assets=model_assets)
        result = {m['guid']: {'chain': [], 'sequences': {}} for m in model_assets}
        level = {m['guid']: [m] for m in model_assets}
        final = {m['guid']: {} for m in model_assets}  # owner -> guid -> (asset, supplier asset)
        for depth, kind in enumerate(chain):
            frontier = [a for assets in level.values() for a in assets]
            deps = _dependencies(frontier, self.host) if frontier else {}
            wanted = {g for a in frontier for g in deps.get(a['guid'], [])}
            located = _locate(self.cache, self.host, guids=wanted) if wanted else {}
            next_level = {}
            for owner, assets in level.items():
                picked = {}
                for asset in assets:
                    for guid in deps.get(asset['guid'], []):
                        for cand in located.get(guid, []):
                            if cand['type'] == kind:  # same asset in several packages: first located copy
                                picked.setdefault(guid, cand)
                                if depth == len(chain) - 1:
                                    final[owner].setdefault(guid, (cand, asset))
                            elif cand['type'] == chain[-1] and depth < len(chain) - 1:
                                final[owner].setdefault(guid, (cand, asset))
                next_level[owner] = list(picked.values())
                if depth < len(chain) - 1:
                    result[owner]['chain'].append(
                        {
                            'type': kind,
                            'assets': [{k: a[k] for k in ('name', 'guid', 'package')} for a in picked.values()],
                        }
                    )
            level = next_level
        models = {m['guid']: m for m in model_assets}
        for owner, found in final.items():
            rows = {}
            for asset, supplier in found.values():
                stem = PurePosixPath(asset['name']).stem
                if stem not in rows:
                    rows[stem] = (asset, supplier)
            groups = {}
            for stem, (asset, supplier) in rows.items():
                group = 'This model' if supplier['guid'] == owner else readable(_tokens(supplier['name']))
                groups.setdefault(group, []).append(stem)
            for group, stems in groups.items():
                labels = readable_labels(stems)  # siblings of 1 source share their leading words
                for stem in stems:
                    row = {k: rows[stem][0][k] for k in ('name', 'guid', 'package', 'type')}
                    row['label'], row['group'] = labels[stem], group
                    result[owner]['sequences'][stem] = row
            result[owner]['model_label'] = readable(_tokens(models[owner]['name']))
        return result

    def lost_roots(self, rigs, sequences):
        """Guids of the sequences that lost the rotation of their root bone, so the model lies on its side. The host
        decides by comparing all sequences of a rig (formats/sequence_root_repair.hpp)."""
        packages = sorted({str(a['package']) for a in [*rigs, *sequences]})
        memo = _LOOKUPS.open(self.host)
        beside = '#'.join(memo.stamp(p) for p in [str(self.host), *packages])
        lost = set()
        for rig in rigs:
            file = str(rig['package'])
            key = f'{memo.stamp(file)}#roots#{_guid(rig["guid"])}#{beside}'
            found = memo.get(key)
            if found is None:
                rows = _run_json([str(self.host), 'animation-roots', *packages, '--guid', rig['guid']])['clips']
                found = [_guid(row['guid']) for row in rows if row['lost']]
                memo.put(file, key, found)
            lost.update(found)
        memo.save()
        return lost


# ---------------------------------------------------------------- CLI: animations usable on 1 entity

_roots = game_roots


def entity_animations(actor, registry, *, game_roots=(), cache=None):
    """The model of 1 entity (sequence actor fields: model / aisettings / classname) and every animation usable on
    it from the game packages: the model's own sequences and those of every rig it includes. Durations are read
    natively by the editor (skit::animation_catalog); this headless listing reports names and sources."""
    rules = registry['actor_models']
    roots = _roots(game_roots)
    settings, folders = load_settings(rules['aisettings'], roots) if roots else ({}, [])
    model = resolve_actor_model(actor, rules, settings, folders)
    out = {'schema': 'rut-sequence-animations-v1', 'model': model, 'animations': []}
    if not model['model']:
        return dict(out, code=model['code'], message=model['message'])
    index = PackageIndex(cache)
    if not index.ok:
        return dict(out, code=index.status['code'], message=index.status['reason'], detail=index.status.get('detail'))
    try:
        found = order_candidates(index.models([model['model']], registry['animation_sources']['chain']).get(model['model'], []), rules.get('package_preference'))
        if not found:
            return dict(out, code='model_not_found', message='Model not found in the game files.')
        tree = index.sequences([found[0]], registry['animation_sources']['chain'])[found[0]['guid']]
    except (RuntimeError, ValueError, KeyError) as error:
        return dict(out, code='read_failed', message='Could not read game files.', detail=str(error))
    model['label'] = tree.get('model_label')
    rows = sorted(tree['sequences'].items(), key=lambda kv: (kv[1]['group'] != 'This model', kv[1]['group'], kv[1]['label']))
    out['animations'] = [
        {'sequence': stem, 'label': row['label'], 'group': row['group'], 'seconds': None, 'guid': row['guid'],
         'package': row['package']}
        for stem, row in rows
    ]
    if not rows:
        return dict(out, code='no_animations', message='This model has no animations.')
    return dict(out, code='ok', message=f'{len(rows)} animations.')


def main(argv=None):
    import argparse

    p = argparse.ArgumentParser(prog='universal_redirect_assets')
    p.add_argument('action', choices=['animations'])
    p.add_argument('--model', help='model asset name')
    p.add_argument('--aisettings', help='NPC settings name')
    p.add_argument('--classname', help='entity class')
    p.add_argument('--game-root', action='append', default=[])
    p.add_argument('--cache', help='asset locator cache (default: beside the RUT host)')
    p.add_argument(
        '--registry', default=str(rut_paths.ROOT / 'foundation/scripts/universal_redirect_clips.json')
    )
    a = p.parse_args(argv)
    registry = json.loads(Path(a.registry).read_text(encoding='utf-8'))
    actor = {k: v for k, v in (('model', a.model), ('aisettings', a.aisettings), ('classname', a.classname)) if v}
    print(json.dumps(entity_animations(actor, registry, game_roots=a.game_root, cache=a.cache), indent=1))


if __name__ == '__main__':
    main()
