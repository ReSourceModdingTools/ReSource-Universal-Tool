"""The menu layouts, made from the layouts of the user's own Titanfall 2 install."""

import copy
from pathlib import PurePosixPath

from .kv import Entry, Scheme, descendants, entry, parse, render

FOLDER = 'scripts/resource/ui/menus/resource_tf2_loadout/'
SOURCE = 'resource/ui/menus/'
MENUS = ('editpilotloadout', 'abilityselect', 'pilotloadouts', 'categoryselect', 'modselect', 'burn_cards')


def child(node, name):
    return next(n for n in node.children if n.key.casefold() == name.casefold())


def read_layouts(game, roots=MENUS):
    """{file name: nodes} of the menus and every layout that they use."""
    scheme, out, todo = Scheme(game.text('resource/basemodui_scheme.res')), {}, [f'{SOURCE}{n}.menu' for n in roots]
    while todo:
        route = todo.pop().replace('\\', '/').casefold()
        name = PurePosixPath(route).name
        if name in out:
            continue
        nodes = parse(game.text(route))
        while nodes[0].key.casefold() == '#base':
            shared = parse(game.text(SOURCE + nodes.pop(0).value))
            child(nodes[0], 'menu').children += shared[0].children
        nodes = out[name] = scheme.expand(nodes)
        nodes[0].key = FOLDER + name
        for node in descendants(nodes):
            if node.key.casefold() == 'controlsettingsfile':
                todo.append(node.value)
                node.value = FOLDER + PurePosixPath(node.value.replace('\\', '/')).name.casefold()
    return out


def left_footer(nodes):
    """Season 3 finds the left footer controls by names of its own. The style keeps its name."""
    for node in descendants(nodes):
        node.key = rename(node.key)
        if node.value and node.key.casefold() != 'style':
            node.value = rename(node.value)
        if node.key.startswith('LeftRuiFooterButton'):
            for key, value in (('behave_as_label', 1), ('ruiDefaultHeight', 36), ('fontHeight', 32)):
                node.set(key, value)


def rename(text):
    return text.replace('RuiFooterButton', 'LeftRuiFooterButton').replace('FooterSizer', 'LeftFooterSizer')


def camo_grid(standard):
    """A page of 5 x 4 camos beside the model. Titanfall 2 has no layout for it that Season 3 can open."""
    menu = entry('menu', ControlName='Frame', xpos=0, ypos=0, zpos=3, wide='f0', tall='f0', visible=0, enabled=1, PaintBackgroundType=0,
                 infocus_bgcolor_override='0 0 0 0', outoffocus_bgcolor_override='0 0 0 0')
    menu.children += [copy.deepcopy(child(standard, n)) for n in ('Vignette', 'ImgTopBar', 'CreditsAvailable')]
    menu.children += [
        entry('MenuTitle', ControlName='Label', xpos=64, ypos=28, wide=1200, tall=84, font='DefaultBoldFont', fontHeight=65,
              labelText='WEAPON CAMO', MouseInputEnabled=0),
        entry('GridBackdrop', ControlName='RuiPanel', xpos=96, ypos=160, wide=734, tall=732, rui='ui/basic_border_box.rpak', MouseInputEnabled=0),
    ]
    grey, gold = '180 180 180 255', '255 182 3 255'
    for name, y, tall, size, color in (('CamoCategory', 172, 40, 37, grey), ('CamoName', 208, 64, 53, gold), ('CamoDescription', 272, 46, 34, gold)):
        menu.children.append(
            entry(name, ControlName='Label', xpos=116, ypos=y, wide=694, tall=tall, font='DefaultRegularFont', fontHeight=size,
                  textAlignment='center', labelText='', fgcolor_override=color, MouseInputEnabled=0)
        )
    for index in range(20):
        row, column = divmod(index, 5)
        near = {
            'navLeft': row * 5 + (column - 1) % 5, 'navRight': row * 5 + (column + 1) % 5,
            'navUp': (row - 1) % 4 * 5 + column, 'navDown': (row + 1) % 4 * 5 + column,
        }
        menu.children.append(
            entry(f'Button{index}', ControlName='RuiButton', xpos=160 + column * 122, ypos=326 + row * 122, zpos=17, wide=114, tall=114,
                  rui='ui/camo_button.rpak', style='RuiButton', labelText='', visible=0, enabled=1, MouseInputEnabled=1,
                  KeyboardInputEnabled=1, **{k: f'Button{v}' for k, v in near.items()})
        )
    for name, x, side in (('PageButtonL', 96, 'left'), ('PageButtonR', 774, 'right')):
        menu.children.append(
            entry(name, ControlName='RuiButton', xpos=x, ypos=440, zpos=18, wide=56, tall=224, rui=f'ui/arrow_button_{side}_tall.rpak',
                  style='RuiButton', MouseInputEnabled=1)
        )
    menu.children += [
        entry('PageLabel', ControlName='Label', xpos=96, ypos=842, zpos=18, wide=734, tall=40, font='DefaultRegularFont', fontHeight=37,
              textAlignment='center', labelText='', fgcolor_override=grey, MouseInputEnabled=0),
        entry('ModelRotateMouseCapture', ControlName='CMouseMovementCapturePanel', xpos=850, zpos=12, wide=1070, tall='%100'),
        copy.deepcopy(child(standard, 'FooterButtons')),
    ]
    return [Entry(FOLDER + 'camoselect.menu', children=[menu])]


