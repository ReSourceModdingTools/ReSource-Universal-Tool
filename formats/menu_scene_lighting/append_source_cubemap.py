"""Append authored TF2 BC6H cubemap frames to a matching S3 VTF array.

No image recompression or color changes. Existing mip/frame/face bytes and
per-frame CMA values are retained. The optional source-file CRC resource is
omitted because it describes the old source file, not the merged array.
"""

import struct
from pathlib import Path

IMAGE = 0x30  # high-res image data
CMA = 0x414D43  # 'CMA' per-frame cubemap values
CRC = 0x435243  # 'CRC' source-file checksum
INLINE = 0x2  # resource value is the data itself


def inspect(blob):
    if blob[:4] != b'VTF\0' or struct.unpack_from('<2I', blob, 4) != (7, 5):
        raise ValueError('Expected inspected VTF7.5 profile')
    header = struct.unpack_from('<I', blob, 12)[0]
    width, height = struct.unpack_from('<2H', blob, 16)
    flags = struct.unpack_from('<I', blob, 20)[0]
    frames = struct.unpack_from('<H', blob, 24)[0]
    fmt = struct.unpack_from('<I', blob, 52)[0]
    mips = blob[56]
    depth = struct.unpack_from('<H', blob, 63)[0]
    if fmt != 66 or not flags & 0x4000 or depth != 1:
        raise ValueError('Expected BC6H cubemap array with depth1')
    count = struct.unpack_from('<I', blob, 68)[0]
    if 80 + 8 * count > header:
        raise ValueError('VTF resource table exceeds header')
    resources = {}
    for i in range(count):
        tag, value = struct.unpack_from('<II', blob, 80 + 8 * i)
        resources[tag & 0xFFFFFF] = (tag >> 24, value)
    if IMAGE not in resources or CMA not in resources:
        raise ValueError('Expected image and CMA resources')
    unsupported = [tag for tag, (rflags, _) in resources.items() if tag not in (IMAGE, CMA) and not rflags & INLINE]
    if unsupported:
        # Out-of-line resources (for example a low-res thumbnail) would be lost
        # or left pointing at stale offsets by the merge.
        raise ValueError('Unsupported external VTF resources: ' + ', '.join(f'{t:06X}' for t in unsupported))
    dataflags, offset = resources[IMAGE]
    if dataflags:
        raise ValueError('Image resource must be external data')
    cflags, cvalue = resources[CMA]
    if cflags == 2:
        cma = struct.pack('<I', cvalue)
    elif cflags == 0:
        count = struct.unpack_from('<I', blob, cvalue)[0]
        cma = blob[cvalue + 4 : cvalue + 4 + count]
    else:
        raise ValueError('Unsupported CMA resource flags')
    if len(cma) != 4 * frames:
        raise ValueError('CMA frame count mismatch')
    # Smallest mip first; each mip stores frames x 6 faces of 16-byte BC6H blocks.
    sizes = [
        max(1, ((width >> m) + 3) // 4) * max(1, ((height >> m) + 3) // 4) * 16 * 6
        for m in reversed(range(mips))
    ]
    if offset + sum(sizes) * frames != len(blob):
        raise ValueError('Unexpected cubemap image layout')
    return dict(
        header=header,
        width=width,
        height=height,
        flags=flags,
        frames=frames,
        format=fmt,
        mips=mips,
        depth=depth,
        offset=offset,
        cma=cma,
        sizes=sizes,
        resources=resources,
    )


def append(target, source, keep=None):
    """keep: how many frames of the target stay, from the first one. Default all."""
    t = inspect(target)
    keep = t['frames'] if keep is None else keep
    if not 0 < keep <= t['frames']:
        raise ValueError(f"Cannot keep {keep} of {t['frames']} cubemap frames")
    s = inspect(source)
    for key in ('width', 'height', 'flags', 'format', 'mips', 'depth'):
        if t[key] != s[key]:
            raise ValueError('Incompatible cubemap ' + key)
    frames = keep + s['frames']
    if frames > 65535:
        raise ValueError('VTF frame count overflow')
    # Keep the target's inline resources (they describe the array, not the file),
    # except the CRC of the old source file.
    kept = [
        ((rflags << 24) | tag, value)
        for tag, (rflags, value) in t['resources'].items()
        if tag not in (IMAGE, CMA, CRC)
    ]
    header = bytearray(target[: t['header']])
    struct.pack_into('<H', header, 24, frames)
    struct.pack_into('<I', header, 68, 2 + len(kept))
    header[80:] = bytes(len(header) - 80)
    cma = t['cma'][: 4 * keep] + s['cma']
    dataoffset = len(header) + 4 + len(cma)
    struct.pack_into('<II', header, 80, IMAGE, dataoffset)
    struct.pack_into('<II', header, 88, CMA, len(header))
    for i, entry in enumerate(kept):
        struct.pack_into('<II', header, 96 + 8 * i, *entry)
    data = []
    target_view, source_view = memoryview(target), memoryview(source)
    to = t['offset']
    so = s['offset']
    for size in t['sizes']:
        data.append(target_view[to : to + size * keep])
        to += size * t['frames']
        data.append(source_view[so : so + size * s['frames']])
        so += size * s['frames']
    result = bytes(header) + struct.pack('<I', len(cma)) + cma + b''.join(data)
    inspect(result)
    return result


if __name__ == '__main__':
    import argparse

    p = argparse.ArgumentParser()
    p.add_argument('target')
    p.add_argument('source')
    p.add_argument('output')
    a = p.parse_args()
    Path(a.output).write_bytes(append(Path(a.target).read_bytes(), Path(a.source).read_bytes()))
