"""Original unattended delivery coordinator over configured Tool producers.

No asset recipes or conversion policies are inferred from map filenames. Existing
project jobs, explicit workflows and source profiles supply those choices.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from contextlib import contextmanager, nullcontext
from pathlib import Path, PurePosixPath
import hashlib
import json
import os
import re
import shutil
import subprocess
import time
import uuid

import rut_processes
import universal_pipeline as pipeline
import universal_project as graph
import universal_cleanup
from universal_map_delivery import EXTENSIONS


@contextmanager
def _resources(options):
    keys = {
        'cpu_threads': 'RESOURCE_UNIVERSAL_CPU_HINT',
        'memory_mib': 'RESOURCE_UNIVERSAL_RAM_MIB',
        'gpu_workers': 'RESOURCE_UNIVERSAL_GPU_WORKERS',
        'vram_mib': 'RESOURCE_UNIVERSAL_VRAM_MIB',
    }
    old = {key: os.environ.get(key) for key in keys.values()}
    for option, key in keys.items():
        value = getattr(options, option, 'auto')
        if value != 'auto':
            os.environ[key] = str(value)
    try:
        yield
    finally:
        for key, value in old.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


def _sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def _same_selection(left, right):
    path_fields = {'profile', 'workflow', 'terminal_stage', 'install_dir', 'document'}
    for key in left.keys() | right.keys():
        a, b = left.get(key), right.get(key)
        if key in path_fields and isinstance(a, str) and isinstance(b, str):
            a, b = (os.path.normcase(os.path.normpath(value)) for value in (a, b))
        if a != b:
            return False
    return True


class Delivery:
    def __init__(self, options, host):
        self.options = options
        self.host = Path(host)
        selected = graph.active_project_path()
        if not selected:
            raise ValueError('Select the shared Tool project before delivering a map')
        self.project = pipeline.path(selected)
        selection = {
            k: getattr(options, k, None)
            for k in ('profile', 'job', 'workflow', 'terminal_stage', 'version', 'folder', 'install_dir', 'document')
        }
        if options.out:
            self.root = pipeline.path(options.out)
        else:
            identity = hashlib.sha256(json.dumps(selection, sort_keys=True).encode()).hexdigest()[:24]
            self.root = graph.cache_path('map-deliveries') / identity
            if not options.resume:
                self.root = self.root / uuid.uuid4().hex[:12]
        self.state_path = self.root / 'delivery-run.json'
        if self.state_path.exists():
            if not options.resume:
                raise ValueError('Delivery already exists; use --resume or a new --out')
            self.state = pipeline.read(self.state_path)
            previous = self.state.get('selection', {})
            # Installation is an optional final destination, not a new asset
            # conversion selection. Allow attaching it to a completed package
            # without replaying publication; never silently retarget an install.
            if (
                self.state.get('schema') == 'resource-map-delivery-run-v1'
                and not previous.get('install_dir')
                and selection.get('install_dir')
                and _same_selection(
                    {k: v for k, v in previous.items() if k != 'install_dir'},
                    {k: v for k, v in selection.items() if k != 'install_dir'},
                )
            ):
                self.state['selection'] = selection
            if self.state.get('schema') != 'resource-map-delivery-run-v1' or not _same_selection(
                self.state.get('selection', {}), selection
            ):
                raise ValueError('Resume selection differs from the configured delivery')
            universal_cleanup.resume_output(self.root)
        else:
            if self.root.exists() and any(self.root.iterdir()):
                raise ValueError('Delivery output contains unrelated files')
            # A folder given with --out belongs to the user and is never registered for the cleanup.
            if not options.out and not self.root.exists():
                family = hashlib.sha256(
                    json.dumps(
                        {k: v for k, v in selection.items() if k not in ('version', 'install_dir')}, sort_keys=True
                    ).encode()
                ).hexdigest()
                universal_cleanup.make_output(self.root, 'map-delivery:' + family, project=self.project)
            self.root.mkdir(parents=True, exist_ok=True)
            self.state = dict(
                schema='resource-map-delivery-run-v1',
                project=str(self.project),
                selection=selection,
                phases={},
                repaired_jobs={},
                relocations={},
                status='running',
                runtime_verified=False,
            )
        # A failed/interrupted producer never commits its temporary alias.
        # Resume from the original configured output, not partial staging.
        recovery = self.root / 'recovered-stages'
        for original, target in list(self.state['relocations'].items()):
            try:
                owner = Path(target).relative_to(recovery).parts[0]
            except (ValueError, IndexError):
                continue
            if owner not in self.state['repaired_jobs']:
                del self.state['relocations'][original]
        self.active = set()
        self.ensured = set()
        self.ensuring = set()
        self.save()

    def save(self):
        pipeline.save(self.state_path, self.state)

    def reload(self):
        # A delivery walks a shared DAG, not a series of independent jobs.
        # Reuse its indexed snapshot until a producer actually changes it.
        token = graph.revision(self.project)
        if getattr(self, '_registry_token', None) == token:
            return
        project = graph.load_project(self.project)
        self.artifacts = {a['id']: a for a in project['artifacts']}
        self.paths = {str(Path(a['path'])).casefold(): a for a in project['artifacts']}
        self.jobs = {j['id']: j for j in project['jobs']}
        self._registry_token = token

    def resolve(self, value):
        self.reload()
        return pipeline.path(self.artifacts[value]['path'] if value in self.artifacts else value)

    def relocate(self, value):
        if not isinstance(value, str):
            return value
        folded = value.replace('\\', '/').casefold()
        for old, new in sorted(self.state['relocations'].items(), key=lambda x: -len(x[0])):
            key = old.replace('\\', '/').casefold()
            if folded == key:
                return new
            if folded.startswith(key.rstrip('/') + '/'):
                return str(Path(new) / value[len(old) :].lstrip('/\\'))
        return value

    def ready(self, row):
        if row.get('status') != 'ready':
            return False
        try:
            return list(graph._identity(Path(row['path']))) == row.get('identity')
        except (OSError, ValueError):
            return False

    def invoke(self, tool, args, label):
        if (self.root / 'CANCEL').exists():
            raise RuntimeError('Delivery cancelled')
        if tool not in pipeline.TOOLS and tool != 'pipeline':
            raise ValueError('Unregistered delivery producer: ' + tool)
        if any(str(arg).split('=', 1)[0] in pipeline.FORBIDDEN for arg in args):
            raise ValueError('Executable overrides are not allowed in delivery jobs')
        logdir = self.root / 'logs'
        logdir.mkdir(exist_ok=True)
        log = logdir / (label + '-' + uuid.uuid4().hex[:8] + '.log')
        command = [str(self.host), '--project', str(self.project), tool, *map(str, args)]
        started = time.monotonic()
        with log.open('wb') as stream:
            child = subprocess.Popen(
                command,
                stdin=subprocess.DEVNULL,
                stdout=stream,
                stderr=subprocess.STDOUT,
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                start_new_session=os.name != 'nt',
            )
            lifetime = pipeline.WorkerLifetime(child)
            try:
                while child.poll() is None:
                    if (
                        time.monotonic() - started > self.options.timeout
                        or log.stat().st_size > 32 * 1024 * 1024
                        or (self.root / 'CANCEL').exists()
                    ):
                        child.kill()
                        child.wait()
                        raise RuntimeError(
                            'Delivery producer cancelled, timed out or exceeded its log budget: ' + str(log)
                        )
                    # Wakes the moment the producer exits instead of sleeping out the poll period.
                    try:
                        child.wait(timeout=0.1)
                    except subprocess.TimeoutExpired:
                        pass
                if child.returncode:
                    action = str(args[0]) if args else ''
                    raise RuntimeError('Delivery producer failed: ' + tool + ' ' + action + '; ' + str(log))
            finally:
                lifetime.close()
        result = None
        for line in reversed(log.read_text(encoding='utf-8', errors='replace').splitlines()):
            try:
                value = json.loads(line)
            except ValueError:
                continue
            if isinstance(value, dict):
                result = value
                break
        if result is None:
            raise ValueError('Producer returned no delivery result: ' + str(log))
        return result

    def ensure(self, value):
        path = self.resolve(self.relocate(str(value)))
        key = str(path).casefold()
        if key in self.ensured or key in self.ensuring:
            return path
        self.ensuring.add(key)
        row = self.paths.get(str(path).casefold())
        try:
            # Finished immutable outputs are delivery inputs in their own
            # right. Their historical conversion staging may be pruned; only
            # rebuild prerequisites when this selected output is unavailable.
            if row and self.ready(row):
                self.ensured.add(key)
                return path
            if row:
                # Changed existing files are new user/source revisions. Never
                # replace an edited recovered map with its original recovery.
                if path.is_file() and list(graph._identity(path)) != row.get('identity'):
                    if row.get('producer'):
                        if self.options.document and path == self.resolve(self.options.document):
                            graph.adopt(self.project, row['id'])
                        else:
                            raise ValueError(
                                'Generated input has deliberate local edits; select its editable document or adopt its '
                                'source revision in the project: '
                                + str(path)
                            )
                    else:
                        graph.import_artifacts(self.project, [path])
                    self.reload()
                    row = self.paths[key]
                for identity in row.get('inputs', []):
                    if identity in self.artifacts:
                        self.ensure(self.artifacts[identity]['path'])
                self.reload()
                row = self.paths.get(key)
            if row and self.ready(row):
                self.ensured.add(key)
                return path
            if row and row.get('producer'):
                self.repair_job(row['producer'])
                path = pipeline.path(self.relocate(str(path)))
            elif not path.is_file():
                raise ValueError('Required source is missing and has no configured producer: ' + str(path))
            elif row and row.get('status') != 'ready':
                raise ValueError('Source is stale and has no configured producer: ' + str(path))
            self.ensured.add(str(path).casefold())
            return path
        finally:
            self.ensuring.remove(key)

    def repair_job(self, key):
        self.reload()
        if key not in self.jobs:
            raise ValueError('Unknown configured project job: ' + key)
        if key in self.active:
            raise ValueError('Cyclic producer dependency: ' + key)
        job = self.jobs[key]
        waiting = time.monotonic()
        while job.get('status') == 'running':
            if (self.root / 'CANCEL').exists() or time.monotonic() - waiting > self.options.timeout:
                raise RuntimeError('Waiting for the configured producer timed out: ' + key)
            live = graph._process_identity(job.get('workerPid', 0)) if job.get('workerPid') else None
            if live is None or live == 'missing':
                graph.refresh(self.project, artifact_ids=[])
                self.reload()
                job = self.jobs[key]
                if job.get('status') == 'running':
                    job = dict(job, status='failed')
                break
            time.sleep(0.5)
            self.reload()
            job = self.jobs[key]
        outputs = [self.artifacts[k] for k in job.get('outputs', []) if k in self.artifacts]
        if job.get('status') == 'passed' and outputs and all(self.ready(a) for a in outputs):
            return
        saved = self.state['repaired_jobs'].get(key)
        if saved:
            self.reload()
            rows = [self.paths.get(str(Path(p)).casefold()) for p in saved['outputs']]
            if rows and all(row and self.ready(row) for row in rows):
                return
        self.active.add(key)
        try:
            for identity in job.get('inputs', []):
                if identity in self.artifacts:
                    self.ensure(self.artifacts[identity]['path'])
            args = list(job.get('argv', []))
            tool = job['module']
            if args[:1] == [tool]:
                args = args[1:]
            if not args:
                raise ValueError('Configured job has no executable Tool action: ' + key)
            if tool == 'maps' and args[0] in (
                'deliver',
                'prepare-source-test',
                'package-source-test',
                'delivery-profile',
            ):
                raise ValueError('Select the map-stage/workflow producer, not a prior delivery coordinator: ' + key)
            indices = [i for i, a in enumerate(args[:-1]) if a in pipeline.OUTPUTS]
            if len(indices) != 1:
                raise ValueError('Configured producer needs one explicit output option: ' + key)
            at = indices[0] + 1
            original = pipeline.path(args[at])
            target = original
            inputs = [str(self.ensure(self.artifacts[k]['path'])) for k in job.get('inputs', []) if k in self.artifacts]
            relocated_args = [self.relocate(a) for a in args]
            recipe = pipeline.producer_recipe(tool, relocated_args, self.host)
            hit = pipeline.reuse_successful_job(
                self.project, tool, job['action'], relocated_args, inputs, recipe=recipe, cache_mode=self.options.cache
            )
            if hit:
                if hit.get('output') and str(original) != hit['output']:
                    self.state['relocations'][str(original)] = hit['output']
                self.state['repaired_jobs'][key] = hit
                self.save()
                return
            if original.exists():
                parent = self.root / 'recovered-stages' / key
                parent.mkdir(parents=True, exist_ok=True)
                target = parent / (
                    uuid.uuid4().hex[:12] + original.suffix if original.suffix else uuid.uuid4().hex[:12]
                )
                self.state['relocations'][str(original)] = str(target)
            target.parent.mkdir(parents=True, exist_ok=True)
            args = [self.relocate(a) for a in args]
            args[at] = str(target)
            result = self.invoke(tool, args, 'recover-' + key[:16])
            self.reload()
            produced = [
                a['path']
                for a in self.artifacts.values()
                if a.get('status') == 'ready' and (Path(a['path']) == target or Path(a['path']).is_relative_to(target))
            ]
            if not produced:
                raise ValueError('Configured producer completed without registered outputs: ' + key)
            owners = {self.paths[str(Path(p)).casefold()].get('producer') for p in produced}
            for owner in owners:
                if owner:
                    pipeline.record_successful_job(self.project, owner, recipe)
            self.state['repaired_jobs'][key] = dict(outputs=produced, result=result)
            self.save()
        except BaseException:
            recovery = self.root / 'recovered-stages' / key
            for original, target in list(self.state['relocations'].items()):
                if Path(target).is_relative_to(recovery):
                    del self.state['relocations'][original]
            self.save()
            raise
        finally:
            self.active.remove(key)

    def workflow(self, raw):
        configured = self.ensure(raw)
        plan = pipeline.read(configured)
        if plan.get('schema') != pipeline.SCHEMA:
            raise ValueError('Choose an existing configured Tool workflow')
        recipes = [
            pipeline.producer_recipe(s['tool'], s.get('args', [s.get('action', '')]), self.host)['sha256']
            for s in plan['stages']
        ]
        fingerprint = hashlib.sha256(json.dumps([_sha(configured), recipes]).encode()).hexdigest()
        if (
            self.options.cache == 'auto'
            and self.state.get('workflow_fingerprint') == fingerprint
            and self.state.get('workflow', {}).get('passed')
            and self.state.get('workflow_terminal')
        ):
            return self.ensure(self.state['workflow_terminal'])
        attempts = self.root / 'workflow'
        attempts.mkdir(exist_ok=True)
        report = pipeline.run(
            dict(plan, outputRoot=str(attempts / uuid.uuid4().hex[:12])),
            self.project,
            self.host,
            workers=self.options.workers,
            timeout=self.options.timeout,
            cache_mode=self.options.cache,
            disposable=not self.options.out,
        )
        self.state['workflow'] = report
        self.save()
        if not report['passed']:
            raise RuntimeError('Configured workflow stopped at its reported unsupported/failed stage')
        stages = []
        for state in report['stages'].values():
            for job in state['jobs']:
                for value in job.get('outputs', []):
                    path = Path(value)
                    if path.suffix.casefold() == '.json' and path.stat().st_size <= graph._ram_bytes():
                        item = graph._json(path)
                        if (
                            item
                            and item.get('schema') == 'resource-map-workflow-stage-v1'
                            and item.get('stage') in (*EXTENSIONS, 'apply-collision')
                        ):
                            stages.append((path, item))
        consumed = {str(Path(v['input']).resolve()).casefold() for _, v in stages if isinstance(v.get('input'), str)}
        terminal = [
            p
            for p, v in stages
            if str(Path(v.get('native', {}).get('output', '')).resolve()).casefold() not in consumed
        ]
        # A sidecar extension can intentionally reuse the same BSP. Select its
        # configured DAG sink, rather than assuming output paths are unique.
        if len(terminal) != 1:
            referenced = {key for item in plan['stages'] for key in item.get('from', []) + item.get('after', [])}
            sink_outputs = {
                str(Path(p))
                for key, state in report['stages'].items()
                if key not in referenced
                for job in state['jobs']
                for p in job.get('outputs', [])
            }
            terminal = [p for p, _ in stages if str(p) in sink_outputs]
        if len(terminal) != 1:
            raise ValueError('Configured workflow has no unique completed map terminal; select --terminal-stage')
        self.state.update(workflow_terminal=str(terminal[0]), workflow_fingerprint=fingerprint)
        self.save()
        return terminal[0]

    def editor_document(self, profile, terminal):
        explicit = self.options.document or next(
            (profile.get(k) for k in ('document', 'recovered_map', 'editable_map') if isinstance(profile.get(k), str)),
            None,
        )
        if explicit:
            return self.ensure(explicit)
        self.reload()
        owner = self.paths.get(str(Path(terminal)).casefold())
        pending = [owner['id']] if owner else []
        seen = set()
        documents = set()
        while pending:
            key = pending.pop()
            if key in seen or key not in self.artifacts:
                continue
            seen.add(key)
            if len(seen) > 100000:
                raise ValueError('Configured map ancestry exceeds project budget')
            row = self.artifacts[key]
            if Path(row['path']).suffix.lower() == '.rmap' and self.ready(row):
                documents.add(row['path'])
            pending.extend(row.get('inputs', []))
            producer = self.jobs.get(row.get('producer'))
            if producer:
                pending.extend(producer.get('inputs', []))
        if len(documents) == 1:
            return Path(next(iter(documents)))
        return None

    def run(self):
        options = self.options
        profile_selection = options.profile
        stage_selection = options.terminal_stage
        workflow_selection = options.workflow
        selected_job = None
        if options.job:
            self.reload()
            selected_job = self.jobs.get(options.job)
            if selected_job is None:
                raise ValueError('Unknown configured project job: ' + options.job)
            argv = selected_job.get('argv', [])

            def option(flag):
                values = [argv[i + 1] for i, a in enumerate(argv[:-1]) if a == flag]
                if len(values) > 1:
                    raise ValueError('Ambiguous configured job option: ' + flag)
                return values[0] if values else None

            profile_selection = profile_selection or option('--profile') or option('--base-profile')
            stage_selection = stage_selection or option('--terminal-stage')
            workflow_selection = workflow_selection or option('--workflow')
        if workflow_selection:
            configured = pipeline.read(self.ensure(workflow_selection)).get('delivery', {})
            if not isinstance(configured, dict):
                raise ValueError('Configured workflow delivery choices must be an object')
            profile_selection = profile_selection or configured.get('profile')
            stage_selection = stage_selection or configured.get('terminal_stage')
        base = self.ensure(profile_selection) if profile_selection else None
        if base:
            profile = pipeline.read(base)
            if profile.get('schema') != 'resource-source-map-test-profile-v1':
                raise ValueError('Selected profile is not a configured source-map delivery')
            # Exact configured dependencies only: no source directory scanning.
            for field in (
                'scene_receipt',
                'scene_bsp',
                'render_receipt',
                'serialization_receipt',
                'model_bindings',
                'material_bindings',
                'bootstrap_receipt',
                'pinned_source_bsp',
                'isolation_receipt',
                'collision_stage',
                *EXTENSIONS.values(),
            ):
                if isinstance(profile.get(field), str):
                    self.ensure(profile[field])
        else:
            profile = {}
        terminal = self.ensure(stage_selection) if stage_selection else None
        if workflow_selection:
            workflow_terminal = self.workflow(workflow_selection)
            if terminal is None:
                terminal = workflow_terminal
        if options.job and not (
            (
                selected_job['module'] == 'maps'
                and selected_job.get('action')
                in ('deliver', 'prepare-source-test', 'package-source-test', 'delivery-profile')
            )
            or (selected_job['module'] == 'pipeline' and workflow_selection)
        ):
            self.repair_job(options.job)
            self.reload()
            job = self.jobs[options.job]
            rows = self.state['repaired_jobs'].get(options.job, {}).get('outputs') or [
                self.artifacts[k]['path'] for k in job.get('outputs', []) if k in self.artifacts
            ]
            choices = []
            for value in rows:
                path = Path(value)
                item = graph._json(path) if path.is_file() and path.suffix.lower() == '.json' else None
                if item and item.get('schema') == 'resource-map-workflow-stage-v1':
                    choices.append(path)
            if terminal is None:
                if len(choices) != 1:
                    raise ValueError('Selected configured job has no unique completed map stage')
                terminal = choices[0]
        if terminal is None:
            field = next((k for k in reversed(list(EXTENSIONS.values())) if profile.get(k)), None)
            value = profile[field] if field else profile.get('collision_stage')
            if not value:
                raise ValueError(
                    'Configured delivery has no final map stage; configure collision/scene production first'
                )
            terminal = self.ensure(value)
        phases = self.state['phases']

        def reusable(key):
            self.reload()
            saved = phases.get(key, {})
            paths = saved.get('delivery_outputs', [])
            return bool(paths) and all(
                (row := self.paths.get(str(Path(p)).casefold())) and self.ready(row) for p in paths
            )

        def complete(key, result, root):
            self.reload()
            result['delivery_outputs'] = [
                a['path']
                for a in self.artifacts.values()
                if a.get('status') == 'ready' and (Path(a['path']) == root or Path(a['path']).is_relative_to(root))
            ]
            if not result['delivery_outputs']:
                raise ValueError('Delivery phase has no registered outputs: ' + key)
            phases[key] = result
            self.save()

        destination = Path(phases.get('profile', {}).get('profile', self.root / 'source-profile.json'))
        if not reusable('profile'):
            if destination.exists():
                destination = self.root / ('source-profile-' + uuid.uuid4().hex[:12] + '.json')
            args = ['delivery-profile', '--terminal-stage', terminal, '--out', destination]
            if base:
                args += ['--base-profile', base]
            if options.version:
                args += ['--version', options.version]
            complete('profile', self.invoke('maps', args, 'profile'), destination)
        effective = pipeline.read(destination)
        name = effective['map_name']
        version = effective.get('map_version')
        if not version:
            raise ValueError('Configured delivery profile needs a release version or --version')
        folder = options.folder or effective.get('mod_folder') or 'ReSource_' + name
        candidate = Path(phases.get('prepare', {}).get('candidate', self.root / 'candidate'))
        packages = Path(self.state.get('package_parent', self.root / 'packages'))
        packages.mkdir(exist_ok=True)
        # A publisher can finish before coordinator bookkeeping is interrupted.
        # Recover its own successful response instead of copying a large map again.
        published = packages / folder
        if not phases.get('package') and published.is_dir():
            self.reload()
            owners = []
            for job in self.jobs.values():
                argv = job.get('argv', [])

                def argument(flag):
                    return next((argv[i + 1] for i, a in enumerate(argv[:-1]) if a == flag), None)

                if (
                    job.get('status') == 'passed'
                    and job.get('module') == 'maps'
                    and 'package-source-test' in argv
                    and argument('--parent')
                    and pipeline.path(argument('--parent')) == packages
                    and argument('--folder') == folder
                    and argument('--profile')
                    and pipeline.path(argument('--profile')) == destination
                ):
                    owners.append(job)
            recovered = None
            if owners:
                for log in sorted((self.root / 'logs').glob('publish-*.log'), reverse=True):
                    if log.stat().st_size > 32 * 1024 * 1024:
                        continue
                    for line in reversed(log.read_text(encoding='utf-8', errors='replace').splitlines()):
                        try:
                            result = json.loads(line)
                        except ValueError:
                            continue
                        native = result.get('native', {}) if isinstance(result, dict) else {}
                        if (
                            native.get('published')
                            and native.get('output')
                            and pipeline.path(native['output']) == published
                        ):
                            recovered = result
                            break
                    if recovered:
                        break
            if recovered:
                owner = max(owners, key=lambda j: j.get('finishedUtc', ''))
                graph.import_artifacts(
                    self.project, [published], producer=owner['id'], input_ids=owner.get('inputs', [])
                )
                complete('package', recovered, published)
        if not reusable('package'):
            if not reusable('prepare'):
                if candidate.exists():
                    candidate = self.root / ('candidate-' + uuid.uuid4().hex[:12])
                complete(
                    'prepare',
                    self.invoke(
                        'maps', ['prepare-source-test', '--profile', destination, '--out', candidate], 'prepare'
                    ),
                    candidate,
                )
            if (packages / folder).exists():
                packages = self.root / ('packages-' + uuid.uuid4().hex[:12])
                packages.mkdir()
            self.state['package_parent'] = str(packages)
            self.save()
            complete(
                'package',
                self.invoke(
                    'maps',
                    [
                        'package-source-test',
                        '--candidate',
                        candidate,
                        '--profile',
                        destination,
                        '--parent',
                        packages,
                        '--folder',
                        folder,
                        '--map',
                        name,
                        '--version',
                        version,
                        *(['--keep-candidate'] if options.keep_candidate else []),
                    ],
                    'publish',
                ),
                packages / folder,
            )
        published = packages / folder
        preview = phases.get('editor_preview', {})
        preview_changed = False
        if preview.get('path'):
            try:
                preview_changed = pipeline.read(preview['path']).get('profile') != str(destination)
            except (OSError, ValueError):
                preview_changed = True
        if getattr(options, 'no_editor_preview', False):
            phases['editor_preview'] = dict(
                status='skipped',
                package=str(published),
                reason='Editor asset companion updates disabled for this delivery',
            )
            self.save()
        elif preview.get('package') != str(published) or preview_changed or preview.get('status') == 'skipped':
            document = self.editor_document(effective, terminal)
            if document:
                try:
                    from universal_map_editor_assets import prepare

                    phases['editor_preview'] = dict(prepare(document, destination, published), package=str(published))
                except (ValueError, OSError) as error:
                    phases['editor_preview'] = dict(status='blocked', package=str(published), error=str(error))
            else:
                phases['editor_preview'] = dict(
                    status='unavailable',
                    package=str(published),
                    reason='No unique editable map in the selected job lineage; select its document to generate editor '
                           'asset aliases',
                )
            self.save()
        if options.install_dir and phases.get('install', {}).get('package') != str(published):
            phases['install'] = dict(
                install_existing(published, options.install_dir, name, self.root / 'CANCEL'), package=str(published)
            )
            self.save()
        self.state.update(
            status='complete', package=str(published), profile=str(destination), map=name, version=version
        )
        self.save()
        return self.state


class GameRunning(ValueError):
    """A program of the game folder runs, so its files cannot be changed now."""


def _game_closed(game_root):
    if os.name != 'nt':
        raise ValueError('Automatic selected-mod installation currently supports Windows only')
    # Each program found gives the path it was started from: the same game in another folder is no reason to wait. One
    # whose path Windows does not tell counts as running here, and a list that fails stops the change.
    # The game executables are the ones installed in the game root that owns the mods folder.
    names = [exe.name for exe in Path(game_root).glob('*.exe')]
    if not names:
        raise ValueError('No game executable found in ' + str(game_root))
    try:
        programs = rut_processes.running(names)
    except OSError as error:
        raise RuntimeError(f'Could not establish whether the game is closed: {error}') from error
    if any(path is None or _started_in(path, game_root) for _, path in programs):
        raise GameRunning('Close the game before installing the selected mod; package remains ready')


def _started_in(program, folder):
    """Whether a running program lies in this folder; yes as long as that cannot be told."""
    if not os.path.isabs(program):
        return True
    try:
        return os.path.samefile(Path(program).parent, folder)
    except OSError:
        return True


def install_existing(source, destination, map_name, cancel):
    """Replace only an explicitly selected, already-owned installed map mod."""
    source = pipeline.path(source)
    destination = pipeline.path(destination)
    _game_closed(destination.parent.parent)
    fresh = not destination.exists()
    if fresh:
        if not destination.parent.is_dir() or destination.parent.name.lower() != 'mods':
            raise ValueError('A new map mod must be installed directly inside the game mods folder')
    elif not destination.is_dir():
        raise ValueError('Selected install destination is not a mod folder')

    files = _owned_files(source, map_name)
    if not fresh:
        # Everything RUT made is written anew, so what is missing there is no loss.
        _owned_files(destination, map_name, complete=False)
    return _replace_installed(source, destination, files, fresh, cancel)


def _fitted_files(root):
    """The files ReDeploy put into an installed mod to fit it to the scripts of its game. It makes them anew after an install."""
    import universal_mod_rebase as rebase
    from universal_redeploy import OVERRIDES_DIR

    return {rebase.BASES, *(f'{OVERRIDES_DIR}/{route}' for route in rebase.read_bases(root))}


def _owned_files(root, map_name, complete=True):
    """Owned file rows of a ReSource map mod; any unowned or unsafe entry stops automatic changes.

    A mod that is about to be replaced need not be complete, one that is installed must be.
    """
    value = pipeline.read(root / 'ReSourceMapMod.json')
    if value.get('schema') != 'resource-map-mod-v1' or value.get('map') != map_name:
        raise ValueError('Selected installed folder is not the same owned map mod')
    files = {row['path']: row for row in value['files']}
    if len(files) != len(value['files']):
        raise ValueError('Duplicate owned map file path')
    for name in files:
        parts = PurePosixPath(name.replace('\\', '/'))
        if parts.is_absolute() or '..' in parts.parts or ':' in name:
            raise ValueError('Unsafe owned mod path')
    actual = set()
    pending = [root]
    while pending:
        for p in pending.pop().iterdir():
            if p.is_symlink() or p.is_junction():
                raise ValueError('Installed mod contains a reparse point')
            if p.is_dir():
                pending.append(p)
            elif p.is_file():
                actual.add(p.relative_to(root).as_posix())
            else:
                raise ValueError('Installed mod contains a nonregular entry')
    owned = {PurePosixPath(name.replace('\\', '/')).as_posix() for name in files} | {'ReSourceMapMod.json'}
    if foreign := sorted(actual - owned - _fitted_files(root)):
        raise ValueError(
            f'The mod folder {root} holds files that RUT did not make, so it was not replaced. '
            'Move them out of it: ' + ', '.join(foreign)
        )
    if complete and (missing := sorted(owned - actual)):
        raise ValueError(f'The map mod {root} is incomplete. Missing files: ' + ', '.join(missing))
    return files


def _each_file(files, work):
    """Run work(name, row) for independent owned files concurrently; first failure wins."""
    from concurrent.futures import FIRST_EXCEPTION, wait
    from universal_resources import file_threads

    if len(files) < 2:
        for name, row in files.items():
            work(name, row)
        return
    with file_threads() as pool:
        futures = [pool.submit(work, name, row) for name, row in files.items()]
        done, pending = wait(futures, return_when=FIRST_EXCEPTION)
        for future in pending:
            future.cancel()
        for future in futures:
            if future in done and future.exception() is not None:
                raise future.exception()


def _stream(source, row, cancel, target=None):
    """Stream-hash source (copying into target when given) and prove it matches its manifest row."""
    if cancel.exists():
        raise RuntimeError('Delivery installation cancelled')
    digest = hashlib.sha256()
    size = 0
    buffer = bytearray(1024 * 1024)
    view = memoryview(buffer)
    with source.open('rb') as src, (target.open('xb') if target else nullcontext()) as dst:
        while read := src.readinto(buffer):
            chunk = view[:read]
            if dst is not None:
                dst.write(chunk)
            digest.update(chunk)
            size += read
    return size == row['bytes'] and digest.hexdigest() == row['sha256']


def _verify_owned(root, files, cancel):
    """Stream-hash every owned file against its manifest row."""

    def verify(name, row):
        if not _stream(root / Path(name), row, cancel):
            raise ValueError('Published mod does not match its manifest: ' + name)

    _each_file(files, verify)


def adopt_in_place(package, map_name, cancel):
    """A published mod that already sits in the game mods folder is installed by registration alone."""
    package = pipeline.path(package)
    if not package.is_dir() or package.parent.name.lower() != 'mods':
        raise ValueError('A map mod is installed in place only directly inside the game mods folder')
    _game_closed(package.parent.parent)
    _verify_owned(package, _owned_files(package, map_name), cancel)
    _name_own_folder(package, package.name)
    return dict(
        installed=str(package),
        game_was_closed=True,
        installed_in_place=True,
        registration=register_mod(package),
    )


def _name_own_folder(root, folder):
    """The engine looks for the level settings of a mod in mods/<folder of the mod>/ inside that mod: give this part of the
    package the name of the folder it is installed in. Without it the map loads and its own models and materials do not."""
    manifest = root / 'ReSourceMapMod.json'
    value = pipeline.read(manifest)
    moved = set()
    for row in value['files']:
        parts = PurePosixPath(row['path'].replace('\\', '/')).parts
        if len(parts) > 2 and parts[0].lower() == 'mods' and parts[1] != folder:
            moved.add(parts[1])
            row['path'] = PurePosixPath(parts[0], folder, *parts[2:]).as_posix()
    if not moved:
        return
    if len(moved) > 1:
        raise ValueError('The map mod holds level settings for more than 1 mod folder: ' + ', '.join(sorted(moved)))
    (root / 'mods' / moved.pop()).rename(root / 'mods' / folder)
    manifest.write_text(json.dumps(value, ensure_ascii=False, separators=(',', ':')), encoding='utf-8', newline='')


def _replace_installed(source, destination, files, fresh, cancel):
    staging =destination.parent / ('.resource-map-install-' + uuid.uuid4().hex)
    backup = destination.parent / ('.resource-map-previous-' + uuid.uuid4().hex)
    staging.mkdir()
    try:
        for parent in sorted({(staging / Path(name)).parent for name in files}):
            parent.mkdir(parents=True, exist_ok=True)

        def install(name, row):
            if not _stream(source / Path(name), row, cancel, staging / Path(name)):
                raise ValueError('Published mod changed during installation: ' + name)

        _each_file(files, install)
        shutil.copyfile(source / 'ReSourceMapMod.json', staging / 'ReSourceMapMod.json')
        _name_own_folder(staging, destination.name)
        _game_closed(destination.parent.parent)
        if fresh:
            staging.rename(destination)
            return dict(
                installed=str(destination),
                game_was_closed=True,
                registration_preserved=False,
                registration=register_mod(destination),
            )
        destination.rename(backup)
        try:
            staging.rename(destination)
        except BaseException:
            backup.rename(destination)
            raise
        # Both paths are literal children reserved by this operation; the old
        # folder was proven to contain only its prior generated mod manifest.
        if backup.parent.resolve() != destination.parent.resolve():
            raise ValueError('Owned install backup escaped destination parent')
        shutil.rmtree(backup)
        return dict(
            installed=str(destination),
            game_was_closed=True,
            registration_preserved=True,
            registration=register_mod(destination),
        )
    finally:
        if staging.exists():
            shutil.rmtree(staging)


def register_mod(destination):
    """Enable the installed mod in the game's mods.vdf list (the SDK loads only listed mods)."""
    found = re.search(r'"id"\s+"([^"\r\n]+)"', (destination / 'mod.vdf').read_text(encoding='utf-8-sig'))
    if not found:
        raise ValueError('Installed mod.vdf has no id to register')
    identity = found.group(1)
    listing = destination.parent / 'mods.vdf'
    if not listing.exists():
        listing.write_text('"ModList"\n{\n\t"' + identity + '"\t\t"1"\n}\n', encoding='utf-8', newline='')
        return dict(id=identity, list=str(listing), added=True)
    text = listing.read_bytes().decode('utf-8-sig')
    listed = re.search(r'^(\s*"' + re.escape(identity) + r'"\s+")([^"\r\n]*)"', text, re.M | re.I)
    if listed:
        # A listed but disabled entry ("0") is not loaded: enable it in place.
        if listed.group(2) != '1':
            listing.write_bytes((text[: listed.end(1)] + '1' + text[listed.end(2) :]).encode('utf-8'))
            return dict(id=identity, list=str(listing), added=False, enabled=True)
        return dict(id=identity, list=str(listing), added=False)
    close = text.rfind('}')
    if close < 0:
        raise ValueError('Game mods.vdf has no mod list to extend')
    line = '\r\n' if '\r\n' in text else '\n'
    head = text[:close]
    if not head.endswith('\n'):
        head += line
    listing.write_bytes((head + '\t"' + identity + '"\t\t"1"' + line + text[close:]).encode('utf-8'))
    return dict(id=identity, list=str(listing), added=True)


