"""The weapons of a game that has no sounds and particle effects, made ready with those of a game that has them.

The result is 1 folder that looks like the unpacked files of a source game: private models and materials, weapon files, impact
tables, springs, surface properties and the texts. The weapon port reads it in front of the other game, see build.Added.

plan is data of the mod that asks for it:
  source, other      the game of the weapons and the game that gives the rest
  owner              the start of the names of the models, and the middle of the name of each weapon: mp_weapon_<tag>_x
  tag
  counterparts       {weapon: the weapon of the other game it is closest to}; a weapon of the same name needs no row
  keep_of            settings that come whole from the counterpart, as patterns: its fire sounds, its crosshair, its pictures
  instead_of         {block or setting of the source game: what stands in for it in the counterpart}
  sounds, effects    {name in the source game: name in the other game}
  tables             {impact table: the table of the other game that gives the sounds it lacks}, where the name differs
  silent             {name: why nothing stands in for it}
  behaviours         {script of the source game: {"callbacks": {..}, "counterpart": [callbacks], "set": {..}, "mods": {mod: {..}}}}
                     own_mods: the same as mods, for weapon mods that only the script here uses
  weapons            the same, for 1 weapon; it comes after that of its script
  defaults           [{"with": {setting: pattern}, "set": {setting: value}}]: what the engine of the source game takes for a setting
                     that a file leaves out, where Season 3 takes another value, or what it says with a setting that Season 3 does
                     not have. It is written for the weapons that match, and never over a value of the file.
  leave_out          {weapon: why}
  categories         where the source game sorts its weapons, when its weapon files do not say it: script, and row, a pattern
                     with the groups category and weapon. It becomes menu_category. A weapon without a row takes the
                     group of the weapons of its class with the same view model, or else with the same type. of_class names the group
                     of the classes that the list leaves out.
A name that is in neither game and in no row is reported and left empty, never guessed.
"""

from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
import fnmatch
from pathlib import Path
import re
import shutil

from effect_event_links import EVENTS, TOKEN
from pilots import config_edits
import port_sounds
import sound_names
from source_set import SourceSet
import universal_mod_merge as texts
import universal_tf2port as tf2port
from weapons import assets
from weapons.source_files import SourceFiles, slashes

WEAPONS, IMPACTS = 'scripts/weapons/', 'scripts/impacts/'
SCRIPT_SETTINGS = ('server_vscript', 'client_vscript', 'projectile_vscript')
NUMBER = re.compile(r'[-+\d.\s]*')
TABLE_LINE = re.compile(r'^[ \t]*(?:"(?P<key>[^"\n]+)"[ \t]+"(?P<value>[^"\n]*)"|"?(?P<block>\w+)"?[ \t]*$)', re.M)
FUNCTION = re.compile(r'\bfunction\s+(\w+)\s*\(')


class Other:
    """What the game that gives the stand-ins has."""

    def __init__(self, tools, profile, game, root, work):
        self.source = tf2port.Source(tools, profile, game, root)
        self.files = SourceFiles(tools, self.source, Path(work))
        with ThreadPoolExecutor(2) as pool:
            effects = pool.submit(assets.effect_names, self.files)
            events = pool.submit(self._events, root)
        self.effects = {name.casefold(): name for name in effects.result()}
        self.sounds = events.result()

    @staticmethod
    def _events(root):
        from miles_v13_import import LegacyBank

        _, bank = port_sounds.source_install([root])
        return {sound_names.event_key(event) for event in LegacyBank(bank).events}

    def weapon(self, name):
        route = f'{WEAPONS}{name}.txt'
        return config_edits.flat(route, self.files.text) if route in self.files.names else {}