def weapon_statistics(menu, left):
    for index in range(5):
        circle = index < 4
        menu.children.append(
            entry(f'TF2CircularStat{index}' if circle else 'TF2NumberStat0', ControlName='RuiPanel', xpos=left + index * 180, ypos=792, zpos=15,
                  wide=100, tall=152, visible=0, MouseInputEnabled=0, KeyboardInputEnabled=0,
                  rui=f'ui/{"circular" if circle else "number"}_stat.rpak')
        )


def buttons(menu):
    return [n for n in menu.children if n.key.startswith('Button') and n.key[6:].isdigit()]


def drop(menu, *names):
    menu.children = [n for n in menu.children if n.key not in names]


def column(chosen):
    """The buttons in 1 column, with keyboard and pad moves that wrap."""
    for index, button in enumerate(chosen):
        if index:
            for key, value in (('xpos', 0), ('pin_to_sibling', chosen[index - 1].key), ('pin_corner_to_sibling', 'TOP_LEFT'),
                               ('pin_to_sibling_corner', 'BOTTOM_LEFT')):
                button.set(key, value)
        button.set('navUp', chosen[index - 1].key)
        button.set('navDown', chosen[(index + 1) % len(chosen)].key)
        button.set('visible', 1)


def wide_select(standard):
    """1 column of wide pictures, for guns."""
    menu = copy.deepcopy(standard)
    chosen = buttons(menu)
    column(chosen)
    for button in chosen:
        size(button, 'loadout_button_large')
        button.set('navLeft', '')
        button.set('navRight', '')
    for button in chosen[1:]:
        button.set('ypos', 6)
    child(menu, 'ItemDetails').set('xpos', 392)
    child(menu, 'ModelRotateMouseCapture').set('xpos', 330)
    child(menu, 'ModelRotateMouseCapture').set('wide', 1590)
    return menu


def pilot_select(standard, pilots):
    """2 columns of wide pictures with the description below the last row, for pilots."""
    menu = copy.deepcopy(standard)
    chosen = buttons(menu)
    for button in chosen:
        size(button, 'suit_button')
    last = max(min(pilots, len(chosen)) - 1, 0) // 2 * 2
    details = child(menu, 'ItemDetails')
    for key, value in (('xpos', 0), ('ypos', 50), ('pin_to_sibling', chosen[last].key), ('pin_corner_to_sibling', 'TOP_LEFT'),
                       ('pin_to_sibling_corner', 'BOTTOM_LEFT')):
        details.set(key, value)
    return menu


def size(button, widget):
    button.set('wide', 224)
    button.set('tall', 112)
    button.set('rui', f'ui/{widget}.rpak')


def category_select(menu, standard):
    """Titanfall 2 shows the guns of a category in a menu of their own. Here both share 1 menu, so it needs the details too."""
    drop(menu, 'ButtonLast')
    chosen = buttons(menu)
    extra = copy.deepcopy(chosen[-1])
    extra.key = f'Button{len(chosen)}'
    extra.set('scriptID', len(chosen))
    extra.set('ypos', 8)
    menu.children.append(extra)
    column([*chosen, extra])
    details = copy.deepcopy(child(standard, 'ItemDetails'))
    details.set('xpos', 648)
    menu.children += [
        details,
        entry('Screen', ControlName='ImagePanel', wide='%100', tall='%100', visible=1, scaleImage=1, fillColor='0 0 0 0', drawColor='0 0 0 0'),
    ]
    capture = child(menu, 'ModelRotateMouseCapture')
    capture.set('xpos', 760)
    capture.set('wide', 1160)


def overview(menu):
    """The list of loadouts. The anchor and the unlock parts have no use here."""
    anchor = child(menu, 'ButtonRowAnchor')
    drop(menu, 'ButtonRowAnchor', 'UnlockReq', 'InputBlocker', 'ButtonTooltip', 'ButtonLast')
    chosen = buttons(menu)
    column(chosen)
    first = chosen[0]
    first.children = [n for n in first.children if not n.key.startswith('pin_')]
    first.set('xpos', anchor.get('xpos'))
    first.set('ypos', anchor.get('ypos'))


