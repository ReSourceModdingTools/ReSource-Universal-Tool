"""The widgets and images of the menu, converted from the user's own Titanfall 2 install."""

import struct

import rui_universal_port as rui

from . import layouts
from .catalog import images

NAME = 'resource_tf2_loadout'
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
    )
    routes = {f'ui/{row["source_name"]}.rpak': row['route'] + '.rpak' for row in report['widgets']}
    out = work / 'widgets/paks/Win64'
    made = [out / name for name in report['load_order']]
    return made, sorted(out.glob('*.dll')), routes, report['image_aliases'], report['missing_images']
