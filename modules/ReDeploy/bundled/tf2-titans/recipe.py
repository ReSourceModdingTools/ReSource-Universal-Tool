"""Every Titan that the settings files of Titanfall 2 describe: bodies, first person arms, cockpits and gibs, in 1 pak.

Each Titan with recolor rules has their looks as extra skins, on every one of its models.
"""

import json
import sys

import rut_paths

for folder in ('modules/RePort/porting', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / folder))

import model_looks  # noqa: E402
import titans  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilots import character_models  # noqa: E402
from weapons.sequence_effects import SequenceEffects  # noqa: E402
from weapons import assets  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/ResourceTitans'
PACK = 'tf2_titans'
LOOKS = 'modules/RePort/porting/recolor_rules'
MENU = 'scripts/vscripts/sh_resource_titan_looks.gnut'


def _list(rows):
    return ', '.join(rows)


def write_menu(path, looks, routes):
    """The Titans with looks, their models and the names of the looks, for the developer menu."""
    looks = sorted(looks, key=lambda r: r['label'])
    lists = {
        'labels': _list(f'"{r["label"]}"' for r in looks),
        'models': _list(f'[ {_list(f"""$"{routes[m]}\"""" for m in r["models"])} ]' for r in looks),
        'looks': _list(f'[ {_list(f"""\"{v["skin"]}\"""" for v in r["variants"].values())} ]' for r in looks),
    }
    text = path.read_text(encoding='utf-8')
    for name, value in lists.items():
        text = text.replace(f'@{name}@', value)
    path.write_text(text, encoding='utf-8', newline='\n')


def build(job):
    ((source_id, root),) = job.sources.items()
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    files = SourceFiles(tools, source, job.work / 'settings')
    roster = titans.roster(files.names, files.text)
    models = titans.models(roster)
    # Some settings still name models that the game was shipped without.
    present = [name for name, found in zip(models, source.named_models(models)) if found]
    if absent := sorted(models.keys() - set(present)):
        job.report(f'{source.data["label"]} itself does not have ' + ', '.join(absent))
    characters = [name for name in present if titans.is_character(models[name])]
    if not characters:
        raise ValueError(f'{source.data["label"]} has no Titans')
    job.report(f'{len(roster)} Titan types use {len(present)} models')
    looks = [json.loads(p.read_text(encoding='utf-8')) for p in sorted((rut_paths.ROOT / LOOKS).glob('titan_*.json'))]
    started = SequenceEffects(present, files, name=PACK, work=job.work / 'effects', tools=tools, source=source,
                              profile=profile, game=job.game, report=job.report)
    pak, routes = character_models.port(characters, PACK, props=[n for n in present if n not in characters], tools=tools, source=source,
                                   profile=profile, game=job.game, work=job.work / 'models', report=job.report,
                                   change=lambda manifests: model_looks.add_looks(started.link(manifests), looks, report=job.report,
                                                                               together=[titans.models([t]) for t in roster]))
    effect_paks = started.paks(routes)
    for platform in profile['port']['platforms']:
        tf2port.stage_paks([pak, *(effect_paks if platform == assets.CLIENT else ())], job.output / FOLDER, platform, game=job.game, report=job.report)
    write_menu(job.output / FOLDER / MENU, looks, routes)
