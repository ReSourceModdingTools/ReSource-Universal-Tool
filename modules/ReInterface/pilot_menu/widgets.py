"""The widgets and images of the menu, converted from the user's own Titanfall 2 install."""

import re
import struct

from pilots import config_edits
import rui_text_images
import rui_universal_port as rui
import universal_mod_files as mod_files

from . import layouts
from .catalog import images

NAME = 'resource_tf2_loadout'
TEXTS = 'resource/localization'
# The footer sizes itself from the screen, which Season 3 hands over as an argument.
OPTIONS = {'footer_button': dict(target_arguments={'actualRes': (6, struct.pack('<2f', 1920, 1080))})}


def convert(game, catalog, menus, target, work):
    """(paks and programs in their load order, {source widget: route}, {source image: image}, images that no package has)"""
    named = layouts.used(menus)
    paks = target / 'paks/Win64'
    report = rui.convert_universal(
        game.package('ui'), work / 'widgets', assets=[n.split('/')[-1].removesuffix('.rpak') for n in named], name=NAME,
        callback=game.package('ui', '.dll'), resources=[game.package('common'), game.package('ui_mp')],
        targets=[paks / 'ui.rpak', paks / 'ui_mp.rpak'], target_resources=[paks / 'common.rpak', paks / 'common_mp.rpak'],
        additional_images=sorted({*images(catalog), 'rui/borders/menu_border_button'}), layout_options=OPTIONS,
        text_names=rui_text_images.installed(target),
    )
    routes = {f'ui/{row["source_name"]}.rpak': row['route'] + '.rpak' for row in report['widgets']}
    out = work / 'widgets/paks/Win64'
    made = [out / name for name in report['load_order']]
    return made, sorted(out.glob('*.dll')), routes, report['image_aliases'], report['missing_images']


def texts(game, target, paks, folder, name):
    """Writes the text of every #KEY that the widgets show and Season 3 lacks, in each language of Titanfall 2."""
    keys = {k.decode() for pak in paks for k in re.findall(rb'(?<=\0)#(\w+)(?=\0)', pak.read_bytes())}
    for path in (target / 'platform/resource/localization').rglob('*english*.txt'):
        known = {k.casefold() for k in config_edits.translations(path.read_bytes())}
        keys = {k for k in keys if k.casefold() not in known}
    made = False
    for language, words in game.languages().items():
        if rows := {k: words[k.casefold()] for k in sorted(keys) if k.casefold() in words}:
            made = True
            path = folder / f'{TEXTS}/{name}_{language}.txt'
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(mod_files.localization_bytes(mod_files.localization_text(rows, language)))
    return [f'{TEXTS}/{name}_%language%.txt'] if made else []
