"""Run the standard TF|2 receipt pipeline directly from installed game archives."""

from pathlib import Path
from types import SimpleNamespace
import json
import re
import sys
import time
from contextlib import contextmanager


@contextmanager
def progress(name, verbose, detail):
    start = time.monotonic()
    print(f'[RUT] {name} started', file=sys.stderr, flush=True)
    if verbose:
        print(f'[RUT] {detail}', file=sys.stderr, flush=True)
    try:
        yield
    except BaseException:
        print(f'[RUT] {name} failed after {time.monotonic()-start:.2f}s', file=sys.stderr, flush=True)
        raise
    print(f'[RUT] {name} finished in {time.monotonic()-start:.2f}s', file=sys.stderr, flush=True)


from rut_scratch import TemporaryDirectory


def installed_maps(chosen=None):
    """The installed TF|2 and its multiplayer maps, for a list to choose from. What is missing is said in error."""
    import universal_tf2port as tf2port

    profile = tf2port.load_profile()
    source_id = profile['default_source']
    label = profile['sources'][source_id]['label']
    try:
        game = tf2port.find_source(profile, source_id, chosen)
    except ValueError as error:
        return dict(source=source_id, game='', maps=[], error=f'{error}. Choose the folder of the game.')
    if game is None:
        return dict(source=source_id, game='', maps=[], error=f'{label} was not found on this computer. Choose its folder.')
    from source_folders import folders
    from tfc_installed_source import map_names

    # A map is made from the packed files of 1 folder: the first one that has maps.
    game = next((folder for folder in folders(game) if map_names(folder)), game)
    maps = map_names(game)
    return dict(source=source_id, game=str(game), maps=maps, error='' if maps else f'No multiplayer maps were found in {game}.')


def register(sub):
    a = sub.add_parser('installed-maps', help='List the multiplayer maps of the installed TF|2')
    a.add_argument('--source-game', metavar='FOLDER', help='TF|2 installation directory, found when left out')
    a = sub.add_parser(
        'convert-installed',
        allow_abbrev=False,
        help='Extract and convert an installed TF|2 multiplayer map to an offline S3 package',
    )
    a.add_argument('--source-game', metavar='FOLDER', required=True, help='TF|2 installation directory')
    a.add_argument('--target-install', metavar='FOLDER', required=True, help='S3 installation containing r5apex.exe')
    a.add_argument('--map', required=True, help='Multiplayer map name')
    a.add_argument('--out', metavar='FOLDER', required=True, help='New conversion workspace outside both games')
    a.add_argument('--resource-cpu', default='auto', help='Automatic or maximum logical threads, e.g. 16 or 32')
    a.add_argument('--verbose', action='store_true', help='Show stage inputs, output and log paths on stderr')
    a.add_argument('--match-script', metavar='FILE.nut|FILE.gnut', help='Optional server match script defining ReSourceMatchInit')
    a.add_argument('--prepare-only', action='store_true', help='Extract map inputs and prepare the conversion recipe')
    a.add_argument('--resume', action='store_true', help='Continue from an existing prepared workspace')


def stamp(path):
    stat = path.stat()
    return [str(path), stat.st_size, stat.st_mtime_ns]


