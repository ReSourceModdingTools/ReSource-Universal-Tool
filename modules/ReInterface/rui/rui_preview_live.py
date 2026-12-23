"""Read the selected classic v39 instance through Universal Native Analysis."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from contextlib import contextmanager
import ctypes as C
from ctypes import wintypes as W
from pathlib import Path
import json
import math
import re
import struct

# The v39 nested renderer bounds the handle, addresses its pool, loads the
# instance through the resulting index, and checks its hidden byte.
_POOL = re.compile(
    rb"\x25(?P<mask>.{4})\x48\x8d\x3d(?P<disp>.{4})" rb"\x48\x8d\x04\x80\x48\x8b\x3c\xc7\x80\x7f(?P<hidden>.)\x00", re.S
)
_VALUE_READ = re.compile(rb"\x8b\x54\x10(?P<data>.)\x83\xfa\xff", re.S)
_POINTER = struct.Struct("<Q")
_HEADER_SIZE = 120
_MODULE_SNAPSHOT = 8
_PROCESS_SNAPSHOT = 2


def locate_pool(binary):
    """Derive the ASLR-relative pool and instance fields from executable bytes."""
    from native_catalog import inspect

    virtual = inspect(binary.path)["sections"]
    results = set()
    for rva, size, raw, flags in binary.pe.sections:
        if not flags & 0x20000000:
            continue
        for match in _POOL.finditer(binary.data, raw, raw + size):
            read = list(_VALUE_READ.finditer(binary.data, max(raw, match.start() - 48), match.start()))
            if len(read) != 1:
                continue
            (mask,) = struct.unpack("<I", match["mask"])
            stride = (1 + 4) * 8
            if mask < 255 or mask > 8191 or (mask + 1) & mask:
                continue
            pool = rva + match.end("disp") - raw + struct.unpack("<i", match["disp"])[0]
            if not any(
                row["rva"] <= pool and pool + stride * (mask + 1) <= row["rva"] + row["virtualBytes"] for row in virtual
            ):
                continue
            hidden, data = match["hidden"][0], read[0]["data"][0]
            if 8 <= hidden < data <= 128:
                results.add((pool, stride, mask + 1, hidden, data))
    if len(results) != 1:
        raise ValueError("Native Analysis could not identify a unique v39 RUI instance pool in this executable.")
    return results.pop()


def locate_globals(binary):
    """Image-relative pointers to globals blocks, found by how code loads the game time from them."""
    found = set()
    for rva, size, raw, flags in binary.pe.sections:
        if flags & 0x20000000:
            # mov r64, [rip + globals]; movss xmm, [r64 + 16]
            for match in re.finditer(
                rb"\x48\x8b[\x05\x0d\x15\x1d\x25\x2d\x35\x3d](.{4})\xf3\x0f\x10[\x40-\x7f]\x10",
                binary.data[raw : raw + size],
                re.S,
            ):
                found.add(rva + match.start() + 7 + struct.unpack("<i", match[1])[0])
    return found


def client_clock(read, base, extent, candidates):
    """Address of the client's game time, or None when the running game does not identify one."""
    clocks = set()
    for candidate in candidates:
        slot = read(base + candidate, 8) if 0 <= candidate <= extent - 8 else None
        (address,) = _POINTER.unpack(slot) if slot else (0,)
        block = read(address, 80) if base <= address < base + extent else None
        if not block:
            continue
        (now,), (tick, interval) = struct.unpack_from("<f", block, 16), struct.unpack_from("<if", block, 64)
        # The tick count and its interval give the same time, within a second of interpolation.
        # The byte after them tells the client's block from the server's.
        if 0 < interval < 1 and math.isfinite(now) and abs(tick * interval - now) < 1 and block[77] == 1:
            clocks.add(address + 16)
    return clocks.pop() if len(clocks) == 1 else None


