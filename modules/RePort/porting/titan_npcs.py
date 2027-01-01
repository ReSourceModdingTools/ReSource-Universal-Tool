"""NPC types and behaviors of the Titans of Titanfall 2 for Season 3, and the data of their loadouts as a script."""

import re

import ai_settings
import titan_classes

SETTINGS, BEHAVIORS = 'scripts/aisettings/', 'scripts/aibehavior/'
TYPE = re.compile(rf'{SETTINGS}(npc_titan\w*)\.txt')
BLOCK = re.compile(r'(?ms)^[ \t]*"?general"?[ \t]*\[(!?)\$(\w+)\]\s*?\n[ \t]*\{[^\n]*\n([^{}]*)^[ \t]*\}[ \t]*\n?')
VALUE = r'(?im)^([ \t]*"?{}"?[ \t]+)"?([^"\s]+)"?'
CLASS, MODEL, BEHAVIOR = (re.compile(VALUE.format(k)) for k in ('npc_titan_player_settings', 'DefaultModelName', 'BehaviorSelector'))
BASE = re.compile(r'(?im)^[ \t]*#base[ \t]+"([^"]+)"')
LABEL = re.compile(r'(?im)^([ \t]*"?title"?[ \t]+)"?(#\w+)"?')
PARTS = 'primary', 'melee', 'ordnance', 'special', 'antirodeo', 'coreAbility'  # the same names in the table and the script
FLAGS = {'keepTitle': 'keep_title_on_autotitan', 'startWithShields': 'start_with_shields', 'damageStates': 'use_damage_states', 'prime': 'isprime'}  # script field: key of a class


def flat(text):
    """The settings as a multiplayer game reads them. Season 3 knows the conditions, but no blocks inside a type."""
    text = BLOCK.sub(lambda m: m[3] if (m[2].casefold() == 'mp') != bool(m[1]) else '', text.replace('\r\n', '\n'))
    return titan_classes.multiplayer(text)


def convert(text, models, classes, label=lambda key: key):
    """A type for Season 3: models by their converted route and the class by its settings asset, as the scripts of Season 3 read it."""
    text = ai_settings.engine_names(flat(text))
    text = MODEL.sub(lambda m: f'{m[1]}"{models.get(m[2].casefold(), m[2])}"', text)
    text = CLASS.sub(lambda m: f'{m[1]}"{titan_classes.route(m[2].casefold())}"' if m[2].casefold() in classes else m[0], text)
    return LABEL.sub(lambda m: f'{m[1]}"{label(m[2])}"', text)


def _own(pattern, name, texts):
    """The value a type has itself or from the types it is based on."""
    while name in texts:
        if found := pattern.search(texts[name]):
            return found[2].casefold()
        base = BASE.search(texts[name])
        name = base and base[1].casefold().removesuffix('.txt')
    return ''


def _with_body(text, model):
    """The type with this body. The source game gives every Titan the body of its class when it spawns. Season 3 cannot
    change the body of an NPC, so the type names it from the start."""
    text = flat(text)
    if MODEL.search(text):
        return MODEL.sub(lambda m: f'{m[1]}"{model}"', text)
    return text.replace('{', f'{{\n\tDefaultModelName\t\t\t"{model}"', 1)


def types(names, read, classes):
    """({type: text}, {type: class}): the types that can be spawned, and those whose class the source game does not have.
    classes: {class: its body}."""
    texts = {m[1]: read(name) for name in sorted(names) if (m := TYPE.fullmatch(name))}
    plain = {name: flat(text) for name, text in texts.items()}
    missing = {name: ident for name in plain if (ident := _own(CLASS, name, plain)) not in classes}
    return {name: _with_body(text, classes[_own(CLASS, name, plain)]) for name, text in texts.items() if name not in missing}, missing


def behaviors(texts):
    """The behaviors that these types ask for, in lower case."""
    return sorted({m[2].casefold() for text in texts.values() for m in BEHAVIOR.finditer(flat(text))})


def quote(text):
    return '"' + str(text).replace('\\', '\\\\').replace('"', '\\"') + '"'


def _list(kind, name, rows):
    """A function that returns these rows of a struct, each a list of 'field = value'."""
    body = [line for row in rows for line in ('\t{', f'\t\t{kind} row', *(f'\t\trow.{r}' for r in row), '\t\tlist.append( row )', '\t}')]
    return [f'array<{kind}> function {name}()', '{', f'\tarray<{kind}> list', *body, '\treturn list', '}', '']


