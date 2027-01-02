"""Converts the menus of any older Source game for Season 3: every layout with its panels, button styles, pictures, fonts and texts,
and a list of what each button does, read from the scripts of the source game.

The layouts stay layouts. Their measures are of a lower screen, so they are multiplied. A menu that fails is named with its reason
and the rest is made without it. Nothing in here knows a menu: which ones there are is read from the source.
"""

import hashlib
import json
import posixpath
import re
import shutil
import time
from dataclasses import dataclass, field
from pathlib import Path

import vgui_script_port
import vgui_text
from vgui_port import (
    CALLS, PAKS, TEXT_KEY, Converter, Face, SourceScheme, font_files, font_packages, known_to, on_this_pc, port_pictures,
    quoted, config_edits, rui_fonts, rut_job_log, stage_pictures, tf2port, vgui_fonts, write_texts,
)
from pilot_menu.kv import Entry, parse, render
from vgui_hud import TARGET, Part, read_layout

MENUS = json.loads(Path(__file__).with_name('menus.json').read_text(encoding='utf-8'))
NUMBER = re.compile(r'(?i)([a-z]?)([-+]?\d+(?:\.\d+)?)f?$')
FITS = 'auto_wide_tocontents'  # an element with this is as wide as its text
ERRORS = (KeyError, ValueError, IndexError, FileNotFoundError, RecursionError)


def scaled(value, factor):
    """A measure of a layout. f0 and %100 are of the whole screen and stay as they are."""
    found = NUMBER.match(value.strip())
    if not found or value.strip()[:1] == '%':
        return value
    return f'{found[1]}{int(float(found[2]) * factor)}'


# ---------------------------------------------------------------- layouts


