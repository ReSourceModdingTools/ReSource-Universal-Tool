# SPDX-License-Identifier: GPL-3.0-or-later
"""Changes the user made on the current frame and has not keyed yet.

Going to another frame, also for a moment, makes Blender take every animated value from its curve again. Whatever
visits other frames has to put these changes back, or the user's pose is gone before a key can be inserted.
"""
from bpy_extras import anim_utils

CLOSE = 1e-5


def curves(block):
    """The curves that play on a data-block."""
    animation = block.animation_data
    if not animation or not animation.action or animation.action_slot is None:
        return ()
    bag = anim_utils.action_get_channelbag_for_slot(animation.action, animation.action_slot)
    return bag.fcurves if bag else ()


def animated_blocks(scene):
    seen = set()
    for ob in scene.objects:
        for block in (ob, ob.data, getattr(ob.data, 'shape_keys', None)):
            if block is not None and block not in seen and getattr(block, 'animation_data', None):
                seen.add(block)
                yield block


def read(block, path, index):
    """The value of an animated property, or None if it is gone or is not a number."""
    try:
        value = block.path_resolve(path)
        value = value if isinstance(value, (bool, int, float, str)) else value[index]
    except (ValueError, TypeError, IndexError, KeyError):
        return None
    return value if isinstance(value, (bool, int, float)) else None


def write(block, path, index, value):
    if path.endswith('"]'):         # a custom property
        start = path.rindex('["')
        owner, key = path[:start], path[start + 2:-2]
        owner = block.path_resolve(owner) if owner else block
        if isinstance(owner[key], (bool, int, float)):
            owner[key] = value
        else:
            owner[key][index] = value
        return
    owner, _, name = path.rpartition('.')
    owner = block.path_resolve(owner) if owner else block
    if isinstance(getattr(owner, name), (bool, int, float)):
        setattr(owner, name, value)
    else:
        getattr(owner, name)[index] = value


def as_shown(curve, frame, like):
    """What the curve gives a property, rounded the way Blender does for whole numbers and switches."""
    value = curve.evaluate(frame)
    if isinstance(like, bool):
        return value > 1 - CLOSE
    return int(value) if isinstance(like, int) else value


class Edits:
    def __init__(self, scene):
        self.scene, self.frame = scene, scene.frame_current
        self.subframe, self.values = scene.frame_subframe, {}
        now = self.frame + self.subframe
        for block in animated_blocks(scene):
            for curve in curves(block):
                value = None if curve.mute else read(block, curve.data_path, curve.array_index)
                if value is not None and abs(value - as_shown(curve, now, value)) > CLOSE * max(1, abs(value)):
                    self.values[block, curve.data_path, curve.array_index] = value

    def has(self, block, paths):
        return any(owner == block and path in paths for owner, path, _ in self.values)

    def drop(self, block, paths):
        """These have been keyed, or are meant to change."""
        self.values = {key: value for key, value in self.values.items() if not (key[0] == block and key[1] in paths)}

    def put_back(self):
        for (block, path, index), value in self.values.items():
            write(block, path, index, value)

    def go(self, frame, layer):
        """Shows a frame. The one the user is on gets the changes back."""
        if frame != self.frame:
            self.scene.frame_set(frame)
            return
        self.scene.frame_set(frame, subframe=self.subframe)
        if self.values:
            self.put_back()
            layer.update()
