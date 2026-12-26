"""Every Titan that the settings files of Titanfall 2 describe: bodies, first person arms, cockpits and gibs, in 1 pak."""

import sys

import rut_paths

for folder in ('modules/RePort/porting', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / folder))

import titans  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilots import character_models  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/ResourceTitans'
PACK = 'tf2_titans'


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
    pak, _ = character_models.port(characters, PACK, props=[n for n in present if n not in characters], tools=tools, source=source,
                                   profile=profile, game=job.game, work=job.work / 'models', report=job.report)
    for platform in profile['port']['platforms']:
        tf2port.stage_paks([pak], job.output / FOLDER, platform, game=job.game, report=job.report)
