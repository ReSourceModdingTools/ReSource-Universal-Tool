"""Titanfall 1 people as Season 3 soldiers: their own bodies and clips with the animation set of the Titanfall 2 Grunts."""

import json
from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/TF1Characters'
PACK = 'tf1_human_npcs'


def bodies(job, names, plan):
    """The bodies with their looks and animations, in a folder of this job."""
    rut_paths.bootstrap()
    from source_set import SourceSet
    import texture_recolor
    import universal_tf2port as tf2port

    root, work = Path(job.sources['tf1']), Path(job.work)
    made = SourceSet(root, work / 'set')
    made.add_models(names)
    for rules in plan['looks']:
        looks = work / 'looks' / rules
        texture_recolor.recolor(root, Path(texture_recolor.__file__).with_name('recolor_rules') / rules, None, looks)
        made.lay_over(looks)
    other = tf2port.Source(tf2port.Tools(), tf2port.load_profile(), 'tf2', job.sources['tf2'])
    for name in names:
        made.animate_like(name, plan['counterpart'], other, plan['clips_below'])
    for name in made.add_materials():
        job.report(f'No material file for {name}')
    made.add_files(path.relative_to(root).as_posix() for path in sorted((root / 'scripts').glob('surfaceproperties*')))
    return made.folder


def build(job):
    folder = job.output / FOLDER
    plan = json.loads((HERE / 'edits/models.json').read_text(encoding='utf-8'))
    npc_mods.add_types(job.game, folder)
    names = [*npc_mods.marked_models(folder), *plan['extra']]
    npc_mods.port(job, folder, PACK, plan['extra'], source=('tf1', bodies(job, names, plan)))
    npc_mods.sounds(job, folder, PACK, needs=['tf2_human_npcs_audio'], root=job.sources['tf2'])
