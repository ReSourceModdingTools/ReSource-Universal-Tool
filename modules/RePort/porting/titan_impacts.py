"""What is seen where a Titan lands: the impact tables of Titanfall 2 for Season 3.

Both games have tables under the same names, and the file of Season 3 wins. Its surfaces have other letters too: snow and ice have their
own, and ice has the one of metal panels in Titanfall 2. So a table comes along under a name of the mod, with a row for every letter of
Season 3 that says what Titanfall 2 shows on those surfaces.
"""

from collections import Counter
import re

from ai_data import kv
from resource_model.surface_catalog import load_surface_catalog
import weapon_config

FOLDER = 'scripts/impacts/'
SURFACES = 'scripts/surfaceproperties_manifest.txt'
DEFINITIONS = 'scripts/damage/damagedefs.txt'
TABLE = 'impact_effect_table'
LANDING = 'landingimpacttable'  # the setting of a player class and of an NPC type
SETTING = re.compile(rf'(?im)^(?P<before>[ \t]*"?(?P<key>{LANDING})"?[ \t]+)"(?P<value>[^"]+)"')
DEFINITION = re.compile(r'\bdamagedef_\w+')
NAMESPACE = 'resource/tf2/landing'  # of the tables. The engine compares only the first 31 letters of 2 table names, so this is short


def letters(catalog):
    """{surface: the letter it has in impact tables} of a surface catalog. A surface without one has that of its base."""
    rows = {name.casefold(): {p['key'].casefold(): p['value'].get('text', '') for p in found} for name, found in catalog['material_definitions'].items()}

    def letter(name, seen=()):
        row = rows.get(name, {})
        if 'gamematerial' in row or name in seen:
            return row.get('gamematerial', '').upper()
        base = row.get('base', 'default').casefold()
        return letter(base, (*seen, name)) if base != name else ''
    return {name: found for name in rows if (found := letter(name))}


def same_surfaces(ours, theirs):
    """{letter of this game: letter that most of its surfaces have in the source game}. A surface the source game lacks counts as its default one."""
    groups = {}
    for surface, letter in ours.items():
        groups.setdefault(letter, []).append(theirs.get(surface))
    default = theirs.get('default')
    return {letter: Counter(known).most_common(1)[0][0] if (known := [f for f in found if f]) else default or letter for letter, found in groups.items()}


def table(text, same, effect):
    """The impact table with the rows this game reads. effect: the new name of an effect."""
    (root,) = weapon_config.parse_keyvalues(text).nodes
    out = [root.key.value, '{']
    for block in root.children:
        rows = {}
        for node in block.children:
            rows.setdefault(node.key.value.casefold(), (node.key.value, node.value.value))
        if block.key.value.casefold() != 'info':
            old = dict(rows)
            for letter, source in same.items():
                if source.casefold() in old:
                    rows[letter.casefold()] = (letter, old[source.casefold()][1])
                else:
                    rows.pop(letter.casefold(), None)
        drawn = block.key.value.casefold().startswith('fx')
        out += [f'\t{block.key.value}', '\t{', *(f'\t\t"{key}"\t"{effect(value) if drawn and value else value}"' for key, value in rows.values()), '\t}']
    return '\n'.join([*out, '}', ''])


def definitions(text):
    """{damage definition: the impact table that its explosion shows}."""
    found = {}
    for root in weapon_config.parse_keyvalues(text).nodes:
        for node in root.children or ():
            for row in node.children or ():
                if row.key.value.casefold() == TABLE:
                    found[node.key.value.casefold()] = row.value
    return found


def with_tables(text, tables):
    """The damage definitions of this game with these tables: {definition: table}. All else stays."""
    found = definitions(text)
    if missing := sorted(tables.keys() - found.keys()):
        raise ValueError('The damage definitions of this Season 3 have no impact table for ' + ', '.join(missing))
    for name in sorted(tables, key=lambda n: found[n].start, reverse=True):
        text = kv._replace_token(text, found[name], tables[name])
    return text


def catalogs(files, game):
    """(surface letters of this game, those of the source game)."""
    manifest = files.unpack([SURFACES])[SURFACES]
    files.unpack(re.findall(r'(?i)"file"\s+"([^"]+)"', manifest.read_text(encoding='utf-8', errors='replace')))
    return letters(load_surface_catalog(game / 'platform' / SURFACES)), letters(load_surface_catalog(manifest, engine_profile='titanfall2'))


def made(folder, text):
    """Settings with the tables that this mod folder has for the ones they name."""
    def name(found):
        new = f'{NAMESPACE}_{found["value"].casefold()}'
        return f'{found["before"]}"{new}"' if (folder / FOLDER / f'{new}.txt').is_file() else found[0]
    return SETTING.sub(name, text)


class LandingTables:
    """The tables that the damage definitions and the settings of Titans name for a landing, under names of the mod."""

    def __init__(self, files, game, script, rows, namespace):
        """script: the landing script of this game. rows: the Titan classes of the source game, whose settings get the new names."""
        self.files, self.namespace, self.names = files, namespace, {}
        ours, theirs = catalogs(files, game)
        self.same = same_surfaces(ours, theirs)
        there = definitions(files.text(DEFINITIONS))
        wanted = {name.casefold() for name in DEFINITION.findall(script)}
        self.definitions = {name: made for name in sorted(wanted & there.keys()) if (made := self.name(there[name].value))}
        for row in rows:
            for values in (row['settings']['top'], row['settings']['global'], *row['settings']['mods'].values()):
                if LANDING in values:
                    values[LANDING] = self.name(values[LANDING])

    def name(self, table):
        """The name of this table in the mod. One that the source game lacks keeps its own."""
        if f'{FOLDER}{table}.txt'.casefold() not in self.files.names:
            return table
        return self.names.setdefault(table.casefold(), f'{self.namespace}_{table.casefold()}')

    def setting(self, text):
        """The settings of an NPC type with these names."""
        return SETTING.sub(lambda m: f'{m["before"]}"{self.name(m["value"])}"', text)

    def write(self, folder, game_text, namespace):
        """Write the tables and the damage definitions. Returns the effects of the source game that they show; namespace: that of the effects."""
        shown = {}

        def effect(name):
            return f'{namespace}/{shown.setdefault(name.casefold(), name)}'
        for old, new in self.names.items():
            path = folder / FOLDER / f'{new}.txt'
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(table(self.files.text(f'{FOLDER}{old}.txt'), self.same, effect), encoding='utf-8', newline='\n')
        path = folder / 'overrides' / DEFINITIONS
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(with_tables(game_text, self.definitions), encoding='utf-8', newline='\n')
        return sorted(shown.values())
