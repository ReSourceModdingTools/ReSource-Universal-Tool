"""Build authored frontend lighting through the Universal Tool's native codecs.

Inputs are extracted original map exports; output is an offline sparse overlay.
No live game state, executable, renderer setting or installed asset is modified.
"""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import zipfile

from .build_menu_lighting_map import emit
from .build_menu_ambient_map import build


def build_parser():
    parser = argparse.ArgumentParser(prog='menu-lighting', description=__doc__)
    parser.add_argument(
        '--source-map',
        '--source-maps',
        metavar='PATH',
        dest='source_map',
        required=True,
        help='Original TF2 frontend BSP or extracted map directory',
    )
    parser.add_argument(
        '--target-map',
        '--target-maps',
        metavar='PATH',
        dest='target_map',
        required=True,
        help='Original S3 rBSP47 BSP or extracted map directory',
    )
    parser.add_argument('--target-script', metavar='FILE', help='Original target script entity sidecar; inferred beside BSP')
    parser.add_argument('--target-cubemap', metavar='FILE.vtf', help='Original target cubemaps.hdr.vtf; defaults to embedded BSP pakfile')
    parser.add_argument('--out', metavar='FOLDER', required=True, help='New empty output directory')
    parser.add_argument('--tool-root', metavar='FOLDER', help='Universal Tool root; normally inferred from installed module')
    parser.add_argument('--keep-intermediates', action='store_true')
    return parser


def _map(value):
    path = Path(value).resolve(strict=True)
    if path.is_file():
        if path.suffix.lower() != '.bsp':
            raise ValueError('Map input must be a BSP or extracted map directory')
        if len(list(path.parent.glob('*.bsp'))) != 1:
            raise ValueError('BSP input must be in an export directory containing exactly one BSP')
        return path.parent, path
    found = list(path.glob('*.bsp'))
    if len(found) != 1:
        raise ValueError('Map directory must contain exactly one BSP: ' + str(path))
    return path, found[0]


def _sha(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for data in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(data)
    return digest.hexdigest()


def build_scene(request, tool_root=None):
    """Return a JSON-serializable build report; never install the result."""
    if isinstance(request, argparse.Namespace):
        request = vars(request)
    source_dir, source = _map(request['source_map'])
    target_dir, target = _map(request['target_map'])
    out = Path(request['out']).resolve()
    for protected in (source_dir, target_dir):
        if out == protected or protected in out.parents:
            raise ValueError('Output must be outside original extracted map directories')
    if out.exists() and any(out.iterdir()):
        raise ValueError('Output directory must be empty; preserve or remove earlier builds explicitly')
    script = Path(request.get('target_script') or target_dir / (target.stem + '_script.ent')).resolve(strict=True)
    tool_root = Path(tool_root or request.get('tool_root') or Path(__file__).resolve().parents[2]).resolve(strict=True)
    for dependency in ('modules/ReBuild/scripts/map_world_collision_convex.py', 'modules/RePort/porting/resource_model/bvh.py'):
        if not (tool_root / dependency).is_file():
            raise ValueError('Universal Tool native collision codec missing: ' + dependency)
    out.mkdir(parents=True, exist_ok=True)
    staging = out / '_intermediate'
    staging.mkdir()
    cube = request.get('target_cubemap')
    if cube:
        cube = Path(cube).resolve(strict=True)
    else:
        # Pakfile lump (0x28): read the one member straight from the file, not the whole lump in memory.
        with zipfile.ZipFile(Path(str(target) + '.0028.bsp_lump')) as archive:
            name = 'materials/maps/' + target.stem + '/cubemaps.hdr.vtf'
            if name not in archive.NameToInfo:
                raise ValueError('Target pakfile has no ' + name + '; pass --target-cubemap')
            cube = staging / 'target-cubemaps.hdr.vtf'
            with archive.open(name) as member, cube.open('wb') as stream:
                shutil.copyfileobj(member, stream, 1024 * 1024)
    spotlight = emit(source_dir, target_dir, staging / 'spotlights')
    report = build(source_dir, target_dir, staging / 'spotlights', script, cube, out, tool_root)
    report.update(
        schema='resource-menu-scene-lighting-v1',
        operation='menu-lighting',
        sourceBspSha256=_sha(source),
        targetBspSha256=_sha(target),
        authoredSpotlights=len(spotlight['source_spot_record_indices']),
        installationPerformed=False,
        intermediatesRetained=bool(request.get('keep_intermediates')),
    )
    report['spotlights'] = spotlight
    # Validate that the independent outputs cannot silently retain stale files.
    if not request.get('keep_intermediates'):
        resolved = staging.resolve()
        if resolved.parent != out or resolved.name != '_intermediate':
            raise ValueError('Intermediate cleanup target escaped build output')
        shutil.rmtree(resolved)
    report['outputs'] = [
        {'path': str(path.relative_to(out)), 'bytes': path.stat().st_size, 'sha256': _sha(path)}
        for path in sorted(out.rglob('*'))
        if path.is_file()
    ]
    (out / 'menu-lighting-report.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    return report


def main(argv=None):
    report = build_scene(build_parser().parse_args(argv))
    print(json.dumps(report, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
