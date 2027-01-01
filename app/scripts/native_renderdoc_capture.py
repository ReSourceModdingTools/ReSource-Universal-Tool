"""Original manual single-frame RenderDoc adapter; no launch without opt-in.

CLI contracts are from RenderDoc's official command-line reference/source.
No RenderDoc implementation code is included here. No download/install occurs.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import time

from foundation.runtime_diagnostics import live_other


def _tool_timeout():
    # universal-settings.json subprocessTimeoutSeconds (None: wait for the tool).
    from universal_worker import settings

    return settings().get('subprocessTimeoutSeconds')


OFFICIAL_RELEASES = 'https://github.com/baldurk/renderdoc/releases/latest'
OFFICIAL_DOWNLOADS = 'https://renderdoc.org/builds'
CLI_REFERENCE = 'https://github.com/baldurk/renderdoc/blob/v1.x/renderdoccmd/renderdoccmd.cpp'
CAPTURE_REFERENCE = 'https://github.com/baldurk/renderdoc/blob/v1.x/docs/how/how_capture_frame.rst'
HOLDER = 'renderdoc'


def _read_profile(file):
    from universal_pipeline import path

    file = path(file)
    if not file.is_file() or file.stat().st_size > 65536:
        raise ValueError('Choose a regular launch profile below64KiB')
    data = json.loads(file.read_text(encoding='utf-8-sig'))
    if data.get('schema') != 'resource-renderdoc-launch-profile-v1':
        raise ValueError('Unknown RenderDoc launch-profile schema')
    executable = path(data['executable'])
    cwd = path(data['working_directory'])
    arguments = data.get('arguments', [])
    if not executable.is_file() or executable.suffix.lower() != '.exe' or not cwd.is_dir():
        raise ValueError('Launch profile executable/working directory is missing')
    if (
        not isinstance(arguments, list)
        or len(arguments) > 64
        or any(not isinstance(a, str) or len(a) > 4096 or any(c in a for c in '\0\r\n') for a in arguments)
    ):
        raise ValueError('Launch profile needs at most64 literal arguments without NUL/newlines')
    arguments = live_other.options(executable, arguments, HOLDER)
    return dict(executable=str(executable), working_directory=str(cwd), arguments=arguments)


def find_renderdoc(explicit=None):
    candidates = []
    if explicit:
        candidates.append(Path(explicit))
    if os.environ.get('RESOURCE_RENDERDOC_PATH'):
        candidates.append(Path(os.environ['RESOURCE_RENDERDOC_PATH']))
    candidates.append(Path(os.environ.get('ProgramFiles', 'C:/Program Files')) / 'RenderDoc/renderdoccmd.exe')
    for candidate in candidates:
        if candidate.is_dir():
            candidate = candidate / 'renderdoccmd.exe'
        if candidate.name.lower() == 'renderdoccmd.exe' and candidate.is_file():
            from universal_pipeline import path

            return path(candidate)
    return None


def _probe(tool):
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    version = subprocess.run([str(tool), 'version'], capture_output=True, timeout=_tool_timeout(), creationflags=flags)
    help_result = subprocess.run(
        [str(tool), 'capture', '--help'], capture_output=True, timeout=_tool_timeout(), creationflags=flags
    )
    text = (help_result.stdout + help_result.stderr).decode(errors='replace')
    if max(len(version.stdout), len(version.stderr), len(help_result.stdout), len(help_result.stderr)) > 65536:
        raise ValueError('RenderDoc version/help output exceeds 64KiB')
    if not all(name in text for name in ('--working-dir', '--capture-file', '--wait-for-exit')):
        raise ValueError('Installed RenderDoc help does not confirm the admitted capture options')
    return dict(
        version=(version.stdout + version.stderr).decode(errors='replace').strip(),
        capture_help_sha256=hashlib.sha256(text.encode()).hexdigest(),
    )


def _existing_target_pids(executable):
    """OS metadata only. A matching existing process must never be reused."""
    import csv
    import io

    basename = Path(executable).name
    if not re.fullmatch(r'[A-Za-z0-9_.-]+\.exe', basename, re.IGNORECASE):
        raise ValueError('Target needs an executable basename safe for an exact tasklist filter')
    tasklist = Path(os.environ['SystemRoot']) / 'System32/tasklist.exe'
    result = subprocess.run(
        [str(tasklist), '/FI', 'IMAGENAME eq ' + basename, '/FO', 'CSV', '/NH'],
        capture_output=True,
        timeout=_tool_timeout(),
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if result.returncode or len(result.stdout) > 1024 * 1024:
        raise ValueError('Cannot safely check for an existing target process; launch refused')
    return [
        int(row[1])
        for row in csv.reader(io.StringIO(result.stdout.decode(errors='replace')))
        if len(row) > 1 and row[0].lower() == basename.lower() and row[1].isdigit()
    ]


def prepare(profile_path, out, renderdoc=None):
    from universal_pipeline import path
    from native_perf_capture import _atomic_json

    profile = _read_profile(profile_path)
    out = path(out)
    if out.exists() or not out.parent.is_dir():
        raise ValueError('RenderDoc output must be a fresh directory beneath an existing parent')
    if shutil.disk_usage(out.parent).free < 4 * 1024**3:
        raise ValueError('RenderDoc requires at least4GiB free-space reserve')
    out.mkdir()
    tool = find_renderdoc(renderdoc)
    facts = _probe(tool) if tool else None
    command = (
        [
            str(tool),
            'capture',
            '--working-dir',
            profile['working_directory'],
            '--capture-file',
            str(out / 'frame'),
            '--wait-for-exit',
            profile['executable'],
            *profile['arguments'],
        ]
        if tool
        else None
    )
    result = dict(
        schema='resource-renderdoc-capture-plan-v1',
        ready=tool is not None,
        renderdoc=str(tool) if tool else None,
        tool_metadata=facts,
        launch=profile,
        command=command,
        output=str(out),
        launch_started=False,
        expected_capture_count=1,
        capture_trigger='Press and release F12 once after the problem is visible; PrintScreen is the alternate default. Follow the actual RenderDoc overlay if your hotkeys were customized.',
        capture_options='Default referenced resources only; no all-resources/all-command-lists/call-stack or continuous capture options enabled.',
        installation=(
            'RenderDoc is missing. Obtain the official Windows64 build from '
            + OFFICIAL_DOWNLOADS
            + '; portable extraction is sufficient. Set RESOURCE_RENDERDOC_PATH to its folder or renderdoccmd.exe. No installation/download was performed.'
            if tool is None
            else None
        ),
        official_sources=[OFFICIAL_RELEASES, OFFICIAL_DOWNLOADS, CLI_REFERENCE, CAPTURE_REFERENCE],
        external_tool_output_hard_bounded=False,
        bounds='Monitor only:2GiB owned-folder threshold and4GiB free reserve. RenderDoc/game may create other files outside this folder; the adapter cannot impose a filesystem quota or intercept external writes.',
        engine_files_changed=False,
        antivirus_changed=False,
    )
    _atomic_json(out / 'renderdoc-plan.json', result)
    return result


def capture(plan, allow_launch=False):
    if not allow_launch:
        raise ValueError('Manual RenderDoc launch requires --allow-launch; the plan alone never launches a target')
    if not plan['ready']:
        raise ValueError(plan['installation'])
    from native_perf_capture import _atomic_json, _guard, _owned_files

    out = Path(plan['output'])
    state = dict(
        schema='resource-renderdoc-status-v1',
        phase='checking-existing-process',
        terminal=False,
        renderdoc_hook_verified=None,
        target_pid=None,
        message='Checking that the target is closed before launching it under RenderDoc',
    )

    def status(phase, message, **values):
        state.update(phase=phase, message=message, **values)
        _atomic_json(out / 'status.json', state)
        print(message, flush=True)

    status(
        'checking-existing-process', 'Checking for an existing game process. No game/debugger launch has occurred yet.'
    )
    started = time.monotonic()
    child = None
    saved = []
    try:
        existing = _existing_target_pids(plan['launch']['executable'])
        if existing:
            state['existing_target_pids'] = existing
            raise ValueError(
                'Close the current '
                + Path(plan['launch']['executable']).name
                + ' normally, then run this capture again. An existing game cannot be reused or assumed RenderDoc-hooked. Nothing was killed or launched.'
            )
        status(
            'launching',
            'RenderDoc is launching a NEW target. Wait for its actual in-game RenderDoc overlay before pressing F12; controller launch alone does not confirm injection.',
        )
        with (out / 'renderdoc.stdout.txt').open('xb') as stdout, (out / 'renderdoc.stderr.txt').open('xb') as stderr:
            child = subprocess.Popen(
                plan['command'],
                cwd=plan['launch']['working_directory'],
                stdout=stdout,
                stderr=stderr,
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
            live_other.follow(plan['launch']['executable'], HOLDER, child.pid, out / 'game.log')
            status(
                'waiting-for-frame',
                'RenderDoc controller started; hook readiness is NOT confirmed by this adapter. In the NEW game, wait for the RenderDoc overlay, then press and release F12 ONCE.',
                controller_pid=child.pid,
            )
            fingerprints = {}
            last_message = ''
            while True:
                try:
                    _guard(out, 2 * 1024**3, 4 * 1024**3)
                except ValueError as error:
                    status(
                        'guard-reached',
                        'Storage guard reached: '
                        + str(error)
                        + '. Stop capturing and close the launched game normally. No game/debugger process was killed.',
                        terminal=True,
                        passed=False,
                    )
                    raise
                files = [(p, size) for p, size in _owned_files(out) if p.suffix.lower() == '.rdc']
                now = time.monotonic()
                for file, size in files:
                    fingerprint = (size, file.stat().st_mtime_ns)
                    old = fingerprints.get(str(file))
                    if old is None or old[0] != fingerprint:
                        fingerprints[str(file)] = (fingerprint, now)
                stable = [(p, s) for p, s in files if s >= 4096 and now - fingerprints[str(p)][1] >= 3]
                if stable and not saved:
                    saved = [dict(path=str(p), bytes=s) for p, s in stable]
                    status(
                        'frame-saved',
                        'Frame file saved. Do not press capture again. Close the game normally to finish this runner.',
                        captures=saved,
                        rdc_semantics_validated=False,
                    )
                if len(files) > 1 and last_message != 'multiple':
                    status(
                        'multiple-frames',
                        'More than one capture file exists. Stop pressing capture; close the game normally. Files are retained.',
                        capture_count=len(files),
                    )
                    last_message = 'multiple'
                if child.poll() is not None:
                    break
                if now - started > 1200:
                    raise TimeoutError(
                        '20-minute monitor deadline reached. Close the launched game normally; no process was killed.'
                    )
                time.sleep(0.5)
        saved = [dict(path=str(p), bytes=s) for p, s in _owned_files(out) if p.suffix.lower() == '.rdc' and s >= 4096]
        passed = child.returncode == 0 and len(saved) == 1
        report = dict(
            schema='resource-renderdoc-capture-v1',
            passed=passed,
            controller_exit=child.returncode,
            captures=saved,
            one_frame_requested=True,
            one_capture_file_verified=len(saved) == 1,
            rdc_semantics_validated=False,
            launch=plan['launch'],
            renderdoc=plan['renderdoc'],
            runtime_debugger_instrumentation=True,
            engine_files_changed=False,
            antivirus_changed=False,
            external_tool_output_hard_bounded=False,
        )
        _atomic_json(out / 'renderdoc-capture.json', report)
        status(
            'completed' if passed else 'failed',
            (
                'SUCCESS: one RDC file saved; open it in RenderDoc for graphics inspection.'
                if passed
                else 'No single completed RDC capture was confirmed; inspect RenderDoc logs.'
            ),
            terminal=True,
            passed=passed,
        )
        return report
    except BaseException as error:
        _atomic_json(
            out / 'renderdoc-capture.json',
            dict(
                schema='resource-renderdoc-capture-v1',
                passed=False,
                error=str(error),
                controller_pid=child.pid if child else None,
                controller_still_running=child is not None and child.poll() is None,
                game_process_killed=False,
                files_deleted=False,
            ),
        )
        status('failed', str(error), terminal=True, passed=False)
        raise


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', required=True)
    parser.add_argument('--out', required=True)
    parser.add_argument('--renderdoc')
    parser.add_argument('--allow-launch', action='store_true')
    args = parser.parse_args(argv)
    plan = prepare(args.profile, args.out, args.renderdoc)
    if not args.allow_launch:
        print(json.dumps(plan))
        return 0 if plan['ready'] else 2
    result = capture(plan, True)
    print(json.dumps(result))
    return 0 if result['passed'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
