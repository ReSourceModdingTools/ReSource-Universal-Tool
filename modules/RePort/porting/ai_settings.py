"""Settings of an NPC (scripts/aisettings) for the target engine.

The files of Titanfall 2 and those of Season 3 that came from them name some settings as Titanfall 2 reads them. The engine of Season 3
looks for other names, finds nothing and uses its default: without the lock type every NPC counts as "small", and a weapon that locks
on "large" targets finds none. The names the engine reads are in foundation/profiles/ai/schema.json.
"""

import re

RENAMED = {'SmartAmmoLockType': 'eSmartAmmoLockType'}


def engine_names(text):
    """The text with each renamed setting under the name the engine reads too. The old name stays, for scripts and the source game."""
    for old, new in RENAMED.items():
        if re.search(rf'(?im)^[ \t]*"?{new}\b', text):
            continue
        text = re.sub(rf'(?im)^([ \t]*"?){old}("?[ \t][^\r\n]*)(\r?\n|\Z)',
                      lambda m: f'{m[0] if m[3] else m[0] + chr(10)}{m[1]}{new}{m[2]}{m[3]}', text)
    return text


def overrides(folder, decode):
    """{file name: (text, encoding)} of the settings files in a folder of the target game that need a name added."""
    out = {}
    for path in sorted(folder.glob('*.txt')):
        text, encoding = decode(path.read_bytes())
        if (new := engine_names(text)) != text:
            out[path.name] = new, encoding
    return out
