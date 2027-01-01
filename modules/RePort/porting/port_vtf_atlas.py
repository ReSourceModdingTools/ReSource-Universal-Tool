"""Bounded VTF animation conversion for authored flipbook shaders.

Every frame becomes 1 layer of a texture array, with all of its mips and its stored blocks. A texture with more
frames than a txtr has layers becomes 1 atlas instead: mip 0 of every frame, decoded, and deliberately no smaller
mips, so filtering cannot blend neighboring frames.
The BC1 color decoding follows the existing authored ReSource hologram helper;
BC2/BC3 alpha and wrapped gutters are local format conversion work. Format
analysis credits: r-ex/rexx, rika, RSX/RePak and the respective contributors.
BC1/BC2/BC3 frames decode through the RUT native host (`texture decode-bc`,
multithreaded, byte-identical); the Python decoder is the fallback when the host
is missing or fails. No downloads or third-party implementation source are used.
"""

from __future__ import annotations

import hashlib
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
import rut_scratch  # noqa: E402
from vtf_mips import drawn_mips  # noqa: E402

# D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION: the largest 2D texture edge the target
# renderer (D3D11, feature level 11) can create. Frames and atlases are bounded by
# it; VTF width/height/frame counts are otherwise bounded only by their uint16 fields.
MAX_ATLAS_DIMENSION = 16384
PADDING = 1
# The layer count of a txtr header is 1 byte.
MAX_LAYERS = 255
MAX_FRAME_DIMENSION = MAX_ATLAS_DIMENSION - 2 * PADDING
FORMATS = {
    0: "RGBA8888",
    2: "RGB888",
    3: "BGR888",
    12: "BGRA8888",
    13: "BC1",
    14: "BC2",
    15: "BC3",
    20: "BC1 one-bit alpha",
}
# The stored blocks a texture array takes as they are: DXGI format (the sRGB one follows it) and bytes per block.
BLOCKS = {13: (71, 8), 20: (71, 8), 14: (74, 16), 15: (77, 16)}


def _check(ok, message):
    if not ok:
        raise ValueError(message)


def _cancel(cancel):
    if cancel is not None and cancel.is_set():
        raise InterruptedError("Animated texture atlas conversion cancelled.")


def _span(start, size, length):
    return 0 <= start <= length and 0 <= size <= length - start


