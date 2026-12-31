"""Read the BSP37 and its loose partitions from the installed TF|2 client VPK."""

import json
from pathlib import Path
import re
import subprocess
from rut_scratch import TemporaryDirectory

from modules.RePort.porting.research_argv import command


def map_names(source_game):
    """The multiplayer maps that have a client archive."""
    found = (re.search(r'client_(mp_\w+)\.bsp\.pak000_dir\.vpk$', p.name.casefold()) for p in Path(source_game, 'vpk').glob('*_dir.vpk'))
    return sorted({m[1] for m in found if m} - {'mp_common'})


def source_vpks(source_game, map_name, *, include_frontend=False):
    """Return client map and shared model providers in lookup order."""
    if not re.fullmatch(r'[a-zA-Z0-9_]{1,64}', map_name):
        raise ValueError('Expected a TF|2 map name without a path or extension')
    game = Path(source_game).expanduser().resolve(strict=True)
    root = game if game.name.casefold() == 'vpk' else game / 'vpk'
    if not root.is_dir():
        raise FileNotFoundError(f'Missing TF|2 VPK directory: {root}')

    def client(name):
        suffix = 'client_' + name.casefold() + '.bsp.pak000_dir.vpk'
        for prefix in ('english', ''):
            path = root / (prefix + suffix)
            if path.is_file():
                return path
        return next((p for p in sorted(root.glob('*' + suffix)) if p.is_file()), None)

    archive = client(map_name)
    if not archive:
        raise FileNotFoundError(f'Missing TF|2 client VPK for {map_name} in {root}')
    common = client('mp_common')
    providers = [archive, common] if common and common != archive else [archive]
    if include_frontend:
        # Legacy model VMTs can use shared textures from this separate archive.
        frontend = client('frontend')
        if frontend and frontend not in providers:
            providers.append(frontend)
    return providers


def _retrieve(host, *args):
    with TemporaryDirectory() as temp:
        argv = command([host, *args], Path(temp) / 'retriever.argv.json')
        result = subprocess.run(
            argv,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
    if result.returncode:
        detail = (result.stdout or result.stderr).decode('utf-8', 'replace')
        raise RuntimeError(f'TF|2 VPK {args[0]} failed: {detail[-1500:]}')
    return json.loads(result.stdout)


def extract(host, source_game, map_name, out):
    """Export only canonical map files, never the duplicate depot snapshots."""
    archive = source_vpks(source_game, map_name)[0]
    out = Path(out).absolute()
    if out.exists() or out.is_symlink():
        raise FileExistsError(f'Expected a fresh map source directory: {out}')
    base = 'maps/' + map_name.casefold()
    inventory = _retrieve(host, 'list', archive, '--match', base)
    pattern = re.compile(re.escape(base) + r'(?:\.bsp(?:\.00[0-7][a-f0-9]\.bsp_lump)?|_[a-z0-9_]+\.ent)', re.I)
    members = [row['name'] for row in inventory['assets'] if pattern.fullmatch(row['name'])]
    if not any(member.casefold() == base + '.bsp' for member in members):
        raise ValueError(f'No canonical {base}.bsp in {archive}')
    selectors = [arg for name in members for arg in ('--name-exact', name)]
    result = _retrieve(host, 'export', archive, *selectors, '--no-auto-dependencies', '--out', out)
    if not result.get('passed'):
        raise RuntimeError(f'Incomplete BSP export from {archive}')
    return out / (base + '.bsp')
