"""Makes the text widgets for the labels of ported VGUI screens.

The game draws the text of a label as a RUI over the finished screen, which has no place while a screen in the 3D world is
painted: a visible label there ends the game. So the labels of such a screen stay hidden and only give the place, and a script
draws their text with these widgets: copies of the game's own label widget, 1 for each look (font, glow, outline, shadow, vertical
place). The rest (text, height, color, alignment, line width) is an argument of the widget. Its argument blend is the width of the
characters here: VGUI text is stretched with its screen, and RUI text keeps its shape on any surface.
"""

import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

for folder in ('modules/ReInterface/rui', 'app/scripts'):
    if (place := str(rut_paths.ROOT / folder)) not in sys.path:
        sys.path.append(place)

import rut_job_log  # noqa: E402
import rui_universal_port as rui  # noqa: E402
from rui_copies import write_copies  # noqa: E402

WIDGET = 'drawtext_vgui_simple'
CANVAS_HEIGHT = 1080  # of that widget
# Places in the values of the widget: 0.0, 1.0, a value that only the outline uses, and 1 for the size of the glow or outline. The program places
# the text before the adapter writes its fixed values, so the vertical place is a default, and what only the drawing reads is fixed.
ZERO, ONE, PLACE, SIZE = 0, 4, 8, 84
COLOR, STRETCH, FACE, ALIGN = 16, 32, 36, 52
# Words of a text style (struct TextFormat of the RUI preview has the same list) and of the only transform.
OUTLINE_ALPHA, BLEND, SHADOW_OPACITY, SHADOW_X, SHADOW_Y, SHADOW_BLUR, TEXT_WIDTH, OUTLINE = 12, 17, 23, 24, 25, 26, 28, 29
PIVOT_X, PIVOT_Y = 3, 4
VERTICAL = {'top': 0.0, 'center': 0.5, 'bottom': 1.0}


def restyle(project, look):
    """Change the extracted project of the label widget to a look. Gives its vertical place and the values the callback must keep.
    native: the engine itself draws its VGUI text with the widget, so place and stretch stay those of the game's own."""
    words, = project['layout']['style_words']
    words[OUTLINE_ALPHA] = COLOR + 12
    if not look.get('native'):
        words[BLEND], words[TEXT_WIDTH] = ONE, STRETCH
    glow, outline, size = look.get('glow'), look.get('outline'), 0.0
    words[OUTLINE] = {0: ZERO, 1: ONE}.get(outline or 0, SIZE)
    if words[OUTLINE] == SIZE:
        size = float(outline)
        if glow:
            raise ValueError(f'The label widget has room for 1 size, and this font has a glow and an outline of {size:g}')
    # A shadow is black in both systems. "shadowglow" is the text blurred with 0.683 times that size, 2 times as strong, and ends at
    # that size. The shadow of a RUI falls from half at the edge of the text to nothing at half its blur, which is the same curve.
    if glow:
        size = 2.0 * glow
        words[SHADOW_OPACITY], words[SHADOW_BLUR] = ONE, SIZE
    elif look.get('shadow'):
        words[SHADOW_OPACITY] = words[SHADOW_X] = words[SHADOW_Y] = ONE
    if look.get('native'):
        return None, {SIZE: size}
    row, = project['transform_records']
    operands = list(row['words'])
    operands[PIVOT_X], operands[PIVOT_Y] = ALIGN, PLACE
    project['transform_edits'] = {str(row['offset']): operands}
    return VERTICAL[look.get('vertical', 'top')], {SIZE: size}


@rut_job_log.tracked('widgets', name=4)
def build_text_widgets(looks, target, work, paks, name):
    """Write <name>_widgets.rpak and .dll into the folder paks. looks: {name of the widget: look}, a look has the face (place in the
    font table) and glow, outline, shadow and vertical. target: the ui package of the game. Gives {name of the widget: its route}."""
    (_, made), = rui.retail_projects(Path(target), [WIDGET], Path(work) / 'projects', rut_paths.HOST)
    source = Path(made['project'])
    copies = []
    for title, look in looks.items():
        project = json.loads(source.read_text(encoding='utf-8'))
        place, fixed = restyle(project, look)
        defaults = bytearray((source.parent / 'defaults.bin').read_bytes())
        if place is not None:  # else the engine gives the place and the font
            struct.pack_into('<f', defaults, PLACE, place)
            struct.pack_into('<I', defaults, FACE, look['face'])
        project['section_edits'] = {'defaults': defaults.hex()}
        copies.append((title, source, project, fixed))
    return write_copies(copies, target, work, paks, name)
