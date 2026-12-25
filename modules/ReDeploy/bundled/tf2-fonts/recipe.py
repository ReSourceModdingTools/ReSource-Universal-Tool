"""The fonts of Titanfall 2 that Season 3 does not have. 1 package for every mod, because the game has 1 place per font."""

import sys

import rut_paths

for folder in ('app/scripts', 'modules/ReDeploy/scripts', 'modules/ReInterface/rui', 'modules/ReInterface'):
    if (path := str(rut_paths.ROOT / folder)) not in sys.path:
        sys.path.append(path)

import rui_fonts  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilot_menu.game import Game  # noqa: E402

NAME = 'resource_titanfall_fonts'


def build(job):
    (source_id, root), = job.sources.items()
    tools = tf2port.Tools()
    game = Game(tools, tf2port.Source(tools, tf2port.load_profile(), source_id, root), job.work / 'game')
    job.report('Converting the fonts of Titanfall 2')
    targets = sorted((job.game / 'paks/Win64').glob('ui*.rpak'))
    pak = rui_fonts.build_fonts(tools, game.package('ui'), targets, job.work / 'fonts', NAME)
    if pak is None:
        raise ValueError('This Season 3 already has every font of Titanfall 2')
    tf2port.stage_paks([pak], job.output / 'mods/ResourceTitanfallFonts', 'Win64')