def locate_font_table(binary):
    # The text job resolves four style faces through one image-relative table.
    # Require the matching indexed loads for all four style lanes.
    forms = [bytes.fromhex(op) for op in ("498b94ca", "4d8b84ca", "4d8b8cca", "4d8b94ca")]
    candidates = set()
    for rva, size, raw, flags in binary.pe.sections:
        if not flags & 0x20000000:
            continue
        for match in re.finditer(re.escape(forms[0]) + rb"(.{4})", binary.data[raw : raw + size], re.S):
            suffix = match[1]
            at = raw + match.end()
            if all(binary.data.find(form + suffix, at, at + 106) != -1 for form in forms[1:]):
                candidates.add(struct.unpack("<I", suffix)[0])
    return candidates.pop() if len(candidates) == 1 else None


def requested_fonts(path, project):
    def section(name):
        leaf = project["sections"][name]["file"]
        if Path(leaf).name != leaf:
            raise ValueError("Invalid native section path.")
        return (path.parent / leaf).read_bytes()

    styles, defaults, jobs = section("styles"), section("defaults"), section("render_jobs")
    for record in project["render_jobs"]["jobs"]:
        if record["type"] != 0 or record["size"] != 22:
            continue
        start = record["offset"]
        if not 0 <= start <= len(jobs) - 22:
            continue
        for style in set(jobs[start + 6 : start + 10]):
            at = style * 68 + 44
            if at + 2 <= len(styles):
                (offset,) = struct.unpack_from("<H", styles, at)
                if offset + 2 <= min(project["counts"]["defaults_bytes"], len(defaults)):
                    yield struct.unpack_from("<H", defaults, offset)[0]


class ProcessEntry(C.Structure):
    _fields_ = [
        ("size", W.DWORD),
        ("usage", W.DWORD),
        ("pid", W.DWORD),
        ("heap", C.c_size_t),
        ("module", W.DWORD),
        ("threads", W.DWORD),
        ("parent", W.DWORD),
        ("priority", W.LONG),
        ("flags", W.DWORD),
        ("name", W.WCHAR * 260),
    ]


class ModuleEntry(C.Structure):
    _fields_ = [
        ("size", W.DWORD),
        ("module_id", W.DWORD),
        ("pid", W.DWORD),
        ("global_usage", W.DWORD),
        ("process_usage", W.DWORD),
        ("base", C.c_void_p),
        ("bytes", W.DWORD),
        ("module", W.HMODULE),
        ("name", W.WCHAR * 256),
        ("path", W.WCHAR * 260),
    ]


def entries(api, flag, pid, record, first, following):
    snapshot = api.k.CreateToolhelp32Snapshot
    snapshot.argtypes, snapshot.restype = [W.DWORD, W.DWORD], W.HANDLE
    handle = snapshot(flag, pid)
    if handle in (None, C.c_void_p(-1).value):
        raise C.WinError(C.get_last_error())
    try:
        row = record()
        row.size = C.sizeof(record)
        for func in (first, following):
            func.argtypes, func.restype = [W.HANDLE, C.POINTER(record)], W.BOOL
        valid = first(handle, C.byref(row))
        while valid:
            yield row
            valid = following(handle, C.byref(row))
    finally:
        api.k.CloseHandle(handle)


def locate_game(source):
    for directory in source.parents:
        executable = directory / "r5apex.exe"
        if executable.is_file():
            return executable.resolve()
    raise ValueError("Could not locate the game executable beside the source package.")


@contextmanager
def process_for_game(path, pid):
    from native_runtime import API

    api = API()
    if pid is None:
        candidates = [
            row.pid
            for row in entries(api, _PROCESS_SNAPSHOT, 0, ProcessEntry, api.k.Process32FirstW, api.k.Process32NextW)
            if row.name.casefold() == path.name.casefold()
        ]
    else:
        candidates = [pid]
    matches = []
    try:
        for pid in candidates:
            handle = api.k.OpenProcess(0x1000 | 0x10, False, pid)  # query image and read memory
            if not handle:
                continue
            try:
                if api.image(handle) == path:
                    api.amd64(handle)
                    matches.append((pid, handle))
                    handle = None
            except OSError:
                continue
            finally:
                if handle:
                    api.k.CloseHandle(handle)
        if len(matches) != 1:
            raise ValueError("Open exactly one running copy of the game from this package’s installation.")
        resolved_pid, handle = matches[0]
        yield api, handle, resolved_pid
    finally:
        for _, handle in matches:
            api.k.CloseHandle(handle)