def run(a, host):
    from tfc_installed_source import extract, source_vpks
    from tfc_installed_materials import source_packages, material_args
    from tfc_route import convert
    from universal_cleanup import atomic
    from universal_pipeline import read
    from universal_resources import pool_workers, cpu_count

    name = a.map.lower()
    if not re.fullmatch(r'mp_[a-z0-9_]{1,60}', name):
        raise ValueError('Expected an mp_ map name without extension')
    game = Path(a.source_game).expanduser().resolve(strict=True)
    target = Path(a.target_install).expanduser().resolve(strict=True)
    root = Path(a.out).expanduser().resolve()
    if any(root == d or d in root.parents for d in (game, target)):
        raise ValueError('Use a separate conversion workspace outside the games')
    allowance = pool_workers(None, cpu_count(), worker_mib=1)
    print(f'[RUT] CPU allowance {allowance}/{cpu_count()} logical processors', file=sys.stderr, flush=True)
    with progress('provider discovery', a.verbose, game):
        vpks = source_vpks(game, name)
        packs = source_packages(game, name)
        model_sources = [*packs, *source_vpks(game, name, include_frontend=True)]
    if a.verbose:
        for path in model_sources:
            print(f'[RUT] Provider {path}', file=sys.stderr, flush=True)
    binary = target / 'r5apex.exe'
    common = target / 'paks/Win64/common.rpak'
    banks = target / 'audio/ship'
    if not (binary.is_file() and common.is_file() and banks.is_dir()):
        raise ValueError('Expected S3 r5apex.exe, paks/Win64/common.rpak and audio/ship')
    match = Path(a.match_script).expanduser().resolve(strict=True) if a.match_script else None
    # Invalidate a resume if selected providers, their backing archives or the target have changed.
    providers = {binary, common, *vpks, *packs}
    if match:
        providers.add(match)
    for vpk in vpks:
        stem = vpk.name[vpk.name.lower().index('client_') : -8]
        providers.update(vpk.parent.glob('*' + stem + '*.vpk'))
    for head in packs:
        providers.update(head.parent.glob(head.stem.split('(')[0] + '(*).rpak'))
        base = head.with_name(head.stem.split('(')[0] + '.rpak')
        if base.is_file():
            providers.add(base)
    providers.update(packs[0].parent.glob('*.starpak'))
    providers.update((game / 'vpk').glob('*client_frontend.bsp.pak000*.vpk'))
    providers.update(p for p in banks.glob('*') if p.is_file())
    for directory in (target / 'scripts', target / 'platform/scripts', game / 'r2/scripts'):
        providers.update(p for p in directory.glob('surfaceprop*') if p.is_file())
    if not match:
        providers.add(Path(__file__).with_name('tfc_gameplay_scripts.py'))
    signature = [stamp(p) for p in sorted(providers)]
    inputs = root / 'inputs'
    source = inputs / 'source/maps' / (name + '.bsp')
    recipe = inputs / 'recipe.json'
    if inputs.exists():
        if not a.resume:
            raise FileExistsError('Use --resume for this existing conversion workspace')
        if read(inputs / 'providers.json') != signature:
            raise ValueError('Source or target providers changed. Use a fresh workspace.')
        settings = read(recipe)
        if not source.is_file() or settings['map'] != name:
            raise ValueError('Different map or missing prepared source')
        # Upgrade only the original installed recipe. The signed map, shared
        # and frontend archives were already tracked in providers.json.
        if settings['models']['source_packages'] == list(map(str, packs)):
            settings['models']['source_packages'] = list(map(str, model_sources))
            atomic(recipe, settings)
    else:
        if root.exists() and any(root.iterdir()):
            raise FileExistsError('Choose an empty workspace for a new conversion')
        root.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=root, prefix='.prepare-') as tmp:
            stage = Path(tmp) / 'inputs'
            stage.mkdir()
            with progress('map extraction', a.verbose, vpks[0]):
                bsp = extract(host, game, name, stage / 'source')
            with progress('material selection', a.verbose, recipe):
                material = material_args(bsp, packs, host=host)
            if not match:
                # The spawn bootstrap rejects maps without supported human spawns.
                # Native packaging supplies the SERVER guard and calls this fragment.
                from tfc_gameplay_scripts import INIT, FLOW

                script = 'void function ReSourceMatchInit()\n{\n' + INIT + '\n}\n' + FLOW
                (stage / 'match.gnut').write_text(script, encoding='ascii')
                match = inputs / 'match.gnut'
            profile = {'match_script': str(match)}
            settings = dict(
                version='1.0',
                map=name,
                target_binary=str(binary),
                auto_particles=True,
                target_install=str(target),
                source_install=str(game),
                banks=str(banks),
                profile=profile,
                models=dict(
                    source_packages=list(map(str, model_sources)),
                    target_packages=[str(common)],
                    collision_tolerance=0.01,
                ),
                options={
                    'troot': material,
                    'model-export': [*map(str, vpks), '--with-dependencies'],
                    'porting': ['{out}/model-export', '--pack'],
                    'assemble-scene': ['--source-prop-lighting'],
                    'isolate-package': ['@ported-package', '--map-name', '{map}_models'],
                },
            )
            atomic(stage / 'recipe.json', settings)
            atomic(stage / 'providers.json', signature)
            stage.rename(inputs)
    if a.resume and inputs.exists():
        print(f'[RUT] Prepared inputs {inputs}', file=sys.stderr, flush=True)
    info = dict(
        map=name,
        recipe=str(recipe),
        source=str(source),
        logical_cpus=cpu_count(),
        cpu_allowance=pool_workers(None, cpu_count(), worker_mib=1),
    )
    if a.prepare_only:
        print(json.dumps(info), flush=True)
        return 0
    build = root / 'conversion'
    with progress('conversion and packaging', a.verbose, build):
        result = convert(
            SimpleNamespace(
                source=str(source),
                out=str(build),
                recipe=str(recipe),
                resume=a.resume and build.exists(),
                from_stage=None,
                verbose=a.verbose,
                inspect=False,
                lump_folder=None,
                auto_particles=True,
            ),
            host,
        )
    if result.get('partial'):
        print(
            '[RUT] Partial conversion. Review the coverage and unresolved entries before installation.',
            file=sys.stderr,
            flush=True,
        )
    print(json.dumps(result, allow_nan=False))
    return 2 if result.get('partial') else 0
