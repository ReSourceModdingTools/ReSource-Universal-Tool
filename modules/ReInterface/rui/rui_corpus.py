"""Converts every RUI of an installed Titanfall 2 and tells which ones lose something, and what.

    python modules/ReInterface/rui/rui_corpus.py --source <Titanfall 2> --game <Season 3> --out <new folder> [--workers N]

Nothing is chosen by name: the list comes from the packages. A widget counts as converted only when its layout, its callback,
its arguments, its fonts and all its images arrive. A reason starts with its kind, so reasons can be counted.
"""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import package_listings  # noqa: E402
from rui_fonts import face_slots  # noqa: E402
from rui_retail_bridge import adapter_widget, install_program  # noqa: E402
from rui_retail_converter import HOME, atlas_catalog, run_json, sprite_source  # noqa: E402
from rui_retail_layout import convert_layout  # noqa: E402
from rui_pack import recompile_project  # noqa: E402
from rui_unpack import extract_native, native_catalog, native_index, open_native_package, write_native_project  # noqa: E402
from universal_resources import WorkerPool, pool_workers  # noqa: E402

DECODER = HOME / 'build/resource_universal.exe'
STYLE_BYTES, STYLE_FACE = 52, 30  # classic v30


def revision(path):
    found = re.fullmatch(r'(.*?)\((\d+)\)', path.stem)
    return (found[1], int(found[2])) if found else (path.stem, 0)


def packages(folder, kind, unread):
    """The packages below a folder that hold assets of this type, the newest revision first. unread gets {package: cause}."""
    def listed(path):
        try:
            rows = package_listings.listed(DECODER, [path], lambda paths: package_listings.assets(run_json([DECODER, 'list', *paths, '--format', 'json'])))
        except (OSError, RuntimeError, ValueError) as error:
            if not any(revision(p)[0] == path.stem for p in path.parent.glob(path.stem + '(*).rpak')):
                unread[str(path)] = str(error)
            return False  # Only the numbered file of a patched package can be read, and it has everything.
        return any(row['type'].strip('\0 ') == kind for row in rows)

    paths = sorted(Path(folder).rglob('*.rpak'), key=lambda p: (revision(p)[0], -revision(p)[1]))
    with ThreadPoolExecutor() as pool:
        return [p for p, has in zip(paths, pool.map(listed, paths)) if has]


def widgets(paths, unread):
    """{widget: the newest package that has it}. unread gets {package: cause}."""
    out = {}
    for path in paths:
        try:
            with open_native_package(path, DECODER) as (package, _):
                names = list(native_catalog(package).values())
        except Exception as error:  # noqa: BLE001  (the reason is the result)
            unread[str(path)] = f'{type(error).__name__}: {error}'
            continue
        for name in names:
            out.setdefault(name, path)
    return out


def convert_some(job):
    path, names, folder, program, faces = job
    try:
        with open_native_package(Path(path), DECODER) as (package, flags):
            catalog = native_catalog(package)
            index = native_index(package, catalog)
            return [convert(path, package, flags, catalog, index, name, Path(folder) / name, program, faces) for name in names]
    except Exception as error:  # noqa: BLE001
        return [(name, [f'package: {type(error).__name__}: {error}'], {}) for name in names]


