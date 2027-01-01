"""Converts VGUI screens and HUD layouts of any Source game for Season 3, and lists every part in them.

The layouts stay layouts: places, sizes, pins and pictures are those of the source. Every part starts hidden, so a script shows
just what it wants. The text of a label is drawn by a text widget (vgui_text.py), since a visible label ends the game on a screen in
the 3D world. What the game does not know is named in the report. Its place stays, so that the parts pinned to it do not move.
"""

from dataclasses import dataclass, field
import json
from pathlib import Path
import posixpath
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

for folder in ('modules/ReInterface', 'modules/ReInterface/rui', 'app/scripts'):
    if (place := str(rut_paths.ROOT / folder)) not in sys.path:
        sys.path.append(place)

import rut_job_log  # noqa: E402
from pilot_menu.kv import Entry, Scheme, descendants, parse, render  # noqa: E402

TARGET = json.loads(Path(__file__).with_name('target.json').read_text(encoding='utf-8'))
SCREENS = 'scripts/vgui_screens.txt'  # the list of the screens that stand in the 3D world
NUMBER = re.compile(r'[-+]?\d+(\.\d+)?')


@dataclass
class Part:
    """1 element of a layout. path: its name, below the names of the nested panels that it is in."""

    path: str
    control: str
    shown: bool
    text: dict | None = None


@dataclass
class Result:
    """What came out of the layouts. problems: {what: [where]}"""

    layouts: dict = field(default_factory=dict)
    parts: dict = field(default_factory=dict)
    images: dict = field(default_factory=dict)
    fonts: dict = field(default_factory=dict)
    problems: dict = field(default_factory=dict)

    def problem(self, what, where):
        self.problems.setdefault(what, []).append(where)


def merge(base, own):
    """The children of 2 blocks as 1 list: the later file adds to the earlier one and replaces its values."""
    out = {n.key.casefold(): n for n in base}
    for node in own:
        old = out.get(node.key.casefold())
        if old is not None and old.value is None and node.value is None:
            node = Entry(old.key, None, merge(old.children, node.children), node.condition)
        out[node.key.casefold()] = node
    return list(out.values())


def applies(condition):
    """Whether a condition such as [$WIN32] or [!$GAMECONSOLE] holds on a PC."""
    tests = re.findall(r'(!?)(\$\w+)', condition)
    found = [(name.upper() in TARGET['true_conditions']) != bool(negated) for negated, name in tests]
    return all(found) if '||' not in condition else any(found)


def on_this_pc(nodes):
    return [Entry(n.key, n.value, on_this_pc(n.children)) for n in nodes if not n.condition or applies(n.condition)]


def read_layout(read, route, seen=()):
    """The elements of a layout file and of the files it is based on."""
    if route.casefold() in seen:
        raise ValueError(f'{route} is based on itself')
    nodes, elements = on_this_pc(parse(read(route))), []
    for node in nodes:
        if node.key.casefold() == '#base':
            base = posixpath.normpath(posixpath.join(posixpath.dirname(route), node.value.replace('\\', '/')))
            elements = merge(elements, read_layout(read, base, (*seen, route.casefold())))
        elif node.value is None:
            elements = merge(elements, node.children)
    return elements


class SourceScheme:
    """Colors, fonts and shared properties of the scheme that the layouts name."""

    def __init__(self, text):
        nodes = on_this_pc(parse(text))[0].children
        block = {n.key.casefold(): n.children for n in nodes if n.value is None}
        self.sets, self.colors = Scheme(text), {n.key.casefold(): n.value for n in block.get('colors', ()) if n.value}
        self.fonts = {n.key.casefold(): n for n in block.get('fonts', ())}

    def color(self, value):
        seen = set()
        while not NUMBER.match(value.strip()):
            name = value.strip().casefold()
            if name in seen or name not in self.colors:
                raise ValueError(f'the scheme has no color {name}')
            seen.add(name)
            value = self.colors[name]
        numbers = [int(float(v)) for v in value.split()]
        return (numbers + [255] * 4)[:4]

    def font(self, name):
        """{key: value} of the first size of a font."""
        found = self.fonts.get(name.casefold())
        size = next((n for n in found.children if n.value is None), None) if found else None
        if size is None or not (size.get('name') and size.get('tall')):
            raise ValueError(f'the scheme has no typeface and size for the font {name}')
        return {n.key.casefold(): n.value for n in size.children if n.value is not None}


