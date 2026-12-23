"""Original bounded adapter for installed DXCAP XML export of an existing capture.

Reading retained XML is offline. Viewer and DXCAP playback operations may start
the recorded executable as a replay target and require explicit --allow-replay.
They do not start a new recording, change drivers, or install dependencies.
"""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
import xml.etree.ElementTree as ET


def _tool_timeout():
    # universal-settings.json subprocessTimeoutSeconds (None: wait for the tool).
    from universal_worker import settings

    return settings().get('subprocessTimeoutSeconds')


def _setting(key, default):
    # universal-settings.json (RUT_SETTINGS) keys, documented fallbacks:
    #   diskReserveBytes: free-disk reserve kept during exports (fallback 4 GiB)
    #   dxcapExportTimeoutSeconds: XML export wall clock (fallback none)
    from universal_worker import settings

    return settings().get(key, default)


MIN_FREE = _setting('diskReserveBytes', 4 * 1024**3)
EXPORT_TIMEOUT = _setting('dxcapExportTimeoutSeconds', None)


def _installed_viewer():
    """Use the registered Analyzer, then installed Visual Studio editions."""
    candidates = []
    try:
        import winreg

        with winreg.OpenKey(winreg.HKEY_CLASSES_ROOT, '.vsglog') as key:
            progid = winreg.QueryValue(key, None)
        with winreg.OpenKey(winreg.HKEY_CLASSES_ROOT, progid + r'\shell\open\command') as key:
            command = winreg.QueryValue(key, None)
        match = re.match(r'\s*(?:"([^"]+\.exe)"|(.+?\.exe))(?:\s|$)', command, re.I)
        if match:
            candidates.append(Path(os.path.expandvars(match.group(1) or match.group(2))))
    except (OSError, ValueError, ImportError):
        pass
    installed = []
    for variable in ('ProgramFiles', 'ProgramFiles(x86)'):
        root = Path(os.environ.get(variable, '')) / 'Microsoft Visual Studio'
        if root.is_dir():
            for path in root.glob('*/*/Common7/IDE/vsga.exe'):
                if path.is_file() and not path.is_symlink():
                    installed.append(path)
    candidates.extend(sorted(installed, key=lambda p: p.stat().st_mtime_ns, reverse=True))
    for path in candidates:
        if path.name.lower() == 'vsga.exe' and path.is_file() and not path.is_symlink():
            return path.resolve(strict=True)
    raise ValueError('Visual Studio Graphics Analyzer (vsga.exe) is not installed or registered')


def open_capture(args):
    """Request a viewer launch; its replay may start the recorded executable."""
    parser = argparse.ArgumentParser(description='Open a verified existing VSGLOG in installed Graphics Analyzer')
    parser.add_argument('--input', required=True)
    parser.add_argument('--expected-sha256', required=True)
    parser.add_argument(
        '--allow-replay',
        action='store_true',
        help='Explicitly allow the viewer to replay the recorded executable, which may start its process',
    )
    options = parser.parse_args(args)
    if not options.allow_replay:
        parser.error(
            'Opening Graphics Analyzer may start the recorded executable for replay; explicit --allow-replay is required'
        )
    from universal_pipeline import path

    source = path(options.input)
    if (
        source.is_symlink()
        or not source.is_file()
        or source.suffix.lower() != '.vsglog'
        or not 0 < source.stat().st_size
    ):
        raise ValueError('Choose an existing nonempty regular VSGLOG capture')
    if not re.fullmatch('[0-9a-fA-F]{64}', options.expected_sha256) or _sha(source) != options.expected_sha256.lower():
        raise ValueError('Capture identity differs from the requested SHA256')
    viewer = _installed_viewer()
    # Process creation does not prove a window is visible on the user's desktop
    # or that the file opened successfully, particularly in sandboxed sessions.
    child = subprocess.Popen(
        [str(viewer), str(source)],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        close_fds=True,
    )
    print(
        json.dumps(
            dict(
                schema='resource-dxcap-open-v1',
                opened=None,
                viewer_process_started=True,
                viewer=str(viewer),
                input=str(source),
                input_sha256=options.expected_sha256.lower(),
                pid=child.pid,
                interactive_requested=True,
                window_visibility_confirmed=False,
                capture_open_confirmed=False,
                game_launched=None,
                recorded_executable_may_start=True,
                recording_started=False,
                instructions='Select the captured frame, choose a problem pixel, then right-click Pixel History.',
            )
        )
    )
    return 0


