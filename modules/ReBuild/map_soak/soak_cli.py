"""Unattended map soak test.

  map-soak plan    --mod MOD [--out FOLDER]   route, items and the generated scripts; starts nothing, installs nothing
  map-soak run     --mod MOD [--out FOLDER]   play the plan in the game and write report.json and report.txt
  map-soak cleanup                            remove the temporary mod an interrupted run left behind

MOD is an installed mod (id or folder name) or a mod folder outside the game, which is installed for the run only.
"""

import argparse
import datetime
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import rut_paths
import rut_scratch

rut_paths.bootstrap()

import universal_mod_files as modfiles  # noqa: E402
import universal_mod_rpak_only as rpak_only  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
from universal_transactions import keeping  # noqa: E402

from foundation.runtime_diagnostics import live_game, live_hold  # noqa: E402
from . import soak_game, soak_map, soak_report, soak_script  # noqa: E402

PROFILE = Path(__file__).resolve().parent / 'soak_profile.json'
STATE_NAME = 'active.json'
HOLDER = 'map-soak'


def _merge(base, extra):
    for key, value in extra.items():
        base[key] = _merge(dict(base[key]), value) if isinstance(value, dict) and isinstance(base.get(key), dict) else value
    return base


def load_profile(path=None, changes=()):
    profile = json.loads(PROFILE.read_text(encoding='utf-8'))
    if path:
        _merge(profile, json.loads(Path(path).read_text(encoding='utf-8-sig')))
    for change in changes:
        name, given, value = change.partition('=')
        node, keys = profile, name.split('.')
        for key in keys[:-1]:
            node = node.get(key) if isinstance(node, dict) else None
        if not given or not isinstance(node, dict) or keys[-1] not in node:
            raise ValueError('Unknown setting in --set: ' + change)
        try:
            node[keys[-1]] = json.loads(value)
        except ValueError:
            node[keys[-1]] = value
    for section, key in (('route', 'fly_speed'), ('route', 'turn_seconds'), ('monitor', 'poll_seconds')):
        if not profile[section][key] > 0:
            raise ValueError(f'{section}.{key} must be above 0')
    return profile


def work_root():
    return rut_paths.WORKSPACE / 'cache' / 'map-soak'


# ---------------------------------------------------------------- the map


def map_names(root):
    """Maps a mod provides: level scripts, loose .bsp files, .bsp files in RPAKs and client VPKs."""
    names = {p.stem for p in (root / 'maps').glob('*.bsp')} | {p.stem for p in (root / 'scripts/levels').glob('*.rson')}
    for path in root.rglob('*.pak000_dir.vpk'):
        found = re.search(r'client_(.+)\.bsp\.pak000_dir\.vpk$', path.name, re.I)
        if found:
            names.add(found.group(1))
    for package in rpak_only.requirements(root).get('files', []):
        names |= {Path(p).stem for p in package['paths'] if re.fullmatch(r'maps/[^/]+\.bsp', p, re.I)}
    return sorted(names)


def map_file(root, name, folder):
    """The .bsp: loose in the mod, else taken out of its RPAK, or out of its VPK by the native host, into folder."""
    loose = root / 'maps' / f'{name}.bsp'
    if loose.is_file():
        return loose
    wanted = re.compile(r'maps/' + re.escape(name) + r'(?:\.bsp(?:\.[0-9a-f]{4}\.bsp_lump)?|_[^/]*\.ent)', re.I)
    found = None
    for pak, member, offset, size in rpak_only.packed_files(root):
        if wanted.fullmatch(member):
            target = Path(folder) / member
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(rpak_only.read_payload(pak, offset, size))
            if member.lower().endswith('.bsp'):
                found = target
    if found:
        return found
    archives = [p for p in root.rglob('*_dir.vpk') if p.name.lower().endswith(f'client_{name}.bsp.pak000_dir.vpk'.lower())]
    if not archives:
        raise ValueError(f'{name} has neither maps/{name}.bsp, loose or in an RPAK, nor a client VPK in {root}')
    if not rut_paths.HOST.is_file():
        raise ValueError('The native host is needed to read a map inside a VPK: ' + str(rut_paths.HOST))
    for archive in archives:
        rows = json.loads(_host('list', str(archive), '--match', name))['assets']
        entries = sorted({row['name'] for row in rows if wanted.fullmatch(row['name'])})
        # Archives with the map's name can hold only additions to it.
        if not any(entry.lower().endswith('.bsp') for entry in entries):
            continue
        selected = [word for entry in entries for word in ('--name-exact', entry)]
        _host('export', str(archive), *selected, '--no-auto-dependencies', '--out', str(folder))
        found = next((p for p in Path(folder).rglob('*.bsp') if p.stem.lower() == name.lower()), None)
        if found:
            return found
    raise ValueError(f'No client VPK in {root} holds maps/{name}.bsp')


