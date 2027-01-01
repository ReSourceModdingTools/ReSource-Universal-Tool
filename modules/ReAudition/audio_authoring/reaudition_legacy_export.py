"""Export original Bink sources from retail Miles v13 banks.

The directory at 0x40, the descriptor pools at 0x48 (shared sources first, then
one block per language), 0x58-byte descriptors and names are read by
reaudition_tf2.SourceReader. Sources remain encoded verbatim. A recording is
taken only when the stream holds a complete matching Bink header and packet
graph, for shared and per-language sources alike. Original banks are never changed.
"""

from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import struct

from miles_v40_pack import Recording, bink_info
from reaudition_stock_catalog import load_stock_catalog, read_project, u32
from reaudition_stock_import import safe_alias
from reaudition_tf2 import SourceReader, source_names


def open_sources(bank, language=None):
    """(catalog, SourceReader) of a v13 bank, in the given language or the first one the install has."""
    bank = Path(bank).resolve()
    data = bank.read_bytes()
    if data[:8] != b"KNBC\x0d\0\0\0":
        raise ValueError("This export profile requires a retail Miles v13 bank.")
    for project in sorted(bank.parent.glob("*.mprj")):
        _, languages, banks = read_project(project)
        if bank.stem.casefold() not in {name.casefold() for name, _ in banks}:
            continue
        for value in [language] if language else languages:
            try:
                catalog = load_stock_catalog(project, bank, value)
            except FileNotFoundError:
                continue
            return catalog, SourceReader(catalog, data)
        raise FileNotFoundError(f"No {language or 'language'} streams are installed for {bank.name}.")
    raise FileNotFoundError(f"No Miles project beside {bank.name} declares this bank.")


def describe_source(reader, name):
    return reader.sources.pop(reader.source(name))


def read_source(catalog, source):
    """(encoded bytes, stream file) of one source, from the stream its descriptor names."""
    if not 24 <= source.resident_bytes <= source.total_bytes:
        raise ValueError(f"Unsupported resident source extent: {source.name}")
    pair = catalog.patches[source.patch] if source.patch < len(catalog.patches) else None
    path = pair and (pair.base if source.language == -1 else pair.localized)
    if not path:
        raise ValueError(f"The stream that holds {source.name} is not installed.")
    with path.open("rb") as handle:
        prefix_bytes = u32(handle.read(32), 8)
        if source.prefix_offset + source.resident_bytes <= prefix_bytes:
            handle.seek(source.prefix_offset)
            raw = handle.read(source.resident_bytes)
            if source.resident_bytes < source.total_bytes:
                handle.seek(prefix_bytes + source.stream_offset)
                raw += handle.read(source.total_bytes - source.resident_bytes)
            # The bank's own frame count can differ from the stream's, so it does not identify a recording.
            if (
                len(raw) == source.total_bytes
                and raw[:5] == b"1FCB\x02"
                and struct.unpack_from("<H", raw, 6)[0] == source.sample_rate
                and u32(raw, 16) == source.total_bytes
            ):
                return raw, path
    raise ValueError(f"Expected one complete source stream for {source.name} in {path.name}")


def _wanted(bank, reader, find="", names=None):
    """[(alias, source)] of the recordings of these names, in the order of the bank."""
    if names is not None:
        names = {name.casefold() for name in names}
    aliases, wanted = {}, []
    for name, _ in source_names(bank):
        if find.casefold() not in name.casefold() or (names is not None and name.casefold() not in names):
            continue
        alias = safe_alias(name, aliases, source=True)
        aliases[alias] = name
        wanted.append((alias, describe_source(reader, name)))
    return wanted


def recordings(bank, names, *, language=None):
    """[(name, alias, Recording)] for a new bank: each is read from its stream when the bank is written."""
    bank = Path(bank).resolve()
    catalog, reader = open_sources(bank, language)
    return [(source.name, alias, Recording(source.name, lambda source=source: read_source(catalog, source)[0]))
            for alias, source in _wanted(bank, reader, names=names)]


def export_sources(bank, output, find="", names=None, *, resume=False, language=None):
    bank, output = Path(bank).resolve(), Path(output).resolve()
    catalog, reader = open_sources(bank, language)
    if output.exists() and not resume:
        raise FileExistsError(output)
    output.mkdir(parents=True, exist_ok=resume)
    wanted = _wanted(bank, reader, find, names)

    def export(item):
        try:
            return write(*item)
        except (KeyError, ValueError, OSError, IndexError, struct.error) as error:
            return dict(name=item[1].name, alias=item[0], error=str(error) or type(error).__name__)

    def write(alias, source):
        raw, stream = read_source(catalog, source)
        file = output / (alias + ".bcf")
        bink_info(file, for_preview=True, data=raw)
        file.write_bytes(raw)
        return dict(
            name=source.name,
            alias=alias,
            index=source.directory_index,
            file=str(file),
            sha256=hashlib.sha256(raw).hexdigest(),
            stream=str(stream),
            language=None if source.language == -1 else catalog.language,
            sampleRate=source.sample_rate,
            frames=u32(raw, 8),
            channels=raw[5],
            descriptorOffset=source.descriptor_offset,
        )

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        rows = list(pool.map(export, wanted))
    report = dict(
        schema="reverberate-retail-source-export-v1",
        bank=str(bank),
        bankSha256=hashlib.sha256(reader.data).hexdigest(),
        version=13,
        sources=[row for row in rows if "error" not in row],
        failed=[row for row in rows if "error" in row],
    )
    (output / "export.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
    return report