def convert(path, package, flags, catalog, index, name, folder, program, faces):
    """(widget, reasons, what it needs from other packages)"""
    from rui_preview_bindings import collect_preview_bindings

    reasons, needs = [], {}
    stage = 'read'
    try:
        sections, report = extract_native(package, name, catalog, index)
        report.update(source=str(path), source_flags=flags, decoded_sha256='')
        styles = sections.get('styles', b'')
        styles = bytes(getattr(styles, 'data', styles))
        needs['faces'] = sorted({struct.unpack_from('<H', styles, at + STYLE_FACE)[0] for at in range(0, len(styles) - STYLE_BYTES + 1, STYLE_BYTES)
                                 if struct.unpack_from('<H', styles, at)[0] == 0})
        try:
            bindings = collect_preview_bindings(Path(path), sections, report)
        except Exception as error:  # noqa: BLE001  (the reason is the result)
            bindings, needs['unread'] = {}, f'{type(error).__name__}: {error}'
        needs['images'] = sorted({*bindings.get('images', {}).values(), *bindings.get('image_dependencies', [])})
        needs['dynamic'] = bindings.get('unbound_images', [])
        stage = 'layout'
        project = write_native_project(folder / 'v30', sections, report)
        private = ('corpus_' + name)[:60]
        done = convert_layout(Path(project['project']), folder / 'v39', private, faces=faces)
        stage = 'pack'
        recompile_project(Path(done['project']), folder / (private + '.rpak'), private_name=private, with_module=True)
        stage = 'callback'
        adapter_widget(done, program)
    except Exception as error:  # noqa: BLE001
        reasons.append(f'{stage}: {type(error).__name__}: {error}')
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    return name, reasons, needs


def run(source, game, out, workers=None):
    """{'total', 'converted', 'failed', 'reasons': {kind: count}, 'widgets': {name: reasons}, 'unread': {package: cause}}"""
    out = Path(out)
    out.mkdir(parents=True)
    unread, rows, programs = {}, [], {}
    found = widgets(packages(source, 'ui', unread), unread)
    for path in set(found.values()):
        try:
            programs[path] = install_program(path.with_suffix('.dll'), out / 'programs')
        except Exception as error:  # noqa: BLE001
            rows += [(name, [f'program: {type(error).__name__}: {error}'], {}) for name, owner in found.items() if owner == path]
    fonts, stock = packages(source, 'font', unread), sorted((game / 'paks/Win64').glob('ui*.rpak'))
    faces = {}  # the place of every font that the game can get
    for path in fonts:
        try:
            faces = {**face_slots(path, stock), **faces}
        except Exception as error:  # noqa: BLE001
            unread[str(path)] = f'{type(error).__name__}: {error}'
    workers, jobs = pool_workers(workers, len(found)), []
    for path in sorted(programs):
        names = sorted(name for name, owner in found.items() if owner == path)
        # Neighbours in the list are alike and take the same time, so every job gets names from the whole list.
        parts = min(len(names), workers)
        jobs += [(str(path), names[i::parts], str(out / 'work'), programs[path], faces) for i in range(parts)]
    with WorkerPool(workers) as pool:
        rows = sorted([*rows, *(row for part in pool.map(convert_some, jobs) for row in part)], key=lambda row: row[0])
    images = atlas_catalog(packages(source, 'uimg', unread), out / 'images/tf2', unread)
    result, dynamic = {}, {}
    for name, reasons, needs in rows:
        if 'unread' in needs:
            reasons.append('callback not understood, so its images are unknown: ' + needs['unread'])
        for face in needs.get('faces', ()):
            if face not in faces:
                reasons.append(f'font: face {face} is in no package')
        for image in needs.get('images', ()):
            if not sprite_source(images, image):
                reasons.append('image: Titanfall 2 has no ' + image)
        result[name] = reasons
        if needs.get('dynamic'):
            dynamic[name] = needs['dynamic']
    failed = {name: reasons for name, reasons in result.items() if reasons}
    kinds = Counter(kind for reasons in failed.values() for kind in {r.partition(':')[0] for r in reasons})
    report = {'total': len(result), 'converted': len(result) - len(failed), 'failed': len(failed), 'reasons': dict(kinds.most_common()),
              'widgets': failed, 'images_from_a_script': dynamic,
              'unread': {str(path): cause for path, cause in unread.items()}}
    for made in ('work', 'images', 'programs'):  # only the text of the report stays
        shutil.rmtree(out / made, ignore_errors=True)
    (out / 'corpus.json').write_text(json.dumps(report, indent=1) + '\n', encoding='utf-8', newline='\n')
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--game', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--workers', type=int)
    options = parser.parse_args(argv)
    report = run(options.source, options.game, options.out, options.workers)
    print(json.dumps({key: report[key] for key in ('total', 'converted', 'failed', 'reasons', 'unread')}, indent=1))


if __name__ == '__main__':
    main()
