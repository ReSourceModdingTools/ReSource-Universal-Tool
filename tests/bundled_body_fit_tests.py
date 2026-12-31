"""Does every body that outfit.json of NPC Intellect gives fit whoever gets it?

    python tests/bundled_body_fit_tests.py GAME npc_intellect_tests.exe [FOLDER]

Takes every model outfit.json names out of the mods installed in GAME (read only), with its clips, and has the test
program ask the plugin's own check about each pair of a worn model and a body for it. Loose parts from the same packs, a
helmet for one, have to be refused. FOLDER, about 1 GB, is kept; without it a temporary one is used. RESOURCE_RESEARCH_HOST
names another resource_universal.exe.
"""
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'app/scripts')]
import universal_tf2port as tf2port  # noqa: E402

PROFILE = ROOT / 'plugins/npc_intellect/profile'
CLIP = re.compile(r'(\S+\.rseq)')
MODEL = re.compile(r'^\s*"?DefaultModelName"?\s+"([^"]+)"', re.I | re.M)


def as_list(value):
    return [value] if isinstance(value, str) else list(value)


def outfit():
    text = (PROFILE / 'outfit.json').read_text(encoding='utf-8')
    return json.loads(re.sub(r'^\s*//.*$', '', text, flags=re.M))


def model_of_type(game, name):
    """The model of an AI settings type, from the mod that brings it."""
    for folder in sorted((game / 'mods').iterdir()):
        path = folder / f'overrides/scripts/aisettings/{name}.txt'
        try:
            found = MODEL.search(path.read_text(encoding='utf-8', errors='replace')) if path.is_file() else None
        except PermissionError:
            continue
        if found:
            return found[1].replace('\\', '/')
    return None


def given(data, game):
    """(part of the name of a worn model, models it can be replaced with) for every rule that gives a model."""
    for row in data['looks'] + data['skins']:
        for worn, models in row.get('swap', {}).items():
            yield worn, as_list(models)
    for row in data['bodies']:
        joins = row.get('joins')
        if joins:
            models = joins.get('models') or [model_of_type(game, joins['type'])]
            for worn in joins['beside']:
                yield worn, [m for m in models if m]


def packs(tools, game, names):
    """{pack: (its models, its rigs)} of the packs that hold a named model."""
    out = {}
    for pack in sorted((game / 'mods').glob('*/paks/Win64/*.rpak')):
        try:
            models = tools.list([pack], '--type', 'mdl_')
        except (RuntimeError, OSError):
            continue
        if any(m['name'] in names for m in models):
            out[pack] = models, {r['guid']: r['name'] for r in tools.list([pack], '--type', 'arig')}
    return out


def take_out(host, pack, folder):
    for kind in ('mdl_', 'arig', 'aseq'):
        subprocess.run([host, 'export', str(pack), '--type', kind, '--model-format', 'native', '--no-auto-dependencies',
                        '--out', str(folder)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def stock_rigs(game, host, tools, missing, folder):
    """{rig: its clips} for the rigs that only the game's own packs hold, taken out with their clips."""
    out, missing = {}, set(missing)
    for pack in sorted((game / 'paks/Win64').glob('*.rpak'), key=lambda p: -p.stat().st_size):
        if not missing:
            break
        try:
            here = {r['guid']: r['name'] for r in tools.list([pack], '--type', 'arig') if r['guid'] in missing}
        except (RuntimeError, OSError):
            continue
        for guid, name in here.items():
            subprocess.run([host, 'export', str(pack), '--guid', guid, '--rig-animations', '--model-format', 'native',
                            '--out', str(folder)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            out[guid] = clips_in(folder, name)
        missing -= here.keys()
    return out


def clips_in(folder, rig):
    text = (folder / rig).with_suffix('.rson').read_text(encoding='utf-8', errors='replace')
    return [folder / c.strip('"').replace('\\', '/') for c in CLIP.findall(text)]


def write_list(game, host, tools, folder):
    data = outfit()
    rules = list(given(data, game))
    wanted = {m for _, models in rules for m in models}
    named = wanted | {m for row in data['skins'] for m in row['models'] if m.endswith('.rmdl')}
    lines = [f'known\t{a.decode()}' for a in sorted(set(re.findall(rb'ACT_[A-Z0-9_]+(?=\0)', (game / 'r5apex.exe').read_bytes())))]
    clips_of, bodies, bones = {}, {}, {}
    found = packs(tools, game, named)
    # A model can use the rigs of another pack.
    rig_at = {guid: (number, guid) for number, (_, rigs) in enumerate(found.values()) for guid in rigs}
    asked = {g for models, _ in found.values() for m in models if m['name'] in named for g in m['dependencies']}
    listed = {a['guid'] for pack in found for a in tools.list([pack])}
    for guid, clips in stock_rigs(game, host, tools, asked - listed, folder / 'stock').items():
        rig_at[guid] = 'stock', guid
        clips_of['stock', guid] = clips
        lines += [f'rig\tstock {guid}\t{clip}' for clip in clips]
    for number, (pack, (models, rigs)) in enumerate(found.items()):
        out = folder / str(number)
        take_out(host, pack, out)
        for guid, name in rigs.items():
            clips_of[number, guid] = clips_in(out, name)
            lines += [f'rig\t{number} {guid}\t{clip}' for clip in clips_of[number, guid]]
        for model in models:
            record = (out / model['name']).with_suffix('.references.json').read_text(encoding='utf-8')
            bones[model['name']] = json.loads(record)['bone_count']
            bodies[model['name']] = [(number, g) if g in rigs else rig_at[g] for g in model['dependencies'] if g in rig_at]
            lines.append(f"model\t{model['name']}\t{out / model['name']}")
            lines += [f"uses\t{model['name']}\t{n} {g}" for n, g in bodies[model['name']]]
    # A part that only lies there has 1 bone, or 1 clip, the pose it was made in.
    loose = {name for name, rigs in bodies.items() if bones[name] == 1 or sum(len(clips_of[r]) for r in rigs) == 1}
    there = named & bodies.keys()
    print(f'{len(there)} of {len(named)} models of outfit.json are installed, not: {sorted(named - there)}')
    bare = sorted(m for m in there if not bodies[m])
    print(f'{len(bare)} of them have their rigs in no pack, so only their hit boxes are compared: {bare}')
    pairs = {(worn, m) for part, models in rules for m in models if m in bodies
             for worn in bodies.keys() - loose if part in worn and worn != m}
    lines += [f'fits\t{worn}\t{m}' for worn, m in sorted(pairs)]
    lines += [f'unfit\t{worn}\t{m}' for worn in sorted(there - loose) for m in sorted(loose)]
    path = folder / 'fit.txt'
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return path


def main(args):
    if len(args) not in (2, 3):
        print(__doc__)
        return 2
    game, program, tools = Path(args[0]), Path(args[1]), tf2port.Tools()
    if not (game / 'mods').is_dir() or not Path(tools.host).is_file():
        print('SKIP: no game with mods, or no resource_universal.exe, here')
        return 0
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(args[2] if len(args) == 3 else temporary)
        path = write_list(game, tools.host, tools, folder)
        done = subprocess.run([program, PROFILE], env={**os.environ, 'NPC_INTELLECT_FIT_LIST': str(path)}, cwd=ROOT,
                              capture_output=True, text=True, encoding='utf-8', errors='replace')
    part = done.stdout.partition('-- fit\n')[2].partition('\n-- ')[0]
    print(part or done.stdout[-500:])
    return int(not part or 'FAIL' in part)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
