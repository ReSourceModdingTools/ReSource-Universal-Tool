"""The screens of a weapon: the widgets its file names, and the panels of the viewmodel they are drawn on.

The game skips a widget that is not loaded and a panel the viewmodel lacks without a word, so the screen stays blank.
"""

from weapons.attachments import settings


def check(tree, made, source, widgets):
    """What leaves a screen blank. tree: the settings of the weapon. made, source: the panels of the ported and of the source
    viewmodel. widgets: {ui/<name>} that will be loaded. Where the source game has no panel either, it shows nothing there too."""
    lost = {n.casefold() for n in source} - {n.casefold() for n in made}
    out = []
    for key, value in settings(tree):
        leaf, name = key.rpartition('/')[2].casefold(), value.casefold().replace('\\', '/')
        if leaf == 'mesh' and name in lost:
            out.append(f'{key} draws on {value}, which the viewmodel does not have')
        elif leaf == 'ui' and name and name.removesuffix('.rpak') not in widgets:
            out.append(f'{key} shows {value}, which no package has')
    return sorted(set(out))
