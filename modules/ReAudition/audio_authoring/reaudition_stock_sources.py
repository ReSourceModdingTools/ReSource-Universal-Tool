"""Reassemble S3 Miles source bytes for editable audio projects."""

import os
from pathlib import Path
import wave

import audio_profiles
from miles_v40_pack import BINK_AUTHORING_CHANNELS, BINK_PREVIEW_CHANNELS, bink_info, pcm_info
from reaudition_stock_catalog import STREAM_TAG
from rut_scratch import TemporaryDirectory

_WAVE = 1
_BINK = 2
_STORED = 0
_STREAMED = 1
_SOURCE_LIMIT = 64 * 1024 * 1024
_COPY_CHUNK = 64 * 1024


class UnsupportedStockSource(ValueError):
    """The source cannot be authored by the current Miles v40 compiler."""


def _read_span(stream, target, offset, length, limit):
    if not 0 <= offset <= limit - length or length < 0:
        raise ValueError(f"Source span exceeds its stream extent at byte {offset}.")
    stream.seek(offset)
    while length:
        count = min(length, _COPY_CHUNK)
        data = stream.read(count)
        if len(data) != count:
            raise ValueError(f"Incomplete source span at byte {stream.tell()}.")
        target.write(data)
        length -= count


def _validate_bink(file, descriptor, *, for_preview=False):
    with file.open("rb") as source:
        header = source.read(24)
    if len(header) != 24 or header[:4] != b"1FCB":
        raise ValueError("The reconstructed source has no Bink Audio header.")
    layouts = BINK_PREVIEW_CHANNELS if for_preview else BINK_AUTHORING_CHANNELS
    if header[4] not in ((0, 1, 2) if for_preview else (2,)) or header[5] not in layouts:
        raise UnsupportedStockSource(f"Bink version {header[4]} with {header[5]} channels is unsupported.")
    _, frames, rate, _ = bink_info(file, for_preview=for_preview)
    if (frames, rate) != (descriptor.decoded_frames, descriptor.sample_rate):
        raise ValueError("Bink Audio metadata differs from the bank source descriptor.")


def _validate_wave(file, descriptor, *, for_preview=False):
    if for_preview:
        from reaudition_multichannel import PreviewWave

        with PreviewWave(file) as source:
            if (source.getnframes(), source.getframerate()) != (descriptor.decoded_frames, descriptor.sample_rate):
                raise ValueError("WAVE metadata differs from the bank source descriptor.")
            if not source.getnframes():
                raise ValueError("WAVE source contains no frames.")
            source.setpos(source.getnframes() - 1)
            if len(source.readframes(1)) != source.getnchannels() * 2:
                raise ValueError("WAVE source contains missing audio frames.")
        return
    try:
        with wave.open(str(file), "rb") as source:
            layout = source.getnchannels(), source.getsampwidth(), source.getframerate()
            frames = source.getnframes()
            if for_preview:
                from reaudition_preview import preview_format

                preview_format(source)
                source.setpos(frames - 1)
                if len(source.readframes(1)) != layout[0] * layout[1]:
                    raise ValueError("The WAVE source contains missing audio frames.")
    except wave.Error as error:
        raise UnsupportedStockSource(f"The WAVE format is unsupported: {error}") from error
    fmt = audio_profiles.bank_format()
    required = fmt["authoring_channels"], fmt["authoring_sample_width"], fmt["mix_rate"]
    if not for_preview and (
        layout != required
        or not fmt["authoring_min_frames"] <= frames <= fmt["mix_rate"] * fmt["authoring_max_seconds"]
    ):
        raise UnsupportedStockSource(
            f"The v40 authoring profile requires {required[0]}-channel {8*required[1]}-bit, {required[2]} Hz PCM "
            f"from {fmt['authoring_min_frames']} frames to {fmt['authoring_max_seconds']} seconds."
        )
    if (frames, layout[2]) != (descriptor.decoded_frames, descriptor.sample_rate):
        raise ValueError("WAVE metadata differs from the bank source descriptor.")
    if not for_preview:
        pcm_info(file)


