"""Titanfall 2 anti pilot turret: model, NPC type, its gun and the weapon that places it."""

import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

FOLDER = 'mods/TurretSmoke'
PACK = 'tf2_turrets'
LOOKS = ('sentry_turret_tf2', 'heavy_turret_tf2')


def build(job):
    folder = job.output / FOLDER
    npc_mods.add_types(job.game, folder)
    npc_mods.route_settings(job.game, folder, npc_mods.port(job, folder, PACK, looks=LOOKS))
    npc_mods.sounds(job, folder, PACK)