STRUCTS = """global struct ResourceTF2TitanClass
{
	asset settings
	string name
	string path
	bool keepTitle
	bool startWithShields
	bool damageStates
	bool prime
	array<string> mods
	int imcSkin
	int militiaSkin
}

global struct ResourceTF2TitanLoadout
{
	string titanClass
	string title
	string primeRef
	bool playable
	int difficulty
	asset setFile
	asset primeSetFile
	string primary
	string melee
	string ordnance
	string special
	string antirodeo
	string coreAbility
	array<string> primaryMods
	array<string> ordnanceMods
	array<string> specialMods
	array<string> passives
}

// What a passive does to a Titan, besides the weapon mod of its name.
global struct ResourceTF2TitanPassive
{
	string name
	float coreTime
	bool electricSmoke
	bool preventCrits
	bool fullClips
	bool warpfall
}
"""
PASSIVE = {name: kind for kind, name in re.findall(r'(?m)^\t(\w+) (\w+)$', STRUCTS[STRUCTS.index('ResourceTF2TitanPassive'):])}  # field: its type
STAGGER = re.compile(r'(?ms)^bool function TitanStagger\(.*?^\}')


def _flag(row, name):
    """A yes/no value of a class that Season 3's settings have no field for."""
    values = {key.casefold(): value for key, value in {**row['settings']['top'], **row['settings']['global']}.items()}
    return 'true' if str(values.get(name, '0')).strip('"') == '1' else 'false'


def data_rows(rows, properties):
    """The fields of the 2 structs, for the classes and for the loadouts of the source game. A row of the loadouts can also have the
    names of weapon mods: {'primaryMods': [name]}, the passives that Titans of a player get: {'passives': [name]}, and the name that
    players read: {'title': text}. Without one the text of the source game for the Titan is used."""
    known = {row['id'] for row in rows}
    classes = [[f'settings = $"{titan_classes.route(r["id"])}"', f'name = {quote(r["id"])}', f'path = {quote(titan_classes.route(r["id"]))}',
                *(f'{field} = {_flag(r, key)}' for field, key in FLAGS.items()),
                *(f'mods.append( {quote(m)} )' for m in r['settings']['mods']),
                *(f'{field} = {number}' for field, number in r.get('skins', {}).items())] for r in rows]
    loadouts = []
    for row in properties:
        sets = {key: row.get(key, '').casefold() for key in ('setFile', 'primeSetFile')}
        if sets['setFile'] not in known:
            raise ValueError(f'The Titan {row["titanRef"]} has no class {row["setFile"]}')
        loadouts.append([f'titanClass = {quote(row["titanRef"])}', f'title = {quote(row.get("title", "#" + row["titanRef"]))}',
                         f'primeRef = {quote(row.get("primeTitanRef", ""))}',
                         f'playable = {row["mp_npcUseAllowed"].casefold()}', f'difficulty = {int(row["difficulty"])}',
                         *(f'{key} = $"{titan_classes.route(name)}"' for key, name in sets.items() if name in known),
                         *(f'{key} = {quote(row[key])}' for key in PARTS),
                         *(f'{part}Mods.append( {quote(mod)} )' for part in PARTS for mod in row.get(f'{part}Mods', ())),
                         *(f'passives.append( {quote(p)} )' for p in row.get('passives', ()))])
    return classes, loadouts


def passive_rows(passives):
    """The fields of the struct of a passive. passives: {passive: {field: value}}."""
    out = []
    for name, values in passives.items():
        if unknown := values.keys() - PASSIVE.keys():
            raise ValueError(f'The passive {name} has fields that the scripts do not know: ' + ', '.join(sorted(unknown)))
        out.append([f'name = {quote(name)}', *(f'{key} = {str(bool(value)).lower() if PASSIVE[key] == "bool" else float(value)}' for key, value in values.items())])
    return out


