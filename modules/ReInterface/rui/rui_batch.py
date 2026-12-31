"""Parallel batch operations on independent native v39 RUI assets."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
import os
from pathlib import Path

from rui_bundle import copy_own_pictures
from rui_pack import Section, build_native_package, recompile_project
from rui_unpack import RpakView, extract_native, native_catalog, native_index, open_native_package, write_native_project


def run_jobs(items, execute, workers=None):
    available = getattr(os, 'process_cpu_count', os.cpu_count)() or 1
    if workers is not None and workers < 1:
        raise ValueError('Worker count must be positive.')
    try:
        from universal_resources import pool_workers
    except ModuleNotFoundError:
        # Standalone RUI distributions do not include the Universal Tool pool.
        count = min(workers or available, len(items))
    else:
        count = pool_workers(workers, len(items))
    if not count:
        return dict(valid=True, available_cores=available, workers=0, passed=0, failed=0, rows=[])

    def run(item):
        try:
            return dict(item=str(item), valid=True, **execute(item))
        except (OSError, ValueError) as error:
            return dict(item=str(item), valid=False, error=str(error))
        except Exception as error:
            # Malformed input can also surface as struct.error or KeyError; one item must not sink the batch.
            return dict(item=str(item), valid=False, error=f'{type(error).__name__}: {error}')

    with ThreadPoolExecutor(max_workers=count, thread_name_prefix='rui') as pool:
        rows = list(pool.map(run, items))
    passed = sum(row['valid'] for row in rows)
    return dict(
        valid=passed == len(rows),
        available_cores=available,
        workers=count,
        passed=passed,
        failed=len(rows) - passed,
        rows=rows,
    )


def _sections_with_locations(data, report):
    locations = {**report['section_locations'], 'header': report['header_location']}
    return {name: Section(locations[name]['page'], locations[name]['offset'], blob) for name, blob in data.items()}


def _canonical(data, report):
    sections = _sections_with_locations(data, report)
    contents = {name: bytearray(section.data) for name, section in sections.items()}

    def locate(page, offset):
        for name, section in sections.items():
            delta = offset - section.offset
            if section.page == page and 0 <= delta < len(section.data):
                return name, delta
        raise ValueError('Round-trip pointer leaves the extracted sections.')

    edges = []
    for row in report['relocations']:
        source, offset = locate(row['source_page'], row['source_offset'])
        target = locate(row['target_page'], row['target_offset'])
        contents[source][offset : offset + 8] = bytes(8)
        edges.append((source, offset, *target))
    return report['guid'], contents, sorted(edges)


def native_batch(source, *, output=None, decoder=None, workers=None):
    """Decompile all assets to a new directory, or verify an in-memory round trip."""
    source = Path(source).resolve(strict=True)
    with open_native_package(source, decoder) as (pak, flags):
        catalog = native_catalog(pak)
        if not catalog:
            raise ValueError('Package contains no retail Titanfall 2 or Apex Season 3 RUI assets.')
        index = native_index(pak, catalog)
        digest = sha256(pak.data).hexdigest()
        if output is not None:
            output = Path(output).resolve()
            output.mkdir(parents=True)

        def execute(guid):
            data, report = extract_native(pak, guid, catalog, index)
            if output is not None:
                report.update(source=str(source), source_flags=flags, decoded_sha256=digest)
                project = write_native_project(output / f'{guid:016x}', data, report)
                return dict(name=report['name'], guid=report['guid'], project=project['project'])
            package, _, locations = build_native_package(report, _sections_with_locations(data, report))
            readback, info = extract_native(RpakView(package), guid)
            if _canonical(data, report) != _canonical(readback, info):
                raise ValueError('Recompiled sections or relocations differ from the original.')
            return dict(name=report['name'], guid=report['guid'], bytes=len(package), relocations=len(locations))

        return run_jobs(sorted(catalog), execute, workers)


def recompile_batch(projects, output, *, workers=None):
    """Compile each direct child control project into its own RPAK."""
    projects = Path(projects).resolve(strict=True)
    manifests = sorted(projects.glob('*/control.json'))
    if not manifests:
        raise ValueError('No control.json projects found in the batch directory.')
    output = Path(output).resolve()
    output.mkdir(parents=True)

    def execute(path):
        return recompile_project(path, output / (path.parent.name + '.rpak'))

    report = run_jobs(manifests, execute, workers)
    for path in manifests:
        copy_own_pictures(path, output)
    return report