class MenuConverter(Converter):
    """height: what the measures of the source are of, 480 in Source games with proportional panels. stock: the pictures of the game."""

    def __init__(self, read, scheme_text, known, prefix, height, stock=()):
        super().__init__(read, SourceScheme(scheme_text), known, prefix)
        self.factor, self.stock = MENUS['height'] / height, stock
        self.found, self.open, self.made = [], [], {}
        self.pressed, self.buttons = [], {}  # buttons: {menu: [(path, name, classes, whether the layout itself says what it does)]}
        self.styles, self.groups, self.faces, self.texts = {}, {}, {}, set()
        self.drawn = {}  # {style: what the text of a button with it needs: colors, distances from the edges, and whether it is in capitals}
        self.looks = {}  # {own name of a typeface: its name in the source, and its glow, outline and shadow}
        block = {n.key.casefold(): n for n in on_this_pc(parse(scheme_text))[0].children if n.value is None}
        self.settings = {n.key.casefold(): n.value for n in block['basesettings'].children if n.value is not None}
        self.child_groups = {n.key.casefold(): n for n in block['buttonchildgroups'].children} if 'buttonchildgroups' in block else {}

    def face(self, name, where):
        """(typeface, height) of a font. The typeface is the name under which the game finds it: 1 for each typeface with its effects,
        since the font is all that the engine tells when it draws a text."""
        try:
            font = self.scheme.font(name)
        except ValueError as error:
            self.result.problem(f'{error}. Its Default is used, as the engine does', where)
            font = self.scheme.font('Default')
        for effect in ('scanlines', 'blur'):
            if float(font.get(effect, 0)):
                self.result.problem(f'The font effect {effect} is left out', f'{name}')
        glow, outline = float(font.get('shadowglow', 0)), float(font.get('outline', 0))
        effects = {'glow': glow, 'outline': outline, 'shadow': float(font.get('dropshadow', 0)) and not glow}  # a glow is also the shadow
        effects = {key: value for key, value in effects.items() if value}
        own = '_'.join([self.prefix, font['name'], *(f'{key}{value:g}' for key, value in effects.items())])
        if 'glow' in effects:
            effects['glow'] *= self.factor  # a size of the source's screen, as the height is. An outline is always that many pixels
        self.looks[own] = dict(typeface=font['name'], **effects)
        self.faces[own] = self.faces.get(own, 0) + 1
        return own, max(1, int(float(font['tall']) * self.factor))

    def image(self, value):
        """A material that only names a color has no texture to convert: where the game has a picture of that name, it is that one."""
        source = posixpath.normpath('vgui/' + value.replace('\\', '/')).casefold()
        if source in self.stock:
            try:
                if '$basetexture' not in self.read(f'materials/{source}.vmt').casefold():
                    return source
            except ERRORS:
                pass  # stage_pictures() names a picture that is missing
        return super().image(value)

    def text(self, value):
        self.texts |= {key.casefold() for key in TEXT_KEY.findall(value)}
        return TEXT_KEY.sub(lambda m: f'#{self.prefix}_{m[1]}'.upper(), value)

    def style(self, name, font, where):
        """A button style of the source, written out in full, since the standard values of the game are others."""
        own = f'{self.prefix}_{name}' + (f'_{font}' if font else '')
        if own in self.styles:
            return own
        base, rows = MENUS['style_base'].casefold() + '.', {}
        for start in (base, name.casefold() + '.'):
            rows |= {key[len(start):]: value for key, value in self.settings.items() if key.startswith(start)}
        if name.casefold() != MENUS['style_base'].casefold() and not any(k.startswith(name.casefold() + '.') for k in self.settings):
            self.result.problem(f'The scheme has no button style {name}. The standard one is used', where)
        out = {}
        for key, value in rows.items():
            if not self.known(f'%s.{key}') and not self.known(key):  # the game reads some as "%s.%s"
                continue
            if key == 'style':
                value = MENUS['styles'].get(value, value)
            elif key.endswith('color'):
                value = ' '.join(map(str, self.scheme.color(value)))
            elif key in MENUS['style_size_keys']:
                value = scaled(value, self.factor)
            elif key in ('font', 'symbolfont'):
                continue
            out[key] = value
        face, tall = self.face(font or rows.get('font', 'Default'), where)
        self.styles[own] = self.drawn[own] = {'style': '0', **out, 'ruifont': face, 'ruifontheight': str(tall)}
        return own

    def button_texts(self, out, style):
        """Add a label with the text of a button to each of its states, at the place where the source draws it."""
        look, at = self.drawn[style], {n.key.casefold(): n for n in out.children if n.value is not None}
        value = lambda key, standard='': at[key].value if key in at else standard
        inset, down = (int(float(look.get(key, 0))) for key in ('textinsetx', 'textinsety'))
        side = next((s for s in ('west', 'east') if s in value('textalignment', 'west').casefold()), 'center')
        own = {key: value(key) for key in ('wide', 'tall')}
        for key, less in (('wide', inset if side != 'center' else 0), ('tall', down)):
            if own[key].lstrip('-').isdigit():
                own[key] = str(max(1, int(own[key]) - less))
        if value(FITS, '0') != '0':  # the button is as wide as its text, so the label is too: without this it keeps the width of an empty panel
            own[FITS] = '1'
            for key, kept in (('font', look['ruifont']), ('fontHeight', look['ruifontheight'])):  # the button measures its text with the font of its label: the style alone does not give it that
                if key.casefold() in at:
                    at[key.casefold()].value = kept
                else:
                    out.children.append(Entry(key, kept))
        rows = {'ControlName': 'Label', 'xpos': str(inset if side == 'west' else 0), 'ypos': str(down), **{k: v for k, v in own.items() if v}, 'visible': '1',
                'labelText': value('labeltext'), 'textAlignment': {'west': 'north-west', 'east': 'north-east', 'center': 'north'}[side],
                'allCaps': look.get('allcaps', '0'), 'font': look['ruifont'], 'fontHeight': look['ruifontheight'], 'MouseInputEnabled': '0'}
        states = {key: self.groups.get(value(key), []) for key in MENUS['child_group_keys']}
        depth = [int(float(z)) for nodes in states.values() for n in nodes if NUMBER.match(z := n.get('zpos', '0'))]
        for key, state in MENUS['button_texts'].items():
            color = look.get(state['color'])
            if color is None or ('over' in state and all(look.get(other, color) == color for other in state['over'])):
                continue
            label = {**rows, 'zpos': str(max(depth, default=0) + state['above']), 'fgcolor_override': color}
            nodes = [*states[key.casefold()], Entry(state['name'], None, [Entry(*row) for row in label.items()])]
            name = f'{self.prefix}_{hashlib.sha256(render(nodes).encode()).hexdigest()[:16]}'  # the same content is the same group
            self.groups[name] = nodes
            if key.casefold() in at:
                at[key.casefold()].value = name
            else:
                out.children.append(Entry(key, name))

    def group(self, name, where):
        """The pictures and labels that a button shows in 1 of its states."""
        own = f'{self.prefix}_{name}'
        if own not in self.groups:
            source = self.child_groups.get(name.casefold())
            if source is None:
                raise ValueError(f'the scheme has no button group {name}')
            self.groups[own] = []
            found, self.found = self.found, []  # a button has these for itself, they are no parts of the menu
            try:
                self.groups[own] = self.elements(self.scheme.sets.expand(source.children), f'group {name}', ())
            finally:
                self.found = found
        return own

    def elements(self, nodes, route, above):
        out = []
        for node in nodes:
            if node.value is not None:
                continue
            before, buttons, depth = len(self.found), len(self.pressed), len(self.open)
            try:
                made = self.element(node, route, above)
            except ERRORS as error:
                del self.found[before:], self.pressed[buttons:]
                self.open = self.open[:depth]
                self.result.problem(f'An element could not be read: {error}', f'{route}: {"/".join((*above, node.key))}')
                continue
            if made:
                out.append(made)
        return out

    def block(self, child, control, route, path):
        """A block in an element: the choices of a list button, how its entries look, or an element of its own."""
        if child.get('ControlName'):
            return self.element(child, route, path)
        if child.key.casefold() == 'list':
            return Entry(child.key, None, [Entry(self.text(n.key), n.value) for n in child.children if n.value is not None])
        if not self.known(child.key):
            self.result.problem(f'The game has no block {child.key} for {control}', f'{route}: {"/".join(path)}')
            return None
        control = MENUS['entry_blocks'].get(child.key.casefold(), control)
        rows = [Entry('ControlName', control), *child.children]
        made = self.element(Entry(child.key, None, rows), route, path, listed=False)
        made.children = [n for n in made.children if n.key != 'ControlName']
        return made

    def element(self, node, route, above, listed=True):
        path = (*above, node.key)
        where, control = f'{route}: {"/".join(path)}', node.get('ControlName')
        if control is None:
            return None
        placed = control if self.known(control) else TARGET['place_control']
        if placed != control:
            self.result.problem(f'The game has no control {control}. Only its place is kept', where)
        out, buttons = Entry(node.key, None, [Entry('ControlName', placed)]), control in MENUS['button_controls']
        part = Part('/'.join(path), control if placed == control else '', node.get('visible', '1') != '0')
        if listed:
            self.found.append(part)
            if buttons:
                own = any(n.key.casefold() in MENUS['own_function_keys'] for n in node.children)
                self.pressed.append((part.path, node.key, (node.get('classname') or '').split(), own))
        mouse = False
        for child in node.children:
            key, value = child.key.casefold(), child.value
            if key == 'controlname':
                continue
            if value is None:
                if placed == control and (made := self.block(child, control, route, path)):
                    out.children.append(made)
                continue
            if placed != control and not (key.startswith('pin_') or key in ('xpos', 'ypos', 'zpos', 'wide', 'tall', 'visible', 'classname', 'scriptid')):
                continue
            if key in ('font', 'style'):
                continue
            if not self.known(key):
                self.result.problem(f'The game has no key {child.key}', where)
                continue
            mouse |= key == 'mouseinputenabled'
            if key in MENUS['size_keys']:
                value = scaled(value, self.factor)
            elif key in TARGET['corner_keys']:
                value = TARGET['corners'][self.corner(value)]
            elif key in TARGET['image_keys']:
                if not value:
                    continue
                value = self.image(value)
            elif key in TARGET['color_keys'] or key.endswith('bgcolor_override'):
                value = ' '.join(map(str, self.color(value)))
            elif key in TARGET['layout_keys']:
                value = self.layout(value.replace('\\', '/'), path)
            elif key in MENUS['child_group_keys']:
                value = self.group(value, where)
            elif key in MENUS['text_keys']:
                value = self.text(value)
            elif key == 'classname':
                value = ' '.join(MENUS['class_names'].get(name, name) for name in value.split())
            out.children.append(Entry(child.key, value))
        if placed != control:
            return out
        font = node.get('font')
        if buttons:
            style = self.style(node.get('style') or MENUS['default_style'], font, where)
            self.button_texts(out, style)
            out.children.append(Entry('style', style))
        elif control in MENUS['text_controls']:
            face, tall = self.face(font or 'Default', where)
            out.children += [Entry('font', face), Entry('fontHeight', str(tall))]
            if control == 'TextEntry':
                out.children += [Entry('style', 'TextEntry'), Entry('KeyboardInputEnabled', '1')]
        if not mouse and control in ('Label', 'ImagePanel'):  # in Season 3 every control in front catches the mouse
            out.children.append(Entry('MouseInputEnabled', '0'))
        return out

    def route(self, source):
        bare = re.sub(r'^(scripts/)?(resource/)?(ui/)?(menus/)?', '', source.casefold())
        return f'{MENUS["menus"]}/{self.prefix}/{bare}'

    def layout(self, route, above=(), parent=None):
        """Convert a panel file. The same file in 2 places is the same layout, and its parts are listed in both."""
        name = self.route(route)
        if route.casefold() in self.open:
            raise ValueError(f'{route} is inside itself')
        self.open.append(route.casefold())
        elements = self.elements(self.scheme.sets.expand(read_layout(self.read, route)), route, above)
        self.open.pop()
        self.result.layouts[name] = render([Entry(name, None, elements)]) + '\n'
        return name

    def menu(self, name, route):
        """Convert 1 menu. Gives its route, or None with the reason in the problems."""
        self.found, self.open, self.pressed = [], [], []
        try:
            top = next(n for n in self.scheme.sets.expand(on_this_pc(parse(self.read(route)))) if n.value is None)
            frame = next((n for n in top.children if n.value is None and n.get('ControlName') == 'Frame'), None)
            if frame is None:
                raise ValueError('it has no frame')
            inner = [n for n in frame.children if n.value is None]
            rows = [Entry('ControlName', 'Frame')]  # the engine opens the menu around this frame and leaves the frame as the layout has it
            for node in frame.children:
                key = node.key.casefold()
                if node.value is None or key in ('controlname', 'modal') or not self.known(key):
                    continue
                value = scaled(node.value, self.factor) if key in MENUS['size_keys'] else node.value
                rows.append(Entry(node.key, ' '.join(map(str, self.color(value))) if key.endswith('color_override') else value))
            target = self.route(route)
            self.open.append(route.casefold())
            rows += self.elements(inner, route, ())
        except (*ERRORS, StopIteration) as error:
            self.result.problem(f'A menu could not be read: {error or "it is empty"}', f'{name} ({route})')
            return None
        self.result.layouts[target] = render([Entry(target, None, [Entry('menu', None, rows)])]) + '\n'
        self.result.parts[name], self.made[name], self.buttons[name] = self.found, target, self.pressed
        return target

    def scheme_with(self, stock):
        """The scheme of the game with the button styles and groups of these menus added. Nothing of it is changed."""
        styles = [Entry(f'{style}.{key}', value) for style, rows in self.styles.items() for key, value in rows.items()]
        asked = {n.casefold() for text in self.result.layouts.values() for n in re.findall(r'(?i)"childgroup\w+"\s+"([^"]+)"', text)}
        groups = [Entry(name, None, nodes) for name, nodes in self.groups.items() if name.casefold() in asked]
        return add_to_block(add_to_block(stock, 'BaseSettings', styles), 'ButtonChildGroups', groups)


