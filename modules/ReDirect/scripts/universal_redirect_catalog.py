"""Readable catalog of what a ReDirect can place, for the Add picker.

Every name, group and visibility decision comes from data:
- characters: the game's AI settings (title -> localisation, BodyType/AIClass -> group); the group is
  named after the game's own model folder of that body type's canonical settings (stem == BaseClass);
- weapons: the game's weapon settings (printname -> localisation, menu_category, playermodel), placed
  as the model-showing class scripts create most often;
- objects: registered classes that game scripts create (CreateEntity evidence) and that can show a
  model (they inherit the common native ancestor of every class whose game settings name a model);
- everything else is listed under Advanced with a plain reason.
Internal names (classnames, native classes, paths) are never labels; they are kept for search only.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import csv
import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path, PurePosixPath

HOME = (rut_paths.ROOT / 'foundation/scripts')
if str(HOME) not in sys.path:
    sys.path.insert(0, str(HOME))
if str(rut_paths.ROOT) not in sys.path:
    sys.path.insert(0, str(rut_paths.ROOT))
from formats.localization import language_sources  # noqa: E402

# Game file-format facts (not entity lists): where the data lives and which keys carry what.
FORMAT = {
    # AIClass is the AI type; BodyType is only the collision body (frag drones report "human").
    'character': {'title_key': 'title', 'kind_keys': ('AIClass', 'BodyType')},
    'weapon': {
        'folder': 'weapons',
        'name_key': 'printname',
        'kind_key': 'menu_category',
        'model_key': 'playermodel',
    },
    'localisation': {'token': '#'},
    'evidence': {
        'inheritance': 'native-entity-inheritance.json',
        'script_refs': 'script-class-references.json',
        'weapon_family': 'weapon-definitions.csv',
        'npc_profiles': 'npc-profiles.csv',
        'create_api': 'CreateEntity',
    },
}

_HASH = re.compile(r'^[0-9a-f]{8}$')


def _vowel(t):
    return any(c in 'aeiouy' for c in t)


def humanize(name):
    """identifier -> 'Words like this'; vowel-less tokens (lmg, smg) are read as abbreviations."""
    words = [w for w in re.split(r'[_\s]+', name) if w and not _HASH.match(w)]
    out = [w.upper() if w.isalpha() and (len(w) <= 2 or not _vowel(w.lower())) else w.lower() for w in words]
    text = ' '.join(out)
    return text[:1].upper() + text[1:] if text else name


def plural(word):
    return word if word.endswith('s') else word + 's'


# ---------------------------------------------------------------- sources


def _localisation(platforms):
    """Language text of the installs and mods the script folders belong to, by RUT's shared finder."""
    roots = dict.fromkeys(root for p in platforms for root in language_sources.owner_roots(p / 'scripts'))
    return language_sources.load(roots, FORMAT['localisation'].get('language'))


def _localise(table, value):
    """Localised text, the value itself when it is already plain text, or None (empty or unresolved)."""
    value = (value or '').strip()
    if not value:
        return None
    token = FORMAT['localisation']['token']
    key = value[len(token) :] if value.startswith(token) else value
    text = (table.get(key) or '').replace('\n', ' ').strip()
    if text:
        return text
    # A bare identifier with no translation is an unresolved key, not a name.
    return None if value.startswith(token) or re.fullmatch(r'[A-Za-z0-9_]+', value) and '_' in value else value


def _evidence_folder(evidence):
    for s in evidence.sources:
        if s.get('role') == 'entity_catalog':
            return Path(s['path']).parent
    return None


def _native_chains(folder):
    path = folder / FORMAT['evidence']['inheritance'] if folder else None
    if not path or not path.is_file():
        return {}
    types = json.loads(path.read_text(encoding='utf-8')).get('types', [])
    return {t['native_class']: t.get('base_classes') or [t['native_class']] for t in types if t.get('side') == 'server'}


def _script_creates(folder):
    path = folder / FORMAT['evidence']['script_refs'] if folder else None
    if not path or not path.is_file():
        return Counter()
    api = FORMAT['evidence']['create_api']
    refs = json.loads(path.read_text(encoding='utf-8'))
    return Counter({k: sum(r.get('api') == api for r in v.get('references', [])) for k, v in refs.items()})


def _csv_column(folder, name, column):
    path = folder / FORMAT['evidence'][name] if folder else None
    if not path or not path.is_file():
        return set()
    with path.open(encoding='utf-8-sig', newline='') as f:
        return {r[column] for r in csv.DictReader(f) if r.get(column)}


def _weapons(script_folders):
    from modules.ReInterface.rui.weapon_config import scalar_settings

    rule = FORMAT['weapon']
    found = {}
    for folder in script_folders:
        wf = folder / rule['folder']
        for path in sorted(wf.glob('*.txt')) if wf.is_dir() else ():
            try:
                s = scalar_settings(path.read_text(encoding='utf-8-sig', errors='replace'))
            except Exception:
                continue
            found[path.stem] = s
    return found


