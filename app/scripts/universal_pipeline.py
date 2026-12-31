"""Typed cross-module batch workflows using the existing shared asset graph.

Converters run in isolated worker processes. Workflow documents provide data and
arguments to bundled modules, never shell commands or executable overrides.
Repeated tools are allowed in distinct stages; dependency cycles are rejected.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from concurrent.futures import ThreadPoolExecutor, wait, FIRST_COMPLETED
from pathlib import Path
import argparse, hashlib, json, os, re, subprocess, sys, time
import rut_job_log
import universal_project as graph
import universal_cleanup
import universal_stage_files as stage_files
import universal_project_wires as wiring
from rut_paths import HOST, ROOT, SCRIPTS
import rut_scratch
from universal_batch import worker_limit

SCHEMA = 'resource-workflow-v1'
TOOLS = {
    'maps',
    'retriever',
    'porting',
    'studio',
    'models',
    'shaders',
    'materials',
    'material-buffer',
    'shader-native',
    'shader-design',
    'packing',
    'rui',
    'rui-project',
    'atlas',
    'particles',
    'native-analysis',
}
OUTPUTS = {'--out', '--output', '-o'}
FORBIDDEN = {'--host', '--universal-cli', '--universal-working', '--decoder', '--rsx', '--python', '--repak'}
ACCEPT = {
    'maps': {'source-compiled-map'},
    'retriever': {'package', 'source-package', 'sound-bank', 'audio'},
    'packing': {'build-manifest'},
    'atlas': {'image', 'texture', 'source-texture'},
    'studio': {'qc', 'qc-include', 'smd', 'mesh'},
    'models': {'source-model', 'model', 'rig', 'sequence', 'geometry'},
    'shaders': {'shader'},
    'materials': {'material', 'source-material'},
    'material-buffer': {'shader', 'material-buffer'},
    'shader-native': {'material', 'shader', 'material-buffer'},
    'rui': {'package', 'native-rui-project'},
    'rui-project': {'rui-project'},
    'particles': {'source-particles', 'particle-interchange', 'compiled-effects', 'package'},
}
ACCEPT['shader-design'] = {'shader-design'}
ACCEPT['porting'] = {
    'source-model',
    'model',
    'rig',
    'sequence',
    'material',
    'source-material',
    'texture',
    'source-texture',
    'build-manifest',
}
ACCEPT['native-analysis'] = {
    'source-compiled-map',
    'source-map-collision',
    'map-collision-components',
    'map-brush-components',
    'map-collision-packet',
}


def producer_source(entry):
    """A producer file: absolute, root-relative ('modules/...') or the bare name of a file in scripts."""
    entry = Path(entry)
    return rut_paths.script(entry) if len(entry.parts) == 1 else ROOT / entry


def recipe_fingerprint(files, version='1'):
    """Pin the actual producer sources; no asset copies or parallel cache store."""
    rows = []
    for raw in sorted(set(map(str, files))):
        file = graph._canonical(raw)
        digest, _, identity = graph._fingerprint(file)
        rows.append(dict(path=str(file), sha256=digest, mtime_ns=identity[3]))
    if not rows:
        raise ValueError('A stage recipe needs its implementation files')
    digest = hashlib.sha256(
        json.dumps(dict(version=str(version), files=[(r['path'], r['sha256']) for r in rows]), sort_keys=True).encode()
    ).hexdigest()
    return dict(sha256=digest, version=str(version), files=rows)


def producer_recipe(module, args=(), host=None):
    """Conservative default; callers can pin a narrower known producer cohort."""
    name = {'maps': 'universal_maps.py', 'retriever': 'universal_worker.py'}.get(
        module, 'universal_' + module.replace('-', '_') + '.py'
    )
    selected = rut_paths.script(name)
    files = [selected if selected.is_file() else rut_paths.script('universal_worker.py')]
    # Default entry points conservatively include their implementation cohort.
    # Orchestrators with an exact stage contract can supply a narrower cohort.
    route_code = None
    if module == 'maps' and args:
        # Pin this dispatch branch and its parser, not unrelated map actions.
        import ast

        source = selected.read_text(encoding='utf-8-sig')
        tree = ast.parse(source)
        blocks = []
        action = str(args[0])
        functions = {n.name: n for n in tree.body if isinstance(n, (ast.FunctionDef, ast.ClassDef))}
        for node in ast.walk(tree):
            if not isinstance(node, ast.If):
                continue
            test = node.test
            if (
                isinstance(test, ast.Compare)
                and isinstance(test.left, ast.Attribute)
                and test.left.attr == 'action'
                and any(isinstance(v, ast.Constant) and v.value == action for v in test.comparators)
            ):
                blocks.extend(node.body)
        lines = source.splitlines()
        parser = []
        taking = False
        for line in lines:
            if 'sub.add_parser(' in line:
                if taking:
                    break
                taking = ('add_parser(' + repr(action)) in line or ('add_parser("' + action + '"') in line
            if taking:
                parser.append(line.strip())
        if blocks:
            pending = list(blocks)
            seen = set()
            while pending:
                node = pending.pop()
                for child in ast.walk(node):
                    if isinstance(child, ast.ImportFrom) and child.module:
                        file = rut_paths.script(child.module.replace('.', os.sep) + '.py')
                        if file.is_file():
                            files.append(file)
                    if (
                        isinstance(child, ast.Name)
                        and child.id in functions
                        and child.id not in seen
                        and child.id != 'main'
                    ):
                        seen.add(child.id)
                        blocks.append(functions[child.id])
                        pending.append(functions[child.id])
            route_code = '\n'.join(parser) + '\n' + '\n'.join(ast.dump(n, include_attributes=False) for n in blocks)
    folders = {
        'porting': 'porting',
        'models': 'porting',
        'materials': 'porting',
        'shaders': 'porting',
        'shader-native': 'porting',
        'material-buffer': 'porting',
        'particles': 'porting',
        'packing': 'packing',
        'rui': 'rui',
        'rui-project': 'rui',
        'atlas': 'atlas',
        'shader-design': 'designer',
    }
    folder = next(iter(rut_paths.folders(folders.get(module, module))), ROOT / module)
    if module == 'native-analysis' and args and args[0] == 'bsp-collision':
        files.extend(
            p for pattern in ('map_native_bsp_collision*.py', 'map_world_collision*.py')
            for scripts in rut_paths.folders('scripts') for p in scripts.glob(pattern)
        )
        folder = (rut_paths.ROOT / 'modules/RePort/porting/resource_model')
    if folder.is_dir():
        files.extend(
            p
            for p in folder.rglob('*')
            if p.is_file()
            and p.suffix.lower() in ('.py', '.hlsl', '.cs', '.cpp', '.hpp', '.vert', '.frag')
            and not any(x in ('tests', 'build', '__pycache__') for x in p.relative_to(folder).parts)
        )
    if folders.get(module) == 'designer':
        # The feature library and family skeletons are producer sources of the designers.
        files.extend(p for p in (rut_paths.ROOT / 'engine/res/designer').rglob('*') if p.is_file())
    if host and Path(host).is_file():
        files.append(Path(host))
    native = HOST
    if module == 'maps' and native.is_file() and native not in files:
        files.append(native)
    recipe = recipe_fingerprint(files)
    if route_code is not None:
        for row in recipe['files']:
            if row['path'] == str(selected.resolve()):
                row.update(
                    source_sha256=row['sha256'],
                    sha256=hashlib.sha256(route_code.encode()).hexdigest(),
                    scope='maps:' + str(args[0]),
                )
        recipe['sha256'] = hashlib.sha256(
            json.dumps(
                dict(version=recipe['version'], files=[(r['path'], r['sha256']) for r in recipe['files']]),
                sort_keys=True,
            ).encode()
        ).hexdigest()
    return recipe


# What follows these options is made by the command, or is its cache: it does not change the result.
PRODUCED = {'--out', '--output', '-o', '--parent', '--list', '--report', '--report-dir', '--report_dir', '--work-cache'}


def _cache_arguments(module, args):
    values = list(map(str, args))
    if values[:1] == [module]:
        values = values[1:]
    result = []
    output = False
    for value in values:
        if output:
            result.append('{output}')
            output = False
            continue
        result.append(value)
        output = value in PRODUCED
    return result


def _folder_files(root):
    """Every file below a folder -> its size and time."""
    files = {}
    pending = [root]
    while pending:
        folder = pending.pop()
        try:
            with os.scandir(folder) as entries:
                for entry in entries:
                    if entry.is_symlink() or entry.is_junction():
                        continue
                    if entry.is_dir():
                        pending.append(entry.path)
                    else:
                        info = entry.stat()
                        files[entry.path] = [info.st_size, info.st_mtime_ns]
        except OSError as error:
            files[folder] = [str(error.errno)]
    return files


def _named_files(control, found):
    """The files a control file names, and those that they name; the assets folder of a build manifest is read whole."""
    if control in found:
        return
    files = found[control] = {}
    try:
        if os.path.getsize(control) > graph._ram_bytes():
            return
        pending = [json.loads(Path(control).read_text(encoding='utf-8-sig'))]
    except (OSError, ValueError, RecursionError):
        return
    if isinstance(pending[0], dict) and isinstance(pending[0].get('assetsDir'), str) and pending[0]['assetsDir']:
        folder = str((Path(control).parent / pending[0]['assetsDir']).resolve())
        if folder not in found and os.path.isdir(folder):
            found[folder] = _folder_files(folder)
    seen = set()
    while pending:
        value = pending.pop()
        if isinstance(value, dict):
            pending.extend(value.values())
        elif isinstance(value, list):
            pending.extend(value)
        elif isinstance(value, str) and value not in seen and '\0' not in value and os.path.isabs(value):
            seen.add(value)
            if not os.path.isfile(value):
                continue
            info = os.stat(value)
            files[os.path.normpath(value)] = [info.st_size, info.st_mtime_ns]
            if value.lower().endswith('.json'):
                _named_files(str(Path(value).resolve()), found)


def source_contents(module, args, folders=()):
    """What a command reads through the paths it is given: folder or control file -> its files with size and time.

    folders: more folders, which the job itself reported."""
    found = {}
    for value in [*_cache_arguments(module, args), *folders]:
        if value.startswith('-'):
            option, _, value = value.partition('=')
            if option in PRODUCED:
                continue
        if not value or '\0' in value:
            continue
        if os.path.isdir(value):
            root = str(Path(value).resolve())
            if root not in found:
                found[root] = _folder_files(root)
        elif value.lower().endswith('.json') and os.path.isfile(value):
            _named_files(str(Path(value).resolve()), found)
    return found


def _source_state(contents, outputs):
    """1 hash per folder or control file, without the files the job itself made: those are checked as its outputs."""
    own = {os.path.normcase(p) for p in outputs}
    return {
        root: hashlib.sha256(
            json.dumps(sorted(item for item in files.items() if os.path.normcase(item[0]) not in own)).encode()
        ).hexdigest()
        for root, files in contents.items()
    }


def _result_only_action(module, args):
    values = list(args)
    if values[:1] == [module]:
        values = values[1:]
    return bool(
        values
        and (
            values[0] in ('inspect', 'validate', 'capabilities', 'query', 'check')
            or (module == 'native-analysis' and values[:2] == ['bsp-collision', 'validate'])
        )
    )


def record_successful_job(project, job_id, recipe, result=None, sources=None, files=None):
    """Attach recipe identity to an existing successful graph producer.

    sources: source_contents of the command, taken before it ran. files: what stage_files.made lists.
    Without them an earlier record keeps its own."""
    if not isinstance(recipe, dict) or not re.fullmatch('[a-f0-9]{64}', recipe.get('sha256', '')):
        raise ValueError('Invalid stage recipe fingerprint')
    with graph.update(project) as view:
        job = view.job(job_id)
        if job is None or job.get('status') != 'passed':
            return
        earlier = job.get('stageCache') or {}
        kept = earlier.get('sources', {})
        files = files if files is not None else earlier.get('files')
        if sources is not None:
            rows = view.artifacts(job['outputs'])
            own = [rows[key]['path'] for key in job['outputs']] + stage_files.paths(job['declaredOutputs'], files)
            kept = _source_state(sources, own)
        job['stageCache'] = {
            'version': 1,
            'recipe': recipe,
            'arguments': _cache_arguments(job['module'], job['argv']),
            'sources': kept,
            'files': files,
        }
        try:
            fits = isinstance(result, dict) and len(json.dumps(result, allow_nan=False).encode()) <= 1024**2
        except ValueError:
            fits = False  # a number that JSON does not have
        result = result if fits else earlier.get('result')
        if isinstance(result, dict):
            job['stageCache']['result'] = result


def reuse_successful_job(project, module, action, args, input_paths, *, recipe, cache_mode='auto'):
    """The outputs of a current successful producer, in the folders this command names.

    A job that ran for the same folders answers with its files. The files of one that ran for other folders are put
    into these, which makes another job of the project. When that is not possible the command has to run."""
    if cache_mode not in ('auto', 'off', 'refresh'):
        raise ValueError('Stage cache mode must be auto, off or refresh')
    if cache_mode != 'auto' or not Path(project).is_file():
        return None
    if not isinstance(recipe, dict) or not re.fullmatch('[a-f0-9]{64}', recipe.get('sha256', '')):
        raise ValueError('Invalid stage recipe fingerprint')
    required = {graph._path_id(p) for p in graph._collect(input_paths)}
    from universal_project_hooks import command_paths

    destinations = [str(graph._canonical(p)) for p in command_paths(module, list(map(str, args)))[1]]
    with graph.query(project) as view:
        found = _reusable_job(view, module, action, args, required, recipe, destinations)
    for cached, job, rows, inputs in found:
        if cached is None:
            record_successful_job(project, job['id'], recipe)
        cached = cached or {}
        result = cached.get('result')
        answer = dict(
            exit=0,
            outputs=[r['path'] for r in rows],
            output=next(iter(destinations), None),
            outputs_metadata=[{k: r[k] for k in ('path', 'sha256', 'size', 'kind')} for r in rows],
            cache='hit',
            reused_job_id=job['id'],
            runtime_visual_parity=False,
            seconds=0,
        )
        if _same_paths(job.get('declaredOutputs', []), destinations):
            return dict(answer, result=result)
        try:
            names, renamer, files = stage_files.place(job['declaredOutputs'], destinations, cached.get('files'))
        except stage_files.NotReusable as reason:
            rut_job_log.info(f'The files of project job {job["id"]} cannot be used in this folder: {reason}. They are made again.')
            continue
        placed = [names.get(os.path.normcase(r['path']), r['path']) for r in rows]
        result = renamer.value(result)
        key = graph.start_job(project, module, action, [module, *map(str, args)], inputs, destinations)
        graph.finish_job(project, key, 0, placed, result)
        record_successful_job(project, key, recipe, result, source_contents(module, args, cached.get('sources', {})), files)
        with graph.query(project) as view:
            made = view.by_paths(placed)
        rows = [made[graph.store.path_key(p)] for p in placed]
        return dict(
            answer,
            outputs=placed,
            placed=True,
            result=result,
            outputs_metadata=[{k: r[k] for k in ('path', 'sha256', 'size', 'kind')} for r in rows],
        )
    if getattr(view, 'pending_refresh', None):
        graph.refresh(project, artifact_ids=view.pending_refresh)
    return None


def _same_paths(first, second):
    return list(map(os.path.normcase, map(str, first))) == list(map(os.path.normcase, map(str, second)))


def _produced_values(module, args):
    """What follows the options of PRODUCED, except the cache folder, which is no result."""
    args = list(map(str, args))
    return [value for option, value in zip(args, args[1:]) if option in PRODUCED and option != '--work-cache']


def _known_destinations(module, job, args, destinations):
    """Can the files of the job be found for each option that names a place for them?"""
    old = job.get('declaredOutputs', [])
    if len(old) != len(destinations):
        return False
    for before, now in zip(_produced_values(module, job.get('argv', [])), _produced_values(module, args)):
        below = os.path.normcase(os.path.abspath(now))
        if any(os.path.normcase(d) == below or os.path.normcase(d).startswith(below + os.sep) for d in destinations):
            continue
        # No list of files covers this option: the same place serves when something is there.
        if before != now or not os.path.exists(now):
            return False
    return True


def _reusable_job(view, module, action, args, required, recipe, destinations):
    """Current successful producers of this result: those that ran for the same folders first, then the newest."""
    same, others = [], []
    arguments = _cache_arguments(module, args)
    contents = {}
    checked = {}
    bad = set()

    def current(key, active=None):
        if key in checked:
            return checked[key]
        row = view.artifact(key)
        if row is None or row.get('status') != 'ready':
            checked[key] = False
            return False
        active = set() if active is None else active
        if key in active:
            return False
        active.add(key)
        try:
            file = graph._canonical(row['path'])
            identity = list(graph._identity(file))
            valid = identity == row.get('identity') or graph._fingerprint(file)[0] == row['sha256']
        except (OSError, ValueError):
            valid = False
        if not valid:
            bad.add(key)
        if valid:
            valid = all(current(parent, active) for parent in row.get('inputs', []))
        active.remove(key)
        checked[key] = valid
        return valid

    for job in view.jobs(module=module, action=action, status='passed', reverse=True):
        if _cache_arguments(module, job.get('argv', [])) != arguments:
            continue
        if not required.issubset(job.get('inputs', [])) or not _known_destinations(module, job, args, destinations):
            continue
        cached = job.get('stageCache')
        here = _same_paths(job.get('declaredOutputs', []), destinations)
        if not here and (others or not ((cached or {}).get('files') or {}).get('whole')):
            continue  # 1 job with all its files is enough to fill another folder
        if not job.get('outputs') and not (
            cached and isinstance(cached.get('result'), dict) and _result_only_action(module, args)
        ):
            continue
        if cached:
            if cached.get('recipe', {}).get('sha256') != recipe['sha256']:
                continue
        else:
            # Legacy graph jobs can be reused only when every implementation
            # file demonstrably predates that successful invocation. Changed
            # recipes rerun once and acquire an explicit content fingerprint.
            from datetime import datetime

            try:
                started = datetime.fromisoformat(job['startedUtc']).timestamp() * 1e9
            except (ValueError, KeyError):
                continue
            if not recipe.get('files') or any(r['mtime_ns'] > started for r in recipe['files']):
                continue
        snapshots = job.get('inputSnapshots', {})
        if any(not current(key) or view.artifact(key)['sha256'] != snapshots.get(key) for key in job.get('inputs', [])):
            continue
        if any(not current(key) for key in job['outputs']):
            continue
        rows = [view.artifact(key) for key in job['outputs']]
        # A record names the folders its job reported; they are looked at again with those of the command.
        recorded = (cached or {}).get('sources', {})
        reported = tuple(root for root in recorded if os.path.isdir(root))
        if reported not in contents:
            contents[reported] = source_contents(module, args, reported)
        files = (cached or {}).get('files')
        own = [r['path'] for r in rows] + stage_files.paths(job.get('declaredOutputs', []), files)
        if _source_state(contents[reported], own) != recorded:
            continue
        if not stage_files.unchanged(job.get('declaredOutputs', []), files):
            continue
        inputs = [view.artifact(key)['path'] for key in job.get('inputs', [])]
        (same if here else others).append(
            (cached, dict(job), rows, inputs)
        )
        if same:
            break
    if bad:
        view.pending_refresh = sorted(bad)
    return same or others


def path(raw):
    p = Path(raw).expanduser().absolute()
    if '..' in p.parts:
        raise ValueError('Workflow paths must not traverse parents')
    if any(q.is_symlink() or q.is_junction() for q in (p, *p.parents)):
        raise ValueError('Workflow paths must not traverse reparse points')
    return p.resolve()


def read(file):
    p = path(file)
    if p.stat().st_size > graph._ram_bytes():
        raise ValueError('Workflow control exceeds available RAM')
    return json.loads(p.read_text(encoding='utf-8-sig'))


def save(file, value):
    p = Path(file)
    temporary = p.with_suffix(p.suffix + '.tmp')
    try:
        temporary.write_text(json.dumps(value, indent=2, allow_nan=False), encoding='utf-8')
        rut_scratch.replace(temporary, p)
    finally:
        temporary.unlink(missing_ok=True)


def detect(file):
    p = path(file)
    kind = graph.classify(p)
    version = None
    with p.open('rb') as stream:
        head = stream.read(16)
    if head[:4] == b'IDST':
        version = int.from_bytes(head[4:8], 'little')
    elif head[:4] == b'RPak':
        version = int.from_bytes(head[4:6], 'little')
    elif head[:4] == b'VTF\0':
        version = [int.from_bytes(head[4:8], 'little'), int.from_bytes(head[8:12], 'little')]
    return {'path': str(p), 'kind': kind, 'version': version, 'bindings': graph.bindings_for(kind)}


def validate(plan):
    if not isinstance(plan, dict) or plan.get('schema') != SCHEMA:
        raise ValueError('Invalid workflow schema')
    json.dumps(plan, allow_nan=False)
    root = path(plan['outputRoot'])
    stages = plan.get('stages')
    ids = {}
    if not isinstance(stages, list) or not 1 <= len(stages) <= 128:
        raise ValueError('Workflow requires 1..128 stages')
    for stage in stages:
        key = stage.get('id')
        tool = stage.get('tool')
        if not isinstance(key, str) or not re.fullmatch('[a-zA-Z0-9_-]{1,64}', key) or key in ids:
            raise ValueError('Invalid/duplicate stage identity')
        if tool not in TOOLS:
            raise ValueError('Unknown workflow module')
        if tool == 'native-analysis' and stage.get('args', [])[:1] != ['bsp-collision']:
            raise ValueError(
                'Only the configured bsp-collision map codec is eligible for automatic native-analysis workflows'
            )
        if stage.get('mode', 'each') not in ('each', 'all'):
            raise ValueError('Stage mode must be each or all')
        for field in ('from', 'after', 'inputs', 'kinds'):
            values = stage.get(field, [])
            if (
                not isinstance(values, list)
                or len(values) > 10_000_000
                or any(not isinstance(x, str) or '\0' in x for x in values)
            ):
                raise ValueError('Invalid workflow ' + field)
        suffix = stage.get('outputSuffix', '')
        if suffix and suffix not in graph.ASSET_EXTENSIONS | {'.txt'}:
            raise ValueError('Unsupported output file suffix')
        if not isinstance(stage.get('parameters', {}), dict):
            raise ValueError('Stage parameters must be an object')
        if 'args' in stage:
            args = stage['args']
            if (
                not isinstance(args, list)
                or not args
                or len(args) > 10_000_000
                or any(not isinstance(x, str) or '\0' in x or len(x) > 32768 for x in args)
            ):
                raise ValueError('Invalid workflow argument list')
            for arg in args:
                if arg.split('=', 1)[0] in FORBIDDEN:
                    raise ValueError('Executable overrides are forbidden in workflows')
                if '{output_dir}' in arg and not arg.startswith('{output_dir}/'):
                    raise ValueError('Auxiliary workflow outputs require a confined relative destination')
            if args.count('{output}') != 1:
                raise ValueError('Each stage must declare exactly one fresh output destination')
            output_indices = [i for i, a in enumerate(args) if a in OUTPUTS]
            if (
                len(output_indices) != 1
                or output_indices[0] + 1 >= len(args)
                or args[output_indices[0] + 1] != '{output}'
                or any(a.startswith(('--out=', '--output=', '-o=')) for a in args)
            ):
                raise ValueError('Output overrides must be rejected before starting a workflow')
        ids[key] = stage
    done = set()
    active = set()

    def visit(key):
        if key in active:
            raise ValueError('Cyclic workflow dependencies')
        if key in done:
            return
        if key not in ids:
            raise ValueError('Unknown workflow dependency: ' + key)
        active.add(key)
        for parent in set(ids[key].get('from', []) + ids[key].get('after', [])):
            visit(parent)
        active.remove(key)
        done.add(key)

    for key in ids:
        visit(key)
    for stage in stages:
        for source in stage.get('inputs', []):
            p = path(source)
            if p == root or p.is_relative_to(root):
                raise ValueError('Inputs must be outside the fresh workflow output root')
            if not p.exists():
                raise FileNotFoundError(p)
            if p.is_dir() and root.is_relative_to(p):
                raise ValueError('Output root must not be nested inside a scanned input folder')
    return root


def accepted(stage, kind):
    kinds = stage.get('kinds')
    return kind in (set(kinds) if kinds else ACCEPT[stage['tool']])


def catalog_action(tool, action):
    import universal_worker as worker

    catalog = json.loads((rut_paths.ROOT / 'build/catalog.json').read_text())
    group = next((x for x in catalog['tools'] + catalog.get('auxiliaryTools', []) if x['id'] == tool), None)
    if group is None:
        raise ValueError('Use explicit stage args for this module/action')
    selected = next((x for x in group['actions'] if x['id'] == action), None)
    if selected is None:
        raise ValueError('Unknown ' + tool + ' action: ' + action)
    return selected


def command(stage, inputs, output):
    tool = stage['tool']
    kind = detect(inputs[0])['kind']
    parameters = dict(stage.get('parameters', {}))
    if 'args' in stage:
        args = []
        for item in stage['args']:
            if item == '{inputs}':
                args.extend(map(str, inputs))
            elif item == '{input}':
                if len(inputs) != 1:
                    raise ValueError('Use {inputs} for an all-input stage')
                args.append(str(inputs[0]))
            elif item == '{output}':
                args.append(str(output))
            elif item.startswith('{output_dir}/'):
                relative = item[len('{output_dir}/') :]
                if (
                    not relative
                    or Path(relative).is_absolute()
                    or '..' in Path(relative).parts
                    or '\\' in relative
                    or ':' in relative
                ):
                    raise ValueError('Auxiliary workflow output escaped its fresh job directory')
                args.append(str(output.parent / relative))
            elif '{' in item or '}' in item:
                raise ValueError('Unknown argument placeholder')
            else:
                args.append(item)
        return tool, args
    if tool == 'maps':
        if len(inputs) != 1:
            raise ValueError('Each map stage requires exactly one compiled source map')
        return tool, [stage.get('action', 'inspect'), str(inputs[0]), '--out', str(output)]
    if tool == 'retriever':
        return tool, ['export', *map(str, inputs), '--all', '--with-dependencies', '--out', str(output)]
    if tool == 'packing':
        if len(inputs) != 1:
            raise ValueError('Packing needs one merged build manifest')
        return 'porting', ['pack', '--manifest', str(inputs[0]), '--output', str(output)]
    if tool == 'atlas':
        args = [*map(str, inputs), '--out', str(output)]
        for name, value in parameters.items():
            if name not in {'mode', 'name', 'size', 'width', 'height', 'max-size', 'padding', 'extrusion', 'duration'}:
                raise ValueError('Unknown atlas parameter')
            args += ['--' + name, str(value)]
        return tool, args
    if tool == 'rui-project':
        return tool, [stage.get('action', 'validate'), '--input', str(inputs[0]), '--output', str(output)]
    defaults = {
        'porting': 'port',
        'studio': 'compile',
        'models': 'run',
        'shaders': 'run',
        'materials': 'convert',
        'material-buffer': 'run',
        'shader-design': 'compose',
    }
    if tool == 'particles':
        defaults[tool] = {
            'source-particles': 'inspect',
            'particle-interchange': 'convert',
            'compiled-effects': 'pack',
            'package': 'validate',
        }[kind]
    action = stage.get('action', defaults.get(tool, 'run'))
    spec = catalog_action(tool, action)
    fields = spec['fields']
    values = parameters
    bindings = [b for b in graph.bindings_for(kind) if b['tool'] == tool]
    key = bindings[0]['field'] if bindings else {'particles': 'manifest'}.get(tool, 'source')
    if tool == 'particles':
        key = {'inspect': 'input', 'validate': 'rpak'}.get(action, 'manifest')
    values[key] = [str(p) for p in inputs]
    output_field = next((f for f in fields if f['key'] in ('output', 'out')), None)
    if output_field is None:
        raise ValueError('This action needs explicit workflow args with a fresh output option')
    values[output_field['key']] = str(output)
    if tool == 'materials':
        stem = re.sub('[^a-z0-9_]', '_', inputs[0].stem.lower())[:30] or 'asset'
        values.setdefault('package', 'workflow_' + stem)
        data = graph._json(inputs[0]) if inputs[0].suffix.lower() == '.json' else None
        values.setdefault('material', str(data.get('name', stem)).replace('\\', '/') if data else stem)
    args = list(spec['command'])
    known = {f['key'] for f in fields}
    if set(values) - known:
        raise ValueError('Unknown stage parameters: ' + ', '.join(sorted(set(values) - known)))
    for field in fields:
        name = field['key']
        value = values.get(name)
        if value is None:
            if field['required']:
                raise ValueError('Required stage parameter: ' + name)
            continue
        if field['options'] and field['options'][0].split('=', 1)[0] in FORBIDDEN:
            raise ValueError('Executable overrides are forbidden')
        if field['kind'] == 'boolean':
            if type(value) is not bool:
                raise ValueError('Boolean parameter required: ' + name)
            if value:
                args += field['options'][:1]
            continue
        items = value if isinstance(value, list) else [value]
        if field['choices'] and any(str(x) not in field['choices'] for x in items):
            raise ValueError('Invalid parameter choice: ' + name)
        if field['positional']:
            args.extend(map(str, items))
        elif field['repeat']:
            for item in items:
                args.extend([field['options'][0], str(item)])
        else:
            args.extend([field['options'][0], *map(str, items)])
    return tool, args


def output_suffix(stage, kind):
    if 'outputSuffix' in stage:
        return stage['outputSuffix']
    if stage['tool'] == 'native-analysis':
        return '.json'
    if stage['tool'] == 'particles':
        return '.rpak' if stage.get('action', 'pack' if kind == 'compiled-effects' else '') == 'pack' else '.json'
    return '.json' if stage['tool'] == 'rui-project' else '.uber' if stage['tool'] == 'material-buffer' else ''


class WorkerLifetime:
    """Closing a timed-out/cancelled worker also terminates its descendants."""

    def __init__(self, child, memory_mib=0):
        self.child = child
        self.handle = None
        if os.name != 'nt':
            return
        import ctypes
        from ctypes import wintypes as w

        class Basic(ctypes.Structure):
            _fields_ = [
                ('processTime', ctypes.c_longlong),
                ('jobTime', ctypes.c_longlong),
                ('flags', w.DWORD),
                ('minimum', ctypes.c_size_t),
                ('maximum', ctypes.c_size_t),
                ('active', w.DWORD),
                ('affinity', ctypes.c_size_t),
                ('priority', w.DWORD),
                ('scheduling', w.DWORD),
            ]

        class IO(ctypes.Structure):
            _fields_ = [('counter' + str(i), ctypes.c_ulonglong) for i in range(6)]

        class Limits(ctypes.Structure):
            _fields_ = [
                ('basic', Basic),
                ('io', IO),
                ('processMemory', ctypes.c_size_t),
                ('jobMemory', ctypes.c_size_t),
                ('peakProcess', ctypes.c_size_t),
                ('peakJob', ctypes.c_size_t),
            ]

        k = ctypes.WinDLL('kernel32', use_last_error=True)
        self.kernel = k
        k.CreateJobObjectW.argtypes = [ctypes.c_void_p, w.LPCWSTR]
        k.CreateJobObjectW.restype = w.HANDLE
        k.SetInformationJobObject.argtypes = [w.HANDLE, ctypes.c_int, ctypes.c_void_p, w.DWORD]
        k.AssignProcessToJobObject.argtypes = [w.HANDLE, w.HANDLE]
        k.CloseHandle.argtypes = [w.HANDLE]
        handle = k.CreateJobObjectW(None, None)
        limits = Limits()
        limits.basic.flags = 0x2000
        if memory_mib:
            limits.basic.flags |= 0x200
            limits.jobMemory = memory_mib * 1024 * 1024
        if (
            not handle
            or not k.SetInformationJobObject(handle, 9, ctypes.byref(limits), ctypes.sizeof(limits))
            or not k.AssignProcessToJobObject(handle, int(child._handle))
        ):
            if handle:
                k.CloseHandle(handle)
            child.kill()
            child.wait()
            raise OSError('Cannot establish workflow worker lifetime boundary')
        self.handle = handle

    def close(self):
        if self.handle:
            self.kernel.CloseHandle(self.handle)
            self.handle = None
        elif os.name != 'nt':
            import signal

            try:
                os.killpg(self.child.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass


def execute(job, host, project, timeout, cancel=None, cache_mode='auto'):
    output = path(job['output'])
    args = job['args']
    indices = [i for i, a in enumerate(args) if a in OUTPUTS]
    if len(indices) != 1 or indices[0] + 1 >= len(args) or path(args[indices[0] + 1]) != output:
        raise ValueError('Stage output does not match its isolated destination')
    if any(a.startswith(('--out=', '--output=', '-o=')) or a.split('=', 1)[0] in FORBIDDEN for a in args):
        raise ValueError('Output/executable override rejected')
    if not any(a == str(p) or a.endswith('=' + str(p)) for p in job['inputs'] for a in args):
        raise ValueError('Stage command does not consume its declared inputs')
    for i, a in enumerate(args[:-1]):
        if a in ('--cache', '--cache-dir', '--report', '--report-dir', '--report_dir') and not path(
            args[i + 1]
        ).is_relative_to(output.parent):
            raise ValueError('Auxiliary writes must remain inside the job directory')
        if (
            job['tool'] == 'native-analysis'
            and args[:1] == ['bsp-collision']
            and a
            in (
                '--ir-output',
                '--scene-output',
                '--source-surface-names-output',
                '--experimental-target-components',
                '--experimental-brush-components',
                '--experimental-world-packet',
            )
            and not path(args[i + 1]).is_relative_to(output.parent)
        ):
            raise ValueError('Map collision codec outputs must remain inside the fresh job directory')
    output.parent.mkdir(parents=True, exist_ok=True)
    if job['suffix']:
        output.parent.mkdir(parents=True, exist_ok=True)
    import universal_worker as worker

    log = output.parent / (output.name + '.worker.log')
    with graph.query(project) as view:
        found = view.by_paths(job['inputs'])
    registered = {p: found[k] for p in job['inputs'] if (k := graph.store.path_key(p)) in found}
    if any(p not in registered or registered[p]['status'] != 'ready' for p in job['inputs']):
        raise ValueError('Stale or missing workflow input')
    before = {p: registered[p]['sha256'] for p in job['inputs']}
    started = time.perf_counter()
    with log.open('wb') as stream:
        environment = os.environ.copy()
        environment['RESOURCE_UNIVERSAL_CPU_HINT'] = str(job.get('cpu_hint', 1))
        if cache_mode != 'auto':  # the job itself looks for an earlier result too
            environment['RESOURCE_STAGE_CACHE'] = cache_mode
        child = subprocess.Popen(
            [
                sys.executable,
                '-B',
                str(rut_paths.ROOT / 'app/scripts/universal_worker.py'),
                '--host',
                str(host),
                '--project',
                str(project),
                job['tool'],
                *args,
            ],
            cwd=rut_paths.ROOT,
            stdin=subprocess.DEVNULL,
            stdout=stream,
            stderr=subprocess.STDOUT,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            start_new_session=os.name != 'nt',
            env=environment,
        )
        lifetime = WorkerLifetime(child)
        try:
            while child.poll() is None:
                if (timeout is not None and time.perf_counter() - started > timeout) or (cancel and cancel.exists()):
                    child.kill()
                    child.wait()
                    return {'exit': 124, 'outputs': [], 'error': 'Cancelled or timed out'}
                time.sleep(0.04)
            code = child.returncode
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
            lifetime.close()
    if any(graph._fingerprint(Path(p))[0] != before[str(p)] for p in job['inputs']):
        graph.refresh(project, artifact_ids=[registered[p]['id'] for p in job['inputs']])
        return {'exit': 2, 'outputs': [], 'error': 'Input changed during conversion'}
    with graph.query(project) as view:
        artifacts = view.under([output])
    produced = [
        a
        for a in artifacts
        if a.get('status') == 'ready'
        and a.get('producer')
        and (Path(a['path']) == output or Path(a['path']).is_relative_to(output))
    ]
    if not code and not produced and not _result_only_action(job['tool'], args):
        return {'exit': 2, 'outputs': [], 'error': 'Module returned no registered converted outputs', 'log': str(log)}
    return {
        'exit': code,
        'outputs': [a['path'] for a in produced] if code == 0 else [],
        'seconds': time.perf_counter() - started,
        'log': str(log),
    }


def configured_timeout(key):
    """Seconds from universal-settings.json (RUT_SETTINGS); None means no timeout.

    Keys: jobTimeoutSeconds (workflow producer jobs), subprocessTimeoutSeconds
    (single native/tool runs). Unset by default: work is never cut off by a fixed cap.
    """
    from universal_worker import settings

    value = settings().get(key)
    if value is not None and (type(value) not in (int, float) or value <= 0):
        raise ValueError(f'{key} must be a positive number of seconds')
    return value


@universal_cleanup.tracked(success=lambda report: report.get('passed', False))
def run(plan, project, host, *, workers='auto', timeout=None, runner=None, cache_mode='auto', disposable=False):
    """Run a plan. disposable: RUT chose outputRoot itself, in the cache of the project, so old runs may be deleted."""
    root = validate(plan)
    if cache_mode not in ('auto', 'off', 'refresh'):
        raise ValueError('Stage cache mode must be auto, off or refresh')
    if root.exists():
        previous = read(root / 'workflow-report.json')
        if previous.get('schema') != 'resource-workflow-report-v1' or {
            k: v.get('spec') for k, v in previous.get('stages', {}).items()
        } != {s['id']: s for s in plan['stages']}:
            raise ValueError('Existing workflow output belongs to a different plan')
    timeout = configured_timeout('jobTimeoutSeconds') if timeout is None else timeout
    if timeout is not None and timeout <= 0:
        raise ValueError('Workflow timeout must be positive seconds')
    count = worker_limit(workers)
    started = time.perf_counter()
    if disposable and not root.exists():
        family = hashlib.sha256(
            json.dumps({k: v for k, v in plan.items() if k != 'outputRoot'}, sort_keys=True).encode()
        ).hexdigest()
        universal_cleanup.make_output(
            root,
            'workflow:' + family,
            project=project,
            inputs=[p for stage in plan['stages'] for p in stage.get('inputs', [])],
        )
    root.mkdir(parents=True, exist_ok=True)
    from universal_resources import cpu_budget

    inner_workers = max(1, cpu_budget() // count)
    if not Path(project).exists():
        graph.initialize(project)
    stages = {s['id']: {'spec': s, 'status': 'pending', 'jobs': [], 'skippedInputs': []} for s in plan['stages']}
    report = {
        'schema': 'resource-workflow-report-v1',
        'stages': stages,
        'workers': count,
        'passed': False,
        'cache': dict(mode=cache_mode, hits=0, reruns=0),
    }
    futures = {}
    queue = []
    total = 0
    # The project graph is the source of truth for wires; None when nothing was rewired.
    wires = wiring.Wires.load(project)
    cancel = root / 'CANCEL'

    def invoke(job):
        recipe = producer_recipe(job['tool'], job['args'], host)
        action = job['args'][0] if job['args'] and not job['args'][0].startswith('-') else 'run'
        if job['tool'] == 'atlas':
            action = 'export'
        elif job['tool'] in ('models', 'shaders') and job['args'] and Path(job['args'][0]).is_file():
            action = 'convert'
        found = reuse_successful_job(
            project, job['tool'], action, job['args'], job['inputs'], recipe=recipe, cache_mode=cache_mode
        )
        if found:
            return found
        destination = Path(job['output'])
        if destination.exists():
            import uuid

            old = str(destination)
            destination = destination.with_name(
                destination.stem + '-attempt-' + uuid.uuid4().hex[:12] + destination.suffix
            )
            job['output'] = str(destination)
            job['args'] = [str(destination) if a == old else a for a in job['args']]
        result = (runner or (lambda item: execute(item, host, project, timeout, cancel, cache_mode)))(job)
        result.setdefault('cache', 'rerun')
        if result.get('exit') == 0:
            with graph.query(project) as view:
                by_path = view.by_paths(result.get('outputs', []))
                producers = view.jobs_by_id({row.get('producer') for row in by_path.values()})
            for identity, candidate in producers.items():
                if (
                    candidate
                    and candidate.get('module') == job['tool']
                    and _cache_arguments(job['tool'], candidate.get('argv', []))
                    == _cache_arguments(job['tool'], job['args'])
                ):
                    record_successful_job(project, identity, recipe)
        return result

    def limit_workers(tool, args):
        flag = wiring.WORKER_FLAGS.get(tool)
        if not flag or tool == 'particles' or (tool == 'porting' and args[:1] != ['port']):
            return args
        if flag not in args:
            return [*args, flag, str(inner_workers)]
        from universal_resources import integer

        at = args.index(flag) + 1
        bounded = min(integer(args[at], cpu_budget(), 'Inner workers', inner_workers), inner_workers)
        return [*args[:at], str(bounded), *args[at + 1 :]]

    def import_missing(files):
        with graph.query(project) as view:
            known = view.by_paths(files)
        missing = [p for p in files if graph.store.path_key(p) not in known]
        if missing:
            graph.import_artifacts(project, missing)

    def rewire(job, outside=False):
        # Swap the recipe's command for the one the graph shows, once every file it reads exists.
        args, inputs = wires.resolve(job['role'], outside)
        import_missing(inputs)
        job.update(args=limit_workers(job['tool'], args), inputs=inputs)

    def finish(key, job, result):
        job.pop('role', None)
        job.update(result, status='passed' if result['exit'] == 0 else 'failed')
        if result.get('output'):
            job['result_root'] = result['output']
        report['cache']['hits' if result.get('cache') == 'hit' else 'reruns'] += 1
        print(
            json.dumps(
                {
                    'schema': 'resource-workflow-event-v1',
                    'stage': key,
                    'job': job['id'],
                    'status': job['status'],
                }
            ),
            flush=True,
        )

    def shape():
        return total, len(queue), [s['status'] for s in stages.values()]

    def settle():
        for state in stages.values():
            if state['status'] == 'running' and all(j['status'] in ('passed', 'failed') for j in state['jobs']):
                state['status'] = 'passed' if all(j['status'] == 'passed' for j in state['jobs']) else 'failed'

    def next_job():
        # The first job whose files exist. A rewired job can read a file that another job here still has to make.
        for i, (key, job) in enumerate(queue):
            if 'role' in job:
                try:
                    rewire(job, outside=not any(s['status'] == 'pending' for s in stages.values()))
                except wiring.Waiting:
                    continue
                except Exception as error:
                    queue.pop(i)
                    finish(key, job, {'exit': 2, 'outputs': [], 'error': str(error)})
                    return next_job()
            return queue.pop(i)
        return None

    def materialise(key, state, partial=False):
        """Queue the jobs of a stage; partial takes what its unfinished parents have made so far."""
        nonlocal total
        spec = state['spec']
        candidates = graph._collect(spec.get('inputs', []))
        origin = []
        for parent in spec.get('from', []):
            for item in stages[parent]['jobs']:
                candidates.extend(path(p) for p in item.get('outputs', []))
                origin.append(item['id'])
        done = {tuple(j['recipeInputs']) for j in state['jobs']}
        selected = []
        skipped = []
        for p in sorted(set(candidates)):
            (selected if accepted(spec, detect(p)['kind']) else skipped).append(p)
        state['skippedInputs'] = list(map(str, skipped))
        if not selected:
            if not partial:
                state.update(
                    status='blocked', error='No compatible inputs; select an appropriate action or input kind'
                )
            return False
        import_missing(selected)
        groups = [selected] if spec.get('mode') == 'all' else [[p] for p in selected]
        added = False
        try:
            for inputs in groups:
                if tuple(map(str, inputs)) in done:
                    continue
                total += 1
                identity = hashlib.sha256('\n'.join(map(str, inputs)).encode()).hexdigest()[:16]
                suffix = output_suffix(spec, detect(inputs[0])['kind'])
                output = root / key / identity
                if suffix:
                    output = output / ('result' + suffix)
                tool, args = command(spec, inputs, output)
                job = {
                    'id': key + '-' + identity,
                    'tool': tool,
                    'logicalTool': spec['tool'],
                    'inputs': list(map(str, inputs)),
                    'recipeInputs': list(map(str, inputs)),
                    'output': str(output),
                    'suffix': suffix,
                    'args': args,
                    'status': 'queued',
                    'cpu_hint': inner_workers,
                }
                if wires:
                    role = wires.add(job, [r for r in wires.roles if r.job['id'] in origin])
                    if 'graphJob' in job:
                        job['role'] = role
                if 'role' not in job:
                    job['args'] = limit_workers(tool, args)
                state['jobs'].append(job)
                queue.append((key, job))
                added = True
            if not partial:
                state['status'] = 'running'
        except (ValueError, OSError) as error:
            queue[:] = [(k, j) for k, j in queue if k != key]
            for job in state['jobs']:
                job.pop('role', None)
            state.update(status='failed', error=str(error))
        return added

    def unblock():
        """Only waiting jobs are left. Go on with what is finished, or say why they cannot run."""
        added = False
        for key, state in stages.items():
            spec = state['spec']
            if (
                state['status'] == 'pending'
                and spec.get('mode') != 'all'
                and all(stages[p]['status'] == 'passed' for p in spec.get('after', []))
                and any(j['status'] == 'passed' for p in spec.get('from', []) for j in stages[p]['jobs'])
            ):
                added |= materialise(key, state, partial=True)
        if added:
            return
        # Nothing else can make their files, so the graph decides: a finished file from outside, or a loop.
        for i, (key, job) in enumerate(queue):
            try:
                rewire(job, outside=True)
            except wiring.Waiting:
                continue
            except Exception as error:
                queue.pop(i)
                finish(key, job, {'exit': 2, 'outputs': [], 'error': str(error)})
                return
            job.pop('role')
            return
        for key, job in queue:
            error = 'The jobs of this workflow wait for each other. Change 1 of their wires'
            finish(key, job, {'exit': 2, 'outputs': [], 'error': error})
        queue.clear()

    def publish():
        report['seconds'] = time.perf_counter() - started
        hidden = {'role', 'recipeInputs', 'result_root'}
        shown = {
            k: {**s, 'jobs': [{a: b for a, b in j.items() if a not in hidden} for j in s['jobs']]}
            for k, s in stages.items()
        }
        save(root / 'workflow-report.json', {**report, 'stages': shown})

    with ThreadPoolExecutor(max_workers=count, thread_name_prefix='resource-workflow') as pool:
        try:
            while True:
                progress = shape()
                for key, state in stages.items():
                    if state['status'] != 'pending':
                        continue
                    spec = state['spec']
                    parents = set(spec.get('from', []) + spec.get('after', []))
                    if any(stages[p]['status'] in ('failed', 'blocked') for p in parents):
                        state.update(status='blocked', error='Upstream stage failed')
                        continue
                    if any(stages[p]['status'] != 'passed' for p in parents):
                        continue
                    materialise(key, state)
                while queue and len(futures) < count and not cancel.exists():
                    ready = next_job()
                    if ready is None:
                        break
                    key, job = ready
                    job['status'] = 'running'
                    futures[pool.submit(invoke, job)] = (key, job)
                settle()
                publish()
                if not futures:
                    if not cancel.exists() and (queue or progress != shape()):
                        if queue and progress == shape():
                            unblock()
                        continue
                    if cancel.exists():
                        for state in stages.values():
                            if state['status'] in ('pending', 'running'):
                                state.update(status='blocked', error='Cancelled')
                    break
                done, _ = wait(futures, timeout=0.25, return_when=FIRST_COMPLETED)
                for future in done:
                    key, job = futures.pop(future)
                    try:
                        result = future.result()
                    except Exception as error:
                        result = {'exit': 2, 'outputs': [], 'error': str(error)}
                    finish(key, job, result)
                settle()
        except BaseException:
            cancel.touch()
            raise
    report['passed'] = all(s['status'] == 'passed' for s in stages.values())
    publish()
    for state in stages.values():
        for job in state['jobs']:
            for name in ('role', 'recipeInputs', 'result_root'):
                job.pop(name, None)
    return report


def plan(inputs, steps, output_root):
    batch = False
    if steps == ['auto']:
        kinds = {detect(p)['kind'] for p in graph._collect(inputs) if graph.bindings_for(detect(p)['kind'])}
        if kinds and kinds <= ACCEPT['atlas']:
            steps = ['atlas', 'packing']
        elif kinds and kinds <= ACCEPT['retriever']:
            steps = ['retriever', 'porting', 'packing']
        elif kinds == {'source-compiled-map'}:
            steps = ['maps:inspect']
        elif kinds == {'qc'}:
            steps = ['studio', 'porting', 'packing']
        elif kinds == {'source-particles'}:
            steps = ['particles', 'particles', 'particles']
        elif kinds == {'build-manifest'}:
            steps = ['packing']
        elif kinds == {'rui-project'}:
            steps = ['rui-project']
        elif kinds == {'shader'}:
            steps = ['shaders']
        elif kinds == {'shader-design'}:
            steps = ['shader-design']
        elif kinds and kinds <= ACCEPT['porting']:
            steps = ['porting', 'packing']
            batch = True
        else:
            raise ValueError('These mixed input kinds need an explicit tool chain')
    result = {'schema': SCHEMA, 'outputRoot': str(path(output_root)), 'stages': []}
    for i, step in enumerate(steps):
        tool, _, action = step.partition(':')
        item = {'id': f'step-{i+1}', 'tool': tool}
        if action:
            item['action'] = action
        if i:
            item['from'] = [f'step-{i}']
        else:
            item['inputs'] = list(map(str, inputs))
        if tool == 'atlas':
            item['mode'] = 'all'
        if batch and i == 0:
            item['mode'] = 'all'
        result['stages'].append(item)
    validate(result)
    return result


def main(args, host, project=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='action', required=True)
    p = commands.add_parser('plan')
    p.add_argument('--input', action='append', required=True)
    p.add_argument('--steps', required=True)
    p.add_argument('--output-root', required=True)
    p.add_argument('--out', required=True)
    p = commands.add_parser('run')
    p.add_argument('--workflow', required=True)
    p.add_argument('--workers', default='auto')
    p.add_argument('--timeout', type=int, default=None)
    p.add_argument('--cache-mode', choices=('auto', 'off', 'refresh'), default='auto')
    p = commands.add_parser('inspect')
    p.add_argument('--input', action='append', required=True)
    p = commands.add_parser('resources')
    p.add_argument('--gpu', action='store_true', help='Query vendor-independent DXGI/D3D adapter budgets')
    opt = parser.parse_args(args)
    if opt.action == 'resources':
        from universal_resources import snapshot

        result = snapshot(gpu=opt.gpu)
    elif opt.action == 'plan':
        result = plan(opt.input, opt.steps.split(','), opt.output_root)
        out = path(opt.out)
        if out.exists():
            raise FileExistsError(out)
        out.parent.mkdir(parents=True, exist_ok=True)
        save(out, result)
    elif opt.action == 'inspect':
        result = {
            'schema': 'resource-workflow-discovery-v1',
            'artifacts': [detect(p) for p in graph._collect(opt.input)],
        }
    else:
        if project is None:
            raise ValueError('Select a shared project with --project or the Project workspace')
        result = run(
            read(opt.workflow), project, host, workers=opt.workers, timeout=opt.timeout, cache_mode=opt.cache_mode
        )
    print(json.dumps(result), flush=True)
    return 0 if result.get('passed', True) else 2
