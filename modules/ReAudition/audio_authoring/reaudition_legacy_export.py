"""Export original Bink sources from retail Miles v13 banks.

MilesBankGetSourceName and SourceTemplateId establish
the directory at 0x40, descriptor pools at 0x48/0x50, 0x58-byte descriptors,
name strings at 0x70 and source count at 0xa0. Sources remain encoded verbatim.
Stream selection requires a complete matching Bink header and packet graph,
not a filename or weapon-specific exception. Original banks are never changed.
"""

import hashlib
import json
from pathlib import Path
import struct

from miles_v40_pack import bink_info
from reaudition_stock_catalog import text_at, check_extent, u32
from reaudition_stock_import import safe_alias


def localized_sources(data):
    """Casefolded names of v13 sources whose descriptors are stored per language, outside the bank."""
    strings, directory, count = u32(data, 0x70), u32(data, 0x40), u32(data, 0xA0)
    check_extent(data, directory, count * 8, "source directory")
    rows = (struct.unpack_from("<II", data, directory + index * 8) for index in range(count))
    return {text_at(data, strings + ref, "source name").casefold() for ref, tag in rows if tag & 0x80000000}


def export_sources(bank, output, find="", names=None, *, resume=False):
    bank, output = Path(bank).resolve(), Path(output).resolve()
    data = bank.read_bytes()
    if data[:8] != b"KNBC\x0d\0\0\0":
        raise ValueError("This export profile requires a retail Miles v13 bank.")
    if output.exists() and not resume:
        raise FileExistsError(output)
    strings, directory, count = u32(data, 0x70), u32(data, 0x40), u32(data, 0xA0)
    check_extent(data, directory, count * 8, "source directory")
    if names is not None:
        names = {name.casefold() for name in names}
    streams = []
    for path in sorted(bank.parent.glob(bank.stem + "*.mstr")):
        with path.open("rb") as handle:
            header = handle.read(32)
        if len(header) >= 24 and header[:6] == b"RTSC\x02\0":
            streams.append((path, struct.unpack_from("<hI", header, 6)))
    output.mkdir(parents=True, exist_ok=resume)
    rows, aliases = [], {}
    for index in range(count):
        ref, tag = struct.unpack_from("<II", data, directory + index * 8)
        name = text_at(data, strings + ref, "source name")
        if find.casefold() not in name.casefold() or (names is not None and name.casefold() not in names):
            continue
        pool = u32(data, 0x50 if tag & 0x80000000 else 0x48)
        at = pool + (tag & 0x7FFFFFFF) * 0x58
        check_extent(data, at, 0x58, "source descriptor")
        rate = struct.unpack_from("<H", data, at + 0x14)[0]
        # Ordinary v13 sources use the nonlocalized RTSC stream. The following
        # ushort is a channel mask (6-channel sources store 0x003f), not locale.
        if tag & 0x80000000:
            raise ValueError(f"Localized source requires its language descriptor pool: {name}")
        language = -1
        total, resident = (u32(data, at + n) for n in (0x28, 0x30))
        prefix, tail = struct.unpack_from("<QQ", data, at + 0x38)
        if not 24 <= resident <= total:
            raise ValueError(f"Unsupported resident source extent: {name}")
        # The bank's own frame count (0x34) can differ from the stream's, so it does not identify a stream.
        matches = {}
        for path, (stream_language, prefix_bytes) in streams:
            if stream_language != language or prefix + resident > prefix_bytes:
                continue
            stream_size = path.stat().st_size
            if prefix_bytes > stream_size or (
                resident < total and prefix_bytes + tail + total - resident > stream_size
            ):
                continue
            with path.open("rb") as handle:
                handle.seek(prefix)
                header = handle.read(24)
                if (
                    header[:5] != b"1FCB\x02"
                    or struct.unpack_from("<H", header, 6)[0] != rate
                    or u32(header, 16) != total
                ):
                    continue
                handle.seek(prefix)
                raw = handle.read(resident)
                if resident < total:
                    handle.seek(prefix_bytes + tail)
                    raw += handle.read(total - resident)
            if len(raw) != total:
                continue
            alias = safe_alias(name, aliases, source=True)
            temporary = output / (alias + ".bcf")
            temporary.write_bytes(raw)
            try:
                bink_info(temporary, for_preview=True)
            except ValueError:
                temporary.unlink()
                continue
            matches[hashlib.sha256(raw).hexdigest()] = (raw, str(path))
        if len(matches) != 1:
            raise ValueError(f"Expected one complete source stream for {name}; found {len(matches)}")
        digest, (raw, stream) = next(iter(matches.items()))
        alias = safe_alias(name, aliases, source=True)
        aliases[alias] = name
        file = output / (alias + ".bcf")
        file.write_bytes(raw)
        rows.append(
            dict(
                name=name,
                alias=alias,
                index=index,
                file=str(file),
                sha256=digest,
                stream=stream,
                sampleRate=rate,
                frames=u32(raw, 8),
                channels=raw[5],
                descriptorOffset=at,
            )
        )
    report = dict(
        schema="reverberate-retail-source-export-v1",
        bank=str(bank),
        bankSha256=hashlib.sha256(data).hexdigest(),
        version=13,
        sources=rows,
    )
    (output / "export.json").write_text(json.dumps(report, indent=2) + "\n")
    return report
