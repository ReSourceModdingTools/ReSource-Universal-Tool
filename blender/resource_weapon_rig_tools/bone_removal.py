# SPDX-License-Identifier: GPL-3.0-or-later
"""Takes bones out of an animation and its rig without changing how the other bones move.

A bone is stored relative to its parent. The bones below a removed one get the closest remaining bone above it
as their parent, and the removed bone's own movement is added to theirs.
"""
import re

from .rig_export import ExportError, some

HELP = ('Bones to take out of the animation if it has them, on every frame. Separate several with commas. '
        'The other bones keep their movement')


def names(text):
    """The bone names in a text box, separated by commas."""
    return list(dict.fromkeys(name for part in re.split(r'[,;\n]', text) if (name := part.strip().strip('"'))))


def toggled(text, name):
    kept = [other for other in names(text) if other.lower() != name.lower()]
    return ', '.join(kept if len(kept) < len(names(text)) else [*kept, name])


def without(parents, gone):
    """{bone that stays: (its new parent or -1, the removed bones between them from the top down)}."""
    result = {}
    for bone, parent in parents.items():
        if bone not in gone:
            between = []
            while parent in gone:
                if parent in between:
                    raise ExportError('The bones follow each other in a circle')
                between.insert(0, parent)
                parent = parents[parent]
            result[bone] = parent, between
    if not result:
        raise ExportError('Every bone would be removed')
    return result


def missing(wanted, titles):
    """A line for the result box about names that are not there."""
    known = {title.lower() for title in titles}
    lost = [name for name in wanted if name.lower() not in known]
    return [f'Not in the animation, nothing to remove: {some(lost)}'] if lost else []


def from_rig(prepared, text):
    """The rig without these bones, and lines for the result box."""
    wanted, bones = names(text), prepared.bones
    lines = missing(wanted, [bone.name for bone in bones])
    gone = {at for at, bone in enumerate(bones) if bone.name.lower() in {name.lower() for name in wanted}}
    if not gone:
        return prepared, lines
    kept = without({at: bone.parent for at, bone in enumerate(bones)}, gone)
    number, made = {at: new for new, at in enumerate(kept)}, []
    for at, (parent, between) in kept.items():
        local = bones[at].local
        for above in reversed(between):
            local = bones[above].local @ local
        made.append(bones[at]._replace(parent=number.get(parent, -1), local=local))
    # A mesh that a removed bone moved follows the closest remaining bone above it.
    heirs = {}
    for at in gone:
        above = bones[at].parent
        while above in gone:
            above = bones[above].parent
        heirs[bones[at].name.lower()] = bones[above].name.lower() if above >= 0 else made[0].name.lower()
    own = {bone.name: made[bone.parent].name if bone.parent >= 0 else '' for bone in made if bone.name in prepared.own}
    titles = [bones[at].name for at in sorted(gone)]
    lines.insert(0, f'Removed from the animation: {some(titles)}')
    original = prepared.original
    if original[0] and {title.lower() for title in titles} & {bone.name.lower() for bone in original[1].bones}:
        # The rest of Respawn's rig refers to its bones by number, so it can't be added to fewer bones.
        if not prepared.own:
            lines.append("These are Respawn's bones, so the animation only plays on the exported rig, not on Respawn's models")
        if original[1].chains or original[1].parameters:
            lines.append("Respawn's IK chains and pose parameters are not in this rig")
        original = None, None
    return prepared._replace(bones=made, own=own, original=original, heirs=heirs,
                             moved=[name for name in prepared.moved if name.lower() not in heirs]), lines
