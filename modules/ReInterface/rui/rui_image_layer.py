"""Compile PNG overlays on existing classic Season 3 RUI geometry."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
from dataclasses import dataclass, replace
from pathlib import Path

from rui_native_layout import job_stream
from rui_pack import _require, recompile_project

STYLE_BYTES = 68
FLOAT32_MAX = struct.unpack('<f', b'\xff\xff\x7f\x7f')[0]
# S3 classic v39 transform scratch has 32-byte frames followed by viewport data.
V39_FRAME_CAPACITY = (0x64A0 - 0x4B40) // 32
V39_FIRST_DONOR_FRAME = 3
# Stock basic_image uses instance float offsets 4 (one) and 8 (zero).
# Translate the UV/style selectors to our own constants. Use the same
# textured image mode, including atlas RGB.
BASIC_IMAGE_JOB = (
    1,
    3,
    0,
    48,
    12,
    8,
    8,
    4,
    4,
    8,
    8,
    4,
    4,
    8,
    8,
    8,
    8,
    8,
    8,
    8,
    0x38,
    7936,
    0,
)
# The basic_image style sets words 19 and 20 to one and zero; the textured
# style uses zero and one at those words.
TEXTURED_IMAGE_STYLE_SELECTORS = (8, 8, 8, 8, 4, 4, 4, 4, 4, 4, 4, 4, 8, 8, 8, 4)
STOCK_IMAGE_STYLE_SELECTORS = (8, 8, 8, 8, 4, 4, 4, 4, 4, 4, 4, 4, 8, 8, 4, 8)


@dataclass
class Timeline:
    index: int
    keys: list
    loop: bool
    slots: tuple[int, ...] = ()
    bindings: tuple = ()  # (pose field index, compiled program) driven by time and Squirrel arguments


@dataclass
class Overlay:
    name: str
    keys: tuple[str, ...]
    anchor_job: int
    opacity: float
    canvas: bool = False
    style_profile: str = "textured"
    slots: tuple[int, ...] = ()
    transform: int = 0
    white: int = 0
    alpha: int = 0
    mask: int = 0
    zero: int | None = None
    motion: tuple[float, ...] | None = None
    motion_slots: tuple[int, ...] = ()
    motion_stream_end: int = 0
    motion_stream_start: int = 0
    motion_first_frame: int = 0
    timelines: tuple[Timeline, ...] = ()


def asset_path_guid(path):
    encoded = path.encode('ascii')
    mask = (1 << 64) - 1
    state = 0
    for offset in range(0, len(encoded) + 1, 4):
        word = int.from_bytes(encoded[offset : offset + 4], 'little') & 0xDFDFDFDF
        mixed = ((0xFB8C4D96501 * word) & mask) >> 24
        total = (0x633D5F1 * state + mixed) & mask
        state = total ^ (total >> 61)
    return (total - 0xAE502812AA7333 * len(encoded)) & mask


def compile_callback(work, source, output):
    # Use the same MSVC x64 setup as the Universal Tool build.
    from rui_bundle import run_tool

    if shutil.which('cl.exe') and os.environ.get('VSCMD_ARG_TGT_ARCH') == 'x64':
        run_tool(
            [
                'cl.exe',
                '/nologo',
                '/LD',
                '/O2',
                '/MT',
                '/utf-8',
                '/std:c++17',
                source.name,
                '/link',
                f'/OUT:{output.name}',
            ],
            work,
        )
        return
    locator = (
        Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)'))
        / 'Microsoft Visual Studio/Installer/vswhere.exe'
    )
    roots = []
    if locator.is_file():
        result = subprocess.run(
            [
                str(locator),
                '-latest',
                '-products',
                '*',
                '-requires',
                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                '-property',
                'installationPath',
            ],
            capture_output=True,
            text=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        roots += [Path(line) for line in result.stdout.splitlines() if line.strip()]
    setup = next((p for r in roots if (p := r / 'VC/Auxiliary/Build/vcvars64.bat').is_file()), None)
    if setup is None:
        raise ValueError('Building a native RUI image layer requires installed MSVC x64 C++ Build Tools.')
    runner = work / 'compile.cmd'
    runner.write_text(
        f'@echo off\ncall "{str(setup).replace("%", "%%")}"\n'
        f'if errorlevel 1 exit /b 1\n'
        f'cl /nologo /LD /O2 /MT /utf-8 /std:c++17 {source.name} /link /OUT:{output.name}\n',
        encoding='utf-8',
    )
    # Explicit relative path: cmd.exe skips the current directory when
    # NoDefaultCurrentDirectoryInExePath is set by the host environment.
    run_tool(['cmd.exe', '/d', '/c', '.\\' + runner.name], work)


def append_layer(manifest, sections, guid, relocations, layer):
    _require(
        manifest['project_format'] == 'classic-rui-v39'
        and {'header', 'styles', 'render_jobs', 'name'} <= sections.keys(),
        'Adding an image needs a classic v39 widget with existing render geometry.',
    )
    header, styles, jobs = (sections[key] for key in ('header', 'styles', 'render_jobs'))
    instance_size, _, style_count, _, job_count = struct.unpack_from('<5H', header.data, 68)
    count = len(layer.keys)
    dynamic = (0,) if layer.motion else tuple(track.index for track in layer.timelines)
    added_styles = 1 + len(dynamic)
    _require(
        style_count + added_styles <= 256
        and job_count + count <= 65535
        and len(styles.data) >= style_count * STYLE_BYTES,
        'This widget has no spare style selector or render-job count.',
    )
    record = job_stream(jobs.data, job_count)
    _require(record['valid'] and record['jobs'], 'Choose a widget with a valid native render job.')
    anchor = layer.anchor_job
    if anchor == -1:
        # Prefer an existing image shape and otherwise reuse the first render frame.
        anchor = next((j['index'] for j in record['jobs'] if j['type'] == 1), 0)
    if layer.canvas:
        # Native frame zero is the full canvas. This does not add transform
        # bytecode or alter the donor callback's native geometry finalizer.
        layer.transform, clip = 0, 0
    else:
        _require(0 <= anchor < job_count, 'Image anchor job is outside this widget’s render jobs.')
        layer.anchor_job = anchor
        layer.transform, clip = struct.unpack_from('<HH', jobs.data, record['jobs'][anchor]['offset'] + 2)

    base = (instance_size + 3) & ~3
    layer.white, layer.alpha, layer.mask = base, base + 4, base + 8
    layer.zero = base + 12
    layer.slots = tuple(base + 16 + 4 * i for i in range(count))
    instance_end = base + 16 + 4 * count
    extended_transforms = None
    if dynamic:
        transforms = sections.get('transform_bytes')
        _require(transforms and transforms.data, 'Live image layers need a native v39 transform section.')
        # Render jobs reference a transform and optional clip frame. Reserve a
        # run above every frame used by the donor, including frame zero.
        donor_frames = [
            frame
            for job in record['jobs']
            for frame in struct.unpack_from('<HH', jobs.data, job['offset'] + 2)
            if frame != 0xFFFF
        ]
        layer.motion_first_frame = max([V39_FIRST_DONOR_FRAME - 1, *donor_frames]) + 1
        _require(
            layer.motion_first_frame + len(dynamic) <= V39_FRAME_CAPACITY and instance_end + 28 * len(dynamic) <= 65535,
            'The animated jobs exceed the v39 transform or instance limit.',
        )
        directions = bytearray((8, len(dynamic)))
        rotations = bytearray((12, len(dynamic)))
        for index in range(len(dynamic)):
            slots = tuple(range(instance_end, instance_end + 28, 4))
            left, top, right, bottom, angle, pivot, alpha = slots
            if layer.motion:
                layer.motion_slots = slots
            else:
                layer.timelines[index].slots = slots
            directions.extend(
                struct.pack('<10H', 0, left, top, 0, right, bottom, layer.zero, layer.zero, layer.white, layer.white)
            )
            rotations.extend(struct.pack('<4H', layer.motion_first_frame + index, angle, pivot, pivot))
            instance_end += 28
        tail = directions + rotations
        layer.motion_stream_start = len(transforms.data)
        layer.motion_stream_end = layer.motion_stream_start + len(tail)
        extended_transforms = replace(transforms, data=transforms.data + tail)
    _require(instance_end <= 65535, 'The image layer exceeds the v39 instance storage limit.')

    image_style = bytearray(STYLE_BYTES)
    struct.pack_into('<5H', image_style, 0, 1, layer.white, layer.white, layer.white, layer.alpha)
    selectors = {4: layer.white, 8: layer.zero}
    use_stock = layer.style_profile == 'basic-image'
    fields = STOCK_IMAGE_STYLE_SELECTORS if use_stock else TEXTURED_IMAGE_STYLE_SELECTORS
    struct.pack_into('<16H', image_style, 10, *(selectors[offset] for offset in fields))
    # Word 21 selects the brightness adjustment. Offset zero belongs to
    # the donor widget and may be nonzero (0.5 for mash_hint_text).
    struct.pack_into('<H', image_style, 42, layer.zero)
    words = list(BASIC_IMAGE_JOB)
    if use_stock:
        words[20] = 0x10  # Native basic_image render mode word.
    words[5:20] = [selectors[offset] for offset in words[5:20]]
    template = struct.pack('<23H', *words)
    additions = bytearray()
    animated_jobs = {layer_index: i + 1 for i, layer_index in enumerate(dynamic)}
    for index, slot in enumerate(layer.slots):
        style_delta = animated_jobs.get(index, 0)
        job = bytearray(template)
        struct.pack_into(
            '<4H',
            job,
            2,
            layer.motion_first_frame + style_delta - 1 if style_delta else layer.transform,
            clip,
            slot,
            layer.mask,
        )
        struct.pack_into('<H', job, 44, style_count + style_delta)
        additions.extend(job)

    identity = sections['name']
    name = layer.name.encode('ascii') + b'\0'
    name_size = len(identity.data)
    if len(name) > name_size:
        # Preserve subsequent section alignment when a short stock name grows.
        name_size += (len(name) - name_size + 15) & ~15
    new_header = bytearray(header.data)
    for offset, value in ((68, instance_end), (72, style_count + added_styles), (76, job_count + count)):
        struct.pack_into('<H', new_header, offset, value)

    original = sections.copy()
    style_end = style_count * STYLE_BYTES
    style_append = bytes(image_style)
    if dynamic:
        slot_rows = (layer.motion_slots,) if layer.motion else (t.slots for t in layer.timelines)
        for slots in slot_rows:
            struct.pack_into('<H', image_style, 8, slots[-1])
            style_append += image_style
        sections['transform_bytes'] = extended_transforms
    sections.update(
        header=replace(header, data=bytes(new_header)),
        name=replace(identity, data=name.ljust(name_size, b'\0')),
        styles=replace(styles, data=styles.data[:style_end] + style_append + styles.data[style_end:]),
        render_jobs=replace(
            jobs, data=jobs.data[: record['bytes_consumed']] + additions + jobs.data[record['bytes_consumed'] :]
        ),
    )
    ordered = sorted(original, key=lambda key: (original[key].page, original[key].offset))
    growth = {}
    for key in ordered:
        source, edited = original[key], sections[key]
        sections[key] = replace(edited, offset=source.offset + growth.get(source.page, 0))
        growth[source.page] = growth.get(source.page, 0) + len(edited.data) - len(source.data)

    def locate(page, offset, width):
        for key in ordered:
            base = original[key]
            local = offset - base.offset
            if base.page == page and 0 <= local <= len(base.data) - width:
                if key == 'styles' and local >= style_end:
                    local += len(style_append)
                if key == 'render_jobs' and local >= record['bytes_consumed']:
                    local += len(additions)
                return key, local
        raise ValueError('A structural relocation lies outside the original sections.')

    rebased = []
    # One mutable copy per patched section, not one per relocation.
    patched = {}
    for row in relocations:
        source_key, index = locate(row['source_page'], row['source_offset'], 8)
        target_key, local = locate(row['target_page'], row['target_offset'], 1)
        _require(
            source_key != 'name' and (target_key != 'name' or local == 0),
            'The original name section contains internal references.',
        )
        source, target = sections[source_key], sections[target_key]
        data = patched.get(source_key)
        if data is None:
            data = patched[source_key] = bytearray(source.data)
        struct.pack_into('<II', data, index, target.page, target.offset + local)
        rebased.append(
            dict(
                source_page=source.page,
                source_offset=source.offset + index,
                target_page=target.page,
                target_offset=target.offset + local,
            )
        )
    for key, data in patched.items():
        sections[key] = replace(sections[key], data=bytes(data))
    return asset_path_guid(f'ui/{layer.name}.rpak'), rebased


OWNER_SOURCE = r"""// The original callback of the widget: only from the adapter that lies beside this DLL, never from a module of the game with the
// same export. Games have widgets of the same name with other data. The adapter reports in the console what it cannot load.
struct CallbackOwner
{
    FARPROC found = nullptr;
    bool asked = false;

