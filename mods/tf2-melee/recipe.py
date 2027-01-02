"""The Data Knife and the kunai as weapons to hold.

Season 3 has the Data Knife, and the kunai is ported from Titanfall 2. Both have attack clips only. Their skeletons
are the one of the knife that Season 3 holds, so a copy of each model gets the animation rig of that knife: its clips
to draw, hold, run with and put away. A model whose blade points the other way from the hand is turned in its copy,
for those clips.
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
import package_listings  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ReSourceTF2Melee'
PACK = 'resource_tf2_melee'
PORTED = 'resource_tf2_melee_models'
NAME, NAME_FIELD, LENGTH = 0x0C, (0x10, 64), 0x50  # Season 3 studio header (version 54)
BONES, BONE_BYTES, LINEAR_BONES = 0xA0, 184, 0x18C
MESH_BYTES = 72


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


def points(mesh):
    """The vertices of a Season 3 model in its rest pose."""
    if mesh[:4] != b'0tVG':
        raise ValueError('Not a Season 3 mesh')
    meshes, count, vertices = (struct.unpack_from('<q', mesh, at)[0] for at in (32, 40, 64))
    rows = []
    for at in range(meshes, meshes + count * MESH_BYTES, MESH_BYTES):
        flags, first, stride, amount = struct.unpack_from('<Q3I', mesh, at)
        for place in (vertices + first + row * stride for row in range(amount)):
            if flags & 3 == 1:
                rows.append(struct.unpack_from('<3f', mesh, place))
            else:
                word = struct.unpack_from('<Q', mesh, place)[0]
                rows.append(((word & 0x1FFFFF) / 1024 - 1024, (word >> 21 & 0x1FFFFF) / 1024 - 1024, (word >> 42) / 1024 - 2048))
    return rows


def matrix(studio, bone):
    """(offset, values) of the matrix that takes the rest pose into the space of a bone"""
    at = struct.unpack_from('<i', studio, BONES + 4)[0] + bone * BONE_BYTES + 84
    return at, struct.unpack_from('<12f', studio, at)


def reach(studio, mesh):
    """Where the weapon bone is, and how far the mesh goes from it on each axis: [(least, most)]"""
    rows = bones(studio)
    weapon = next((at for at, row in enumerate(rows) if row[0] == 'weapon_bone'), 0)
    _, m = matrix(studio, weapon)
    centre = [-sum(m[4 * row + axis] * m[4 * row + 3] for row in range(3)) for axis in range(3)]
    return centre, [(min(row) - at, max(row) - at) for row, at in zip(zip(*points(mesh)), centre)]


def turned(studio, mesh, owner, owner_mesh):
    """The model with its blade on the side where the model that the clips were made for has it.

    The bones of both are alike, so only the meshes tell. The half turn goes around the wide side of the blade, which keeps
    the side of the palm. It is made in the matrices of the bones that carry the weapon, not in the mesh.
    """
    centre, ours = reach(studio, mesh)
    _, theirs = reach(owner, owner_mesh)
    *_, wide, along = sorted(range(3), key=lambda axis: theirs[axis][1] - theirs[axis][0])
    if (sum(ours[along]) > 0) == (sum(theirs[along]) > 0):
        return studio
    studio, rows, carried = bytearray(studio), bones(studio), set()
    count, table = len(rows), struct.unpack_from('<i', studio, LINEAR_BONES)[0]
    if table and struct.unpack_from('<i', studio, table)[0] != count:
        raise ValueError('The second bone table of the model has another size')
    names = {row[0] for row in rows}
    for bone, (name, parent, _) in enumerate(rows):
        if name != 'weapon_bone' and parent not in carried and 'weapon_bone' in names:
            continue
        carried.add(name)
        at, m = matrix(studio, bone)
        m = list(m)
        for row in range(0, 12, 4):
            for axis in range(3):
                if axis != wide:
                    m[row + 3] += 2 * centre[axis] * m[row + axis]
                    m[row + axis] = -m[row + axis]
        struct.pack_into('<12f', studio, at, *m)
        if table:
            struct.pack_into('<12f', studio, table + struct.unpack_from('<i', studio, table + 24)[0] + bone * 48, *m)
    return bytes(studio)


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
    """Make the held copies from the models of the user's game and the ported ones."""
    plan = json.loads((HERE / 'models.json').read_text(encoding='utf-8'))
    routes = npc_mods.port(job, folder, PORTED, [row['from'] for row in plan if row['from'].endswith('.mdl')])
    for row in plan:
        row['from'] = routes.get(row['from'], row['from'])
    tools, paks = tf2port.Tools(), Path(job.game) / 'paks/Win64'
    wanted = sorted({name for row in plan for name in (row['from'], row['like'])})
    found = {}
    for package in [*package_listings.opened(paks, 'common*.rpak'), *sorted((folder / 'paks/Win64').glob('*.rpak'))]:
        names = {row['name'].replace('\\', '/').casefold(): row['name'] for row in tools.listed([str(package)]) if row['type'] == 'mdl_'}
        here = [name for name in wanted if name not in found and name.casefold() in names]
        if here:
            paths = tools.extract_all(package, [names[name.casefold()] for name in here], job.work / 'source' / package.stem)
            found.update(zip(here, map(Path, paths)))
    if missing := [name for name in wanted if name not in found]:
        raise ValueError(f'Neither this Season 3 nor the port has {", ".join(missing)}')

    assets, entries = job.work / 'assets', []
    for row in plan:
        source, like, name = found[row['from']], found[row['like']], row['name']
        studio, owner = source.read_bytes(), like.read_bytes()
        if moved := fits(studio, owner):
            raise ValueError(f'The clips of {row["like"]} do not fit {row["from"]}: {", ".join(moved[:5])}')
        studio = turned(studio, source.with_suffix('.vg').read_bytes(), owner, like.with_suffix('.vg').read_bytes())
        target = assets / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(named(studio, name))
        for part in ('.vg', '.phy'):
            if source.with_suffix(part).is_file():
                os.link(source.with_suffix(part), target.with_suffix(part))
        entries.append({'_type': 'mdl_', '_path': str(PurePosixPath(name)), **({'$animrigs': [row['rig']]} if 'rig' in row else {})})
    manifest = job.work / 'models.json'
    manifest.write_text(json.dumps(dict(name=PACK, version=8, keepDevOnly=True, assetsDir=str(assets), outputDir=str(job.work / 'paks'),
                                        streamFileMandatory=f'paks/Win64/{PACK}.starpak', files=entries)), encoding='utf-8')
    (job.work / 'paks').mkdir(exist_ok=True)
    pak = pack(manifest, job.work / 'paks' / f'{PACK}.rpak')
    for platform in tf2port.load_profile()['port']['platforms']:
        tf2port.stage_paks([pak], folder, platform, after=[f'{PORTED}.rpak'])


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    npc_mods.edit_scripts(job.game, job.output / FOLDER, HERE / 'edits/scripts.json')


def build(job):
    folder = job.output / FOLDER
    scripts(job)
    held_models(job, folder)