def draw_scalar_offsets(project):
    """Select instance floats consumed by the v39 preview compositor."""
    offsets = set()
    for style in project.get("layout", {}).get("style_words", []):
        # Colors, tint, blend, premultiply and color matrix; then the type's own
        # words. Word 22 of a text style selects an integer font index.
        offsets.update(style[1:22])
        if style and style[0] == 0:
            offsets.update(style[23:34])
        elif style and style[0] == 2:
            offsets.update(style[22:29])
    # Transform records also contain frame indices. Only take operands
    # read as float selectors by the matching operation in the renderer.
    transform_selectors = {
        2: (1, 2, 3, 4),
        3: (1, 2, 3, 4),
        4: (1, 2, 3, 4),
        5: (1, 2, 3, 4),
        6: (1, 2, 3, 4),
        7: (1, 2, 3, 4),
        8: (1, 2, *range(4, 10)),
        9: (1, 2, *range(4, 10)),
        10: (1, 2, *range(4, 10)),
        11: (1, 2, 4, 5, *range(7, 15)),
        12: (1, 2, 3),
    }
    for group in project.get("transform_groups", []):
        indices = transform_selectors.get(group.get("opcode"), ())
        for operands in group.get("operands", []):
            offsets.update(operands[i] for i in indices if i < len(operands))
    for job in project.get("render_jobs", {}).get("jobs", []):
        words = job.get("words", [])
        kind = job.get("type")
        if kind in (1, 4) and len(words) >= 23:
            # Drawn range, image region, mask pivot, translation, scale and rotation.
            offsets.update(words[5:20])
            # The mask placement flag is 1 byte, read from its aligned word.
            offsets.add(words[20] & ~3)
        elif kind in (2, 3) and len(words) >= 14:
            # Drawn range and image region.
            offsets.update(words[4:12])
        elif kind == 0 and len(words) >= 11:
            # Fit width, fit height, wrap width, alignment and line gap.
            offsets.update(words[6:11])
    return offsets