class StandIns:
    """Which sound or effect takes the place of one. used: {(kind, name): what it became}, '' for nothing."""

    def __init__(self, plan, other):
        self.other, self.used = other, {}
        self.rows = {kind: {k.casefold(): v for k, v in plan.get(kind, {}).items()} for kind in ('sounds', 'effects')}
        self.silent = {k.casefold(): v for k, v in plan.get('silent', {}).items()}
        for kind, has in (('sounds', self._sound), ('effects', self._effect)):
            if wrong := sorted(v for v in self.rows[kind].values() if not has(v)):
                raise ValueError(f'{other.source.data["label"]} does not have the stand-ins {", ".join(wrong)}')

    def _sound(self, name):
        return sound_names.event_key(name) in self.other.sounds

    def _effect(self, name):
        return slashes(name).casefold() in self.other.effects

    def _of(self, kind, has, name):
        if not name or has(name):
            return name
        new = self.rows[kind].get(name.casefold(), '')
        self.used[kind, name] = new
        return new

    def sound(self, name):
        return self._of('sounds', self._sound, name)

    def effect(self, name):
        return self._of('effects', self._effect, name)

    def event(self, name, number, text):
        """The text of an event in a sequence, see source_sequences.rename_events."""
        if name in EVENTS and (match := TOKEN.match(text)):
            new = self.effect(match[3])
            return text if new == match[3] else new and text[:match.start(3)] + new + text[match.end(3):]
        return self.sound(text) if text and port_sounds.names_sound(name, number) else text

    def impact_table(self, text, other):
        """other: the same table of the other game. Its sound takes the place of 1 that is missing, for the same material."""
        instead = {(block, key): value for block, key, value, _ in table_rows(other)}
        out, end = [], 0
        for block, key, value, span in table_rows(text):
            new = value
            if 'sound' in block or 'sound' in key:
                new = value if not value or self._sound(value) else instead.get((block, key)) or self.sound(value)
            elif not NUMBER.fullmatch(value):
                new = self.effect(value)
            out += [text[end:span[0]], new]
            end = span[1]
        return ''.join(out) + text[end:]


def table_rows(text):
    """(block, key, value, where the value is) of each row of an impact table, names in lower case."""
    block = ''
    for line in TABLE_LINE.finditer(text):
        if line['key']:
            yield block, line['key'].casefold(), line['value'], line.span('value')
        elif line['block']:
            block = line['block'].casefold()


def own_name(name, tag):
    """mp_weapon_car becomes mp_weapon_<tag>_car: the kind of a weapon stays readable from its name."""
    first, kind, rest = name.split('_', 2)
    return f'{first}_{kind}_{tag}_{rest}'


def matching(name, patterns):
    return any(fnmatch.fnmatchcase(name, p) for p in patterns)