def extract_stock_source(catalog, descriptor, output, *, for_preview=False):
    """Export a bounded source from verified local streams and return its path.

    The caller supplies an output filename or stem. Existing files are kept.
    """
    if catalog.format_version == 13:
        from reaudition_tf2 import extract_source

        return extract_source(catalog, descriptor, output, for_preview)
    codec = descriptor.codec
    if codec not in (_WAVE, _BINK):
        raise UnsupportedStockSource(f"Miles codec {codec} is outside the editable import profile.")
    if descriptor.location_mode or descriptor.storage_mode not in (_STORED, _STREAMED):
        raise UnsupportedStockSource("The source storage profile is unsupported.")
    size = descriptor.total_bytes
    if not 0 < size <= _SOURCE_LIMIT:
        raise UnsupportedStockSource("Encoded size is outside the editable source limit of 64 MiB.")
    suffix = ".bcf" if codec == _BINK else ".wav"
    output = Path(output)
    if output.suffix:
        if output.suffix.casefold() != suffix:
            raise ValueError(f"Use a {suffix} output filename for this source.")
    else:
        output = output.with_suffix(suffix)
    if output.exists():
        raise FileExistsError(output)

    if not 0 <= descriptor.patch < len(catalog.patches):
        raise ValueError("The source refers to an unknown stream patch.")
    streams = catalog.patches[descriptor.patch]
    stream_path = streams.base if descriptor.language == -1 else streams.localized
    if stream_path is None:
        raise FileNotFoundError(f"No stream for {descriptor.name}, patch {descriptor.patch}.")

    prefix_size = descriptor.resident_bytes if descriptor.storage_mode == _STREAMED else size
    if not 0 <= prefix_size <= size:
        raise ValueError("The resident size exceeds the encoded source size.")
    initial_bytes = descriptor.prefix_bytes

    with TemporaryDirectory(prefix=".reverberate-source-", dir=output.parent) as temp:
        staged = Path(temp, output.name)
        with Path(stream_path).open("rb") as stream, staged.open("wb") as target:
            info = os.fstat(stream.fileno())
            header = stream.read(STREAM_TAG.size)
            if len(header) != STREAM_TAG.size or header[:4] != b"RTSC":
                raise ValueError(f"Stream {stream_path} has no Miles stream header.")
            _, version, language, _, patch, _, tag, checksum = STREAM_TAG.unpack(header)
            if (version, language, patch, tag) != (2, descriptor.language, descriptor.patch, catalog.build_tag):
                raise ValueError(f"Stream {stream_path} does not match the project and source.")
            if checksum and checksum != descriptor.expected_stream_hash:
                raise ValueError(f"Stream {stream_path} has an unexpected compatibility word.")
            if not len(header) <= initial_bytes <= info.st_size:
                raise ValueError("The resident stream extent exceeds the file.")
            if prefix_size:
                _read_span(stream, target, descriptor.prefix_offset, prefix_size, initial_bytes)
            if prefix_size < size:
                _read_span(stream, target, initial_bytes + descriptor.stream_offset, size - prefix_size, info.st_size)
            current = os.fstat(stream.fileno())
            if (info.st_size, info.st_mtime_ns) != (current.st_size, current.st_mtime_ns):
                raise ValueError(f"Stream {stream_path} changed during extraction.")

        if codec == _BINK:
            _validate_bink(staged, descriptor, for_preview=for_preview)
        else:
            _validate_wave(staged, descriptor, for_preview=for_preview)
        # Windows rename preserves an existing destination. Use an exclusive
        # hard link for the same behavior on POSIX.
        if os.name == "nt":
            staged.rename(output)
        else:
            os.link(staged, output)
    return output
