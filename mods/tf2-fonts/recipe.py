"""The fonts of Titanfall 2 that Season 3 does not have, and the images its texts name. 1 mod for all, because each has 1 place in the game."""

import sys

import rut_paths

for folder in ('app/scripts', 'modules/ReDeploy/scripts', 'modules/ReInterface/rui', 'modules/ReInterface'):
    if (path := str(rut_paths.ROOT / folder)) not in sys.path:
        sys.path.append(path)

import package_listings  # noqa: E402
import rui_fonts  # noqa: E402
import rui_text_images  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilot_menu.game import Game  # noqa: E402

NAME = 'resource_titanfall_fonts'


def build(job):
    (source_id, root), = job.sources.items()
    tools = tf2port.Tools()
    game = Game(tools, tf2port.Source(tools, tf2port.load_profile(), source_id, root), job.work / 'game')
    job.report('Converting the fonts of Titanfall 2')
    targets = package_listings.opened(job.game / 'paks/Win64', 'ui*.rpak')
    pak = rui_fonts.build_fonts(tools, game.package('ui'), targets, job.work / 'fonts', NAME)
    if pak is None:
        raise ValueError('This Season 3 already has every font of Titanfall 2')
    paks = job.game / 'paks/Win64'
    images = rui_text_images.build(
        game.package('ui'), game.package('ui', '.dll'), [game.package(p) for p in ('common', 'common_mp', 'ui_mp')],
        sorted({*targets, *package_listings.opened(paks, 'common*.rpak')}), job.work / 'text_images', 'resource_titanfall_text',
    )
    tf2port.stage_paks([pak, *images], job.output / 'mods/ResourceTitanfallFonts', 'Win64')
