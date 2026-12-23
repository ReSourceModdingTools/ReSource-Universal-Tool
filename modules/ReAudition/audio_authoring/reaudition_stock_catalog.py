"""Read a compiled Miles v40 project and enumerate one of its authored banks.

The directory, relocation, and sidecar fields follow the S3 Native Analysis
catalog in miles_v40_layouts.h and miles-bank-loading.md. This module reads
metadata only. Miles opens the waveform payloads during replay.
"""

from dataclasses import dataclass
import mmap
from pathlib import Path
import re
import struct

VERSION = 40
PROJECT_HEADER_BYTES = 0x100
BANK_HEADER_BYTES = 0xC8
STREAM_HEADER_BYTES = 0x20
VERSION_TAG = struct.Struct("<4sI")
STREAM_TAG = struct.Struct("<4sHhIHHII")
DIRECTORY_ENTRY = struct.Struct("<II")
SAFE_STEM = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_-]*\Z")


@dataclass(frozen=True)
class StreamPair:
    base: Path | None
    localized: Path | None


@dataclass(frozen=True)
class StockCatalog:
    project: Path
    bank: Path
    bank_name: str
    language: str
    languages: tuple[str, ...]
    available_languages: tuple[str, ...]
    events: tuple[str, ...]
    patches: tuple[StreamPair, ...]
    project_banks: tuple[str, ...]
    build_tag: int
    bank_id: int
    bank_slot: int
    source_count: int
    format_version: int = 40

    def qualified_name(self, name):
        if name not in self.events:
            raise ValueError(f"{name!r} is absent from {self.bank_name}'s authored event directory.")
        return f"/{self.bank_name}/{name}"


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def check_extent(data, start, size, label):
    if start < 0 or start + size > len(data):
        raise ValueError(f"The {label} extends beyond the end of the file.")


def text_at(data, start, label):
    end = data.find(b"\0", start, min(start + 1024, len(data)))
    if start < 0 or end <= start:
        raise ValueError(f"The {label} has an invalid string reference.")
    try:
        return data[start:end].decode("utf-8")
    except UnicodeDecodeError as error:
        raise ValueError(f"The {label} has invalid UTF-8.") from error


def name_at(data, start, label):
    name = text_at(data, start, label)
    if not SAFE_STEM.fullmatch(name):
        raise ValueError(f"The {label} is not a valid filename component.")
    return name


def read_project(project):
    from reaudition_tf2 import version

    if version(project) == 13:
        from reaudition_tf2 import read_project as read_legacy

        return read_legacy(project)
    with project.open("rb") as handle:
        if handle.seek(0, 2) < PROJECT_HEADER_BYTES:
            raise ValueError("The Miles project header is incomplete.")
        with mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
            if VERSION_TAG.unpack_from(data) != (b"JRPC", VERSION):
                raise ValueError("Choose a compiled Miles JRPC version 40 project.")
            strings = u32(data, 0x18)
            languages, language_count = u32(data, 0x98), u32(data, 0xD8)
            banks, bank_count = u32(data, 0x68), data[0xF2]
            check_extent(data, languages, 4 * language_count, "project language directory")
            check_extent(data, banks, DIRECTORY_ENTRY.size * bank_count, "project bank directory")
            language_names = tuple(
                name_at(data, strings + u32(data, languages + 4 * index), "project language")
                for index in range(language_count)
            )
            expected_banks = []
            for index in range(bank_count):
                name, hash_word = DIRECTORY_ENTRY.unpack_from(data, banks + DIRECTORY_ENTRY.size * index)
                expected_banks.append((name_at(data, strings + name, "project bank name"), hash_word))
            return u32(data, 0xFC), language_names, tuple(expected_banks)


def read_bank(bank, build_tag, language_count, expected_banks):
    from reaudition_tf2 import version

    if version(bank) == 13:
        from reaudition_tf2 import read_bank as read_legacy

        return read_legacy(bank, build_tag, language_count, expected_banks)
    with bank.open("rb") as handle:
        if handle.seek(0, 2) < BANK_HEADER_BYTES:
            raise ValueError("The Miles bank header is incomplete.")
        with mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
            if VERSION_TAG.unpack_from(data) != (b"KNBC", VERSION):
                raise ValueError("Choose a compiled Miles KNBC version 40 bank.")
            if u32(data, 0x10) != build_tag:
                raise ValueError("The Miles bank and project have different build tags.")
            name, slot, hash_word = name_at(data, u32(data, 0x18), "bank name"), data[0xA0], u32(data, 0x14)
            if (
                slot >= len(expected_banks)
                or expected_banks[slot][0].casefold() != name.casefold()
                or expected_banks[slot][1] != hash_word
            ):
                raise ValueError(f"{name}.mbnk does not match bank slot {slot} in the selected project.")

            index, strings, event_count = u32(data, 0x68), u32(data, 0x80), u32(data, 0xB0)
            check_extent(data, index, DIRECTORY_ENTRY.size * event_count, "authored event directory")
            events = tuple(
                text_at(data, strings + u32(data, index + DIRECTORY_ENTRY.size * row), "authored event")
                for row in range(event_count)
            )
            stream_meta, patch_sets = u32(data, 0x98), u32(data, 0xAC)
            slots = language_count + 1
            check_extent(data, stream_meta, DIRECTORY_ENTRY.size * slots * patch_sets, "stream metadata")
            if not 1 <= patch_sets <= 0x10000:
                raise ValueError("The bank has an invalid stream set count.")
            metadata = tuple(
                tuple(
                    DIRECTORY_ENTRY.unpack_from(data, stream_meta + DIRECTORY_ENTRY.size * (patch * slots + column))
                    for column in range(slots)
                )
                for patch in range(patch_sets)
            )
            return name, u32(data, 0x0C), slot, u32(data, 0xA8), events, metadata


