"""Original bounded metadata exporter for an already-open qrenderdoc capture.

Run only in qrenderdoc's Python shell. Does not launch or capture a process,
open a capture, export buffers/textures, replace shaders, or contact a network.
Invoking export_draw_report DOES replay the open capture to inspect each draw.
"""

import json
import math
from pathlib import Path
import time

REFERENCES = [
    'https://github.com/baldurk/renderdoc/blob/v1.x/renderdoc/api/replay/pipestate.h',
    'https://github.com/baldurk/renderdoc/blob/v1.x/renderdoc/api/replay/renderdoc_replay.h',
    'https://github.com/baldurk/renderdoc/blob/v1.x/renderdoc/api/replay/data_types.h',
    'https://github.com/baldurk/renderdoc/blob/v1.x/qrenderdoc/Code/Interface/QRDInterface.h',
]
MAX_BYTES = 32 * 1024 * 1024
MAX_ACTIONS = 100000


def _snapshot(value, depth=0):
    """Public metadata only, with bounded recursion/arrays/strings; never call methods."""
    if value is None or isinstance(value, (bool, int)):
        return value
    if isinstance(value, float):
        return value if math.isfinite(value) else str(value)
    if isinstance(value, str):
        return value[:1024]
    if depth >= 3:
        return str(value)[:256]
    if hasattr(value, '__len__') and hasattr(value, '__getitem__'):
        size = len(value)
        result = [_snapshot(value[i], depth + 1) for i in range(min(size, 32))]
        if size > 32:
            result.append({'truncated_items': size - 32})
        return result
    result = {}
    for name in sorted(n for n in dir(value) if not n.startswith('_'))[:64]:
        try:
            item = getattr(value, name)
            if not callable(item):
                result[name] = _snapshot(item, depth + 1)
        except Exception as error:
            result[name] = {'unavailable': str(error)[:160]}
    return result or str(value)[:256]