def _common_ancestor(chains):
    chains = [c for c in chains if c]
    if not chains:
        return None
    rest = [set(c) for c in chains[1:]]
    return next((t for t in chains[0] if all(t in r for r in rest)), None)


def _parts(model):
    return PurePosixPath((model or '').replace('\\', '/').lower()).parts


def _generated_folders(models):
    """Top model folders whose subfolders are mostly hash-suffixed (ported output): storage, not taxonomy."""
    subs = defaultdict(set)
    for m in models:
        p = _parts(m)
        if len(p) > 3:
            subs[p[1]].add(p[2])
    return {f for f, s in subs.items() if sum(bool(_HASH.match(x.rsplit('_', 1)[-1])) for x in s) * 2 > len(s)}


def _folder_of(model, generated=frozenset()):
    """The game's model taxonomy folder: the segment under the model root (mdl/<folder>/...)."""
    p = _parts(model)
    return p[1] if len(p) > 2 and p[1] not in generated else None


def _lead_stripper(names):
    """Drops the longest leading words shared by at least 1/3 of the names (mp_weapon_ ...)."""
    split = [n.split('_') for n in names]
    counts = Counter(tuple(t[:d]) for t in split for d in range(1, len(t)))
    shared = {p for p, c in counts.items() if c * 3 >= len(split)}

    def strip(name):
        t = name.split('_')
        d = max((d for d in range(1, len(t)) if tuple(t[:d]) in shared), default=0)
        return '_'.join(t[d:])

    return strip


# ---------------------------------------------------------------- catalog


