"""What a weapon names in its settings and scripts, against what its models, the scripts and the game have.

A script that plays an effect on an attachment a model lacks stops with an error, and that ends the match. Settings and
sequences that name one only draw nothing there.
"""

import re
import struct

import rut_paths  # noqa: F401
from effect_event_links import EVENTS
from resource_model.animations import model_sequence_events
import universal_mod_merge as texts

# {version of a model file: bytes of an attachment}. The count and the place of the list are at the same offset in both games.
ROW = {53: 92, 54: 60}
HEADER = 244
FUNCTION = re.compile(r'^(?:[\w<>, ]+ )?function\s+(\w+)\s*\([^\n]*\n\{(.*?)^\}', re.M | re.S)
GLOBAL = re.compile(r'^\s*global function\s+(\w+)', re.M)
CONSTANT = re.compile(r'^\s*(?:global )?const\s+(?:\w+\s+)?(\w+)\s*=\s*(\$?"[^"\n]*")', re.M)
EFFECT = re.compile(r'\bPlayWeaponEffect\w*\s*\(((?:[^()]|\([^()]*\))*)\)')
LOOKUP = re.compile(r'\bweapon\.LookupAttachment\s*\(\s*([^()]*?)\s*\)')
CALL = re.compile(r'\b(\w+)\s*\(')
SIGNAL = re.compile(r'\b(?:Signal|EndSignal|WaitSignal)\s*\(\s*(?:\w+\s*,\s*)?"(\w+)"')
REGISTERED = re.compile(r'\bRegisterSignal\s*\(\s*"(\w+)"')
ADDED_MOD = re.compile(r'\b(?:mods\.append|AddMod)\s*\(\s*"(\w+)"\s*\)')
CALLBACK = re.compile(r'On[A-Z]\w*')
# {display S3 has for the lock-on of a weapon: attachments of the view model that its screen hangs on}
LOCK_DISPLAYS = {'none': (), 'smart_pistol': (), 'rocket_launcher': ('SCR_BL', 'SCR_TR'), 'homing_rockets': (), 'shoulder_rockets': (), 'arc_tool': (),
                 'predator_cannon': ()}


def names(data):
    """The attachments of a model file of either game."""
    row = ROW.get(struct.unpack_from('<i', data, 4)[0])
    if not row:
        raise ValueError('Unknown model version')
    count, table = struct.unpack_from('<2i', data, HEADER)
    out = []
    for at in range(table, table + count * row, row):
        start = at + struct.unpack_from('<i', data, at)[0]
        out.append(data[start : data.index(b'\0', start)].decode('latin-1'))
    return out


class Scripts:
    """The functions of script files. A function is found in its own file first, then among the global ones.

    stock: folder of the game's own scripts. The engine registers some signals itself, and those scripts use them.
    """

    def __init__(self, paths, stock=None):
        self.bodies, self.public, self.constants, self.signals = {}, {}, {}, set()
        for path in paths:
            text = re.sub(r'//.*|/\*.*?\*/', '', texts.decode(path.read_bytes())[0].replace('\r\n', '\n'), flags=re.M)
            self.bodies.update({(path, name): body for name, body in FUNCTION.findall(text)})
            self.public.update({name: (path, name) for name in GLOBAL.findall(text)})
            self.signals.update(REGISTERED.findall(text), SIGNAL.findall(text) if stock and stock in path.parents else ())
            self.constants.update({(path, name): value for name, value in CONSTANT.findall(text)})
        self.shared = {name: value for (_, name), value in self.constants.items()}

    def reached(self, name):
        """[(file, function)] that a global function runs, itself included."""
        todo, found = [self.public.get(name)], []
        while todo:
            place = todo.pop()
            if place not in self.bodies or place in found:
                continue
            found.append(place)
            todo += [(place[0], n) if (place[0], n) in self.bodies else self.public.get(n) for n in CALL.findall(self.bodies[place])]
        return found

    def literal(self, path, word):
        word = self.constants.get((path, word)) or self.shared.get(word) or word
        return word.strip('$"') if '"' in word else None

    def uses(self, name):
        """{(function, 'viewmodel', 'playermodel' or None for either, attachment)}."""
        out = set()
        for path, function in self.reached(name):
            for match in EFFECT.finditer(self.bodies[path, function]):
                parts = [p.strip() for p in match[1].split(',')]
                point = self.literal(path, parts[2]) if len(parts) > 2 else None
                if point:
                    out |= {(function, side, point) for side, effect in zip(('viewmodel', 'playermodel'), parts) if self.literal(path, effect) != ''}
            for word in LOOKUP.findall(self.bodies[path, function]):
                if point := self.literal(path, word):
                    out.add((function, None, point))
        return out


