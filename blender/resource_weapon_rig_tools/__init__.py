# SPDX-License-Identifier: GPL-3.0-or-later
"""ReSource Animation Tools: character setup, weapon setup, parent switching, FK/IK snapping and export to
the game in 1 tab.

The folder keeps the name resource_weapon_rig_tools because ReSource Universal Tool looks it up
by that name and calls auto_merge() when it sends a weapon to Blender.
"""
bl_info = {
    "name": "ReSource Animation Tools",
    "author": "ReSource workflow tools, FK/IK snapping by Henry Jiang",
    "version": (2, 5, 0), "blender": (5, 0, 0),
    "location": "3D View > Sidebar > ReSource", "category": "Rigging",
    "description": "Set up characters and weapons, switch parents, snap FK/IK and export to the game from 1 tab",
}

import importlib

from . import weapon, pose, characters, parent_switch, fkik, game_rigs, game_materials, rig_export, game_export, smd_fix, bone_test, ui

MODULES = (weapon, pose, characters, parent_switch, fkik, rig_export, game_export, smd_fix, bone_test, ui)
# Blender reloads only this file when the add-on changes on disk.
for _module in (game_rigs, game_materials, *MODULES):
    importlib.reload(_module)

auto_merge = weapon.auto_merge


def register():
    for module in MODULES:
        module.register()


def unregister():
    for module in reversed(MODULES):
        module.unregister()