def build(evidence, settings, folders, *, character_rule):
    """character_rule: registry actor_models.aisettings (class_key, model_key)."""
    ev_folder = _evidence_folder(evidence)
    chains = _native_chains(ev_folder)
    creates = _script_creates(ev_folder)
    classes = evidence.classes
    chain_of = lambda cls: chains.get((classes.get(cls) or {}).get('native_class'), [])

    script_folders = list(dict.fromkeys(Path(f).parent for f in folders))
    platforms = list(dict.fromkeys(p.parent for p in script_folders))
    loc = _localisation(platforms)
    weapons = _weapons(script_folders)

    ckey, mkey = character_rule['class_key'], character_rule['model_key']
    crule = FORMAT['character']
    entries = []

    # Characters --------------------------------------------------------
    chars = []
    for name, s in sorted(settings.items()):
        sc = s['scalars']
        cls, model = sc.get(ckey), sc.get(mkey)
        if cls not in classes:
            continue
        kind = next((sc[k] for k in crule['kind_keys'] if sc.get(k)), None)
        chars.append({'name': name, 'cls': cls, 'model': model, 'kind': kind, 'sc': sc})
    npc_classes = {c['cls'] for c in chars} | _csv_column(ev_folder, 'npc_profiles', 'base_class')
    character_base = _common_ancestor([chain_of(k) for k in npc_classes if k in classes])

    # group per body type: the model folder of that type's canonical settings (stem == class), else majority
    generated = _generated_folders([s['scalars'].get(mkey) for s in settings.values()])
    folder_of = lambda m: _folder_of(m, generated)
    kind_folder = {}
    by_kind = defaultdict(list)
    for c in chars:
        by_kind[c['kind']].append(c)
    for kind, members in by_kind.items():
        canon = [folder_of(c['model']) for c in members if c['name'] == c['cls'] and folder_of(c['model'])]
        counts = Counter(folder_of(c['model']) for c in members if folder_of(c['model']))
        kind_folder[kind] = canon[0] if canon else (counts.most_common(1)[0][0] if counts else None)

    # Namespace words: a leading classname word shared by 3+ registered classes (npc_, prop_, info_ ...).
    first = Counter(k.split('_', 1)[0] for k in classes if '_' in k)
    namespace = {w for w, n in first.items() if n >= 3}

    def plain(identifier):
        head, _, rest = identifier.partition('_')
        return humanize(rest if rest and head in namespace else identifier)

    def class_name(cls):
        """A class's readable name: its canonical settings' title, else its classname minus the namespace."""
        canon = (settings.get(cls) or {}).get('scalars', {})
        return _localise(loc, canon.get(crule['title_key'])) or plain(cls)

    named = []
    for c in chars:
        folder = kind_folder.get(c['kind'])
        group = plural(humanize(folder)) if folder else plural(humanize(c['kind'] or 'character'))
        named.append((c, _localise(loc, c['sc'].get(crule['title_key'])), group))
    # A title several settings share is a type, not a name: then the settings' own words name it.
    shared = Counter((t, g) for _, t, g in named if t)
    for c, title, group in named:
        own = '_'.join(w for w in c['name'].split('_') if w and w not in set(c['cls'].split('_')))
        if title and shared[(title, group)] == 1:
            label = title
        elif own:
            label = humanize(own)
        else:
            label = title or plain(c['name'])
        kind_name = class_name(c['cls'])
        detail = kind_name if kind_name.casefold() != label.casefold() else ''
        entries.append(
            {
                'label': label,
                'detail': detail,
                'group': group,
                'classname': c['cls'],
                'aisettings': c['name'],
                'model': c['model'] or '',
                'source': 'character',
                'advanced': not c['model'],
                'reason': '' if c['model'] else 'Has no model in the game files',
                'search': ' '.join(filter(None, (c['name'], c['cls'], c['kind'], c['model']))),
            }
        )

    # Model capability: common ancestor of every class whose game settings name a model.
    model_classes = [chain_of(c['cls']) for c in chars if c['model']]
    model_classes += [chain_of(f) for f in _csv_column(ev_folder, 'weapon_family', 'entity_family')]
    model_classes += [chain_of(f) for f in _csv_column(ev_folder, 'npc_profiles', 'base_class')]
    model_base = _common_ancestor(model_classes)
    shows_model = lambda cls: bool(model_base) and model_base in chain_of(cls)
    is_character = lambda cls: bool(character_base) and character_base in chain_of(cls)

    spawnable = {k for k, n in creates.items() if n and k in classes}
    objects = sorted(
        (k for k in spawnable if shows_model(k) and not is_character(k)), key=lambda k: (-creates[k], k)
    )
    prop_class = objects[0] if objects else None

    # Weapons -----------------------------------------------------------
    wrule = FORMAT['weapon']
    wgroup = plural(humanize(wrule['folder'].rstrip('s')))
    taken = set()
    short = _lead_stripper(list(weapons))
    for name, sc in sorted(weapons.items()):
        model, token = sc.get(wrule['model_key']), sc.get(wrule['name_key'])
        if not (model and token and prop_class):
            continue
        kind = sc.get(wrule['kind_key']) or ''
        label = _localise(loc, token) or humanize(short(name))
        detail = humanize(kind) if kind else ''
        if (label, detail) in taken:
            continue
        taken.add((label, detail))
        # Shown by default: weapons the game sorts into a weapon type; the rest (abilities, skins,
        # dev tools) stay under Advanced.
        shown = bool(kind)
        entries.append(
            {
                'label': label,
                'detail': detail,
                'group': wgroup,
                'classname': prop_class,
                'aisettings': '',
                'model': model,
                'source': 'weapon',
                'advanced': not shown,
                'reason': '' if shown else 'Not sorted into a weapon type in the game files',
                'search': ' '.join(filter(None, (name, kind, model))),
            }
        )

    # Objects and the rest: readable name from the classname minus its namespace word. Objects share 1
    # group named after the most-created object class's namespace word (prop_ -> Props).
    used = {e['classname'] for e in entries if e['aisettings']}
    prop_head = prop_class.partition('_')[0] if prop_class else ''
    object_group = plural(humanize(prop_head)) if prop_head in namespace else 'Objects'

    for k in sorted(classes):
        if k in used:
            continue
        cat = classes[k].get('category') or ''
        if k in objects:
            label = plain(k) if k.partition('_')[0] == prop_head else humanize(k)
            adv, reason, group = False, '', object_group
        else:
            label = plain(k)
            adv = True
            group = cat or 'Other'
            reason = (
                'The game never creates this from a script'
                if k not in spawnable
                else 'A character type with no settings in the game files'
                if is_character(k)
                else 'Has no model; it is invisible in the scene'
            )
        entries.append(
            {
                'label': label,
                'detail': '',
                'group': group,
                'classname': k,
                'aisettings': '',
                'model': '',
                'source': 'object' if not adv else 'engine',
                'advanced': adv,
                'reason': reason,
                'search': ' '.join(filter(None, (k, cat))),
            }
        )

    # Group order: characters, weapons, objects, then Advanced; inside each, larger groups first.
    rank = {'character': 0, 'weapon': 1, 'object': 2, 'engine': 3}
    size = Counter((e['advanced'], rank[e['source']], e['group']) for e in entries)
    seen, groups = set(), []
    for (a, r, g), n in sorted(size.items(), key=lambda x: (x[0][0], x[0][1], -x[1], x[0][2])):
        if (a, g) not in seen:
            seen.add((a, g))
            groups.append({'name': g, 'advanced': a, 'count': sum(m for (b, _, h), m in size.items() if (b, h) == (a, g))})
    entries.sort(key=lambda e: (e['advanced'], e['group'], e['label'].casefold(), e['detail']))
    return {'groups': groups, 'entries': entries, 'needs_game': not settings, 'model_class': prop_class or ''}
