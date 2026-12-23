"""Stream ReMDL output and publish typed artifacts for connected GUI actions."""

import json
from pathlib import Path
import subprocess
import sys


def run_studio(executable, args, working=None):
    process = subprocess.Popen(
        [str(executable), *args],
        cwd=working,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding='utf-8',
        errors='replace',
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    artifacts = {}
    command = args[0] if args else ''
    for line in process.stdout:
        print(line, end='', flush=True)
        text = line.strip()
        if not text or len(text) > 32768 or len(artifacts) >= 10000:
            continue
        path = Path(text)
        if not path.is_absolute():
            continue
        try:
            if not path.is_file():
                continue
        except OSError:
            continue
        suffix = path.suffix.lower()
        kind = (
            'qc'
            if suffix == '.qc'
            else (
                'fragment'
                if suffix == '.qci'
                else (
                    'collision'
                    if suffix == '.smd'
                    and (
                        command in ('collision-simplify', 'collision-export')
                        or path.name.lower().endswith('.collision.smd')
                    )
                    else 'source' if suffix in ('.smd', '.dmx', '.mdl', '.rmdl', '.rrig') else 'output'
                )
            )
        )
        artifacts[str(path).casefold()] = {'path': str(path), 'kind': kind}
    process.stdout.close()
    code = process.wait()
    if code == 0 and artifacts:
        print(
            json.dumps(
                {'schema': 'resource-studio-artifacts-v1', 'command': command, 'artifacts': list(artifacts.values())}
            ),
            flush=True,
        )
    return code