def export_draw_report(context, output, max_draws=2000, gpu_timings=False):
    import renderdoc as rd

    if isinstance(max_draws, bool) or not isinstance(max_draws, int) or not 1 <= max_draws <= 5000:
        raise ValueError('max_draws must be an integer from1 through5000')
    if not context.IsCaptureLoaded():
        raise RuntimeError('Open an existing capture in qrenderdoc before exporting')
    output = Path(output).absolute()
    if output.exists() or not output.parent.is_dir() or output.parent.is_symlink():
        raise ValueError('Choose a fresh report filename in an existing regular folder')
    saved_event = int(context.CurEvent())
    report = dict(
        schema='resource-renderdoc-draw-report-v1',
        created_unix=time.time(),
        api=None,
        renderdoc_version=None,
        max_draws=max_draws,
        max_actions=MAX_ACTIONS,
        max_report_bytes=MAX_BYTES,
        gpu_timings_requested=bool(gpu_timings),
        draws=[],
        diagnostics=[],
        complete=False,
        resource_payloads_exported=False,
        references=REFERENCES,
    )
    try:
        report['renderdoc_version'] = str(rd.GetVersionString())
    except Exception:
        report['renderdoc_version'] = 'unavailable in this API version'
    try:
        messages = context.DebugMessages()
        report['capture_messages'] = [_snapshot(messages[i]) for i in range(min(len(messages), 128))]
        report['capture_messages_truncated'] = len(messages) > 128
    except Exception as error:
        report['capture_messages_unavailable'] = str(error)[:512]

    def replay(controller):
        errors = report['diagnostics']

        def checked(label, operation):
            try:
                return _snapshot(operation())
            except Exception as error:
                if len(errors) < 128:
                    errors.append({'field': label, 'error': str(error)[:512]})
                return {'unavailable': str(error)[:256]}

        try:
            report['api'] = checked('GetAPIProperties', controller.GetAPIProperties)
            structured = controller.GetStructuredFile()
            stack = [iter(controller.GetRootActions())]
            selected = []
            visited = 0
            while stack:
                action = next(stack[-1], None)
                if action is None:
                    stack.pop()
                    continue
                visited += 1
                if visited > MAX_ACTIONS:
                    raise ValueError('Capture action count exceeds bounded exporter limit')
                if action.flags & rd.ActionFlags.Drawcall:
                    if len(selected) < max_draws:
                        selected.append(action)
                    else:
                        report['draw_limit_reached'] = True
                # Iterator traversal avoids duplicating the action tree in Python.
                if action.children:
                    stack.append(iter(action.children))
            report['actions_visited'] = visited
            durations = {}
            if gpu_timings:
                try:
                    counter = rd.GPUCounter.EventGPUDuration
                    if counter not in controller.EnumerateCounters():
                        raise RuntimeError('EventGPUDuration is unsupported by this replay driver')
                    description = controller.DescribeCounter(counter)
                    report['gpu_duration_counter'] = _snapshot(description)
                    if description.resultByteWidth not in (4, 8):
                        raise RuntimeError('Unsupported GPU duration result width')
                    if description.resultType not in (rd.CompType.Float, rd.CompType.Double):
                        raise RuntimeError('GPU duration counter is not floating point')
                    ids = {int(action.eventId) for action in selected}
                    for index, result in enumerate(controller.FetchCounters([counter])):
                        if index >= MAX_ACTIONS:
                            raise ValueError('GPU counter result limit exceeded')
                        if int(result.eventId) in ids:
                            value = result.value.d if description.resultByteWidth == 8 else result.value.f
                            durations[int(result.eventId)] = dict(
                                value=_snapshot(float(value)), unit=str(description.unit)
                            )
                except Exception as error:
                    errors.append({'field': 'GPU duration', 'error': str(error)[:512]})
            used = 0
            for action in selected:
                event = int(action.eventId)
                controller.SetFrameEvent(event, True)
                state = controller.GetPipelineState()
                row = dict(
                    event_id=event,
                    name=str(action.GetName(structured))[:1024],
                    flags=str(action.flags),
                    num_indices=int(action.numIndices),
                    num_instances=int(action.numInstances),
                    index_offset=int(action.indexOffset),
                    vertex_offset=int(action.vertexOffset),
                    base_vertex=int(action.baseVertex),
                    indexed=bool(action.flags & rd.ActionFlags.Indexed),
                    instance_offset=int(action.instanceOffset),
                    vs=str(state.GetShader(rd.ShaderStage.Vertex)),
                    ps=str(state.GetShader(rd.ShaderStage.Pixel)),
                    topology=str(state.GetPrimitiveTopology()),
                )
                operations = {
                    'vertex_buffers': lambda: state.GetVBuffers(),
                    'index_buffer': lambda: state.GetIBuffer(),
                    'vertex_inputs': lambda: state.GetVertexInputs(),
                    'vs_constant_bindings': lambda: state.GetConstantBlocks(rd.ShaderStage.Vertex),
                    'ps_constant_bindings': lambda: state.GetConstantBlocks(rd.ShaderStage.Pixel),
                    'render_targets': lambda: state.GetOutputTargets(),
                    'depth_target': lambda: state.GetDepthTarget(),
                    'viewport0': lambda: state.GetViewport(0),
                    'scissor0': lambda: state.GetScissor(0),
                    'blend': lambda: state.GetColorBlends(),
                    'blend_factor': lambda: state.GetBlendFactor(),
                    'independent_blend': lambda: state.IsIndependentBlendingEnabled(),
                    'depth': lambda: state.GetDepthTestState(),
                    'raster': lambda: state.GetRasterState(),
                    'stencil_enabled': lambda: state.IsStencilTestEnabled(),
                    'stencil_faces': lambda: state.GetStencilFaces(),
                }
                for label, operation in operations.items():
                    row[label] = checked(label, operation)
                # Preserve full D3D11 raster/OM metadata (including viewport arrays)
                # in addition to the portable subset; no resource payloads are read.
                if state.IsCaptureD3D11():
                    row['d3d11_rasterizer'] = checked(
                        'D3D11 rasterizer', lambda: controller.GetD3D11PipelineState().rasterizer
                    )
                    row['d3d11_output_merger'] = checked(
                        'D3D11 output merger', lambda: controller.GetD3D11PipelineState().outputMerger
                    )
                if event in durations:
                    row['gpu_duration'] = durations[event]
                encoded_size = len(json.dumps(row, ensure_ascii=False).encode('utf-8'))
                if used + encoded_size > MAX_BYTES - 256 * 1024:
                    report['report_byte_limit_reached'] = True
                    break
                used += encoded_size
                report['draws'].append(row)
            report['complete'] = not (report.get('draw_limit_reached') or report.get('report_byte_limit_reached'))
            report['pipeline_fields_complete'] = not errors
            # Do not consume GetDebugMessages(): those messages belong to the UI too.
        except Exception as error:
            errors.append({'field': 'replay', 'error': str(error)[:1024]})
        finally:
            try:
                controller.SetFrameEvent(saved_event, True)
                report['selected_event_restored'] = True
            except Exception as error:
                report['selected_event_restored'] = False
                errors.append({'field': 'restore selected event', 'error': str(error)[:512]})

    context.Replay().BlockInvoke(replay)
    payload = (json.dumps(report, ensure_ascii=False, separators=(',', ':'), allow_nan=False) + '\n').encode('utf-8')
    if len(payload) > MAX_BYTES:
        raise ValueError('Report byte budget exceeded; no output written')
    with output.open('xb') as destination:
        destination.write(payload)
    print(
        'Saved RenderDoc draw metadata:',
        output,
        'draws:',
        len(report['draws']),
        'complete:',
        report['complete'],
        'diagnostics:',
        len(report['diagnostics']),
    )
    return str(output)