def add_to_block(text, name, nodes):
    found = re.search(rf'(?m)^\s*"?{name}"?\s*(?://.*)?\r?\n\s*\{{', text)
    if not found:
        raise ValueError(f'the scheme of the game has no block {name}')
    return text[: found.end()] + '\n' + render(nodes, 2) + text[found.end() :]


# ---------------------------------------------------------------- scripts


@dataclass
class Menu:
    """actions: [(class or name, buttons, kind, target, function)], footer: [(gamepad or pc, label, function)],
    rows: [(class, label, kind, target, function)] of the buttons that a script fills from a list."""

    name: str
    route: str = ''
    script: str = ''
    actions: list = field(default_factory=list)
    footer: list = field(default_factory=list)
    rows: list = field(default_factory=list)


def bare_code(text):
    """A script without its comments."""
    return re.sub(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*[\s\S]*?\*/', lambda m: m[0] if m[0][0] == '"' else ' ', text.replace('\r\n', '\n'))


def functions(text):
    """{name: (arguments, body)}"""
    out = {}
    for found in re.finditer(r'(?m)^[ \t]*function\s+(\w+)\s*\(([^)]*)\)\s*\{', text):
        depth, at = 1, found.end()
        while depth and at < len(text):
            depth += {'{': 1, '}': -1}.get(text[at], 0)
            at += 1
        out[found[1]] = [a.split('=')[0].strip() for a in found[2].split(',') if a.strip()], text[found.end() : at - 1]
    return out


MENU = r'GetMenu\(\s*"(\w+)"\s*\)'


def unwrapped(handler):
    """The function in a handler: Bind( F ), F or AdvanceMenuEventHandler( GetMenu( "X" ) )."""
    handler = handler.strip()
    while found := re.fullmatch(r'Bind\(\s*([\s\S]*?)\s*\)', handler):
        handler = found[1]
    return handler


def read_menus(scripts):
    """{name: Menu} from the UI scripts of the source. scripts: {route: text}. An action is (class or name, buttons, kind, target, function)."""
    menus, made, home = {}, {}, {}
    for route, text in scripts.items():
        text = bare_code(text)
        for name, row in functions(text).items():
            made[name], home[name] = row, route
        for found in re.finditer(r'\bAdd(?:Menu|Submenu)\w*\(\s*"(\w+)"\s*,(?:\s*"(\w+)"\s*,)?\s*"([^"]+\.menu)"', text):
            name = found[2] or found[1]  # a second name is a second menu from the same file
            menus.setdefault(name, Menu(name)).route = found[3].replace('\\', '/').casefold()
    given = {}  # {(function, argument): menus}
    for _, body in made.values():
        for found in re.finditer(rf'\b(\w+)\(\s*{MENU}\s*\)', body):
            if found[1] in made and made[found[1]][0]:
                given.setdefault((found[1], made[found[1]][0][0]), set()).add(found[2])
    opens = {name: sorted(set(re.findall(rf'\bAdvanceMenu\(\s*{MENU}', body))) for name, (_, body) in made.items()}

    def does(handler):
        """(kind, target, function) of a handler"""
        handler = unwrapped(handler)
        if target := re.search(MENU, handler):
            return 'open', target[1], ''
        call = (re.match(r'\w+', handler) or [''])[0]
        inner = re.fullmatch(r'\s*thread\s+(\w+)\(.*\)\s*', made.get(call, ('', ''))[1])  # a function that only starts another one
        goal = opens.get(call) or (opens.get(inner[1]) if inner else None) or ()
        if call == 'PCBackButton_Activate' or re.fullmatch(r'\s*(CloseTopMenu|CloseDialog|UICodeCallback_NavigateBack)\(.*\)\s*', made.get(call, ('', ''))[1]):
            return 'back', '', call
        return ('open', goal[0], call) if len(goal) == 1 else ('call', call, call)

    row = re.compile(
        rf'\b(?P<set>[\w.]+)\s*(?:=|<-)\s*(?P<value>[^\n]+)|\b(?P<more>[\w.]+)\.extend\((?P<extra>[^\n]+)\)'
        rf'|\bforeach\s*\(\s*(?:\w+\s*,\s*)?(?P<one>\w+)\s+in\s+(?P<all>[\w.]+)\s*\)'
        rf'|\bAddEventHandlerToButton(?P<many>Class)?\(\s*(?P<menu>{MENU}|[\w.]+)\s*,\s*"(?P<button>\w+)"\s*,\s*UIE_CLICK\s*,\s*(?P<does>[^\n]+?)\s*\)\s*(?=\n|;|$)'
        rf'|(?P<on>[^\n]+?)\.AddEventHandler\(\s*UIE_CLICK\s*,\s*(?P<then>[^\n]+?)\s*\)\s*(?=\n|;|$)')

    def elements(text, names, sets):
        """[(menus, class or name, buttons)] that an expression of a script stands for"""
        if text.strip() in sets:
            return sets[text.strip()]
        for pattern, by in ((rf'(?:GetElementsByClassname\w*)\(\s*(?:{MENU}|([\w.]+))\s*,\s*"(\w+)"', 'class'), (rf'GetElem\(\s*(?:{MENU}|([\w.]+))\s*,\s*"(\w+)"', 'name'),
                            (rf'(?:{MENU}|([\w.]+))\.GetChild\(\s*"(\w+)"', 'name')):
            if found := re.search(pattern, text):
                owners = {found[1]} if found[1] else names.get(found[2], set())
                if owners:
                    return [(owners, by, found[3])]
        return []

    def add(owners, *action):
        for owner in sorted(owners & set(menus)):
            if action not in menus[owner].actions:
                menus[owner].actions.append(action)
            menus[owner].script = menus[owner].script or home[function]

    for function, (_, body) in made.items():
        names, sets = {argument: found for (to, argument), found in given.items() if to == function}, {}
        for owner in set().union(*names.values()) if names else ():
            if owner in menus:
                menus[owner].script = menus[owner].script or home[function]
        for found in row.finditer(body):
            if found['set']:
                whole = re.match(rf'\s*{MENU}\s*$', found['value'])
                if whole:
                    names[found['set']] = {whole[1]}
                elif found['value'].strip() in names:
                    names[found['set']] = names[found['value'].strip()]
                elif listed := elements(found['value'], names, sets):
                    sets[found['set']] = listed
            elif found['more']:
                sets[found['more']] = [*sets.get(found['more'], ()), *elements(found['extra'], names, sets)]
            elif found['one']:
                if found['all'] in sets:
                    sets[found['one']] = sets[found['all']]
            elif found['button']:
                whole = re.match(MENU, found['menu'])
                add({whole[1]} if whole else names.get(found['menu'], set()), 'class' if found['many'] else 'name', found['button'], *does(found['does']))
            elif listed := elements(found['on'], names, sets):
                for one in listed:
                    add(*one, *does(found['then']))
    for function, (_, body) in made.items():
        for names, rows in re.findall(r'((?:case\s+"\w+"\s*:\s*)+)([\s\S]*?)(?=\bbreak\b|\bcase\b|$)', body) if 'footerData' in body else ():
            lines = re.findall(r'footerData\.(gamepad|pc)\.append\(\s*\{\s*label\s*=\s*"([^"]+)"(?:\s*,\s*func\s*=\s*(\w+))?', rows)
            for name in re.findall(r'"(\w+)"', names):
                if name in menus:
                    menus[name].footer += [line for line in lines if line not in menus[name].footer]
        # buttons that a script fills from a list: { name = "#TEXT", activateFunc = F }
        if listed := re.findall(r'\{\s*name\s*=\s*"([^"]+)"\s*,\s*activateFunc\s*=\s*(Bind\(\s*\w+\s*\)|\w+)', body):
            for menu in menus.values():
                shown = next((action[1] for action in menu.actions if action[0] == 'class' and home.get(action[4]) == home[function]), None)
                if shown:  # the buttons of this class show the list, and its function takes the place of theirs
                    menu.rows = [(shown, label, *does(handler)) for label, handler in listed]
    return menus


def inventory(menus, converter, names):
    """Every menu of the source as data: its files, scripts, parts, buttons and what is missing."""
    problems = {}
    for what, where in converter.result.problems.items():
        for place in where:
            problems.setdefault(place.split(': ')[0].split(' (')[-1].rstrip(')').casefold(), {}).setdefault(what, 0)
            problems[place.split(': ')[0].split(' (')[-1].rstrip(')').casefold()][what] += 1
    rows = {}
    for name, menu in sorted(menus.items()):
        parts = converter.result.parts.get(name)
        rows[name] = dict(
            layout=menu.route, layout_found=menu.route in names, converted=parts is not None, script=menu.script, parts=len(parts or ()),
            buttons=sum(p.control in MENUS['button_controls'] for p in parts or ()),
            opens=sorted({t for _, _, kind, t, _ in menu.actions if kind == 'open'}), calls=sorted({t for _, _, kind, t, _ in menu.actions if kind == 'call'}),
            problems=problems.get(menu.route, {}))
    used = {menu.route for menu in menus.values()}
    spare = sorted(n for n in names if n.endswith('.menu') and n not in used)
    return dict(menus=rows, layouts_without_a_script=spare)


# ---------------------------------------------------------------- the list for scripts


def own_fonts(tools, converter, files, scheme_text, game, mod, work):
    """([pak] with the typefaces of the menus under their own names, {name: the one of the game instead}, {name: place in the font table}).
    Free places only: a typeface of the game or of another mod is not used, since a mod can be taken away."""
    opened = {}
    for route in font_files(scheme_text):
        try:
            path = files.unpack([route])[route.casefold()]
            with Face(path.read_bytes()) as face:
                opened |= {name: path for name, look in converter.looks.items() if look['typeface'].casefold() in {n.casefold() for n in face.names}}
        except ValueError as error:
            converter.result.problem(f'A font could not be read: {error}', route)
    taken = {slot for package in font_packages(tools, game, mod) for slot in rui_fonts.all_advances(package)}
    free, rows, other = [s for s in range(rui_fonts.SLOTS) if s not in taken], [], {}
    for name in sorted(converter.faces, key=lambda n: -converter.faces[n]):
        if name not in opened:
            why = 'The source game has no file of this font'
        elif not free:
            why = 'The font table of the game is full'
        else:
            rows.append((name, opened[name], free.pop(0)))
            continue
        other[name] = TARGET['label_font']
        converter.result.problem(f'{why}. {TARGET["label_font"]} is used', f'{name} ({converter.faces[name]} texts)')
    return ([vgui_fonts.build_fonts(rows, game / PAKS / 'ui.rpak', work, f'{mod.casefold()}_fonts')] if rows else []), other, {name: slot for name, _, slot in rows}


def text_effects(converter, places, game, mod, work):
    """[pak] with the widgets that draw the fonts with a glow, outline or shadow. The plugin gives them to the engine, which draws all
    VGUI text with 1 widget. Without the plugin the texts are there without the effects."""
    name = mod.name.casefold()
    looks = {own: dict(look, native=True) for own, look in converter.looks.items() if own in places and len(look) > 1}
    if not looks:
        return []
    titles = {own: re.sub(r'\W', '_', own).casefold() for own in looks}
    drawn = work / 'made'
    drawn.mkdir(parents=True, exist_ok=True)
    vgui_text.build_text_widgets({titles[own]: look for own, look in looks.items()}, game / PAKS / 'ui.rpak', work / 'texts', drawn, f'{name}_text')
    (mod / PAKS).mkdir(parents=True, exist_ok=True)
    for program in drawn.glob('*.dll'):
        shutil.copyfile(program, mod / PAKS / program.name)
    paks = sorted(drawn.glob('*.rpak'))
    rows = [dict(pak=f'{name}_text_widgets.rpak', font=own, face=places[own], widget=titles[own], stock=vgui_text.WIDGET) for own in sorted(looks)]
    needs = dict(format='resource-mod-requirements-v1', plugins=[dict(file='ResourceVguiTextEffects.dll', contract=1)], vguiTextEffects=rows)
    (mod / 'resource_requirements.json').write_text(json.dumps(needs, indent=2) + '\n', encoding='utf-8', newline='\n')
    return paks


def stock_pictures(folder):
    """The pictures that the layouts of the game name."""
    return {found.replace('\\', '/').casefold() for path in Path(folder).rglob('*') if path.suffix in ('.menu', '.res')
            for found in re.findall(r'(?im)^\s*"?image"?\s+"?([^"\s]+)', path.read_text('utf-8', 'replace'))}  # fmt: skip


def all_keys(files, pattern):
    """Every text key of the source game."""
    before, after = pattern.casefold().split('{}')
    return {key for route in files.names if route.startswith(before) and route.endswith(after)
            for key in config_edits.translations(files.unpack([route])[route].read_bytes())}  # fmt: skip


def port_menus(tools, files, data, game, work, mod, report=print):
    """Write all menus of a source game into the folder of a mod. Gives the converter, the inventory and what mod.vdf must name.

    data: prefix, scheme, texts (see write_texts), height, scripts [starts of routes], and what vgui_script_port.port_scripts() takes.
    A part that fails is a problem in the report; the other menus and the rest go on."""
    started, game, work, mod = time.perf_counter(), Path(game), Path(work), Path(mod)
    scheme_text = files.text(data['scheme'])
    scripts = sorted(n for n in files.names if n.endswith(('.nut', '.gnut')) and n.startswith(tuple(data['scripts'])))
    menus = read_menus({route: files.text(route) for route in scripts})
    for route in sorted(n for n in files.names if n.endswith('.menu') and n not in {m.route for m in menus.values()}):
        menus[posixpath.basename(route)[:-5]] = Menu(posixpath.basename(route)[:-5], route)  # no script of the source opens these
    converter = MenuConverter(files.text, scheme_text, known_to(game / 'r5apex.exe'), data['prefix'], data['height'], stock_pictures(game / 'platform'))
    result = converter.result
    report(f'Converting {len(menus)} menus')
    for name, menu in menus.items():
        converter.menu(name, menu.route)
        rut_job_log.step(f'{name}: {len(result.parts.get(name, ()))} parts')
    scripts = None
    try:
        scripts = vgui_script_port.port_scripts(files, data, converter, menus, mod, report, game)
    except (ValueError, OSError, KeyError, StopIteration) as error:
        result.problem(f'The scripts could not be translated: {error!r}. The mod has the layouts only', data['scripts_first'])

    fonts, other, places = [], {}, {}
    try:
        fonts, other, places = own_fonts(tools, converter, files, scheme_text, game, mod.name, work / 'fonts')
    except (ValueError, OSError, KeyError) as error:
        other = {name: TARGET['label_font'] for name in converter.faces}
        result.problem(f'The fonts could not be made: {error}. {TARGET["label_font"]} is used', f'{len(other)} fonts')
    try:
        fonts += text_effects(converter, places, game, mod, work / 'text')
    except (ValueError, OSError, KeyError) as error:
        result.problem(f'The glow, outline and shadow of the fonts are left out: {error}', f'{len(converter.looks)} fonts')
    stock = (game / 'platform' / MENUS['scheme']).read_text('utf-8', 'replace').replace('\r\n', '\n')
    written = {**result.layouts, MENUS['scheme']: converter.scheme_with(stock)}
    for route, text in written.items():
        for name, instead in other.items():
            text = text.replace(f'"{name}"', f'"{instead}"')
        path = mod / 'overrides' / route
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8', newline='\n')

    report(f'Converting {len(result.images)} pictures')
    materials, missing = stage_pictures(result.images, files)
    pak, failed = port_pictures(tools, materials, game / PAKS / 'common_early.rpak', f'{mod.name.casefold()}_pictures', work / 'pictures')
    for what, why in [*missing, *failed]:
        result.problem(f'A picture is left out: {why}', Path(what).name)
    if paks := [*([pak] if pak else []), *fonts]:
        tf2port.stage_paks(paks, mod, 'Win64')

    written_texts = all_keys(files, data['texts']) | set(converter.texts)  # the scripts put many keys together while they run
    lines, keys = write_texts(files, data['texts'], written_texts, data['prefix'], mod, mod.name.casefold())
    for key in sorted(converter.texts - set(keys)):
        result.problem('The source game has no text for this key', key)
    listed = inventory(menus, converter, files.names)
    for what, where in sorted(result.problems.items()):
        report(f'{what}: {len(where)} ({", ".join(where[:3])}{", …" if len(where) > 3 else ""})')
    rut_job_log.step(f'{len(converter.made)} of {len(menus)} menus, {len(result.layouts)} layouts, {len(materials) - len(failed)} pictures in {time.perf_counter() - started:.1f} s')
    return converter, {'menus': listed, 'scripts': scripts, 'problems': result.problems}, lines