def refresh_generated(game):
    """Make the mods anew that ReDeploy generates from all installed ones: the map names, the joined game files and the sounds.

    The map itself is installed by then, so a failure is told and leaves it in place.
    """
    import universal_redeploy as redeploy

    try:
        done = redeploy.merge(game)
    except Exception as error:
        message = f'The map is installed, but what the mods of this game share could not be made anew: {error}'
        print(message, file=sys.stderr)
        return dict(ok=False, warnings=[message])
    for warning in done['warnings']:
        print(warning, file=sys.stderr)
    return dict(ok=True, changed=done['changed'], maps=done.get('map_names', []), warnings=done['warnings'])


def install_published(package, destination, output=None):
    """Direct publication adoption: never resolve conversion ancestry or caches."""
    source = pipeline.path(package)
    destination = pipeline.path(destination)
    # The same folder is in-place adoption (the package was published straight into the game mods folder).
    if source != destination and (source.is_relative_to(destination) or destination.is_relative_to(source)):
        raise ValueError('Published package and installed mod must be separate folders')
    manifest_path = source / 'ReSourceMapMod.json'
    manifest_bytes = manifest_path.read_bytes()
    if len(manifest_bytes) > graph._ram_bytes():
        raise ValueError('Published manifest exceeds available RAM')
    manifest = json.loads(manifest_bytes.decode('utf-8-sig'))
    name, version = manifest.get('map'), manifest.get('map_version')
    if (
        manifest.get('schema') != 'resource-map-mod-v1'
        or not isinstance(name, str)
        or not name
        or not isinstance(version, str)
        or not version
    ):
        raise ValueError('Select a published map package with a named map and version')
    if output is None:
        cache = graph.cache_path('map-installations')
        if cache is None:
            raise ValueError('Select a shared project or provide --out for the install receipt')
        output = cache / (uuid.uuid4().hex + '.json')
    receipt = pipeline.path(output)
    if receipt.exists():
        raise ValueError('Installation receipt already exists; choose a fresh --out')
    receipt.parent.mkdir(parents=True, exist_ok=True)
    cancel = receipt.with_suffix('.cancel')
    if source == destination:
        result = adopt_in_place(source, name, cancel)
    else:
        result = install_existing(source, destination, name, cancel)
    result['generated'] = refresh_generated(destination.parent.parent)
    report = dict(
        schema='resource-map-install-receipt-v1',
        map=name,
        map_version=version,
        package=str(source),
        manifest_sha256=hashlib.sha256(manifest_bytes).hexdigest(),
        upstream_producers_resolved=False,
        upstream_producers_replayed=False,
        **result,
        receipt=str(receipt),
    )
    with receipt.open('x', encoding='utf-8') as stream:
        json.dump(report, stream, indent=2, allow_nan=False)
    return report


@universal_cleanup.tracked(success=lambda report: report.get('status') == 'complete')
def run(options, host):
    if not any((options.profile, options.job, options.workflow, options.terminal_stage)):
        raise ValueError('Choose a configured map profile, job, workflow or terminal stage')
    if not 1 <= options.timeout <= 86400:
        raise ValueError('Delivery timeout must be 1..86400 seconds')
    from universal_resources import integer, cpu_count, memory, MIB

    for key, maximum in (
        ('cpu_threads', cpu_count()),
        ('memory_mib', memory()[0] // MIB),
        ('gpu_workers', 64),
        ('vram_mib', 1048576),
    ):
        integer(getattr(options, key), maximum, key, 1)
    delivery = Delivery(options, host)
    try:
        with _resources(options):
            return delivery.run()
    except Exception as error:
        delivery.state.update(status='blocked', error=str(error))
        delivery.save()
        raise