def _sha(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        while chunk := stream.read(1024**2):
            digest.update(chunk)
    return digest.hexdigest()


def _owned_size(root):
    total = 0
    count = 0
    for folder, dirs, files in os.walk(root, followlinks=False):
        for name in dirs + files:
            path = Path(folder) / name
            if path.is_symlink() or getattr(path, 'is_junction', lambda: False)():
                raise ValueError('Unexpected linked export artifact')
        for name in files:
            total += (Path(folder) / name).stat().st_size
            count += 1
            if count > 10000:
                raise ValueError('Owned export file-count budget exceeded')
    return total


def _xml_rows(path):
    # Installed DXCAP emits top-level Moment/Method XML fragments, not a document.
    parser = ET.XMLPullParser(events=('start', 'end'))
    parser.feed('<DXCAPEvents>')
    depth = 0
    elements = 0
    carry = b''
    with path.open('rb') as stream:
        while chunk := stream.read(65536):
            check = (carry + chunk).upper()
            if b'<!DOCTYPE' in check or b'<!ENTITY' in check:
                raise ValueError('XML entities are not admitted')
            carry = chunk[-16:]
            parser.feed(chunk)
            for event, element in parser.read_events():
                if event == 'start':
                    # Streaming pull parser: completed elements are cleared, so element
                    # count and nesting depth are bounded by the file, not by caps.
                    depth += 1
                    elements += 1
                else:
                    if depth == 2:
                        yield element
                        element.clear()
                    depth -= 1
        parser.feed('</DXCAPEvents>')
        for event, element in parser.read_events():
            if event == 'end' and depth == 2:
                yield element
                element.clear()
            depth += 1 if event == 'start' else -1
        parser.close()


def _value(element):
    # XML is a tree (no cycles); nesting and array sizes come from the capture.
    import sys

    limit = sys.getrecursionlimit()
    sys.setrecursionlimit(max(limit, limit + sum(1 for _ in element.iter())))
    try:
        return _tree_value(element)
    finally:
        sys.setrecursionlimit(limit)


def _tree_value(element):
    children = list(element)
    if children:
        if all(child.tag.rsplit('}', 1)[-1] == 'Element' for child in children):
            return [_tree_value(child) for child in children]
        return {child.get('name', child.tag): _tree_value(child) for child in children}
    return {key: str(value) for key, value in element.attrib.items() if key not in ('name', 'type')}


def inspect_xml(path, moments=None):
    """Original sequential D3D11 setter-state reconstruction from DXCAP metadata."""
    import copy

    names = Counter()
    definitions = {}
    contexts = {}
    draws = []
    errors = []
    moment = None
    methods = 0
    draw_count = 0
    instances = 0
    retained_bytes = 0
    truncated = False

    def scalar(row):
        return row.get('handle', row.get('value')) if isinstance(row, dict) else row

    def array(row, count):
        if isinstance(row, list):
            return row
        # A null whole-array pointer is serialized as one pointer attribute.
        # Retain that literal instead of inventing array contents/stride values.
        return [row] * count

    for element in _xml_rows(path):
        tag = element.tag.rsplit('}', 1)[-1]
        if tag == 'Moment':
            moment = element.get('value')
            continue
        if tag != 'Method':
            if re.search('error|warning', tag, re.I) and len(errors) < 128:
                errors.append(dict(tag=tag, attributes=dict(element.attrib)))
            continue
        methods += 1
        name = element.get('name', '')
        names[name] += 1
        params = {child.get('name', child.tag): _value(child) for child in element}
        context = element.get('handle', '')
        state = contexts.setdefault(context, {})
        if name.startswith('Create'):
            outputs = [child for child in element if child.get('isOutput') == 'true' and child.get('handle')]
            for child in outputs:
                handle = child.get('handle')
                if len(definitions) >= 100000:
                    raise ValueError('DXCAP resource-definition budget exceeded')
                definitions[handle] = dict(method=name, moment=moment, parameters=params)
        elif name == 'IASetVertexBuffers':
            first = int(scalar(params['StartSlot']))
            count = int(scalar(params['NumBuffers']))
            buffers = array(params.get('ppVertexBuffers', []), count)
            strides = array(params.get('pStrides', []), count)
            offsets = array(params.get('pOffsets', []), count)
            slots = state.setdefault('vertex_buffers', {})
            if first < 0 or first + len(buffers) > 32 or len(buffers) != len(strides) or len(buffers) != len(offsets):
                raise ValueError('Invalid captured vertex-buffer array')
            for i, buffer in enumerate(buffers):
                slots[str(first + i)] = dict(
                    buffer=scalar(buffer), stride=scalar(strides[i]), offset=scalar(offsets[i])
                )
        elif name in ('VSSetShader', 'PSSetShader'):
            key = 'pVertexShader' if name.startswith('VS') else 'pPixelShader'
            state['vs' if name.startswith('VS') else 'ps'] = scalar(params.get(key))
        elif name == 'IASetInputLayout':
            state['input_layout'] = scalar(params.get('pInputLayout'))
        elif name == 'IASetIndexBuffer':
            state['index_buffer'] = params
        elif name == 'IASetPrimitiveTopology':
            state['topology'] = params
        elif name == 'OMSetBlendState':
            state['blend'] = params
        elif name == 'OMSetDepthStencilState':
            state['depth_stencil'] = params
        elif name == 'RSSetState':
            state['rasterizer'] = params
        elif name in ('OMSetRenderTargets', 'OMSetRenderTargetsAndUnorderedAccessViews'):
            state['render_targets'] = params
        elif name == 'RSSetViewports':
            state['viewports'] = params
        elif name.startswith(('VSSetConstantBuffers', 'PSSetConstantBuffers')):
            stage = 'vs_constants' if name.startswith('VS') else 'ps_constants'
            slots = state.setdefault(stage, {})
            first = int(scalar(params.get('StartSlot', {'value': '0'})))
            count = int(scalar(params.get('NumBuffers', {'value': '0'})))
            buffers = array(params.get('ppConstantBuffers', []), count)
            if first < 0 or first + len(buffers) > 14:
                raise ValueError('Invalid captured constant-buffer array')
            for i, buffer in enumerate(buffers):
                row = dict(buffer=scalar(buffer))
                for key in ('pFirstConstant', 'pNumConstants'):
                    values = params.get(key)
                    if isinstance(values, list) and i < len(values):
                        row[key] = scalar(values[i])
                slots[str(first + i)] = row
        elif name.startswith(('VSSetShaderResources', 'PSSetShaderResources')):
            stage = 'vs_resources' if name.startswith('VS') else 'ps_resources'
            slots = state.setdefault(stage, {})
            first = int(scalar(params.get('StartSlot', {'value': '0'})))
            count = int(scalar(params.get('NumViews', {'value': '0'})))
            resources = array(params.get('ppShaderResourceViews', []), count)
            if first < 0 or first + len(resources) > 128:
                raise ValueError('Invalid captured shader-resource array')
            for i, resource in enumerate(resources):
                slots[str(first + i)] = scalar(resource)
        elif name in ('VSSetSamplers', 'PSSetSamplers'):
            stage = 'vs_samplers' if name.startswith('VS') else 'ps_samplers'
            slots = state.setdefault(stage, {})
            first = int(scalar(params.get('StartSlot', {'value': '0'})))
            count = int(scalar(params.get('NumSamplers', {'value': '0'})))
            samplers = array(params.get('ppSamplers', []), count)
            if first < 0 or first + len(samplers) > 16:
                raise ValueError('Invalid captured sampler array')
            for i, sampler in enumerate(samplers):
                slots[str(first + i)] = scalar(sampler)
        elif name == 'ClearState':
            state.clear()
        elif name == 'ExecuteCommandList':
            if len(errors) < 128:
                errors.append(
                    dict(
                        moment=moment,
                        warning='ExecuteCommandList requires deferred-context replay; reconstructed immediate state may be incomplete',
                    )
                )
        if name in (
            'Draw',
            'DrawIndexed',
            'DrawInstanced',
            'DrawIndexedInstanced',
            'DrawAuto',
            'DrawInstancedIndirect',
            'DrawIndexedInstancedIndirect',
        ):
            draw_count += 1
            count = scalar(params.get('InstanceCount', {'value': '1'}))
            instances += int(count) if count is not None else 0
            if moments is not None and moment not in moments:
                continue
            row = dict(moment=moment, context=context, method=name, parameters=params, state=copy.deepcopy(state))
            size = len(json.dumps(row, separators=(',', ':')).encode())
            draws.append(row)
            retained_bytes += size
        result = params.get('Return', {})
        if isinstance(result, dict) and result.get('value', '').startswith(('E_', 'DXGI_ERROR')) and len(errors) < 128:
            errors.append(dict(moment=moment, method=name, result=result))
    # Only metadata definitions are retained; bytecode/resource data are pointer placeholders.
    needed = set()
    for draw in draws:
        state = draw['state']
        for key in ('vs', 'ps', 'input_layout'):
            if state.get(key):
                needed.add(state[key])
        for key in ('blend', 'depth_stencil', 'rasterizer', 'index_buffer', 'render_targets'):
            for value in state.get(key, {}).values():
                if isinstance(value, dict) and value.get('handle'):
                    needed.add(value['handle'])
        for key in ('vertex_buffers', 'vs_constants', 'ps_constants'):
            for row in state.get(key, {}).values():
                if row.get('buffer'):
                    needed.add(row['buffer'])
        for key in ('vs_resources', 'ps_resources', 'vs_samplers', 'ps_samplers'):
            needed.update(state.get(key, {}).values())
    # View bindings refer to backing buffers/textures. Retain their creation
    # descriptors too, without reading any actual resource contents.
    pending = list(needed)
    visited = set()
    while pending:
        handle = pending.pop()
        if handle in visited:
            continue
        visited.add(handle)
        definition = definitions.get(handle)
        if not definition:
            continue
        values = [definition['parameters']]
        while values:
            value = values.pop()
            if isinstance(value, dict):
                target = value.get('handle')
                if target and target not in needed:
                    needed.add(target)
                    pending.append(target)
                values.extend(value.values())
            elif isinstance(value, list):
                values.extend(value)
    return dict(
        schema='resource-dxcap-xml-summary-v1',
        xml_schema='DXCAP Moment/Method fragments',
        methods=methods,
        method_counts=dict(names),
        draw_count=draw_count,
        total_direct_instances=instances,
        draws=draws,
        definitions={key: value for key, value in definitions.items() if key in needed},
        diagnostics=errors,
        metadata_truncated=truncated,
        draw_metadata_schema_verified=True,
        limitations=[
            'No GPU durations are present in this XML export.',
            'Resource handles are capture-local, not original engine GUIDs.',
            'Setter metadata is reconstructed sequentially per context; resource contents are not exported.',
            'Inherited/default states absent from capture XML are not guessed.',
        ],
    )


def export(input_path, out, expected_sha256, allow_replay=False):
    if not allow_replay:
        raise ValueError(
            'DXCAP playback may start the recorded executable; explicit --allow-replay is required. Use retained XML for offline inspection.'
        )
    from universal_pipeline import path
    from native_perf_capture import _atomic_json

    source = path(input_path)
    out = path(out)
    if not re.fullmatch('[0-9a-fA-F]{64}', expected_sha256):
        raise ValueError('Supply the exact capture SHA256')
    if source.is_symlink() or not source.is_file():
        raise ValueError('Choose a regular existing capture')
    before = source.stat()
    digest = _sha(source)
    if digest != expected_sha256.lower():
        raise ValueError('Capture hash differs from requested input')
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use a fresh output folder beneath an existing parent')
    if shutil.disk_usage(out.parent).free < MIN_FREE:
        raise ValueError(f'DXCAP XML export requires {MIN_FREE:,} bytes free reserve (diskReserveBytes)')
    tool = Path(os.environ['SystemRoot']) / 'System32/dxcap.exe'
    if not tool.is_file():
        raise ValueError('Installed Windows/System32/dxcap.exe is missing')
    help_result = subprocess.run(
        [str(tool), '/?'],
        capture_output=True,
        timeout=_tool_timeout(),
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    help_text = (help_result.stdout + help_result.stderr).decode(errors='replace')
    if (
        help_result.returncode
        or len(help_text) > 65536
        or '-toXML <filename>' not in help_text
        or '-p [filename]' not in help_text
    ):
        raise ValueError('Installed DXCAP help does not confirm XML playback export')
    out.mkdir()
    temp = out / 'temp'
    temp.mkdir()
    xml = out / 'events.xml'
    command = [str(tool), '-p', str(source), '-toXML', str(xml)]
    receipt = dict(
        schema='resource-dxcap-report-v1',
        input=str(source),
        input_sha256=digest,
        input_bytes=before.st_size,
        command=command,
        passed=False,
        complete=False,
        game_launched=None,
        recorded_executable_may_start=True,
        recording_started=False,
        gpu_replay_may_occur=True,
        warp_requested=False,
        debug_layer_requested=False,
        max_output_bytes=None,
        minimum_free_bytes=MIN_FREE,
        timeout_seconds=EXPORT_TIMEOUT,
        hard_filesystem_quota=False,
        antivirus_changed=False,
        terminated_owned_export=False,
    )
    child = None
    started = time.monotonic()
    try:
        env = dict(os.environ, TEMP=str(temp), TMP=str(temp))
        with (out / 'export.log').open('xb') as log:
            child = subprocess.Popen(
                command,
                cwd=out,
                env=env,
                stdout=log,
                stderr=subprocess.STDOUT,
                stdin=subprocess.DEVNULL,
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
            while child.poll() is None:
                if EXPORT_TIMEOUT is not None and time.monotonic() - started > EXPORT_TIMEOUT:
                    raise TimeoutError('Owned DXCAP XML export exceeded dxcapExportTimeoutSeconds')
                if shutil.disk_usage(out).free < MIN_FREE:
                    raise ValueError('Free disk reserve fell below diskReserveBytes')
                time.sleep(0.25)
        receipt['exit_code'] = child.returncode
        if child.returncode:
            raise RuntimeError('DXCAP XML export failed; see owned export.log')
        if not xml.is_file() or not xml.stat().st_size:
            raise ValueError('DXCAP returned without a nonempty XML report')
        if (source.stat().st_size, source.stat().st_mtime_ns) != (before.st_size, before.st_mtime_ns) or _sha(
            source
        ) != digest:
            raise ValueError('Input capture changed during export')
        summary = inspect_xml(xml)
        raw = (json.dumps(summary, separators=(',', ':'), ensure_ascii=False) + '\n').encode()
        if shutil.disk_usage(out).free - len(raw) < MIN_FREE:
            raise ValueError('Summary would drop free disk below diskReserveBytes')
        (out / 'events-summary.json').write_bytes(raw)
        receipt.update(
            passed=True,
            complete=True,
            xml=str(xml),
            xml_bytes=xml.stat().st_size,
            xml_sha256=_sha(xml),
            summary=str(out / 'events-summary.json'),
        )
    except Exception as error:
        if child is not None and child.poll() is None:
            child.terminate()
            receipt['terminated_owned_export'] = True
            try:
                child.wait(timeout=10)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
        receipt['error'] = str(error)
    receipt['elapsed_seconds'] = time.monotonic() - started
    _atomic_json(out / 'report.json', receipt)
    return receipt


def main(args):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', required=True)
    parser.add_argument('--out', required=True)
    parser.add_argument('--expected-sha256', required=True)
    parser.add_argument(
        '--allow-replay',
        action='store_true',
        help='Explicitly allow fresh DXCAP playback, which may start the recorded executable; not needed with --existing-xml',
    )
    parser.add_argument('--existing-xml', help='Reinspect one retained XML export without replay')
    parser.add_argument('--expected-xml-sha256')
    parser.add_argument(
        '--draw-moment',
        action='append',
        default=[],
        help='Retain only these draw moments when reading existing XML; repeat up to64times',
    )
    options = parser.parse_args(args)
    if options.existing_xml:
        from universal_pipeline import path

        source = path(options.input)
        xml = path(options.existing_xml)
        out = path(options.out)
        if not source.is_file() or source.is_symlink():
            raise ValueError('Capture must be a regular file')
        if (
            not re.fullmatch('[0-9a-fA-F]{64}', options.expected_sha256)
            or _sha(source) != options.expected_sha256.lower()
        ):
            raise ValueError('Capture identity differs')
        if not options.expected_xml_sha256 or not re.fullmatch('[0-9a-fA-F]{64}', options.expected_xml_sha256):
            raise ValueError('Retained XML requires an exact SHA256')
        if not xml.is_file() or xml.is_symlink() or _sha(xml) != options.expected_xml_sha256.lower():
            raise ValueError('Retained XML identity differs')
        if out.exists() or not out.parent.is_dir():
            raise ValueError('Use a fresh summary output folder')
        if len(options.draw_moment) > 64 or any(not re.fullmatch('[0-9]{1,12}', v) for v in options.draw_moment):
            raise ValueError('Invalid bounded draw moment selection')
        before = xml.stat()
        summary = inspect_xml(xml, set(options.draw_moment) if options.draw_moment else None)
        raw = (json.dumps(summary, separators=(',', ':')) + '\n').encode()
        if (xml.stat().st_size, xml.stat().st_mtime_ns) != (before.st_size, before.st_mtime_ns) or _sha(
            xml
        ) != options.expected_xml_sha256.lower():
            raise ValueError('Retained XML changed during inspection')
        if len(raw) > 32 * 1024**2:
            raise ValueError('Metadata summary exceeds 32MiB')
        out.mkdir()
        (out / 'events-summary.json').write_bytes(raw)
        result = dict(
            schema='resource-dxcap-report-v1',
            passed=True,
            complete=True,
            replay_performed=False,
            retained_xml=str(xml),
            xml_sha256=options.expected_xml_sha256.lower(),
            input_sha256=options.expected_sha256.lower(),
            summary=str(out / 'events-summary.json'),
        )
        (out / 'report.json').write_text(json.dumps(result, indent=2) + '\n')
    else:
        if options.draw_moment:
            parser.error('--draw-moment requires --existing-xml')
        if options.expected_xml_sha256:
            parser.error('--expected-xml-sha256 requires --existing-xml')
        result = export(options.input, options.out, options.expected_sha256, options.allow_replay)
    print(json.dumps(result))
    return 0 if result['passed'] else 2
