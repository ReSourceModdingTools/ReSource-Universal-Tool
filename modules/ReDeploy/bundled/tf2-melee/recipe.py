"""The Data Knife and the kunai as weapons to hold.

Season 3 has both with attack clips only. Their skeletons are the one of the knife that Season 3 holds, so a copy of each
model gets the animation rig of that knife: its clips to draw, hold, run with and put away.
"""

import json
import os
from pathlib import Path, PurePosixPath
import struct
import subprocess
import sys

import rut_paths

for part in ('modules/ReBuild/ai_authoring', 'app/scripts'):
    if str(rut_paths.ROOT / part) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / part))

import npc_mods  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ReSourceTF2Melee'
PACK = 'resource_tf2_melee'
NAME, NAME_FIELD, LENGTH = 0x0C, (0x10, 64), 0x50  # Season 3 studio header (version 54)
BONES, BONE_BYTES = 0xA0, 184


def bones(studio):
    """[(name, parent name, rest position and rotation)] of a Season 3 model"""
    count, first = struct.unpack_from('<2i', studio, BONES)
    rows = []
    for at in range(first, first + count * BONE_BYTES, BONE_BYTES):
        name, parent = struct.unpack_from('<2i', studio, at)
        text = studio[at + name:studio.index(0, at + name)].decode()
        rows.append((text, rows[parent][0] if parent >= 0 else None, struct.unpack_from('<7f', studio, at + 32)))
    return rows


def fits(studio, other, slack=0.01):
    """The bones both models have, below the same parent, but in another place: empty when the clips of other fit."""
    have = {name: (parent, rest) for name, parent, rest in bones(other)}
    skeleton = [row for row in bones(studio) if row[0] in have and row[0].startswith(('jx_', 'ja_', 'def_l_', 'def_r_', 'weapon'))]
    return [name for name, _, rest in skeleton if max(abs(a - b) for a, b in zip(rest, have[name][1])) > slack]


def named(studio, name):
    """The model under another name."""
    studio = bytearray(studio)
    if studio[:8] != b'IDST\x36\0\0\0' or struct.unpack_from('<I', studio, LENGTH)[0] != len(studio):
        raise ValueError('Not a finished Season 3 model')
    at, size = NAME_FIELD
    studio[at:at + size] = name.encode()[:size - 1].ljust(size, b'\0')
    struct.pack_into('<I', studio, NAME, len(studio))
    studio += name.encode() + b'\0'
    studio += b'\0' * (-len(studio) % 4)
    struct.pack_into('<I', studio, LENGTH, len(studio))
    return bytes(studio)


def pack(manifest, target):
    """Run RePackage on 1 manifest. Returns the pak."""
    folder = rut_paths.ROOT / 'modules/RePackage/repackage/bin'
    tool = folder / 'RePackage.Port.dll'
    command = [rut_paths.ROOT / 'build/dotnet/dotnet.exe', tool] if tool.exists() else [folder / 'RePackage.exe']
    done = subprocess.run([str(part) for part in (*command, manifest)], capture_output=True, text=True, errors='replace',
                          creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    if done.returncode or not target.is_file():
        raise ValueError((done.stderr + done.stdout)[-4000:] or 'The knife models could not be packed.')
    return target


def held_models(job, folder):
    """Make the held copies from the models of the user's game."""
    plan = json.loads((HERE / 'models.json').read_text(encoding='utf-8'))
    tools, paks = tf2port.Tools(), Path(job.game) / 'paks/Win64'
    rig_model = plan['rig'].replace('animrig/', 'mdl/').replace('.rrig', '.rmdl')
    wanted, found = [rig_model, *plan['models'].values()], {}
    for package in sorted(paks.glob('common*.rpak')):
        names = {row['name'].replace('\\', '/').casefold(): row['name'] for row in tools.listed([str(package)]) if row['type'] == 'mdl_'}
        here = [name for name in wanted if name not in found and name.casefold() in names]
        if here:
            paths = tools.extract_all(package, [names[name.casefold()] for name in here], job.work / 'source' / package.stem)
            found.update(zip(here, map(Path, paths)))
    if missing := [name for name in wanted if name not in found]:
        raise ValueError(f'This Season 3 has no {", ".join(missing)}')

    owner, assets, entries = found[rig_model].read_bytes(), job.work / 'assets', []
    for name, source in plan['models'].items():
        studio = found[source].read_bytes()
        if moved := fits(studio, owner):
            raise ValueError(f'The clips of {rig_model} do not fit {source}: {", ".join(moved[:5])}')
        target = assets / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(named(studio, name))
        os.link(found[source].with_suffix('.vg'), target.with_suffix('.vg'))
        entries.append({'_type': 'mdl_', '_path': str(PurePosixPath(name)), '$animrigs': [plan['rig']]})
    manifest = job.work / 'models.json'
    manifest.write_text(json.dumps(dict(name=PACK, version=8, keepDevOnly=True, assetsDir=str(assets), outputDir=str(job.work / 'paks'),
                                        streamFileMandatory=f'paks/Win64/{PACK}.starpak', files=entries)), encoding='utf-8')
    (job.work / 'paks').mkdir(exist_ok=True)
    pak = pack(manifest, job.work / 'paks' / f'{PACK}.rpak')
    for platform in tf2port.load_profile()['port']['platforms']:
        tf2port.stage_paks([pak], folder, platform)


def build(job):
    folder = job.output / FOLDER
    npc_mods.edit_scripts(job.game, folder, HERE / 'edits/scripts.json')
    held_models(job, folder)