def popup(menu, standard):
    """The mod list opens over the loadout menu, which has to stay in view and take no input."""
    menu.set('modal', 0)
    drop(menu, 'FooterButtons')
    menu.children.append(copy.deepcopy(child(standard, 'FooterButtons')))


def boost_select(menu, grid, count):
    """The boosts in 2 columns. Titanfall 2 places these buttons from script: 224 x 112 with 6 between them, row by row."""
    drop(menu, 'MatchmakingStatus')
    child(menu, 'MenuTitle').set('labelText', '#MENU_BURNCARD_MENU')
    rows = (count + 1) // 2
    chosen = []
    for index in range(count):
        row, column = divmod(index, 2)
        button = child(grid, f'GridButton{row}x{column}')
        button.key = f'Button{index}'
        near = {'navLeft': row * 2 + 1 - column, 'navRight': row * 2 + 1 - column, 'navUp': (row - 1) % rows * 2 + column, 'navDown': (row + 1) % rows * 2 + column}
        for key, value in dict(xpos=column * 230, ypos=row * 118, wide=224, tall=112, visible=1).items():
            button.set(key, value)
        for key, value in near.items():
            button.set(key, f'Button{min(value, count - 1)}')
        chosen.append(button)
    grid.children = chosen


def input_only_on_buttons(nodes):
    """Season 3 lets every control catch the mouse unless its layout says no."""
    for node in descendants(nodes):
        kind = node.get('ControlName')
        if kind in ('RuiPanel', 'Label', 'ImagePanel', 'RuiButton'):
            node.set('MouseInputEnabled', int(kind == 'RuiButton'))
            node.set('KeyboardInputEnabled', int(kind == 'RuiButton'))


def build_layouts(game, pilots, boosts=0):
    layouts = read_layouts(game)
    menu = {n: nodes[0].children[0] for n, nodes in layouts.items()}
    standard = menu['abilityselect.menu']
    left_footer(layouts['footer_buttons.res'])
    popup(menu['modselect.menu'], standard)
    overview(menu['pilotloadouts.menu'])
    category_select(menu['categoryselect.menu'], standard)
    weapon_statistics(menu['categoryselect.menu'], 650)
    wide = wide_select(standard)
    weapon_statistics(wide, 392)
    layouts['weaponselect.menu'] = [Entry(FOLDER + 'weaponselect.menu', children=[wide])]
    layouts['pilotselect.menu'] = [Entry(FOLDER + 'pilotselect.menu', children=[pilot_select(standard, pilots)])]
    layouts['camoselect.menu'] = camo_grid(standard)
    boost_select(menu['burn_cards.menu'], layouts['burn_card_selection_grid.res'][0], boosts)
    layouts.pop('button_locked_tooltip.res', None)
    # The guns of a category open in the wide menu, so these are only there because the layout names them.
    weapons = [n for n in menu['categoryselect.menu'].children if n.key.startswith('WeaponButton')]
    for name, nodes in layouts.items():
        for node in descendants(nodes):
            if (node.value or '').startswith('#') and node.key.casefold() == 'labeltext':
                node.value = game.words(node.value)
        input_only_on_buttons(nodes)
        if name.endswith('.menu'):
            # Season 3 opens the menus from script. A layout that starts in view stays above the others.
            nodes[0].children[0].set('visible', 0)
    for button in weapons:
        button.set('MouseInputEnabled', 0)
        button.set('KeyboardInputEnabled', 0)
    # A text field gets the input of its own style in Season 3, and sits above the pictures.
    name_box = child(layouts['pilotloadout.res'][0], 'RenameEditBox')
    for key, value in (('style', 'TextEntry'), ('font', 'DefaultBoldFont'), ('fontHeight', 53), ('textAlignment', 'west'), ('zpos', 15),
                       ('MouseInputEnabled', 1), ('KeyboardInputEnabled', 1)):
        name_box.set(key, value)
    return layouts


def used(layouts):
    """The widgets that the layouts name."""
    nodes = descendants([n for nodes in layouts.values() for n in nodes])
    return sorted({n.value for n in nodes if n.key.casefold() == 'rui' and n.value})


def write_layouts(layouts, folder, routes):
    """routes: {source widget: route in the game}."""
    for name, nodes in layouts.items():
        for node in descendants(nodes):
            if node.key.casefold() == 'rui' and node.value:
                node.value = routes[node.value]
        path = folder / FOLDER / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(render(nodes) + '\n', encoding='utf-8', newline='\n')