def stagger(text):
    """{'sources': [weapon], 'damage': number, 'wait': seconds}: the attacks that make a Titan stumble, from the script of the source game."""
    text = '\n'.join(line.split('//')[0] for line in STAGGER.search(text.replace('\r\n', '\n'))[0].split('\n'))
    return {'sources': list(dict.fromkeys(re.findall(r'case eDamageSourceId\.(\w+):', text))),
            'damage': float(re.search(r'DamageInfo_GetDamage\( damageInfo \) < ([\d.]+)', text)[1]),
            'wait': float(re.search(r'lastStaggerTime < ([\d.]+)', text)[1])}


def with_passives(properties, defaults):
    """The loadouts with the passives of the default loadouts of the source game, which names them by class. Some classes have none."""
    have = {row['setFile'].casefold(): [row[key] for n in range(1, 7) if (key := f'passive{n}') in row] for row in defaults}
    return [{**row, 'passives': have.get(row['setFile'].casefold(), [])} for row in properties]


def _values(kind, name, values):
    return [f'array<{kind}> function {name}()', '{', '\treturn [', *(f'\t\t{v},' for v in values), '\t]', '}', '']


def more(prefix, rows, properties, models):
    """The script of a mod that adds Titans to those of script(): the classes, their loadouts and the models to load."""
    classes, loadouts = data_rows(rows, properties)
    out = [f'global function {prefix}{name}' for name in ('Classes', 'Loadouts', 'Models')] + ['']
    out += _list('ResourceTF2TitanClass', prefix + 'Classes', classes) + _list('ResourceTF2TitanLoadout', prefix + 'Loadouts', loadouts)
    return '\n'.join(out + _values('asset', prefix + 'Models', [f'$"{m}"' for m in models]))


def script(rows, properties, kinds, models, dome, dome_effect, texts, camos, kits, nose_arts=(), impacts=(), passives=None, staggers=None):
    """The script with the data of the Titans: their classes, the loadouts of the source game, the NPC types, the models to load,
    the texts {'#KEY': text} that the scripts show, the camos in the order of the source game, the kits for a Titanfall,
    the impact tables to load, (model, the skin mods of its nose arts) for each model that has some, what the passives do as for
    passive_rows() and the result of stagger()."""
    staggers = staggers or {'sources': [], 'damage': 0.0, 'wait': 0.0}
    classes, loadouts = data_rows(rows, properties)
    prefix = 'ResourceTF2TitanData_'
    out = [f'global function {prefix}{name}' for name in ('Classes', 'Loadouts', 'Types', 'Models', 'Dome', 'DomeEffect', 'Label', 'Camos', 'Kits', 'Impacts', 'NoseArts', 'Passives', 'StaggerSources', 'StaggerDamage', 'StaggerWait')] + ['', STRUCTS]
    out += _list('ResourceTF2TitanClass', prefix + 'Classes', classes) + _list('ResourceTF2TitanLoadout', prefix + 'Loadouts', loadouts)
    out += _list('ResourceTF2TitanPassive', prefix + 'Passives', passive_rows(passives or {}))
    for kind, name, values in (('string', 'Types', [quote(k) for k in kinds]), ('string', 'Camos', [quote(c) for c in camos]), ('string', 'Kits', [quote(k) for k in kits]),
                               ('string', 'Impacts', [quote(i) for i in impacts]), ('string', 'StaggerSources', [quote(s) for s in staggers['sources']]),
                               ('asset', 'Models', [f'$"{m}"' for m in models])):
        out += _values(kind, prefix + name, values)
    for name, value in (('Dome', dome), ('DomeEffect', dome_effect)):
        out += [f'asset function {prefix}{name}()', '{', f'\treturn $"{value}"', '}', '']
    for name, value in (('StaggerDamage', staggers['damage']), ('StaggerWait', staggers['wait'])):
        out += [f'float function {prefix}{name}()', '{', f'\treturn {value}', '}', '']
    out += [f'string function {prefix}Label( string key )', '{', '\tswitch ( key )', '\t{',
            *(line for key, text in texts.items() for line in (f'\t\tcase {quote(key)}:', f'\t\t\treturn {quote(text)}', '')),
            '\t}', '', '\treturn key', '}', '']
    out += [f'// The skin mods of the nose arts of a model, by number.', f'array<string> function {prefix}NoseArts( asset model )', '{',
            *(line for model, mods in nose_arts for line in (f'\tif ( model == $"{model}" )', f'\t\treturn [ {", ".join(quote(m) for m in mods)} ]')), '\treturn []', '}', '']
    return '\n'.join(out)