class Weapon:
    """1 weapon file of the source game on its way."""

    def __init__(self, name, tree, plan, stand_ins, models, functions, report):
        self.name, self.tree, self.plan, self.stand_ins, self.models = name, tree, plan, stand_ins, models
        self.functions, self.report = functions, report
        self.other = stand_ins.other.weapon(plan.get('counterparts', {}).get(name, name))

    def made(self):
        rows = [row for script in dict.fromkeys(self._value(k) for k in SCRIPT_SETTINGS) if (row := self.plan['behaviours'].get(Path(script).name))]
        rows += [row] if (row := self.plan.get('weapons', {}).get(self.name)) else []
        if not rows:
            self.report(f'{self.name}: nothing says how its script {self._value(SCRIPT_SETTINGS[0])} behaves here')
        tree = self._block({k: v for k, v in self.tree.items() if k not in SCRIPT_SETTINGS}, self.other)
        mods, others = tree.get('mods', ['Mods', {}])[1], self.other.get('mods', ['', {}])[1]
        for name, (key, mod) in mods.items():
            mods[name] = [key, self._block(mod, others.get(name, ['', {}])[1], name)]
        for row in rows:
            for callback in row.get('counterpart', ()):
                if (found := self.other.get(callback.casefold())) is None:
                    self.report(f'{self.name}: its counterpart has no {callback}')
                else:
                    self._callback(tree, *found)
            for key, value in row.get('callbacks', {}).items():
                self._callback(tree, key, value)
            tree |= self._set(row.get('set', {}))
            for mod, changes in row.get('mods', {}).items():
                if mod.casefold() in mods:
                    mods[mod.casefold()][1].update(self._set(changes))
            for mod, changes in row.get('own_mods', {}).items():
                tree.setdefault('mods', ['Mods', mods])[1][mod.casefold()] = [mod, self._set(changes)]
        for row in self.plan.get('defaults', ()):
            if all(key in tree and matching(str(tree[key][1]).casefold(), [pattern]) for key, pattern in row['with'].items()):
                tree = self._set(row['set']) | tree
        return tree

    def _set(self, rows):
        return {k.casefold(): [k, self._name(k.casefold(), v)] for k, v in rows.items()}

    def _value(self, key):
        value = self.tree.get(key, ['', ''])[1]
        return value if isinstance(value, str) else ''

    def _callback(self, tree, key, value):
        if value in self.functions:
            tree[key.casefold()] = [key, value]
        else:
            self.report(f'{self.name}: {key} {value} is a function that Season 3 does not have, so it is left out')

    def _block(self, tree, other, mod=''):
        """The settings with names that are there. What keep_of says comes from the counterpart, whole."""
        patterns, out = self.plan.get('keep_of', ()), {}
        instead = {k.casefold(): v.casefold() for k, v in self.plan.get('instead_of', {}).items()}
        for key, (name, value) in tree.items():
            if matching(key, patterns) or key in instead:
                if mod and not any(matching(k, patterns) or k in instead.values() for k in other):
                    self.report(f'{self.name}: {mod} has its own {name} {value if isinstance(value, str) else ""}, and the counterpart has no mod with one')
            elif isinstance(value, dict):
                out[key] = [name, value if key == 'mods' else self._block(value, {}, mod)]
            else:
                out[key] = [name, self._name(key, value)]
        kept = {k: v for k, v in other.items() if matching(k, patterns) or k in instead.values()}
        # The other game too names sounds that it does not have.
        return out | {k: [name, self.stand_ins.sound(v) if isinstance(v, str) and 'sound' in k and not NUMBER.fullmatch(v.strip()) else v]
                      for k, (name, v) in kept.items()}

    def _name(self, key, value):
        plain = slashes(value.strip())
        if plain.casefold().endswith('.mdl'):
            if not (new := self.models.get(plain.casefold())):
                self.report(f'{self.name}: {plain} is in none of the files, so nothing is drawn')
            return new or ''
        if not plain or NUMBER.fullmatch(plain) or 'table' in key or 'attach' in key:
            return value
        if 'sound' in key:
            return self.stand_ins.sound(plain)
        return self.stand_ins.effect(plain) if 'effect' in key or 'fx' in key else value


def named_models(trees):
    """The models that these settings name, in lower case."""
    return sorted({m for tree in trees for v in config_edits.values(tree) if (m := slashes(v.strip()).casefold()).endswith('.mdl')})


def script_functions(folders):
    return {name for folder in folders for path in sorted(Path(folder).rglob('*nut')) for name in FUNCTION.findall(texts.decode(path.read_bytes())[0])}


def categories(plan, files):
    """{weapon: its group in the menus of the source game}, in lower case."""
    if not (where := plan.get('categories')) or where['script'] not in files.names:
        return {}
    return {row['weapon'].casefold(): row['category'].casefold() for row in re.finditer(where['row'], files.text(where['script']), re.M)}


ALIKE = (('weaponclass', 'viewmodel'), ('weaponclass', 'weapon_type_flags'))


def grouped(groups, trees, of_class=()):
    """groups for all weapons that have one or are made like weapons that have one. trees: {weapon: its settings}.
    of_class: {weapon class: the group of its weapons that are still without one}."""
    def values(name, keys):
        found = tuple(str(trees[name].get(key, ('', ''))[1]).strip().casefold() for key in keys)
        return found if all(found) else None

    result = {name: groups[name.casefold()] for name in trees if name.casefold() in groups}
    for keys in ALIKE:
        known = defaultdict(Counter)
        for name in trees:
            if name.casefold() in groups and (found := values(name, keys)):
                known[found][groups[name.casefold()]] += 1
        for name in trees:
            if name not in result and (same := known.get(values(name, keys))):
                result[name] = same.most_common(1)[0][0]
    for name in trees:
        if name not in result and (found := values(name, ('weaponclass',))) and found[0] in of_class:
            result[name] = of_class[found[0]]
    return result