def known_to(program):
    """Whether a whole text, such as the name of a control or of a key, is in the game program."""
    texts = {text.decode().casefold() for text in re.findall(rb'(?<![ -~])[ -~]+(?=\0)', Path(program).read_bytes())}
    return lambda text: text.casefold() in texts


class Converter:
    """read(route): text of a source file. known: see known_to. prefix: name of the pictures and layouts, so that they replace none."""

    def __init__(self, read, scheme, known, prefix):
        self.read, self.scheme, self.known, self.prefix = read, scheme, known, prefix
        self.result = Result()

    def image(self, value):
        """A picture is a material below materials/vgui."""
        source = posixpath.normpath('vgui/' + value.replace('\\', '/')).casefold()
        name = f'vgui/{self.prefix}/{source.removeprefix("vgui/")}'
        self.result.images[name] = source
        return name

    def label(self, node, where):
        """What a text widget needs to draw the text of a label."""
        name = node.get('font') or 'Default'  # the font that the engine gives a label without one
        font = self.scheme.font(name)
        aligned = (node.get('textAlignment') or 'west').casefold()
        if aligned not in TARGET['text_align']:  # the engine keeps its own, the left middle
            self.result.problem(f'The engine knows no text alignment {aligned}. The text is at the left', where)
            aligned = 'west'
        across, vertical = TARGET['text_align'][aligned]
        corner = node.get('pin_corner_to_sibling')
        if node.get('auto_wide_tocontents', '0') != '0' and corner:  # as wide as its text: it grows away from the pinned corner
            across = TARGET['align_of_corner'][self.corner(corner)]
        look = dict(face=font['name'], vertical=vertical, **{k: float(font[s]) for k, s in (('glow', 'shadowglow'), ('outline', 'outline')) if float(font.get(s, 0))})
        if float(font.get('dropshadow', 0)) and 'glow' not in look:
            look['shadow'] = True
        for key in ('scanlines', 'blur'):
            if float(font.get(key, 0)):
                self.result.problem(f'The font effect {key} is left out', f'{where} ({name})')
        self.result.fonts[json.dumps(look, sort_keys=True)] = look
        return dict(
            look=look, height=float(font['tall']), align=across, text=node.get('labelText', ''), color=self.color(node.get('fgcolor_override', '255 255 255 255')),
            caps=node.get('allcaps', '0') != '0', wrap='1' in (node.get('wrap'), node.get('centerwrap')), inset=float(node.get('textinsetx', 0)),
            order=int(node.get('zpos', 0)),
        )

    def color(self, value):
        return self.scheme.color(value)

    @staticmethod
    def corner(value):
        corners = TARGET['corners']
        return int(value) if value.isdigit() else corners.index(value.upper())

    @staticmethod
    def place(value, size):
        """A place counted from the middle (c) or the far edge (r) of a panel as one from its start. The engine takes the size of the
        whole screen for both, and a panel of a script is laid out in units of its own."""
        found = re.fullmatch(r'([cr])([+-]?\d+(?:\.\d+)?)?', value.strip(), re.I)
        if not found or size is None:
            return value
        offset = float(found[2] or 0)
        return f'{int(size / 2 + offset if found[1] in "cC" else size - offset)}'

    def element(self, node, route, above, size=(None, None)):
        path = '/'.join((*above, node.key))
        where = f'{route}: {path}'
        control = node.get('ControlName')
        if control is None:
            return None
        placed = control
        if not self.known(control):
            self.result.problem(f'The game has no control {control}. Only its place is kept', where)
            placed = TARGET['place_control']
        part, out = Part(path, control if placed == control else '', node.get('visible', '1') != '0'), Entry(node.key)
        for child in node.children:
            key, value = child.key.casefold(), child.value
            if value is None:
                self.result.problem(f'The block {child.key} in an element is left out', where)
                continue
            if placed != control and not (key.startswith('pin_') or key in ('xpos', 'ypos', 'zpos', 'wide', 'tall', 'visible')):
                continue
            if not self.known(key):
                self.result.problem(f'The game has no key {child.key} for {control}', where)
                continue
            if key in TARGET['corner_keys']:
                value = TARGET['corners'][self.corner(value)]
            elif key in TARGET['image_keys']:
                if not value:
                    continue
                value = self.image(value)
            elif key in TARGET['color_keys']:
                value = ' '.join(map(str, self.color(value)))
            elif key in TARGET['layout_keys']:
                inner = [float(v) if re.fullmatch(r'\d+(\.\d+)?', v or '') else None for v in (node.get('wide'), node.get('tall'))]
                value = self.layout(value.replace('\\', '/'), (*above, node.key), part, inner)
            elif key in ('xpos', 'ypos'):
                value = self.place(value, size[key == 'ypos'])
            elif key in ('font', 'labeltext', 'visible', 'controlname'):
                continue
            out.children.append(Entry(child.key, value))
        out.children[:0] = [Entry('ControlName', placed), Entry('visible', '0')]
        if control in TARGET['text_controls']:
            part.text = self.label(node, where)
            out.children += [Entry('font', TARGET['label_font']), Entry('fontHeight', f'{part.text["height"]:g}'), Entry('labelText', '')]
        self.found.append(part)
        return out

    def layout(self, route, above=(), parent=None, size=(None, None), only=()):
        """Convert 1 layout and those in its panels. size: of the panel it is in, only: the elements to take, none = all. Gives the route of the new file."""
        if route.casefold() in self.open:
            raise ValueError(f'{route} is inside itself')
        self.open.append(route.casefold())
        depth = len(self.open)
        bare = route.casefold().removeprefix(TARGET['layouts'] + '/').replace('/', '_')  # the game reads the layouts of its screens there
        name = f'{TARGET["layouts"]}/{self.prefix}_{bare}'.casefold()
        elements = []
        for node in self.scheme.sets.expand(read_layout(self.read, route)):
            if node.value is not None:
                self.result.problem(f'The value {node.key} outside an element is left out', route)
                continue
            if only and node.key.casefold() not in only:
                continue
            before = len(self.found)
            try:
                made = self.element(node, route, above, size)
            except (KeyError, ValueError, IndexError, FileNotFoundError) as error:
                del self.found[before:]
                self.open = self.open[:depth]
                self.result.problem(f'An element could not be read: {error}', f'{route}: {"/".join((*above, node.key))}')
                continue
            if made:
                elements.append(made)
        self.result.layouts[name] = render([Entry(posixpath.basename(name), None, elements)]) + '\n'
        self.open.pop()
        return name

    def screen(self, name, route, size=(None, None), only=()):
        """Convert the layout of 1 screen. size: its width and height in the units of the layout, only: the elements to take, none = all. A failure is reported and leaves the other screens as they are."""
        self.found, self.open = [], []
        try:
            made = self.layout(route, size=size, only={part.casefold() for part in only})
        except (KeyError, ValueError, IndexError, FileNotFoundError) as error:
            self.result.problem(f'A screen could not be read: {error}', f'{name} ({route})')
            return None
        for part in only:
            if part.casefold() not in {found.path.casefold() for found in self.found}:
                self.result.problem('The layout has no such element', f'{name}: {part}')
        self.result.parts[name] = self.found
        rut_job_log.step(f'{name}: {len(self.found)} parts')
        return made


def screens_of(text):
    """{name: (width, height, layout route)} of scripts/vgui_screens.txt."""
    rows = {}
    for node in on_this_pc(parse(text))[0].children:
        if node.value is None and node.get('resfile'):
            rows[node.key] = int(node.get('pixelswide')), int(node.get('pixelshigh')), node.get('resfile').replace('\\', '/')
    return rows


def visible_labels(text):
    """The labels of a layout that the game draws by itself when its screen stands in the 3D world, which ends the game."""
    return [
        node.key for node in descendants(parse(text))
        if node.value is None and (node.get('ControlName') or '') in TARGET['text_controls'] and node.get('visible', '1') != '0' and not node.condition
    ]


def world_screen_labels(read, names):
    """[(screen, layout, [labels that end the game])] of the screens in a list that the same mod brings the layouts of.

    read: gives the text of a file under a search path, names: {name in small letters: its path}."""
    rows = screens_of(read(names[SCREENS])) if SCREENS in names else {}
    out = []
    for name, (_, _, route) in rows.items():
        if route.casefold() in names and (labels := visible_labels(read(names[route.casefold()]))):
            out.append((name, route, labels))
    return out
