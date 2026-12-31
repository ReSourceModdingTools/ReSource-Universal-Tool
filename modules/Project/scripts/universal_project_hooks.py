"""Project observation around existing worker dispatch, without changing codecs.

Only declared input files and explicit generated destinations are observed.
Source directories are never crawled to infer output ownership. Existing worker
stdout remains unchanged; a bounded tail is retained for structured result data.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
import contextlib
import hashlib
import json
import os
import re
import sys
import time

import rut_job_log
import universal_stage_files as stage_files

OUTPUT_OPTIONS = {'--output', '--out', '-o'}
CONTROL_OPTIONS = {'--report', '--report-dir', '--report_dir', '--state'}
REPORT_OPTIONS = {'--report', '--report-dir', '--report_dir'}
PATH_KEYS = {'output', 'out', 'outputDir', 'output_dir', 'assets_dir', 'manifest', 'rpak', 'build'}


def _ram_bytes():
    # Control JSON is read whole: the real bound is the RAM available right now.
    from universal_resources import memory

    return memory()[1]


class ObservedOutput:
    def __init__(self, stream, limit=8 * 1024**2):
        self.stream = stream
        self.limit = limit
        self.parts = []
        self.length = 0

    def write(self, text):
        result = self.stream.write(text)
        if text:
            self.parts.append(text)
            self.length += len(text)
            while self.length > self.limit and len(self.parts) > 1:
                self.length -= len(self.parts.pop(0))
            if self.length > self.limit:
                self.parts = [self.parts[0][-self.limit :]]
                self.length = self.limit
        return result

    def flush(self):
        return self.stream.flush()

    def fileno(self):
        return self.stream.fileno()

    def isatty(self):
        return self.stream.isatty()

    @property
    def encoding(self):
        return getattr(self.stream, 'encoding', 'utf-8')

    def report(self):
        text = ''.join(self.parts).strip()
        # Most workers emit one JSON document; logged workers terminate with a
        # JSON result line. Arbitrary log prose never establishes output paths.
        try:
            value = json.loads(text)
            return value if isinstance(value, dict) else None
        except (ValueError, TypeError):
            pass
        for line in reversed(text.splitlines()):
            if not line.startswith('{'):
                continue
            try:
                value = json.loads(line)
            except ValueError:
                continue
            if isinstance(value, dict) and not value.get('kind'):
                return value
        return None


def read_control(path):
    path = Path(path)
    if not path.is_file() or path.stat().st_size > _ram_bytes():
        return None
    try:
        value = json.loads(path.read_text(encoding='utf-8-sig'))
    except (OSError, ValueError, UnicodeError):
        return None
    return value if isinstance(value, dict) else None


def recipe_conversion(tool, args):
    return tool == 'maps' and args[:1] == ['convert-tf2'] and any(arg.split('=', 1)[0] == '--recipe' for arg in args)


def command_paths(tool, args):
    """Locate explicit command paths without interpreting shell text."""
    inputs = []
    outputs = []
    skip = set()
    codec_outputs = (
        {
            '--source-surface-names-output',
            '--experimental-target-components',
            '--experimental-brush-components',
            '--experimental-world-packet',
            '--ir-output',
            '--scene-output',
        }
        if tool == 'native-analysis' and args[:1] == ['bsp-collision']
        else set()
    )
    for i, arg in enumerate(args):
        for option in OUTPUT_OPTIONS | CONTROL_OPTIONS | codec_outputs:
            if arg == option and i + 1 < len(args):
                skip.add(i + 1)
                if option in OUTPUT_OPTIONS | REPORT_OPTIONS | codec_outputs:
                    outputs.append(Path(args[i + 1]).expanduser().resolve())
                break
            if arg.startswith(option + '='):
                if option in OUTPUT_OPTIONS | REPORT_OPTIONS | codec_outputs:
                    outputs.append(Path(arg.split('=', 1)[1]).expanduser().resolve())
                break
    for i, arg in enumerate(args):
        if i in skip or arg.startswith('-') or '\0' in arg:
            continue
        try:
            path = Path(arg).expanduser()
        except (ValueError, OSError):
            continue
        if path.is_file():
            inputs.append(path.resolve())
        elif path.is_dir():
            # Known project controls are useful inputs; never enumerate all
            # assets merely because a source folder was supplied.
            for name in ('build.json', 'control.json', 'project.json'):
                if (path / name).is_file():
                    inputs.append((path / name).resolve())
            if tool == 'rui' and args[:1] == ['recompile-batch']:
                controls = list(path.glob('*/control.json'))
                inputs.extend(p.resolve() for p in controls)
    if tool == 'maps' and args[:1] == ['convert-tf2']:
        from tfc_job import job_inputs

        inputs.extend(job_inputs(args))
        if recipe_conversion(tool, args):
            # The route tracks its own intermediates. Avoid hashing the entire
            # workspace twice just to observe an unchanged resume.
            outputs = [root / 'conversion.json' for root in outputs]
    if tool == 'maps' and args[:1] == ['serialize-props']:
        outputs.extend(root / 'sprp.bin' for root in list(outputs))
    if tool == 'maps' and args[:1] == ['package-source-test']:
        values = {a: args[i + 1] for i, a in enumerate(args[:-1]) if a in ('--parent', '--folder')}
        if values.get('--parent') and values.get('--folder'):
            parent = Path(values['--parent']).expanduser().resolve()
            output = (parent / values['--folder']).resolve()
            if output.parent != parent:
                raise ValueError('Published map folder must be a direct child of --parent')
            outputs.append(output)
    if tool == 'maps' and args[:1] == ['prepare-editor-preview']:
        values = {a: args[i + 1] for i, a in enumerate(args[:-1]) if a in ('--document', '--profile', '--package')}
        if values.get('--document'):
            document = Path(values['--document']).expanduser().resolve()
            outputs.append(Path(str(document) + '.assets.json'))
        if values.get('--package'):
            # Published manifest owns the provider closure; do not rehash all
            # large RPAKs merely to produce a small editor alias sidecar.
            manifest = Path(values['--package']).expanduser().resolve() / 'ReSourceMapMod.json'
            if manifest.is_file():
                inputs.append(manifest)
    if tool == 'maps' and len(args) == 2 and args[0] in ('cubemap-assets', 'environment-assets'):
        # These producers already declare their destination and inputs in a
        # bounded request. Observe that same declaration automatically rather
        # than requiring a second project-import command after completion.
        control = read_control(args[1]) or {}
        for key in ('out', 'output'):
            if isinstance(control.get(key), str) and control[key]:
                outputs.append(Path(control[key]).expanduser().resolve())
        for key in ('source_bsp', 'inventory', 'material_bindings', 'model_bindings', 'bootstrap'):
            if isinstance(control.get(key), str) and Path(control[key]).is_file():
                inputs.append(Path(control[key]).resolve())
    if tool == 'studio':
        import universal_studio_surfaces

        inputs.extend(universal_studio_surfaces.inputs(args))
    # Native workspaces use a control request rather than repeating all paths.
    if tool == 'shader-native' and len(args) == 2:
        control = read_control(args[1]) or {}
        if args[0] == 'authored-world-blend':
            for layer in control.get('layers', []):
                if not isinstance(layer, dict) or not isinstance(layer.get('material'), str):
                    continue
                material = Path(layer['material']).expanduser().resolve()
                for source in (material, material.with_suffix('.uber')):
                    if source.is_file():
                        inputs.append(source)
                metadata = read_control(material) or {}
                root = Path(layer.get('assets', material.parent)).expanduser().resolve()
                for slot, reference in metadata.get('$textures', {}).items():
                    raw = layer.get('textures', {}).get(slot)
                    source = Path(raw).expanduser().resolve() if raw else (root / reference).with_suffix('.dds')
                    if source.is_file():
                        inputs.append(source)
        for key in ('output', 'out'):
            if isinstance(control.get(key), str) and control[key]:
                outputs.append(Path(control[key]).expanduser().resolve())
        for key in ('source', 'shader', 'buffer', 'uber', 'manifest'):
            if isinstance(control.get(key), str) and Path(control[key]).is_file():
                inputs.append(Path(control[key]).resolve())
        for texture in control.get('textures', []):
            if isinstance(texture, dict) and isinstance(texture.get('dds'), str) and Path(texture['dds']).is_file():
                inputs.append(Path(texture['dds']).resolve())
    if tool == 'packing':
        action = args[0] if args else ''
        state_path = next((args[i + 1] for i, a in enumerate(args[:-1]) if a == '--state'), None)
        state = read_control(state_path) if state_path else None
        if state:
            if action == 'build' and state.get('outputDir'):
                outputs.append(Path(state['outputDir']).resolve())
            for entry in state.get('entries', []):
                if isinstance(entry, dict) and isinstance(entry.get('source'), str) and Path(entry['source']).is_file():
                    inputs.append(Path(entry['source']).resolve())
        request_path = next((args[i + 1] for i, a in enumerate(args[:-1]) if a == '--request'), None)
        request = read_control(request_path) if request_path else None
        if request and action == 'save' and request.get('path'):
            outputs.append(Path(request['path']).resolve())
    if tool == 'porting' and args[:1] == ['pack'] and not outputs:
        manifest_path = next((args[i + 1] for i, a in enumerate(args[:-1]) if a == '--manifest'), None)
        manifest = read_control(manifest_path) if manifest_path else None
        if manifest and manifest.get('outputDir'):
            path = Path(manifest['outputDir'])
            outputs.append(
                (Path(manifest_path).resolve().parent / path).resolve() if not path.is_absolute() else path.resolve()
            )
    return list(dict.fromkeys(inputs)), list(dict.fromkeys(outputs))


def output_roots(tool, args, initial):
    """Resolve build destinations after a packing state was updated by a job."""
    _, discovered = command_paths(tool, args)
    return list(dict.fromkeys([*initial, *discovered]))


def report_output_roots(report, known, started):
    """Output roots a producer resolved itself (no explicit destination option).

    Only a report's own `output` path counts, and only when this invocation
    created it, so a pre-existing folder is never adopted wholesale."""
    value = report.get('output') if isinstance(report, dict) else None
    if not isinstance(value, str) or not value:
        return []
    path = Path(value).resolve()
    if any(path == Path(p).resolve() or Path(p).resolve() in path.parents for p in known):
        return []
    try:
        info = path.stat()
    except OSError:
        return []
    created = getattr(info, 'st_birthtime_ns', None) or (info.st_ctime_ns if os.name == 'nt' else None)
    return [path] if created is not None and created >= started else []


def _stable_digest(path):
    def identity():
        s = path.stat()
        return s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns

    before = identity()
    with path.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    if identity() != before:
        raise ValueError('Generated destination changed during observation: ' + str(path))
    return digest


def _files_below(root, extensions):
    """The real paths of the files of these types below a real folder. Links are not followed.

    The folder is resolved and no link is entered, so every path found is a real path too. The listing itself says
    what is a link: asking the disk for each file again costs more than reading a small asset."""
    folders = [root]
    while folders:
        with os.scandir(folders.pop()) as entries:
            for entry in sorted(entries, key=lambda item: item.name):
                link = entry.is_symlink() or entry.is_junction()
                if entry.is_dir(follow_symlinks=False):
                    if not link and entry.name not in {'.git', '__pycache__', '.cache'}:
                        folders.append(entry.path)
                elif Path(entry.name).suffix.lower() in extensions:
                    if link:
                        raise ValueError('Generated artifact cannot be a link')
                    yield Path(entry.path)


def _destination_files(api, outputs):
    """Bounded enumeration of explicit output destinations, including plain folders."""
    selected = {}
    for raw in dict.fromkeys(outputs):
        path = Path(raw)
        if not path.exists():
            continue
        if path.is_symlink() or path.is_junction():
            raise ValueError('Generated destination cannot be a link')
        root = path.resolve()
        if root.is_file():
            candidates = [root]
        elif root.is_dir():
            candidates = _files_below(root, getattr(api, 'ASSET_EXTENSIONS', set()))
        else:
            continue
        selected.update((os.path.normcase(str(file)), file) for file in candidates)
    files = list(selected.values())
    return [file for file, kind in zip(files, api.ordered_io(api.classify, files)) if kind != 'metadata']


def snapshot_outputs(api, outputs, inputs=()):
    excluded = {os.path.normcase(str(Path(p).resolve())) for p in inputs}
    return {
        path: _stable_digest(path)
        for path in _destination_files(api, outputs)
        if os.path.normcase(str(path)) not in excluded
    }


def changed_outputs(api, outputs, before, inputs=()):
    excluded = {os.path.normcase(str(Path(p).resolve())) for p in inputs}
    changed = []
    for path in _destination_files(api, outputs):
        if os.path.normcase(str(path)) in excluded:
            continue
        # A new artifact receives its complete hash in graph publication. Only
        # pre-existing destinations need a second read to prove byte changes.
        if path not in before or _stable_digest(path) != before[path]:
            changed.append(path)
    return changed


def _report_summary(report):
    # Graph finish must not re-add unchanged paths from a tool's report after
    # observation has selected the exact files this invocation actually changed.
    if not isinstance(report, dict):
        return None
    return {
        k: report[k]
        for k in ('schema', 'status', 'passed', 'valid', 'asset_count')
        if k in report and isinstance(report[k], (str, int, bool))
    }


def _registered_inputs(api, project, job, inputs):
    result = set(inputs)
    if hasattr(api, 'job_input_paths'):
        result.update(p.resolve() for p in api.job_input_paths(project, job))
    elif hasattr(api, 'load_project'):
        state = api.load_project(project)
        by_id = {a['id']: a for a in state['artifacts']}
        owner = next(j for j in state['jobs'] if j['id'] == job)
        result.update(Path(by_id[key]['path']).resolve() for key in owner['inputs'])
    return result


def receipt_documents(outputs, report):
    """The report of a job and the receipts it left in its output folders."""
    roots = {p for p in outputs if p.is_dir()}
    bases = set(roots)
    if isinstance(report, dict):
        for key in ('manifest', 'report', 'run', 'project'):
            raw = report.get(key)
            if not isinstance(raw, str):
                continue
            path = Path(raw).resolve()
            if path in roots or not roots.isdisjoint(path.parents):
                bases.add(path if path.is_dir() else path.parent)
    documents = [report] if isinstance(report, dict) else []
    for base in bases:
        for relative in (
            'model-conversion.json',
            'conversion.json',
            'assets/conversion.json',
            'report.json',
            '.port-reports/source-evidence.json',
            'source_inputs/batch/.port-reports/source-evidence.json',
            'source-files.json',
        ):
            document = read_control(base / relative)
            if document is not None:
                documents.append(document)
    return roots, documents


def reported_folders(outputs, report):
    """Folders a job searched, by its own account: a file that is new there can change the result."""
    _, documents = receipt_documents(outputs, report)
    return [
        raw
        for document in documents
        for raw in document.get('source_folders') or []
        if isinstance(raw, str) and Path(raw).is_absolute()
    ]


def receipt_inputs(outputs, report):
    """Read exact dependency declarations, never arbitrary source directories."""
    roots, documents = receipt_documents(outputs, report)
    expected = {}

    def add(raw, digest=None):
        if not isinstance(raw, str) or not Path(raw).is_absolute():
            return
        path = Path(raw).resolve()
        if path in roots or not roots.isdisjoint(path.parents):
            return
        if not path.is_file():
            return
        if digest is not None and (not isinstance(digest, str) or re.fullmatch('[0-9a-fA-F]{64}', digest) is None):
            return
        if path in expected and digest and expected[path] not in (None, digest.lower()):
            raise ValueError('Conflicting declared source hashes: ' + str(path))
        expected[path] = digest.lower() if digest else expected.get(path)

    def unchanged(raw, seen):
        """The file is registered as it is now, so it has to be the one the job read."""
        if 'mtime_ns' not in seen or not isinstance(raw, str) or not Path(raw).is_absolute():
            return
        try:
            now = Path(raw).stat()
        except FileNotFoundError:
            raise ValueError('Source was removed while the job ran: ' + raw) from None
        if (now.st_size, now.st_mtime_ns) != (seen.get('size'), seen['mtime_ns']):
            raise ValueError('Source changed while the job ran: ' + raw)

    for document in documents:
        for raw in document.get('source_export_receipts', []):
            add(raw)
        # Native stage receipts expose their immediate input explicitly; retain
        # its provenance automatically without rescanning source directories.
        for key, digest in (('input', 'input_sha256'), ('source_bsp', 'source_sha256')):
            if isinstance(document.get(key), str):
                add(document[key], document.get(digest))
        inputs = document.get('inputs')
        if isinstance(inputs, dict):
            for raw, value in inputs.items():
                if isinstance(value, str):
                    add(raw, value)
                elif isinstance(value, dict):
                    add(raw, value.get('sha256'))
                    unchanged(raw, value)
        # An inspection has no output folder: its rows are the files it read.
        for row in document.get('rows') or []:
            if isinstance(row, dict) and isinstance(row.get('fingerprint'), dict):
                add(row.get('path'))
                unchanged(row.get('path'), row['fingerprint'])
        for row in document.get('included_models', []):
            if isinstance(row, dict):
                add(row.get('source'), row.get('sha256'))
        # Export evidence is path -> native-asset identity + exact source hash.
        for raw, value in document.items():
            if isinstance(value, dict) and value.get('sha256') and value.get('type'):
                add(raw, value['sha256'])
    return expected


def attach_receipt_inputs(api, project, job, outputs, report):
    expected = receipt_inputs(outputs, report)
    if not expected:
        return
    api.attach_job_inputs(
        project, job, list(expected), expected_hashes={str(path): digest for path, digest in expected.items() if digest}
    )


def _checkpoint_port_inputs(tool, args):
    """Only the map route owns this fresh staging tree and its .tfc manifest."""
    marker = os.environ.get('RESOURCE_MAP_CHECKPOINT_ROOT')
    if (
        not marker
        or tool != 'porting'
        or args[:1] != ['port']
        or '--pack' not in args
        or os.environ.get('RESOURCE_STAGE_CACHE') != 'off'
    ):
        return None
    root = Path(marker).resolve()
    source = root / 'model-export'
    receipt = source / 'resource-export.json'
    checkpoint = read_control(root / '.tfc' / 'model-export.json') or {}
    if (
        checkpoint.get('stage') != 'model-export'
        or checkpoint.get('status') != 'done'
        or Path(args[1]).resolve() != source
        or not receipt.is_file()
    ):
        return None
    inputs, outputs = command_paths(tool, args)
    if outputs != [root / 'porting'] or outputs[0].exists():
        return None
    return [*inputs, receipt]


def _dispatch_code(dispatch):
    try:
        result = dispatch()
        return 0 if result is None else int(result)
    except SystemExit as error:
        return 0 if error.code is None else error.code if isinstance(error.code, int) else 1


def invoke(project_path, tool, args, dispatch):
    """Record a successful or failed producer; preserve the backend's exit code."""
    # Checkpoints.stage validates and inventories the entire port tree on return.
    # Do not publish transient intermediates as independent shared-project assets.
    stage_inputs = _checkpoint_port_inputs(tool, args)
    if stage_inputs is not None:
        before = {path: _stable_digest(path) for path in stage_inputs}
        code = _dispatch_code(dispatch)
        if code == 0:
            for path, digest in before.items():
                if _stable_digest(path) != digest:
                    raise ValueError('Map port input changed during conversion: ' + str(path))
        return code
    import universal_project as api

    project = Path(project_path).expanduser().resolve()
    if not project.exists():
        try:
            api.initialize(project)
        except FileExistsError:
            # Another producer may have initialized this shared project while
            # this worker waited for the cross-process graph lock.
            if not project.is_file():
                raise
    inputs, outputs = command_paths(tool, args)
    action = args[0] if args and not args[0].startswith('-') else 'run'
    if tool == 'atlas':
        action = 'export'
    elif tool in ('models', 'shaders') and args and Path(args[0]).is_file():
        action = 'convert'
    from universal_pipeline import producer_recipe, record_successful_job, reuse_successful_job, source_contents

    recipe = producer_recipe(tool, args, os.environ.get('RESOURCE_RESEARCH_HOST'))
    # The route must check --out and its own markers even after a successful job.
    cached = (
        None
        if recipe_conversion(tool, args)
        else reuse_successful_job(
            project,
            tool,
            action,
            args,
            inputs,
            recipe=recipe,
            cache_mode=os.environ.get('RESOURCE_STAGE_CACHE', 'auto'),
        )
    )
    if cached:
        original = cached.pop('result', None)
        rut_job_log.info(
            'Nothing was made: '
            + ('the files of an earlier run of the same job were put into this folder' if cached.get('placed') else 'the result of an earlier run of the same job is used again')
            + f' (project job {cached.get("reused_job_id")}).'
        )
        # A job without an option for its output says itself where it went.
        cached = {key: value for key, value in cached.items() if value is not None or key not in (original or {})}
        print(json.dumps({**(original or dict(schema='resource-stage-cache-result-v1')), **cached}), flush=True)
        return 0
    sources = source_contents(tool, args)
    listed = not recipe_conversion(tool, args)
    earlier = stage_files.before(outputs, project) if listed else {}
    job = api.start_job(project, tool, action, [tool, *args], input_paths=inputs, output_paths=outputs)
    observed = ObservedOutput(sys.stdout)
    code = 1
    report = None
    prior_producer = os.environ.get('RESOURCE_PRODUCER_JOB_ID')
    os.environ['RESOURCE_PRODUCER_JOB_ID'] = job
    try:
        protected_inputs = _registered_inputs(api, project, job, inputs)
        before = snapshot_outputs(api, outputs, protected_inputs)
        codec_metadata_before = {
            p: _stable_digest(p)
            for p in outputs
            if tool == 'native-analysis'
            and args[:1] == ['bsp-collision']
            and p.is_file()
            and p.suffix.lower() == '.json'
            and api.classify(p) == 'metadata'
        }
        started = time.time_ns()
        with contextlib.redirect_stdout(observed):
            code = _dispatch_code(dispatch)
        report = observed.report()
    except BaseException as error:
        api.finish_job(
            project,
            job,
            130 if isinstance(error, KeyboardInterrupt) else 1,
            report={'error': str(error), 'type': type(error).__name__},
        )
        raise
    finally:
        if prior_producer is None:
            os.environ.pop('RESOURCE_PRODUCER_JOB_ID', None)
        else:
            os.environ['RESOURCE_PRODUCER_JOB_ID'] = prior_producer
    # Only exact new/changed artifacts become this producer's outputs. This also
    # supports ReMDL's plain output folders without requiring a build receipt.
    destinations = output_roots(tool, args, outputs) if code == 0 else ()
    if code == 0:
        destinations = [*destinations, *report_output_roots(report, destinations, started)]
    generated = ()
    if code == 0:
        try:
            attach_receipt_inputs(api, project, job, destinations, report)
            generated = changed_outputs(api, destinations, before, protected_inputs)
            if tool == 'native-analysis' and args[:1] == ['bsp-collision']:
                # The codec explicitly declares small JSON controls (including
                # source-indexed arrays without a schema). Register only these
                # exact changed files, never a native-analysis workspace crawl.
                for p in destinations:
                    if (
                        p.is_file()
                        and p.suffix.lower() == '.json'
                        and api.classify(p) == 'metadata'
                        and p.stat().st_size <= _ram_bytes()
                        and p not in protected_inputs
                        and (p not in codec_metadata_before or _stable_digest(p) != codec_metadata_before[p])
                    ):
                        generated.append(p)
            rut_job_log.info(f'Adding {len(generated)} files to the project history.')
            # Exact pre-existing companions consumed by a newly-written model
            # are dependencies, not newly-produced unrelated outputs.
            companions = []
            if hasattr(api, 'declared_companions'):
                changed = set(generated)
                for found in api.ordered_io(api.declared_companions, generated):
                    companions.extend(p for p in found if p not in changed)
                if companions:
                    api.attach_job_inputs(project, job, list(dict.fromkeys(companions)))
        except BaseException as error:
            api.finish_job(project, job, 1, report={'error': str(error), 'type': type(error).__name__})
            raise
    api.finish_job(project, job, code, output_paths=generated, report=_report_summary(report))
    if code == 0:
        for root, files in source_contents(tool, (), reported_folders(destinations, report)).items():
            sources.setdefault(root, files)
        files = stage_files.made([str(p) for p in outputs], earlier, project) if listed else None
        record_successful_job(project, job, recipe, report, sources, files)
    return code
