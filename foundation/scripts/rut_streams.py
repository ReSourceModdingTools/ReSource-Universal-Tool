"""Deduplicates the streamed data of packages RUT has just packed."""

import json
import subprocess
from pathlib import Path

import rut_paths


def deduplicate(packages, starmaps=()):
    """Store each streamed byte of the packages once and stream what the game already has from its own files.

    A package that cannot be deduplicated stays as it was packed. Returns the notes to show the user. starmaps: the
    stream indexes the packer wrote for these packages; they describe the layout before this step.
    """
    packages = [str(Path(p).resolve()) for p in packages]
    result = subprocess.run(
        [str(rut_paths.HOST), 'dedupe-streams', *packages],
        capture_output=True,
        text=True,
        encoding='utf-8',
        errors='replace',
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    try:
        report = json.loads(result.stdout)
    except ValueError:
        report = {}
    if result.returncode or not report.get('passed'):
        return ['Streamed data was left as it was packed: ' + (result.stderr or result.stdout).strip()[-2000:]]
    if not report['changed']:
        return report['notes']
    for path in map(Path, starmaps):
        path.unlink(missing_ok=True)
    saved = report['bytes_before'] - report['bytes_after']
    return [f'Streamed data stored once: {saved} of {report["bytes_before"]} bytes removed.', *report['notes']]