def visible_instances(read, pool, callback, project):
    """Stable values of every visible instance of the RUI, in address order, without retaining process pointers."""
    base, stride, count, hidden_at, data_at = pool
    total_size = project["counts"]["instance_bytes"]
    # The game keeps only the arguments in an instance. What a callback calculates lives past them in
    # its own frame, so instance memory beyond the arguments belongs to something else.
    kept_size = project["counts"]["defaults_bytes"]
    if not 0 < total_size <= 65535 or not 0 <= kept_size <= total_size:
        raise ValueError("Invalid v39 instance size.")
    name = project["name"]
    draw_offsets = draw_scalar_offsets(project)

    def string(address, limit=4096):
        result = bytearray()
        while address and len(result) < limit:
            size = min(limit - len(result), 4096 - address % 4096, 256)
            raw = read(address, size)
            if raw is None:
                return None
            stop = raw.find(b"\0")
            if stop >= 0:
                result.extend(raw[:stop])
                try:
                    return result.decode("utf-8")
                except UnicodeDecodeError:
                    return None
            result.extend(raw)
            address += size
        return None

    def values(address):
        raw = read(address + data_at, kept_size) if kept_size else b""
        if raw is None:
            return None
        result, scalars, text, nested = {}, {}, {}, {}
        for arg in project.get("argument_descriptors", []):
            offset, kind = arg["offset"], arg["kind"]
            size = {1: 8, 2: 8, 3: 4, 4: 4, 5: 4, 6: 8, 7: 12, 8: 16, 9: 4, 12: 8}.get(kind, 0)
            if not size or not 0 <= offset <= len(raw) - size:
                continue
            if kind in (1, 2, 12):
                (pointer,) = _POINTER.unpack_from(raw, offset)
                argument_text = string(pointer) if pointer else ""
                if argument_text is not None and (kind != 12 or all(ord(char) >= 32 for char in argument_text)):
                    result[str(offset)] = argument_text
            elif kind in (3, 4):
                (result[str(offset)],) = struct.unpack_from("<i", raw, offset)
            else:
                floats = struct.unpack_from("<" + "f" * (size // 4), raw, offset)
                if all(math.isfinite(value) for value in floats):
                    result[str(offset)] = floats[0] if size == 4 else list(floats)
                for i, value in enumerate(floats):
                    if math.isfinite(value):
                        scalars[str(offset + i * 4)] = value
        targets = {}
        for job in project.get("render_jobs", {}).get("jobs", []):
            offset = job.get("target_offset")
            if job.get("type") in (3, 4) and type(offset) is int and 0 <= offset <= len(raw) - 4:
                (targets[str(offset)],) = struct.unpack_from("<I", raw, offset)
            words = job.get("words", [])
            if job.get("type") == 0 and len(words) > 5 and 0 <= words[5] <= len(raw) - 8:
                (pointer,) = _POINTER.unpack_from(raw, words[5])
                content = string(pointer) if pointer > 0x10000 else ""
                if content is not None:
                    text[str(words[5])] = content
            if job.get("type") == 5 and len(words) > 3 and 0 <= words[3] <= len(raw) - 4:
                (child,) = struct.unpack_from("<I", raw, words[3])
                if child == 0xFFFFFFFF:
                    continue
                slot = read(base + (child & (count - 1)) * stride, 8)
                child_address = _POINTER.unpack(slot)[0] if slot else 0
                child_instance = read(child_address, data_at) if child_address > 0x10000 else None
                if child_instance and not child_instance[hidden_at]:
                    header = _POINTER.unpack_from(child_instance)[0]
                    name_pointer = read(header, 8) if header > 0x10000 else None
                    child_name = string(_POINTER.unpack(name_pointer)[0], 1024) if name_pointer else None
                    if child_name and re.fullmatch(r"[a-zA-Z0-9_][a-zA-Z0-9_./-]*", child_name):
                        nested[str(words[3])] = child_name
        for offset in draw_offsets:
            if type(offset) is int and 0 <= offset <= len(raw) - 4:
                (value,) = struct.unpack_from("<f", raw, offset)
                if math.isfinite(value):
                    scalars[str(offset)] = value
        return result, scalars, targets, text, nested

    pointers = set()
    block = min(count, 65536 // stride)
    for start in range(0, count, block):
        raw = read(base + start * stride, min(block, count - start) * stride)
        if raw is None:
            raise ValueError("The live RUI pool could not be read.")
        pointers.update(_POINTER.unpack_from(raw, at)[0] for at in range(0, len(raw), stride))

    matches = []
    headers = {}
    for pointer in sorted(pointers):
        if pointer <= 0x10000:
            continue
        instance = read(pointer, data_at)
        if not instance or instance[hidden_at]:
            continue
        (header_pointer,) = _POINTER.unpack_from(instance)
        if header_pointer not in headers:
            header = read(header_pointer, _HEADER_SIZE) if header_pointer > 0x10000 else None
            valid = (
                bool(header)
                and struct.unpack_from("<Q", header, 104)[0] == callback
                and (
                    struct.unpack_from("<H", header, 68)[0] == total_size
                    and struct.unpack_from("<H", header, 76)[0] == project["counts"]["jobs"]
                )
            )
            headers[header_pointer] = valid and string(_POINTER.unpack_from(header)[0], 1024) == name
        if not headers[header_pointer]:
            continue
        first = values(pointer)
        live_instance = read(pointer, data_at)
        if (
            first is not None
            and first == values(pointer)
            and live_instance
            and not live_instance[hidden_at]
            and (_POINTER.unpack_from(live_instance)[0] == header_pointer)
        ):
            matches.append(first)
    return matches


@contextmanager
def open_capture(path, pid=None, game=None):
    """Attach to the running game and yield a function that reads the visible instances of the RUI.

    game: executable to use when the source package is not inside the running installation."""
    from native_analysis import Image
    from native_runtime import sha

    project = json.loads(path.read_text(encoding="utf-8-sig"))
    if project.get("native_version") != 39 or project.get("project_format") != "classic-rui-v39":
        raise ValueError("Expected a classic v39 native control.json.")
    source = (path.parent / project["source"]).resolve(strict=True)
    try:
        executable = locate_game(source)
    except ValueError:
        if game is None:
            raise
        executable = game
    if game is not None:
        executable = Path(game).resolve(strict=True)
    dll = source.with_suffix(".dll").resolve(strict=True)
    with process_for_game(executable, pid) as (api, handle, game_pid):
        engine = Image(executable)
        pool, stride, count, hidden, data = locate_pool(engine)
        binary = Image(dll)
        callback = next(
            (
                row["rva"]
                for row in binary.inventory()["exports"]
                if row["name"] == project["name"] and not row["forwarder"]
            ),
            None,
        )
        modules = {}
        for entry in entries(api, _MODULE_SNAPSHOT, game_pid, ModuleEntry, api.k.Module32FirstW, api.k.Module32NextW):
            item = Path(entry.path).resolve()
            if item in (executable, dll):
                modules[item] = (entry.base, entry.bytes)
            elif dll not in modules and item.name.casefold() == dll.name.casefold() and sha(item) == binary.sha:
                modules[dll] = (entry.base, entry.bytes)  # the same callbacks in another installation
        if callback is None or executable not in modules or dll not in modules:
            raise ValueError("The matching runtime callback is not loaded. Open the screen containing the widget.")
        engine_base, extent = modules[executable]
        dll_base, dll_extent = modules[dll]
        if pool + stride * count > extent or callback >= dll_extent:
            raise ValueError("The derived RUI addresses exceed the loaded image bounds.")
        if sha(dll) != binary.sha or sha(executable) != engine.sha:
            raise ValueError("A module changed on disk during capture.")

        def read(address, size):
            if not address or address + size >= (1 << 47):
                return None
            result = api.read(handle, address, size)
            return bytes.fromhex(result["bytes"]) if result["complete"] else None

        if read(dll_base + callback, 16) != binary.pe.read(callback, 16):
            raise ValueError("The live callback code does not match the source DLL.")
        table = locate_font_table(engine)
        clock = client_clock(read, engine_base, extent, locate_globals(engine))
        fonts = sorted(face for face in set(requested_fonts(path, project)) if face < 32)

        def state(values):
            args, scalars, targets, text, nested = values
            faces = {}
            if table and table + 32 * 8 <= extent:
                for face in fonts:
                    address = read(engine_base + table + face * 8, 8)
                    descriptor = _POINTER.unpack(address)[0] if address else 0
                    fingerprint = read(descriptor + 8, 40) if descriptor else None
                    if fingerprint and any(fingerprint):
                        faces[str(face)] = fingerprint.hex()
            return {
                "schema": "resource-rui-live-preview-v1",
                "pid": game_pid,
                "guid": project["guid"],
                "callback_sha256": binary.sha,
                "engine_sha256": engine.sha,
                "arguments": args,
                "scalars": scalars,
                "render_targets": targets,
                "font_faces": faces,
                "render_text": text,
                "nested_widgets": nested,
            }

        def game_time():
            raw = read(clock, 4) if clock else None
            (now,) = struct.unpack("<f", raw) if raw else (math.nan,)
            return now if math.isfinite(now) and now >= 0 else None

        def instances():
            place = (engine_base + pool, stride, count, hidden, data)
            return [state(values) for values in visible_instances(read, place, dll_base + callback, project)]

        instances.game_time = game_time
        yield instances


def capture(path, pid=None):
    """Use a hash-matched callback export in the live copy of the same installation."""
    with open_capture(path, pid) as instances:
        found = instances()
    if len(found) != 1:
        name = json.loads(path.read_text(encoding="utf-8-sig"))["name"]
        raise ValueError(
            f"Found {len(found)} stable visible instances of {name}. "
            "Open the screen with a single instance and retry."
        )
    return found[0]