    FARPROC find(const wchar_t *module, const char *exportName)
    {
        if (asked)
            return found;
        asked = true;
        static wchar_t file[32768];
        HMODULE own = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<const wchar_t *>(&file), &own);
        DWORD folder = GetModuleFileNameW(own, file, ARRAYSIZE(file));
        while (folder && file[folder - 1] != L'\\' && file[folder - 1] != L'/')
            --folder;
        if (!folder || folder + lstrlenW(module) >= ARRAYSIZE(file))
            return nullptr;
        lstrcpyW(file + folder, module);
        if (const HMODULE program = LoadLibraryExW(file, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32))
            found = GetProcAddress(program, exportName);
        return found;
    }
};
"""


def module_exports(dll):
    from native_analysis import Image

    return {item['name'] for item in Image(dll).inventory()['exports'] if not item['forwarder']}


def callback_owner(project, callback):
    """(package, DLL) that the project was read from: the DLL holds the original callback of exactly this version of the widget."""
    provenance = project.get('source')
    donor = Path(provenance) if isinstance(provenance, str) and provenance else None
    if callback is not None:
        callback = callback.resolve(strict=True)
        if callback.with_suffix('.rpak').is_file():
            donor = callback.with_suffix('.rpak')
        choices = [callback]
    else:
        if donor is None or not donor.parent.is_dir():
            raise ValueError(f'The RPAK that this RUI was read from is missing: {donor}. Open the RUI from the game again.')
        # A game can keep the callbacks in the DLL of another package. The name most like that of the package comes first.
        stem = donor.stem.lower()
        choices = sorted(
            donor.parent.glob('*.dll'), key=lambda dll: (-len(os.path.commonprefix([stem, dll.stem.lower()])), len(dll.stem), dll.name)
        )
    dll = next((dll for dll in choices if project['name'] in module_exports(dll)), None)
    if dll is None:
        raise ValueError(f'No DLL beside {donor.name if donor else callback} has the original callback of {project["name"]}.')
    return donor, dll


def neighbours(dll):
    """The DLLs beside this one that it names, and those that they name: what an adapter loads when it runs."""
    found, left = [], [Path(dll)]
    while left:
        current = left.pop()
        for name in re.findall(rb'(?:[A-Za-z0-9_.-]\0)+\.\0d\0l\0l\0', current.read_bytes(), re.IGNORECASE):
            other = current.with_name(name.decode('utf-16-le'))
            if other.is_file() and other != Path(dll) and other not in found:
                found.append(other)
                left.append(other)
    return found


def bring_program(project, callback, target, adapter, export):
    """Put the program of the widget into the folder target, and an adapter DLL that runs it under the name export.
    Gives the package to load with it, or None when the program stands alone, as those of the games do."""
    from native_analysis import Image
    from rui_adapter import write_adapter
    from rui_retail_bridge import adapter_widget, install_program

    donor, dll = callback_owner(project, callback)
    package = None
    if Image(dll).inventory()['imports']:
        program, package = dict(module=dll.name, exports=module_exports(dll)), donor
        for file in (dll, *neighbours(dll)):
            if not (target / file.name).exists():
                shutil.copyfile(file, target / file.name)
    else:
        program = install_program(dll, target)
    jobs = project['render_jobs']
    offsets = [job['offset'] for job in jobs['jobs']] + [jobs['bytes_consumed']]
    row = dict(project, name=export, retail_conversion=dict(source_name=project['name'], job_offsets=[(at, at) for at in offsets]))
    write_adapter(adapter, [adapter_widget(row, program, source_profile='classic-s3-v39')])
    return package, program['module']


def canvas_layout(project_path, project, rows):
    _require(isinstance(rows, list) and rows, 'Choose at least one PNG layer.')
    paths, bounds = [], []
    dimensions = project['layout']
    width, height = float(dimensions['width']), float(dimensions['height'])
    _require(
        math.isfinite(width) and math.isfinite(height) and width > 0 and height > 0,
        'This widget needs finite canvas dimensions.',
    )
    side = min(1024, 4096 // math.ceil(math.sqrt(len(rows))) - 8)
    _require(side > 0, 'Too many images for one canvas atlas.')
    scale = side / max(width, height)
    for row in rows:
        _require(
            isinstance(row, dict) and isinstance(row.get('path'), str) and row['path'],
            'Each image layer needs a PNG path.',
        )
        rect, opacity = row.get('rect'), row.get('opacity')
        _require(
            isinstance(rect, list)
            and len(rect) == 4
            and all(type(v) in (float, int) and math.isfinite(v) for v in [*rect, opacity]),
            'Each image layer needs finite bounds and opacity.',
        )
        x, y, w, h = rect
        _require(
            x >= 0 and y >= 0 and w > 0 and h > 0 and x + w <= 1.0000001 and y + h <= 1.0000001 and 0 <= opacity <= 1,
            'Image layer must fit the canvas.',
        )
        paths.append((project_path.parent / row['path']).resolve(strict=True))
        bounds.append([*rect, opacity])
    return paths, dict(width=max(1, round(width * scale)), height=max(1, round(height * scale)), layers=bounds)


NATIVE_POSE_FIELDS = ('x', 'y', 'width', 'height', 'rotation', 'opacity')


def split_layer_draft(draft):
    """Accept the original layer list or {"layers": [...], "arguments": {name: default}}."""
    if isinstance(draft, dict):
        arguments = draft.get('arguments', {})
        _require(
            isinstance(arguments, dict)
            and all(
                re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', str(name)) and type(value) in (int, float, bool)
                for name, value in arguments.items()
            ),
            'Layer-draft arguments must map identifiers to numbers or booleans.',
        )
        return draft.get('layers', []), {str(k): float(v) for k, v in arguments.items()}
    return draft, {}


def _compile_bindings(row, arguments):
    from rui_expression import ExpressionError, compile_expression, parse_bindings

    try:
        bindings = parse_bindings(row.get('bindings', {}))
        result = []
        for key, source in bindings.items():
            _require(
                key in NATIVE_POSE_FIELDS,
                f'Native layer bindings support {", ".join(NATIVE_POSE_FIELDS)}; got {key!r}.',
            )
            result.append((NATIVE_POSE_FIELDS.index(key), compile_expression(source, {}, ('time', *arguments))))
        return tuple(result)
    except ExpressionError as exc:
        raise ValueError(f'Layer {row.get("name", "")!r} binding: {exc}') from exc


def collect_timelines(rows, arguments=None):
    arguments = arguments or {}
    tracks = []
    for index, row in enumerate(rows):
        keys = row.get('keyframes', [])
        _require(isinstance(keys, list), 'A layer’s keyframes must be a list.')
        bindings = _compile_bindings(row, arguments)
        if not (keys or row.get('live') or bindings):
            continue
        if not keys:
            keys = [
                dict(time=0, rect=row['rect'], rotation=row.get('rotation', 0), opacity=row['opacity'], easing='linear')
            ]
        previous = -1
        normalized = []
        for key in keys:
            _require(
                isinstance(key, dict) and isinstance(key.get('rect'), list) and len(key['rect']) == 4,
                'A keyframe needs a position and size.',
            )
            time, rect = key.get('time'), key['rect']
            rotation = key.get('rotation', 0)
            easing = key.get('easing', 'linear')
            values = [time, *rect, rotation, key.get('opacity')]
            _require(
                all(type(v) in (float, int) and math.isfinite(v) for v in values), 'Keyframe values must be finite.'
            )
            # Times and rotations are emitted as float32 literals; only the float32 range bounds them.
            _require(
                0 <= time <= FLOAT32_MAX
                and time > previous
                and abs(rotation) <= FLOAT32_MAX
                and min(rect[:2]) >= 0
                and min(rect[2:]) > 0
                and rect[0] + rect[2] <= 1.0000001
                and rect[1] + rect[3] <= 1.0000001
                and 0 <= key['opacity'] <= 1
                and easing in ('linear', 'smooth', 'hold'),
                'Use increasing keyframe times, positive sizes, valid opacity and easing.',
            )
            previous = struct.unpack('<f', struct.pack('<f', time))[0]
            _require(
                not normalized or previous > normalized[-1]['time'],
                'Keyframe times must be distinct at runtime precision.',
            )
            normalized.append(dict(time=previous, rect=rect, opacity=key['opacity'], rotation=rotation, easing=easing))
        tracks.append(Timeline(index, normalized, bool(row.get('loop', False)), bindings=bindings))
    return tuple(tracks)


def build_image_layers(
    control,
    images,
    work,
    target,
    image_defaults,
    *,
    anchor_job=-1,
    opacity=0.45,
    callback=None,
    canvas=False,
    style_profile="textured",
    placed_layers=None,
    animate_first=False,
):
    from manifest_core import resolve_repackage
    from rui_bundle import HOME, run_tool

    project = json.loads(control.read_text(encoding='utf-8-sig'))
    _require(
        isinstance(project.get('name'), str) and re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*', project['name']),
        'The project needs the original named callback export.',
    )
    placement = None
    motion = None
    timelines = ()
    placed_layers, motion_arguments = split_layer_draft(placed_layers) if placed_layers else (placed_layers, {})
    if animate_first:
        _require(placed_layers, 'Choose a saved image project for the motion preset.')
    if placed_layers:
        images, placement = canvas_layout(control, project, placed_layers)
        canvas, opacity = True, 1.0
        timelines = collect_timelines(placed_layers, motion_arguments)
        _require(not (timelines and animate_first), 'Choose either authored keyframes or the motion preset.')
        for track in timelines:
            placement['layers'][track.index] = None
        if animate_first:
            motion = tuple(placement['layers'][0])
            placement['layers'][0] = None
    _require(
        images and all(path.suffix.lower() == '.png' for path in images),
        'Select PNG files for the new native image layers.',
    )
    _require(math.isfinite(opacity) and 0 < opacity <= 1, 'Image opacity must be greater than 0 and at most 1.')
    owner = hashlib.sha256(callback_owner(project, callback)[1].read_bytes()).hexdigest()
    digest = hashlib.sha256(f'rui-image-v7:{anchor_job}:{opacity}:{owner}'.encode())
    if canvas:
        digest.update(b':canvas')
    if motion or timelines:
        digest.update(b':generic-v39-motion')
    if motion:
        digest.update(json.dumps(motion).encode())
    if timelines:
        digest.update(json.dumps([(t.index, t.keys, t.loop, t.bindings) for t in timelines], sort_keys=True).encode())
        digest.update(json.dumps(motion_arguments, sort_keys=True).encode())
    if placement:
        digest.update(json.dumps(placement, sort_keys=True).encode())
    if style_profile != 'textured':
        digest.update(style_profile.encode())
    for path in (control, *images):
        with path.open('rb') as stream:
            digest.update(hashlib.file_digest(stream, 'sha256').digest())
    name = 'rs_img_' + digest.hexdigest()[:12]
    atlas_name = name + '_atlas'
    keys = tuple(f'{name}_{i+1}' for i in range(len(images)))
    layer = Overlay(name, keys, anchor_job, opacity, canvas, style_profile, motion=motion, timelines=timelines)
    rpak = work / (name + '.rpak')
    report = recompile_project(control, rpak, image_defaults=image_defaults, image_layer=layer)
    pngs = []
    for key, image in zip(keys, images):
        png = work / (key + '.png')
        shutil.copyfile(image, png)
        pngs.append(png)
    atlas = work / 'atlas'
    atlas_command = [
        rut_paths.HOST,
        'atlas',
        *pngs,
        '--out',
        atlas,
        '--name',
        atlas_name,
        '--mode',
        'ui',
    ]
    if placement:
        plan = work / 'image-placement.json'
        plan.write_text(json.dumps(placement), encoding='utf-8')
        atlas_command.extend(['--canvas-layout', plan])
    run_tool(atlas_command)
    run_tool([resolve_repackage({}), atlas / 'build.json'], atlas)
    atlas_rpak = atlas / 'packed' / (atlas_name + '.rpak')
    _require(atlas_rpak.is_file(), 'RePackage did not produce the image atlas.')

    template = (Path(__file__).resolve().parents[3] / 'plugins/rui_image_callback/rui_image_callback.cpp').read_text(encoding='utf-8-sig')
    rows = ',\n'.join(f'    {{{offset}, "{key}"}}' for offset, key in zip(layer.slots, keys))
    dynamic_constants = ''
    if layer.zero is not None:
        dynamic_constants = (
            f'    store(values, {layer.white}, 1.0f);\n'
            f'    store(values, {layer.zero}, 0.0f);\n'
            f'    store(values, {layer.mask}, UINT32_MAX);\n'
        )
    program = name + '_program.dll'
    donor_package, module = bring_program(project, callback, target, target / program, project['name'])
    before, after = motion_callback(layer)
    runtime = ''
    if timelines:
        runtime = timeline_runtime(timelines, motion_arguments)
        before = '    sample_motion(globals, values);'
    substitutions = {
        'RUI_CALLBACK_OWNER': OWNER_SOURCE,
        'RUI_EXPORT_NAME': name,
        'RUI_DONOR_MODULE': 'L' + json.dumps(program),
        'RUI_DONOR_MAIN': json.dumps(project['name']),
        'RUI_DONOR_HIDDEN': json.dumps(project['name'] + '__hidden'),
        'RUI_IMAGE_BINDINGS': rows,
        'RUI_DYNAMIC_CONSTANTS': dynamic_constants,
        'RUI_ALPHA_OFFSET': str(layer.alpha),
        'RUI_OPACITY': f'{opacity:.8f}f',
        'RUI_MOTION_BEFORE': before,
        'RUI_MOTION_AFTER': after,
        'RUI_RUNTIME': runtime,
    }
    callback_source = work / 'callback.cpp'
    for token, value in substitutions.items():
        template = template.replace(token, value)
    callback_source.write_text(template, encoding='utf-8')
    compile_callback(work, callback_source, rpak.with_suffix('.dll'))
    report.update(
        widget_route='ui/' + name,
        original_widget=project['name'],
        image_keys=list(keys),
        anchor_job=None if layer.canvas else layer.anchor_job,
        transform=layer.transform,
        opacity=opacity,
        callback_owner=module,
        image_style=style_profile,
    )
    if placement:
        report['image_placement'] = placement
    if motion:
        report['animated_image'] = dict(
            index=0, frame=layer.motion_first_frame, starting_rect=list(motion[:4]), opacity=motion[4], period_seconds=6
        )
    if timelines:
        report['motion_layers'] = [t.index + 1 for t in timelines]
        report['motion_arguments'] = motion_arguments
    report['weapon_ui_route'] = report['widget_route']
    return rpak, atlas_rpak, report, donor_package


def timeline_runtime(timelines, arguments=None):
    from rui_expression import encode_program

    arguments = arguments or {}
    easing = {'linear': 0, 'smooth': 1, 'hold': 2}

    def literal(value):
        return f'{value:.8f}f'

    arrays, rows = [], []
    for i, track in enumerate(timelines):
        keys = []
        for key in track.keys:
            pose = ', '.join(map(literal, (*key['rect'], key['rotation'], key['opacity'])))
            keys.append(f"    {{{literal(key['time'])}, {{{pose}}}, {easing[key['easing']]}}}")
        arrays.append(f'static const Key keys{i}[] = {{\n' + ',\n'.join(keys) + '\n};')
        bindings = []
        for j, (field_index, program) in enumerate(track.bindings):
            ops = ', '.join(
                f'{{{code}, {index}, {literal(value)}}}'
                for code, index, value in encode_program(program, list(arguments))
            )
            arrays.append(f'static const Op ops{i}_{j}[] = {{{ops}}};')
            bindings.append(f'{{{field_index}, ops{i}_{j}, {len(program)}}}')
        if bindings:
            arrays.append(f'static const Binding bindings{i}[] = {{{", ".join(bindings)}}};')
        slots = ', '.join(map(str, track.slots))
        binding_ref = f'bindings{i}, {len(bindings)}' if bindings else 'nullptr, 0'
        rows.append(
            f'    {{{track.index + 1}, keys{i}, {len(track.keys)}, {str(track.loop).lower()}, {slots}, {binding_ref}}}'
        )
    values = ', '.join(literal(value) for value in arguments.values()) or literal(0)
    arrays.append(f'static constexpr unsigned argumentCount = {len(arguments)};')
    arrays.append(f'static float argumentValues[{max(1, len(arguments))}] = {{{values}}};')
    definitions = '\n'.join([*arrays, 'static const Track tracks[] = {', ',\n'.join(rows), '};'])
    template = Path(__file__).with_name('rui_motion_runtime.hpp').read_text(encoding='utf-8-sig')
    return template.replace('RUI_TRACK_DEFINITIONS', definitions)


def motion_callback(layer):
    if layer.motion is None and not layer.timelines:
        return '', ''
    before = ''
    if layer.motion:
        x, y, w, h, opacity = (f'{value:.8f}f' for value in layer.motion)
        left, top, right, bottom, angle, pivot, alpha = layer.motion_slots
        before = f'''
    const float clock = globals ? load<float>(globals, 0x98) : 0.0f;
    const float phase = std::isfinite(clock) ? std::fmod(clock, 6.0f) * 1.04719755f : 0.0f;
    const float wave = std::sin(phase), cross = std::cos(phase);
    const float width = {w} * (1.0f + 0.35f * wave);
    const float height = {h} * (1.0f + 0.35f * cross);
    const float centerX = {x} + {w} * 0.5f + 0.10f * wave;
    const float centerY = {y} + {h} * 0.5f + 0.07f * cross;
    store(values, {left}, centerX - width * 0.5f);
    store(values, {top}, centerY - height * 0.5f);
    store(values, {right}, centerX + width * 0.5f);
    store(values, {bottom}, centerY + height * 0.5f);
    store(values, {angle}, 0.08333333f * wave);
    store(values, {pivot}, 0.5f);
    store(values, {alpha}, {opacity} * (0.65f + 0.35f * cross));
'''
    # Slot 6 starts at the scratch cursor. Run only the independent tail,
    # then restore the donor cursor for any subsequent engine work.
    count = 1 if layer.motion else len(layer.timelines)
    after = f'''
    const auto* header = load<const void*>(instance, 0);
    const auto* transform = header ? load<const char*>(header, 16) : nullptr;
    auto* state = load<char*>(instance, 24);
    if (transform && state) {{
        const auto donorCount = load<unsigned>(state, 8);
        if (donorCount >= {V39_FIRST_DONOR_FRAME} && donorCount <= {V39_FRAME_CAPACITY}) {{
            const auto* donorCursor = load<const char*>(state, 0);
            store(state, 0, transform + {layer.motion_stream_start});
            store(state, 8, {layer.motion_first_frame}u);
            reinterpret_cast<ExecuteTransforms>(utilities[6])(instance, {layer.motion_stream_end});
            store(state, 0, donorCursor);
            store(state, 8, std::max(donorCount, {layer.motion_first_frame + count}u));
        }}
    }}
'''
    return before, after