def settings(tree, path=''):
    for key, value in tree.values():
        if isinstance(value, dict):
            yield from settings(value, f'{path}{key}/')
        else:
            yield path + key, value


def callbacks(tree, scripts):
    return sorted({value for key, value in settings(tree) if key.rpartition('/')[2].casefold().startswith('on') and value in scripts.public})


def check(tree, models, scripts, events=()):
    """([what stops a match], [what only draws nothing]) of a weapon.

    tree: its settings. models: {'viewmodel': [attachment], 'playermodel': [attachment]}.
    events: {'viewmodel': [source model file and the ones with its animations]}, for the effects that the sequences start.
    """
    have = {side: {n.casefold() for n in found} for side, found in models.items()}
    either = set().union(*have.values())
    lacks = lambda side, point: point.casefold() not in (have.get(side, either) if side else either)  # noqa: E731
    errors, notes = [], []
    for callback in callbacks(tree, scripts):
        for function, side, point in sorted(scripts.uses(callback), key=str):
            if lacks(side, point):
                errors.append(f'{callback} uses the attachment {point} in {function}, which the {side or "model"} does not have')
    for key, value in settings(tree):
        leaf = key.rpartition('/')[2].casefold()
        # The trail is on the projectile. A number switches something and names no point.
        if 'attach' in leaf and not leaf.startswith('projectile') and re.fullmatch(r'[A-Za-z_]\w*', value) and lacks(None, value):
            notes.append(f'{key} names the attachment {value}, which neither model has')
    for side, files in dict(events).items():
        for event, _, options in set().union(*map(model_sequence_events, files)):
            words = options.decode('utf-8', 'replace').split()
            if event in EVENTS and any('attachment' in word for word in words[1:-1]) and lacks(side, words[-1]):
                notes.append(f'A sequence of the {side} starts {words[0]} at {words[-1]}, which it does not have')
    return errors, sorted(set(notes))


def script_faults(tree, scripts, view, was=''):
    """([what stops a match], [what does not work]) of the callbacks, the shot and the lock-on of a weapon.

    view: the attachments of its view model. was: the class name the weapon had in its own game.
    """
    errors, notes = [], []
    given = {key.casefold(): value for key, value in settings(tree)}
    mods = {key for key, _ in tree.get('mods', ['', {}])[1].values()}
    for key, value in settings(tree):
        if CALLBACK.fullmatch(key.rpartition('/')[2]) and value and value not in scripts.public:
            errors.append(f'{key} names the function {value}, which no script has')
    for callback in callbacks(tree, scripts):
        for path, function in scripts.reached(callback):
            body = scripts.bodies[path, function]
            for signal in sorted(set(SIGNAL.findall(body)) - scripts.signals):
                notes.append(f'{callback} uses the signal {signal} in {function}, which no script registers')
            for mod in sorted(set(ADDED_MOD.findall(body)) - mods):
                notes.append(f'{callback} gives it the mod {mod} in {function}, which this weapon does not have')
            if was and re.search(rf'"{re.escape(was)}"', body):
                notes.append(f'{callback} asks for the class name {was} in {function}, which this weapon no longer has')
    if given.get('ballistic_type', '').casefold() != 'hitscan' and not given.get('projectilemodel'):
        errors.append('It fires projectiles and names no projectile model')
    display = given.get('smart_ammo_hud_type', '').casefold()
    if display and display not in LOCK_DISPLAYS:
        notes.append(f'smart_ammo_hud_type names {display}, which the game does not have')
    elif given.get('smart_ammo_hud_lock_style', 'default').casefold() != 'default' and not display:
        notes.append('It has a lock-on display, but no smart_ammo_hud_type says which')
    for point in LOCK_DISPLAYS.get(display, ()):
        if point.casefold() not in {n.casefold() for n in view}:
            notes.append(f'Its screen hangs on the attachment {point}, which the viewmodel does not have')
    return errors, sorted(set(notes))
