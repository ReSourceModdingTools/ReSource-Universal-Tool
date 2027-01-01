"""Original opt-in adapter for the installed Microsoft one-frame DXCAP tool.

Preparing/checking never launches a target. Manual capture uses a visible DXCAP
console so its own exact capture-key prompt remains accessible to the user.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

from foundation.runtime_diagnostics import live_other


def _tool_timeout():
    # universal-settings.json subprocessTimeoutSeconds (None: wait for the tool).
    from universal_worker import settings

    return settings().get('subprocessTimeoutSeconds')
HOLDER = 'dxcap'


def prepare(profile_path, out):
    from universal_pipeline import path
    from native_perf_capture import _atomic_json

    source = path(profile_path)
    if not source.is_file() or source.stat().st_size > 65536:
        raise ValueError('Choose a regular launch profile below64KiB')
    profile = json.loads(source.read_text(encoding='utf-8-sig'))
    if profile.get('schema') != 'resource-dxcap-launch-profile-v1':
        raise ValueError('Unknown DXCAP launch-profile schema')
    executable = path(profile['executable'])
    cwd = path(profile['working_directory'])
    arguments = profile.get('arguments', [])
    if not executable.is_file() or executable.suffix.lower() != '.exe' or not cwd.is_dir():
        raise ValueError('Configured executable/working directory is missing')
    if (
        not isinstance(arguments, list)
        or len(arguments) > 64
        or any(not isinstance(a, str) or len(a) > 4096 or any(c in a for c in '\0\r\n') for a in arguments)
    ):
        raise ValueError('Choose at most64 literal launch arguments without NUL/newlines')
    arguments = live_other.options(executable, arguments, HOLDER)
    tool = Path(os.environ['SystemRoot']) / 'System32/dxcap.exe'
    if not tool.is_file():
        raise ValueError(
            'Microsoft DXCAP is not installed at Windows/System32/dxcap.exe; nothing was installed or launched'
        )
    help_result = subprocess.run(
        [str(tool), '/?'],
        capture_output=True,
        timeout=_tool_timeout(),
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    text = (help_result.stdout + help_result.stderr).decode(errors='replace')
    if (
        help_result.returncode
        or len(text) > 65536
        or not all(item in text for item in ('manual+3', '-terminateonsave', '-file', '-c '))
    ):
        raise ValueError('Installed DXCAP help does not confirm the admitted manual one-frame command')
    out = path(out)
    if out.exists() or not out.parent.is_dir():
        raise ValueError('DXCAP output must be a fresh folder beneath an existing parent')
    if shutil.disk_usage(out.parent).free < 4 * 1024**3:
        raise ValueError('DXCAP needs at least4GiB free-space reserve')
    out.mkdir()
    capture = out / 'frame.vsglog'
    # -c is the last DXCAP option; every subsequent argument belongs to target.
    command = [
        str(tool),
        '-frame',
        'manual+1',
        '-file',
        str(capture),
        '-terminateonsave',
        '-c',
        str(executable),
        *arguments,
    ]
    result = dict(
        schema='resource-dxcap-capture-plan-v1',
        ready=True,
        launch_started=False,
        tool=str(tool),
        installed_help_sha256=hashlib.sha256(text.encode()).hexdigest(),
        output=str(out),
        capture=str(capture),
        command=command,
        launch=dict(executable=str(executable), working_directory=str(cwd), arguments=arguments),
        expected_capture_count=1,
        manual_trigger='After the problem is visible, return to the NEW Microsoft DXCAP console and follow its displayed keystroke prompt. Installed help defines manual+N as manual start followed by N frames; it does not name F12 or another specific key.',
        storage_guard=dict(owned_volume_mib=2048, minimum_free_gib=4, monitor_seconds=900, hard_filesystem_quota=False),
        scope='One manually triggered Direct3D frame. No system-wide GPU usage collection, forced TDR, driver validation, replay, WARP or installation.',
        engine_files_changed=False,
        antivirus_changed=False,
    )
    _atomic_json(out / 'dxcap-plan.json', result)
    (out / 'installed-dxcap-help.txt').write_text(text, encoding='utf-8')
    return result


def capture(plan, allow_launch=False):
    if not allow_launch:
        raise ValueError('Launch requires explicit --allow-launch; --check only prepares a plan')
    from native_renderdoc_capture import _existing_target_pids
    from native_perf_capture import _atomic_json, _guard, _owned_files

    out = Path(plan['output'])
    state = dict(
        schema='resource-dxcap-status-v1', phase='checking-existing-process', terminal=False, capture_hook_verified=None
    )

    def status(phase, message, **values):
        state.update(phase=phase, message=message, **values)
        _atomic_json(out / 'status.json', state)
        print(message, flush=True)

    child = None
    started = time.monotonic()
    try:
        status('checking-existing-process', 'Checking the target is closed. No game or capture has been started yet.')
        existing = _existing_target_pids(plan['launch']['executable'])
        if existing:
            raise ValueError(
                'Close the current '
                + Path(plan['launch']['executable']).name
                + ' normally, then rerun. Existing processes are not captured, reused or killed.'
            )
        _guard(out, 2 * 1024**3, 4 * 1024**3)
        status(
            'launching',
            'Opening a NEW interactive Microsoft DXCAP console and configured game. Controller launch is not graphics-hook confirmation.',
        )
        # A visible, independent console is required for DXCAP's own manual
        # keystroke prompt. No stdin automation or guessed capture hotkey.
        child = subprocess.Popen(
            plan['command'],
            cwd=plan['launch']['working_directory'],
            creationflags=getattr(subprocess, 'CREATE_NEW_CONSOLE', 0),
        )
        live_other.follow(plan['launch']['executable'], HOLDER, child.pid, out / 'game.log')
        status(
            'waiting-for-manual-trigger',
            'Load the problem map in the NEW game. When its broken view is visible, return to the NEW DXCAP console and follow its capture-key prompt. Exactly ONE frame is requested.',
            controller_pid=child.pid,
        )
        while child.poll() is None:
            _guard(out, 2 * 1024**3, 4 * 1024**3)
            if time.monotonic() - started > 900:
                raise TimeoutError(
                    'DXCAP monitor reached15minutes. Close the game/DXCAP console normally; no process was killed.'
                )
            time.sleep(0.5)
        _guard(out, 2 * 1024**3, 4 * 1024**3)
        files = [(p, size) for p, size in _owned_files(out) if p.suffix.lower() == '.vsglog']
        expected = Path(plan['capture'])
        verified = len(files) == 1 and files[0][0] == expected and files[0][1] >= 4096
        # Successful exit is insufficient: require an actual regular nonempty
        # expected capture file, then retain its content fingerprint for analysis.
        digest = None
        if verified:
            hasher = hashlib.sha256()
            with expected.open('rb') as stream:
                while block := stream.read(1024**2):
                    hasher.update(block)
            digest = hasher.hexdigest()
        passed = child.returncode == 0 and verified
        result = dict(
            schema='resource-dxcap-capture-v1',
            passed=passed,
            controller_exit=child.returncode,
            capture=str(expected) if verified else None,
            capture_bytes=expected.stat().st_size if verified else 0,
            capture_sha256=digest,
            one_capture_file_verified=verified,
            vsglog_semantics_validated=False,
            command=plan['command'],
            manual_frame_count=1,
            capture_hook_verified=None,
            engine_files_changed=False,
            antivirus_changed=False,
            processes_killed=False,
            external_tool_output_hard_bounded=False,
        )
        _atomic_json(out / 'dxcap-capture.json', result)
        status(
            'completed' if passed else 'failed',
            (
                'SUCCESS: one nonempty VSGLOG frame file saved. Graphics replay/draw inspection is a separate step.'
                if passed
                else 'FAILED: no single completed nonempty VSGLOG file was confirmed. Controller exit alone is not a capture.'
            ),
            terminal=True,
            passed=passed,
            capture=result['capture'],
        )
        return result
    except BaseException as error:
        _atomic_json(
            out / 'dxcap-capture.json',
            dict(
                schema='resource-dxcap-capture-v1',
                passed=False,
                error=str(error),
                controller_pid=child.pid if child else None,
                controller_still_running=child is not None and child.poll() is None,
                processes_killed=False,
                files_deleted=False,
            ),
        )
        status(
            'failed',
            str(error) + ' No game/debugger process was killed; close any launched console/game normally.',
            terminal=True,
            passed=False,
        )
        raise


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', required=True)
    parser.add_argument('--out', required=True)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--allow-launch', action='store_true')
    args = parser.parse_args(argv)
    if args.check and args.allow_launch:
        raise ValueError('--check and --allow-launch cannot be combined')
    plan = prepare(args.profile, args.out)
    if args.check or not args.allow_launch:
        print(json.dumps(plan))
        return 0
    result = capture(plan, True)
    print(json.dumps(result))
    return 0 if result['passed'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
