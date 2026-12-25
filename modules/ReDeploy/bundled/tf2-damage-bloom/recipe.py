"""The bloom of a hurt Titanfall 2 pilot: its materials and HUD elements, and our changes to the health script of the user's game.

Season 3 still has the shader of these materials and still reads HUD materials as loose files, so they are delivered as they are.
"""

from pathlib import Path
import re
import shutil
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ReSourceDamageBloom'
LAYOUT = 'resource/ui/hudscripted_mp.res'
ELEMENTS = ('damageOverlayRedBloom', 'damageOverlayOrangeBloom')


def element(text, name):
    """The entry of 1 HUD element, from its name to its closing bracket."""
    found = re.search(rf'^[ \t]*{re.escape(name)}[ \t]*\n[ \t]*\{{[^{{}}]*\}}', text, re.MULTILINE | re.IGNORECASE)
    if not found:
        raise ValueError(f'The HUD of this Titanfall 2 has no {name}')
    return found[0]


def with_elements(layout, entries):
    """The HUD layout with the entries before its last bracket. Entries it already has stay as they are."""
    newline = '\r\n' if '\r\n' in layout else '\n'
    names = {line.strip().casefold() for line in layout.splitlines()}
    new = [entry for name, entry in entries.items() if name.casefold() not in names]
    end = layout.rindex('}')
    return layout[:end].rstrip() + ''.join(newline * 2 + entry.replace('\n', newline) for entry in new) + newline + layout[end:]


def build(job):
    (source_id, root), = job.sources.items()
    tools, folder = tf2port.Tools(), job.output / FOLDER
    source = tf2port.Source(tools, tf2port.load_profile(), source_id, root)
    archives = sorted(source.root.glob(source.data['model_archives']))

    def listed(match):
        return {row['name'].replace('\\', '/').casefold(): row for row in tools.list(archives, '--match', match)}

    def take(rows):
        files = source.files([(row['package'], row['name']) for row in rows.values()])
        return {name: path for name, (path, _) in zip(rows, files)}

    layouts = listed(LAYOUT)
    if LAYOUT not in layouts:
        raise ValueError(f'This Titanfall 2 has no {LAYOUT}')
    theirs = take({LAYOUT: layouts[LAYOUT]})[LAYOUT].read_text(encoding='utf-8', errors='surrogateescape')
    entries = {name: element(theirs, name) for name in ELEMENTS}

    images = [re.search(r'^\s*image\s+"?([^"\s]+)', entry, re.MULTILINE)[1].replace('\\', '/').casefold() for entry in entries.values()]
    rows = listed(str(Path(images[0]).parent).replace('\\', '/'))
    wanted = [f'materials/{image}.vmt' for image in images]
    wanted += sorted({d.replace('\\', '/').casefold() for name in wanted if name in rows for d in rows[name]['dependencies']})
    if missing := [name for name in wanted if name not in rows]:
        raise ValueError(f'This Titanfall 2 has no {", ".join(missing)}')
    for name, path in take({name: rows[name] for name in wanted}).items():
        target = folder / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)

    ours = (Path(job.game) / 'platform' / LAYOUT).read_bytes().decode('utf-8', 'surrogateescape')
    target = folder / 'overrides' / LAYOUT
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(with_elements(ours, entries).encode('utf-8', 'surrogateescape'))
    npc_mods.edit_scripts(job.game, folder, HERE / 'edits/scripts.json')
