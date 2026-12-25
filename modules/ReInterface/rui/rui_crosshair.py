"""Give a Season 3 weapon config the crosshair of a Titanfall 2 weapon.

port_crosshair() works on the text of any config, so each mod does it to its own weapon files: the RUI_CrosshairData
block, the settings with 'crosshair' in their name and the same settings of the weapon's mods.
"""

from weapon_config import parse_weapon_config, rewrite_weapon_config

BLOCK = 'rui_crosshairdata'


def config_routes(widgets, images=None):
    """Routes for weapon configs, which name widgets with and without '.rpak'. widgets is {'ui/<name>.rpak': new route}."""
    routes = {**widgets, **(images or {})}
    routes.update({old.removesuffix('.rpak'): new.removesuffix('.rpak') for old, new in widgets.items()})
    return routes


def _chain(text, base):
    """The text and every #base file below it, nearest first."""
    texts, names = [text], set()
    for each in texts:
        for node in parse_weapon_config(each).nodes:
            if node.key.value.casefold() == '#base' and node.value.value.casefold() not in names:
                names.add(node.value.value.casefold())
                texts.append(base(node.value.value))
    return texts


def _crosshair_values(nodes):
    return {n.key.value: n.value.value for n in nodes if n.value and 'crosshair' in n.key.value.casefold()}


def crosshair(source, routes, base=None):
    """(block text or None, settings, {mod: settings}) of a Titanfall 2 config. base(name) reads a #base file."""
    block, settings, mods = None, {}, {}
    for text in _chain(source, base):
        text = rewrite_weapon_config(text, routes=routes)
        children = parse_weapon_config(text).weapon.children
        for name, value in _crosshair_values(children).items():
            if value != '<KEEP_DEFAULT>':
                settings.setdefault(name, value)
        for node in children:
            key = node.key.value.casefold()
            if key == BLOCK and block is None:
                block = text[node.key.start : node.close + 1]
            elif key == 'mods':
                for mod in node.children:
                    for name, value in _crosshair_values(mod.children).items():
                        mods.setdefault(mod.key.value, {}).setdefault(name, value)
    return block, settings, mods


def port_crosshair(text, source, routes, base=None):
    """text with the crosshair of source, or None when source has no crosshair of its own."""
    block, settings, mods = crosshair(source, routes, base)
    if block is None:
        return None
    newline = '\r\n' if '\r\n' in text else '\n'
    block = block.replace('\r\n', '\n').replace('\n', newline)
    weapon = parse_weapon_config(text).weapon
    old = [n for n in weapon.children if n.key.value.casefold() == BLOCK]
    for node in reversed(old):
        text = text[: node.key.start] + block + text[node.close + 1 :]
    if not old:
        text = text[: weapon.close] + newline + '    ' + block + newline + text[weapon.close :]
    return rewrite_weapon_config(text, settings=settings, mods=mods)