def prepare(plan, sources, work, scripts, report=print):
    """(folder, [weapon class], facts). scripts: the folders with the scripts that Season 3 and the mod have."""
    profile, tools, work = tf2port.load_profile(), tf2port.Tools(), Path(work)
    source = tf2port.Source(tools, profile, plan['source'], sources[plan['source']])
    files = SourceFiles(tools, source, source.root if source.loose else work / 'own')
    folder = work / 'ready'
    other = Other(tools, profile, plan['other'], sources[plan['other']], work / 'other')
    stand_ins = StandIns(plan, other)
    names = sorted(Path(r).stem for r in files.names if r.startswith(WEAPONS) and r.endswith('.txt') and r.count('/') == 2)
    trees, skipped = {}, dict(plan.get('leave_out', {}))
    for name in names:
        tree = config_edits.flat(f'{WEAPONS}{name}.txt', files.text) if re.search(r'\bWeaponData\b', files.text(f'{WEAPONS}{name}.txt'), re.I) else {}
        if tree and name not in skipped:
            trees[name] = tree
        elif tree:
            report(f'{name} is left out: {skipped[name]}')

    wanted = named_models(trees.values())
    found = {m for m, row in zip(wanted, source.named_models(wanted)) if row}
    made = SourceSet(files.work, folder, None if source.loose else files)
    made.add_models(sorted(found))
    made.add_animations()
    models, absent = made.make_private(plan['owner'], files, stand_ins.event)
    for material in absent:
        report(f'{source.data["label"]} itself does not have the material {material}')

    functions, classes = script_functions(scripts), []
    listed = categories(plan, files)
    groups = grouped(listed, trees, plan.get('categories', {}).get('of_class', {}))
    if plan.get('categories'):
        own = sum(n.casefold() in listed for n in trees)
        report(f'{own} of {len(trees)} weapons have a group in {plan["categories"]["script"]}, {len(groups) - own} take it from weapons like them')
        if lacking := [n for n in trees if n not in groups]:
            report('Without a group: ' + ', '.join(lacking))
    for name, tree in trees.items():
        try:
            tree = Weapon(name, tree, plan, stand_ins, models, functions, report).made()
        except (ValueError, KeyError) as error:  # the others go on
            skipped[name] = str(error)
            report(f'{name} cannot be made: {error}')
            continue
        if group := groups.get(name):
            tree.setdefault('menu_category', ['menu_category', group])
        classes.append(own_name(name, plan['tag']))
        _write(folder / f'{WEAPONS}{classes[-1]}.txt', config_edits.text(tree))
    for route in (r for r in files.names if r.startswith(IMPACTS)):
        same = IMPACTS + plan.get('tables', {}).get(Path(route).stem, Path(route).stem) + '.txt'
        _write(folder / route, stand_ins.impact_table(files.text(route), other.files.text(same) if same in other.files.names else ''))
    plain = [r for r in files.names if r.startswith('scripts/surfaceproperties') or r in (f'{WEAPONS}springs.txt', 'resource/r1_english.txt')]
    for route, path in files.unpack(plain).items():
        (folder / route).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, folder / route)
    facts = defaultdict(dict)
    for (kind, name), new in sorted(stand_ins.used.items()):
        facts[kind][name] = new
        if not new:
            report(f'Nothing stands in for the {kind[:-1]} {name}: {stand_ins.silent.get(name.casefold(), "no row names it")}')
    facts |= {'models': models, 'skipped': skipped}
    assets.write_json(work / 'stand_ins.json', facts)
    return folder, classes, facts


def _write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', errors='surrogateescape', newline='\n')