def stream_file(folder, bank_name, stem, language, patch, build_tag, expected, *, inspect_header=True):
    suffix = f"_patch_{patch}" if patch else ""
    path = folder / f"{bank_name}_{stem}{suffix}.mstr"
    initial_bytes, wanted_hash = expected
    if not path.is_file():
        if not wanted_hash and initial_bytes <= STREAM_HEADER_BYTES:
            return None
        raise FileNotFoundError(f"Missing Miles stream {path.name}. Keep the bank and its matching streams together.")
    if not inspect_header:
        return path
    with path.open("rb") as handle:
        header = handle.read(STREAM_HEADER_BYTES)
        if len(header) != STREAM_HEADER_BYTES:
            raise ValueError(f"The header for {path.name} is incomplete.")
        magic, version, locale, _, patch_number, _, stream_build, stream_hash = STREAM_TAG.unpack_from(header)
        if (
            (magic, version, locale, patch_number, stream_build) != (b"RTSC", 2, language, patch, build_tag)
            or handle.seek(0, 2) < initial_bytes
            or (stream_hash and stream_hash != wanted_hash)
        ):
            raise ValueError(f"{path.name} does not match this Miles bank's stream metadata.")
    return path


def load_stock_catalog(project: Path, bank: Path, language: str = "english") -> StockCatalog:
    """Open disk-backed project and bank metadata without starting Miles."""
    project, bank = Path(project).resolve(), Path(bank).resolve()
    build_tag, languages, expected_banks = read_project(project)
    name, bank_id, slot, source_count, events, metadata = read_bank(bank, build_tag, len(languages), expected_banks)
    try:
        selected = next(index for index, value in enumerate(languages) if value.casefold() == language.casefold())
    except StopIteration:
        raise ValueError(f"{language!r} is absent from the Miles project's language directory.") from None
    from reaudition_tf2 import version

    if version(project) == 13:
        from reaudition_tf2 import stream_file as stream_legacy

        patches = []
        for patch, row in enumerate(metadata):
            base = stream_legacy(bank.parent, name, 'stream', -1, patch, build_tag, row[0])
            localized = stream_legacy(
                bank.parent, name, languages[selected], selected, patch, build_tag, row[selected + 1]
            )
            patches.append(StreamPair(base, localized))
        available = tuple(
            value
            for i, value in enumerate(languages)
            if any(
                stream_legacy(bank.parent, name, value, i, patch, build_tag, row[i + 1])
                for patch, row in enumerate(metadata)
            )
        )
        if not any(pair.localized for pair in patches):
            raise FileNotFoundError(f'No {language} streams are installed for this Titanfall 2 bank.')
        return StockCatalog(
            project,
            bank,
            name,
            languages[selected],
            languages,
            available,
            events,
            tuple(patches),
            tuple(n for n, _ in expected_banks),
            build_tag,
            bank_id,
            slot,
            source_count,
            13,
        )
    patches = []
    for patch, row in enumerate(metadata):
        base = stream_file(bank.parent, name, "stream", -1, patch, build_tag, row[0])
        localized = stream_file(bank.parent, name, languages[selected], selected, patch, build_tag, row[selected + 1])
        patches.append(StreamPair(base, localized))
    available = []
    for index, value in enumerate(languages):
        try:
            for patch, row in enumerate(metadata):
                stream_file(bank.parent, name, value, index, patch, build_tag, row[index + 1], inspect_header=False)
        except FileNotFoundError:
            continue
        available.append(value)
    return StockCatalog(
        project,
        bank,
        name,
        languages[selected],
        languages,
        tuple(available),
        events,
        tuple(patches),
        tuple(name for name, _ in expected_banks),
        build_tag,
        bank_id,
        slot,
        source_count,
    )