def _host(*arguments, timeout=None):
    result = subprocess.run(
        [str(rut_paths.HOST), *arguments],
        capture_output=True,
        timeout=timeout,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if result.returncode:
        detail = (result.stderr or result.stdout).decode('utf-8', 'replace').strip()
        raise RuntimeError(f'{arguments[0]} failed: {detail[-400:]}')
    return result.stdout.decode('utf-8', 'replace')


def mod_scripts(root):
    base = root / 'scripts' / 'vscripts'
    return {
        p.relative_to(base).as_posix(): p.read_text(encoding='utf-8', errors='replace')
        for p in sorted(base.rglob('*'))
        if p.suffix in ('.nut', '.gnut') and p.is_file()
    }


def locate_mod(game, value):
    """(mod folder, installed row or None)."""
    outside = Path(value)
    state = redeploy.scan(game)
    mods = game / redeploy.MODS_DIR
    wanted = {value.casefold()}
    if outside.is_dir():
        path = outside.resolve()
        if not path.is_relative_to(mods.resolve()):
            if not (path / 'mod.vdf').is_file():
                raise ValueError('Not a mod folder (no mod.vdf): ' + str(path))
            return path, None
        wanted = {path.relative_to(mods.resolve()).as_posix().casefold()}
    row = next((m for m in state['mods'] if {str(m['folder']).casefold(), str(m['id']).casefold()} & wanted), None)
    if not row:
        raise ValueError('No installed mod and no mod folder named ' + value)
    return Path(row['path']), row


def make_plan(game, root, name, profile, folder):
    data = soak_map.read_map(map_file(root, name, folder), mod_scripts(root), profile['references'])
    route = soak_map.plan_route(data, profile['route']['cell_size'])
    items = [
        {'kind': kind, 'name': key, 'sources': sorted(sources)}
        for kind, group in (('model', 'script_models'), ('effect', 'effects'), ('sound', 'sounds'))
        for key, sources in sorted(data[group].items())
    ]
    defined = _defined(game)
    respawn = next((c for c in profile['respawn_calls'] if c.split('(')[0].strip() in defined), '')
    files = soak_script.build_mod(profile, route['stops'], items, respawn)
    return data, route, items, files


def _defined(game):
    from universal_reconnect import _game_functions

    return _game_functions(game)[0]


# ---------------------------------------------------------------- the temporary mod


def _strip_status(path, mod_id):
    """Take only our own line out of the mod status list the game rewrote."""
    raw = path.read_bytes()
    kept = [
        line
        for line in raw.splitlines(keepends=True)
        if not re.match(rb'\s*"' + re.escape(mod_id.encode()) + rb'"\s+"[^"]*"\s*$', line, re.I)
    ]
    path.write_bytes(b''.join(kept))


def undo(state):
    """Undo the installs of a run, newest first. A drifted temporary mod loses exactly the files we wrote."""
    game, problems = Path(state['game']), []
    for entry in reversed(state['installs']):
        try:
            redeploy.rollback(game, entry['transaction'])
            continue
        except (ValueError, OSError, RuntimeError) as exc:
            reason = str(exc)
        folder = redeploy.packs.folder(game, entry['folder'])
        try:
            redeploy._game_closed(game)
            for relative in entry['files']:
                (folder / relative).unlink(missing_ok=True)
            for path in sorted((p for p in folder.rglob('*') if p.is_dir()), reverse=True):
                if not any(path.iterdir()):
                    path.rmdir()
            if folder.is_dir() and not any(folder.iterdir()):
                folder.rmdir()
            status = game / redeploy.MODS_DIR / redeploy.STATUS_LIST
            if status.is_file():
                _strip_status(status, entry['id'])
            if folder.exists():
                problems.append(f'{folder} still holds files this run did not write')
        except (ValueError, OSError, RuntimeError) as exc:
            problems.append(f'{entry["folder"]} is still installed: {reason}; {exc}')
    return problems


def _install(state, state_path, game, source, folder):
    with keeping(True):  # the run undoes it
        result = redeploy.install(game, source, folder=folder, enable=True)
    if not result['ok']:
        raise ValueError('; '.join(e['message'] for e in result['errors']))
    state['installs'].append(
        {
            'transaction': result['transaction'],
            'folder': folder,
            'id': modfiles.read_mod_id(Path(source) / 'mod.vdf'),
            'files': [p.relative_to(source).as_posix() for p in Path(source).rglob('*') if p.is_file()],
        }
    )
    state_path.write_text(json.dumps(state, indent=2), encoding='utf-8')


def cleanup():
    path = work_root() / STATE_NAME
    if not path.is_file():
        return {'ok': True, 'message': 'Nothing to clean up'}
    redeploy.configure(None, use_settings=True)
    problems = undo(json.loads(path.read_text(encoding='utf-8')))
    if not problems:
        path.unlink()
    return {'ok': not problems, 'errors': [{'message': p} for p in problems]}


# ---------------------------------------------------------------- after the run


def probe_audio(names, folder, skipped):
    """{event: audible, silent, missing or unknown} from the installed banks, when the native host can tell."""
    if not names:
        return {}
    listing = Path(folder) / 'events.txt'
    listing.write_text('\n'.join(names) + '\n', encoding='utf-8')
    try:
        return {row['event']: row['sound'] for row in json.loads(_host('audio-event-probe', str(listing)))['events']}
    except (OSError, RuntimeError, ValueError, KeyError) as exc:
        skipped.append(f'Whether sounds are silent in their banks: {exc}')
        return {}


def find_crash(result, profile, clean_end):
    files = [
        str(path)
        for session in result['sessions']
        for pattern in profile['crash_files']
        for path in sorted(Path(session).glob(pattern))
    ]
    if not files and result['ended'] not in ('crash', 'hang'):
        return None
    when = 'while quitting, after the test' if clean_end else 'not responding' if result['ended'] == 'hang' else 'during the test'
    if result['ended'] == 'crash' and not result['mounted']:
        when = 'while loading'
    return {'when': when, 'exit_code': result['exit_code'], 'files': files}


def explain_crash(crash, profile, given, folder, skipped):
    """Hand the crash files to the crash explainer when there is one."""
    settings = profile['crash_explainer']
    script = Path(given) if given else rut_paths.script(settings['script']) if settings['script'] else None
    if not crash['files']:
        skipped.append('Crash explanation: the game wrote no crash files')
        return
    if not script or not script.is_file():
        skipped.append('Crash explanation: no crash explainer installed')
        return
    out = Path(folder) / 'crash_explained.json'
    values = {'path': crash['files'][0], 'out': str(out)}
    try:
        result = subprocess.run(
            [sys.executable, str(script), *(part.format(**values) for part in settings['command'])],
            capture_output=True,
            timeout=settings['timeout'],
        )
        crash['explanation'] = str(out)
        crash['explained'] = json.loads(out.read_text(encoding='utf-8'))
    except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
        crash.pop('explanation', None)
        skipped.append(f'Crash explanation: {exc}')
    else:
        if result.returncode:
            skipped.append(f'Crash explanation: the explainer ended with exit code {result.returncode}')


def _narrate(text):
    print(text, file=sys.stderr, flush=True)


def _choose_map(root, asked):
    names = map_names(root)
    if asked:
        if asked.lower() not in (n.lower() for n in names):
            raise ValueError(f'{asked} is not a map of this mod: ' + (', '.join(names) or 'it has none'))
        return asked
    if len(names) != 1:
        raise ValueError('Choose a map with --map: ' + ', '.join(names) if names else f'{root} has no map')
    return names[0]


def run(opts):
    if opts.action == 'cleanup':
        return cleanup()
    profile = load_profile(opts.profile, opts.set)
    redeploy.configure(None, use_settings=True)
    game = redeploy.game_root(opts.game)
    root, installed = locate_mod(game, opts.mod)
    name = _choose_map(root, opts.map)
    stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
    out = Path(opts.out).resolve() if opts.out else work_root() / f'{name}-{stamp}'
    if out.exists() and any(out.iterdir()):
        raise ValueError('Choose an empty output folder: ' + str(out))
    out.mkdir(parents=True, exist_ok=True)
    with rut_scratch.TemporaryDirectory(prefix='rut-soak-') as temporary:
        data, route, items, files = make_plan(game, root, name, profile, temporary)
        plan = {
            'schema': 'resource-map-soak-plan-v1',
            'map': name,
            'mod': str(root),
            'cell_size': route['cell_size'],
            'stops': route['stops'],
            'stops_added_for_models': route['added_for_models'],
            'estimated_seconds': round(soak_map.flight_seconds(route['stops'], profile['route'], profile['probe'])),
            'items': items,
            'placed_models': len(data['models']),
            'soundscapes': {k: sorted(v) for k, v in data['soundscapes'].items()},
            'computed_references': data['computed'],
        }
        (out / 'plan.json').write_text(json.dumps(plan, indent=2), encoding='utf-8')
        mod_files = out / 'mod'
        modfiles.write_tree(mod_files, files)
        brief = {
            'map': name,
            'out': str(out),
            'stops': len(route['stops']),
            'items': len(items),
            'placed_models': len(data['models']),
            'estimated_seconds': plan['estimated_seconds'],
        }
        if opts.action == 'plan':
            return {'ok': True, **brief}
        if installed and installed.get('load_state') != 'enabled':
            raise ValueError(f'The game would not load {installed["id"]}: {installed.get("skip_reason") or installed.get("load_state")}')
        return _play(opts, profile, game, root, installed, data, items, plan, mod_files, out, temporary, brief)


def _play(opts, profile, game, root, installed, data, items, plan, mod_files, out, temporary, brief):
    state_path = work_root() / STATE_NAME
    if state_path.is_file():
        raise ValueError('An earlier soak test was interrupted; run map-soak cleanup first')
    state_path.parent.mkdir(parents=True, exist_ok=True)
    executable = game / (opts.executable or redeploy.game_profile()['executable'])
    if not executable.is_file():
        raise ValueError('Game executable not found: ' + str(executable))
    extra = ' '.join(profile['launch']['extra_options'])

    def begin():
        return live_game.begin(game, plan['map'], extra, holder=HOLDER, executable=executable.name, apart=opts.apart)

    state, skipped = {'game': str(game), 'installs': []}, []
    _narrate(f'{plan["map"]}: {brief["stops"]} stops, {brief["items"]} items, about {brief["estimated_seconds"]} s in the level')
    before = live_hold.take(game, HOLDER, os.getpid())
    try:
        if not installed:
            _install(state, state_path, game, root, root.name)
        _install(state, state_path, game, mod_files, profile['mod']['folder'])
        result = soak_game.run(begin, game, plan['map'], profile['mod']['log_token'], profile['monitor'], narrate=_narrate)
    finally:
        problems = undo(state)
        live_hold.release(game, HOLDER, before)
        if problems:
            _narrate('Cleanup incomplete, run map-soak cleanup: ' + '; '.join(problems))
        else:
            state_path.unlink(missing_ok=True)
    body = soak_report.analyse(result, items, plan['stops'], data, profile)
    soak_report.merge_audio(body, probe_audio([i['name'] for i in items if i['kind'] == 'sound'], temporary, skipped))
    crash = find_crash(result, profile, body['complete'])
    if crash:
        explain_crash(crash, profile, opts.crash_explainer, out, skipped)
    skipped += [f'{c["call"]} in {c["source"]}: argument {c["argument"]} is computed at run time' for c in data['computed']]
    skipped += [f'Soundscape {s}: heard in place, not played on its own' for s in data['soundscapes']]
    report = {
        'schema': 'resource-map-soak-report-v1',
        'map': plan['map'],
        'mod': plan['mod'],
        'command': result.pop('command'),
        'game_run': {k: v for k, v in result.items() if k not in ('lines', 'level_line')},
        **body,
        'crash': crash,
        'cleanup_errors': problems,
        'skipped': skipped,
    }
    report['summary'] = soak_report.summary(report)
    report['passed'] = soak_report.passed(report)
    (out / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    (out / 'report.txt').write_text(soak_report.text(report), encoding='utf-8')
    return {
        'ok': not problems,
        'passed': report['passed'],
        **brief,
        'ended': result['ended'],
        'reason': result['reason'],
        'crash': crash and crash['when'],
        'frames': report['frames'],
        **report['summary'],
        'errors': [{'message': p} for p in problems],
    }


def parser():
    p = argparse.ArgumentParser(
        prog='universal_worker.py map-soak', description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = p.add_subparsers(dest='action', required=True)
    for action, text in (('plan', 'Write the route, items and scripts only'), ('run', 'Play the plan in the game')):
        q = sub.add_parser(action, help=text)
        q.add_argument('--mod', required=True, help='Installed mod id or folder name, or a mod folder outside the game')
        q.add_argument('--map', help='Map name, when the mod has more than 1')
        q.add_argument('--game', help='Game folder (default: found from the RUT settings and launcher libraries)')
        q.add_argument('--out', help='New or empty report folder (default: in the workspace cache)')
        q.add_argument('--profile', help='JSON merged over soak_profile.json')
        q.add_argument('--set', action='append', default=[], metavar='KEY.PATH=VALUE', help='Change 1 profile value')
        if action == 'run':
            q.add_argument('--apart', action='store_true', help='Run beside a game of another folder: on a desktop nobody sees, with settings of its own')
            q.add_argument('--executable', help='Game executable relative to the game folder (default: from the game profile)')
            q.add_argument('--crash-explainer', help='Crash explainer script (default: the profile\'s)')
    sub.add_parser('cleanup', help='Remove what an interrupted run left installed')
    return p


def main(args):
    opts = parser().parse_args(args)
    try:
        result = run(opts)
    except (ValueError, OSError, RuntimeError) as exc:
        result = {'ok': False, 'errors': [{'message': str(exc)}]}
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