def _image_size(width, height, fmt):
    _check(fmt in FORMATS, f"Unsupported VTF atlas image format {fmt}.")
    if fmt in {13, 20}:
        return ((width + 3) // 4) * ((height + 3) // 4) * 8
    if fmt in {14, 15}:
        return ((width + 3) // 4) * ((height + 3) // 4) * 16
    return width * height * (3 if fmt in {2, 3} else 4)


def inspect_vtf_frames(source):
    """Read VTF7.0-7.5 metadata and validate every frame/mip/resource extent."""
    source = Path(source).resolve(strict=True)
    size = source.stat().st_size
    _check(64 <= size, "VTF is truncated.")
    with source.open("rb") as stream:
        header = stream.read(80)
    _check(header[:4] == b"VTF\0", "Invalid VTF signature.")
    major, minor, header_size = struct.unpack_from("<III", header, 4)
    _check(major == 7 and 0 <= minor <= 5, "Only VTF7.0-7.5 atlas input is supported.")
    _check(
        header_size >= (80 if minor >= 3 else 65 if minor >= 2 else 64) and header_size <= size,
        "Invalid VTF header size.",
    )
    width, height, flags, frames, first_frame = struct.unpack_from("<HHIHH", header, 16)
    _check(
        0 < width <= MAX_FRAME_DIMENSION and 0 < height <= MAX_FRAME_DIMENSION,
        "VTF frame dimensions exceed the D3D11 texture limit.",
    )
    _check(1 <= frames, "Invalid VTF animation frame count.")
    _check(not flags & 0x4000, "Cubemap VTFs need a separate face-aware conversion; no faces will be dropped.")
    depth = struct.unpack_from("<H", header, 63)[0] if minor >= 2 else 1
    _check(depth == 1, "Volume VTFs need a separate slice-aware conversion; no slices will be dropped.")
    fmt = struct.unpack_from("<I", header, 52)[0]
    _check(fmt in FORMATS, f"No verified VTF atlas decoder for image format {fmt}.")
    mips = header[56]
    _check(1 <= mips <= max(width, height).bit_length(), "Invalid VTF mip count.")
    low_fmt = struct.unpack_from("<I", header, 57)[0]
    low_width, low_height = header[61], header[62]
    _check(bool(low_width) == bool(low_height), "Invalid VTF thumbnail dimensions.")
    low_size = _image_size(low_width, low_height, low_fmt) if low_width else 0
    resources = []
    high = []
    if minor >= 3:
        count = struct.unpack_from("<I", header, 68)[0]
        _check(80 + count * 8 <= header_size, "Invalid VTF resource table extent.")
        with source.open("rb") as stream:
            stream.seek(80)
            table = stream.read(count * 8)
        _check(len(table) == count * 8, "Truncated VTF resource table.")
        for index in range(count):
            tag, resource_flags, value = struct.unpack_from("<3sBI", table, index * 8)
            _check(resource_flags in {0, 2}, "Unsupported VTF resource flags.")
            resources.append((tag, resource_flags, value))
            if tag == b"\x30\0\0":
                _check(resource_flags == 0, "The VTF high-resolution resource cannot be inline.")
                high.append(value)
        _check(len(high) == 1, "The VTF high-resolution resource is missing or ambiguous.")
        image_offset = high[0]
    else:
        image_offset = header_size + low_size
    sizes = [_image_size(max(1, width >> mip), max(1, height >> mip), fmt) for mip in range(mips)]
    image_bytes = sum(sizes) * frames
    _check(
        image_offset >= header_size and _span(image_offset, image_bytes, size),
        "VTF mip/frame image data is truncated or overlaps its header.",
    )
    image_end = image_offset + image_bytes
    external_spans = [(image_offset, image_end, b"\x30\0\0")]
    seen_tags = set()
    with source.open("rb") as stream:
        for tag, resource_flags, value in resources:
            _check(tag not in seen_tags, "Duplicate VTF resource tags are ambiguous.")
            seen_tags.add(tag)
            if tag == b"\x30\0\0" or resource_flags & 2:
                continue
            _check(value >= header_size, "VTF resource overlaps the header.")
            if tag == b"\x01\0\0":
                _check(low_size > 0, "A VTF thumbnail resource has no image dimensions.")
                length = low_size
            else:
                _check(_span(value, 4, size), "VTF resource length is truncated.")
                stream.seek(value)
                length = 4 + struct.unpack("<I", stream.read(4))[0]
            _check(_span(value, length, size), "VTF resource payload exceeds the file.")
            external_spans.append((value, value + length, tag))
    external_spans.sort()
    for previous, following in zip(external_spans, external_spans[1:]):
        _check(previous[1] <= following[0], "VTF external resource payloads overlap.")
    offsets = [0] * mips
    cursor = image_offset
    for mip in reversed(range(mips)):
        offsets[mip] = cursor
        cursor += sizes[mip] * frames
    _check(cursor == image_end, "VTF frame/mip accounting differs from the resource extent.")
    drawn = drawn_mips(flags, mips)
    return {
        "source": str(source),
        "source_bytes": size,
        "version": f"{major}.{minor}",
        "header_size": header_size,
        "width": width,
        "height": height,
        "format": fmt,
        "format_name": FORMATS[fmt],
        "flags": flags,
        "frames": frames,
        "first_frame": first_frame,
        "mips": drawn,
        "mip_offsets": offsets[:drawn],
        "frame_bytes": sizes[:drawn],
        "image_offset": image_offset,
        "image_bytes": image_bytes,
        "wrap_s": not bool(flags & 4),
        "wrap_t": not bool(flags & 8),
    }


def _rgb565(value):
    return (
        ((value >> 11 & 31) * 255 + 15) // 31,
        ((value >> 5 & 63) * 255 + 31) // 63,
        ((value & 31) * 255 + 15) // 31,
    )


def _palette(c0, c1, four_colors):
    a, b = _rgb565(c0), _rgb565(c1)
    if four_colors or c0 > c1:
        colors = (a, b, tuple((2 * x + y) // 3 for x, y in zip(a, b)), tuple((x + 2 * y) // 3 for x, y in zip(a, b)))
        return [(*rgb, 255) for rgb in colors]
    return [(*a, 255), (*b, 255), (*(tuple((x + y) // 2 for x, y in zip(a, b))), 255), (0, 0, 0, 0)]


def decode_frame(payload, width, height, fmt, cancel=None):
    """Decode one stored mip/frame to RGBA8 without an alpha/color transform."""
    _check(0 < width <= MAX_FRAME_DIMENSION and 0 < height <= MAX_FRAME_DIMENSION, "Invalid frame decoder dimensions.")
    _check(len(payload) == _image_size(width, height, fmt), "VTF frame payload size differs from its format.")
    _cancel(cancel)
    if fmt == 0:
        return bytearray(payload)
    if fmt in {13, 14, 15, 20}:
        native = _decode_bc_native(payload, width, height, fmt, cancel)
        return native if native is not None else _decode_bc_python(payload, width, height, fmt, cancel)
    output = bytearray(width * height * 4)
    if fmt in {2, 3}:
        # Strided channel copies run at C speed; channel order is the only difference.
        red, blue = (0, 2) if fmt == 2 else (2, 0)
        output[0::4] = payload[red::3]
        output[1::4] = payload[1::3]
        output[2::4] = payload[blue::3]
        output[3::4] = b"\xff" * (width * height)
        return output
    if fmt == 12:
        output[0::4] = payload[2::4]
        output[1::4] = payload[1::4]
        output[2::4] = payload[0::4]
        output[3::4] = payload[3::4]
        return output
    raise ValueError(f"No verified VTF atlas decoder for image format {fmt}.")


_BC_NAMES = {13: "bc1", 20: "bc1", 14: "bc2", 15: "bc3"}


def _decode_bc_native(payload, width, height, fmt, cancel=None):
    """Decode BC blocks with the native host; None when the host is missing or fails (caller falls back)."""
    try:
        from porting_core import host_executable

        host = Path(host_executable())
    except Exception:
        return None
    if not host.is_file():
        return None
    with rut_scratch.TemporaryDirectory(prefix="rut_bc_") as folder:
        source, target = Path(folder) / "blocks.bin", Path(folder) / "pixels.rgba"
        source.write_bytes(payload)
        try:
            process = subprocess.Popen(
                [str(host), "texture", "decode-bc", _BC_NAMES[fmt], str(width), str(height), str(source), "--out", str(target)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        except OSError:
            return None
        try:
            while True:
                try:
                    code = process.wait(timeout=0.1)
                    break
                except subprocess.TimeoutExpired:
                    if cancel is not None and cancel.is_set():
                        process.kill()
                        process.wait()
                        _cancel(cancel)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
        if code or not target.is_file():
            return None
        output = bytearray(target.read_bytes())
    return output if len(output) == width * height * 4 else None


def _decode_bc_python(payload, width, height, fmt, cancel=None):
    """Pure-Python BC1/BC2/BC3 decode; the reference the native decoder matches byte for byte."""
    output = bytearray(width * height * 4)
    block_bytes = 8 if fmt in {13, 20} else 16
    wide, high = (width + 3) // 4, (height + 3) // 4
    row_bytes = width * 4
    for by in range(high):
        _cancel(cancel)
        rows = min(4, height - by * 4)
        for bx in range(wide):
            at = (by * wide + bx) * block_bytes
            color_at = at if block_bytes == 8 else at + 8
            c0, c1, indices = struct.unpack_from("<HHI", payload, color_at)
            palette = _palette(c0, c1, block_bytes == 16)
            if fmt == 14:
                bits = int.from_bytes(payload[at : at + 8], "little")
                texels = [
                    bytes((*palette[(indices >> (2 * pixel)) & 3][:3], ((bits >> (4 * pixel)) & 15) * 17))
                    for pixel in range(16)
                ]
            elif fmt == 15:
                a0, a1 = payload[at], payload[at + 1]
                if a0 > a1:
                    ap = [a0, a1] + [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
                else:
                    ap = [a0, a1] + [((5 - i) * a0 + i * a1) // 5 for i in range(1, 5)] + [0, 255]
                bits = int.from_bytes(payload[at + 2 : at + 8], "little")
                texels = [
                    bytes((*palette[(indices >> (2 * pixel)) & 3][:3], ap[(bits >> (3 * pixel)) & 7]))
                    for pixel in range(16)
                ]
            else:
                colors = [bytes(color) for color in palette]
                texels = [colors[(indices >> (2 * pixel)) & 3] for pixel in range(16)]
            columns = min(4, width - bx * 4)
            dest = (by * 4 * width + bx * 4) * 4
            for y in range(rows):
                output[dest : dest + columns * 4] = b"".join(texels[y * 4 : y * 4 + columns])
                dest += row_bytes
    return output


def _grid(width, height, frames):
    cell_width, cell_height = width + 2 * PADDING, height + 2 * PADDING
    choices = []
    for columns in range(1, min(frames, MAX_ATLAS_DIMENSION // cell_width) + 1):
        rows = (frames + columns - 1) // columns
        w, h = columns * cell_width, rows * cell_height
        if h <= MAX_ATLAS_DIMENSION:
            choices.append((max(w, h), w * h, abs(w - h), columns, rows, w, h))
    _check(choices, "All VTF frames cannot fit in a D3D11 texture; no frames will be discarded.")
    _, _, _, columns, rows, w, h = min(choices)
    return columns, rows, w, h


def still_layout(info):
    """The layout of build_atlas for a texture of 1 frame that is bound with its own mips."""
    width, height = info['width'], info['height']
    return dict(
        frame_count=1, columns=1, rows=1, atlas_width=width, atlas_height=height, frame_width=width, frame_height=height,
        cell_width=width, cell_height=height, padding=0, atlas_mip_count=info['mips'], source_mip_count=info['mips'],
        source_format=info['format_name'], wrap_s=info['wrap_s'], wrap_t=info['wrap_t'],
    )


def _dds_header(width, height, srgb=False):
    header = bytearray(128)
    header[:4] = b"DDS "
    struct.pack_into("<7I", header, 4, 124, 0x100F, height, width, width * 4, 0, 1)
    struct.pack_into("<II", header, 76, 32, 0x41)
    struct.pack_into("<5I", header, 88, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000)
    struct.pack_into("<I", header, 108, 0x1000)
    if srgb:
        struct.pack_into('<II4s', header, 76, 32, 4, b'DX10')
        header[88:108] = bytes(20)
        header.extend(struct.pack('<5I', 29, 3, 0, 1, 0))  # RGBA8_UNORM_SRGB, 2D
    return header


def _build_layers(source, destination, info, cancel, srgb):
    """Write every frame of a VTF as 1 layer of a DDS texture array, with all of its mips."""
    width, height, mips = info["width"], info["height"], info["mips"]
    # Direct3D 11 needs whole blocks at the largest mip of a block compressed texture.
    stored = info["format"] in BLOCKS and not width % 4 and not height % 4
    dxgi, unit = BLOCKS[info["format"]] if stored else (28, 4)
    pitch = (width + 3) // 4 * ((height + 3) // 4) * unit if stored else width * unit
    header = b"DDS " + struct.pack(
        "<7I", 124, (0x81007 if stored else 0x100F) | (0x20000 if mips > 1 else 0), height, width, pitch, 0, mips)
    header += bytes(44) + struct.pack("<II4s5I", 32, 4, b"DX10", 0, 0, 0, 0, 0)
    header += struct.pack("<5I", 0x1000 | (0x400008 if mips > 1 else 0), 0, 0, 0, 0)
    header += struct.pack("<5I", dxgi + bool(srgb), 3, 0, info["frames"], 0)
    hashes = []
    with source.open("rb") as stream, destination.open("xb") as target:
        target.write(header)
        for frame in range(info["frames"]):
            for mip in range(mips):
                _cancel(cancel)
                size = info["frame_bytes"][mip]
                stream.seek(info["mip_offsets"][mip] + frame * size)
                payload = stream.read(size)
                _check(len(payload) == size, "VTF changed or truncated during frame reading.")
                if not mip:
                    hashes.append(hashlib.sha256(payload).hexdigest())
                target.write(payload if stored else decode_frame(
                    payload, max(1, width >> mip), max(1, height >> mip), info["format"], cancel))
    name = {71: "BC1", 74: "BC2", 77: "BC3", 28: "RGBA8"}[dxgi]
    return dict(
        still_layout(info), layers=True, frame_count=info["frames"], frame_payload_sha256=hashes,
        sampler="layer = frame; wrapping by the sampler, a clamped axis stays half a texel inside",
        format=name + (" UNORM SRGB" if srgb else " UNORM"),
    )


def _hash(source, cancel=None):
    digest = hashlib.sha256()
    with source.open("rb") as stream:
        for data in iter(lambda: stream.read(1024 * 1024), b""):
            _cancel(cancel)
            digest.update(data)
    return digest.hexdigest()


@rut_job_log.tracked('atlas', note=lambda r, *a, **k: f"{r['frame_count']} frames of {r['frame_width']}x{r['frame_height']}, {rut_job_log.dds(r['path'])}")
def build_atlas(source, destination, cancel=None, *, srgb=False):
    """Write a fresh DDS with every source animation frame: 1 layer per frame ("layers" in the result), or an atlas.

    A layer keeps all mips and is sampled like a texture of its own. The atlas is for more frames than a txtr has
    layers. Its frame UV = uv_origin + (column,row)*uv_cell_step + local_uv*uv_scale.
    Apply local frac for wrapping or saturate for clamped axes, then sample with
    linear clamp at explicit mip 0. One-pixel wrap/clamp-aware gutters avoid
    frame seams; do not generate atlas mipmaps or enable anisotropic filtering.
    """
    from batch_work_cache import made_dds

    _check(isinstance(srgb, bool), 'Atlas color-space selection must be Boolean.')
    _cancel(cancel)
    source = Path(source).resolve(strict=True)
    destination = Path(destination).resolve()
    _check(source != destination, "Atlas output cannot replace its source VTF.")
    if destination.exists():
        raise FileExistsError("Atlas destination already exists; choose a fresh file.")
    info = inspect_vtf_frames(source)
    source_hash = _hash(source, cancel)
    common = {
        "path": str(destination),
        "source": str(source),
        "source_sha256": source_hash,
        "source_version": info["version"],
        "source_flags": info["flags"],
        "first_frame_header": info["first_frame"],
        "all_frame_mip_extents_validated": True,
        "srgb": srgb,
        "alpha_preserved": True,
    }
    if info["frames"] <= MAX_LAYERS:
        destination.parent.mkdir(parents=True, exist_ok=True)
        try:
            layout = _build_layers(source, destination, info, cancel, srgb)
            _check(_hash(source, cancel) == source_hash, "Source VTF changed during the conversion.")
        except BaseException:
            destination.unlink(missing_ok=True)
            raise
        made_dds(destination, 'vtf frames', source_hash, srgb)
        return common | layout
    columns, rows, width, height = _grid(info["width"], info["height"], info["frames"])
    cell_width, cell_height = info["width"] + 2 * PADDING, info["height"] + 2 * PADDING
    atlas = bytearray(width * height * 4)
    payload_hashes, rgba_hashes = [], []
    with source.open("rb") as stream:
        for frame in range(info["frames"]):
            _cancel(cancel)
            stream.seek(info["mip_offsets"][0] + frame * info["frame_bytes"][0])
            payload = stream.read(info["frame_bytes"][0])
            _check(len(payload) == info["frame_bytes"][0], "VTF changed or truncated during frame decoding.")
            decoded = decode_frame(payload, info["width"], info["height"], info["format"], cancel)
            payload_hashes.append(hashlib.sha256(payload).hexdigest())
            rgba_hashes.append(hashlib.sha256(decoded).hexdigest())
            cell_x, cell_y = (frame % columns) * cell_width, (frame // columns) * cell_height
            row_bytes = info["width"] * 4
            for y in range(cell_height):
                if y % 64 == 0:
                    _cancel(cancel)
                local_y = y - PADDING
                src_y = local_y % info["height"] if info["wrap_t"] else min(max(local_y, 0), info["height"] - 1)
                row = decoded[src_y * row_bytes : (src_y + 1) * row_bytes]
                left = row[-4:] if info["wrap_s"] else row[:4]
                right = row[:4] if info["wrap_s"] else row[-4:]
                start = ((cell_y + y) * width + cell_x) * 4
                atlas[start : start + cell_width * 4] = left + row + right
    _check(_hash(source, cancel) == source_hash, "Source VTF changed during atlas conversion.")
    _cancel(cancel)
    destination.parent.mkdir(parents=True, exist_ok=True)
    created = False
    try:
        with destination.open("xb") as stream:
            created = True
            stream.write(_dds_header(width, height, srgb))
            view = memoryview(atlas)
            for at in range(0, len(atlas), 1024 * 1024):
                _cancel(cancel)
                stream.write(view[at : at + 1024 * 1024])
        _check(destination.stat().st_size == (148 if srgb else 128) + len(atlas), "Atlas DDS write was incomplete.")
    except Exception:
        if created and destination.is_file():
            destination.unlink()
        raise
    made_dds(destination, 'vtf frames', source_hash, srgb)
    return common | {
        "source_format": info["format_name"],
        "frame_count": info["frames"],
        "frame_width": info["width"],
        "frame_height": info["height"],
        "source_mip_count": info["mips"],
        "atlas_mip_count": 1,
        "all_mip0_frames_preserved": True,
        "columns": columns,
        "rows": rows,
        "atlas_width": width,
        "atlas_height": height,
        "cell_width": cell_width,
        "cell_height": cell_height,
        "padding": PADDING,
        "wrap_s": info["wrap_s"],
        "wrap_t": info["wrap_t"],
        "uv_origin": [PADDING / width, PADDING / height],
        "uv_scale": [info["width"] / width, info["height"] / height],
        "uv_cell_step": [cell_width / width, cell_height / height],
        "sampler": "linear clamp, explicit mip 0; local wrap/clamp per axis",
        "format": "RGBA8 UNORM SRGB" if srgb else "RGBA8 UNORM",
        "frame_payload_sha256": payload_hashes,
        "frame_rgba_sha256": rgba_hashes,
    }
