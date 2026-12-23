"""Coordinate explicit native package revisions through the typed native writer."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import argparse
import json
from pathlib import Path
import universal_pipeline as workflow
from universal_maps import _call


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--request', required=True)
    parser.add_argument('--out', required=True)
    args = parser.parse_args(argv)
    request, destination = workflow.path(args.request), workflow.path(args.out)
    if not request.is_file() or request.stat().st_size > 1024 * 1024:
        raise ValueError('Native revision requires a bounded regular request file')
    if destination.exists() or not destination.parent.is_dir():
        raise ValueError('Native revision output must be fresh beneath an existing parent')
    native = (Path(__file__).resolve().parents[2] / 'build/resource_universal.exe')
    if not native.is_file() or native.is_symlink():
        raise ValueError('Bundled native package revision component is unavailable')
    report = _call(
        native,
        ['native-package-revise', request, destination],
        destination.parent / (destination.name + '.revision.log'),
    )
    print(json.dumps(report))
    return 0
