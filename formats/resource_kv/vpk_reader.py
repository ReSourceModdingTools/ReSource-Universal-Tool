"""Read-only access to entries of directory VPKs: the tree is parsed here, only the wanted entries are read, and the
compressed ones are decoded together by one RUT host process. Format facts: formats/profiles/formats/vpk.json."""

from __future__ import annotations

import json
import os
from pathlib import Path
import struct
import subprocess
import zlib

import rut_paths
import rut_scratch

VPK = json.loads((Path(__file__).resolve().parents[1] / "profiles/formats/vpk.json").read_text(encoding="utf-8"))
MAGIC = bytes.fromhex(VPK["directory_magic"])
_END, _EMBEDDED = 0xFFFF, 0x7FFF  # chunk list terminator; archive number of data kept in the directory file


def host_executable():
    """RUT native host: the one the worker published, else the build output of this install."""
    return Path(os.environ.get("RESOURCE_RESEARCH_HOST") or rut_paths.ROOT / "build/resource_universal.exe")


def run_host(args):
    host = host_executable()
    if not host.is_file():  # Windows only says that a file is missing, which reads as if the package were gone.
        raise FileNotFoundError(f"The RUT host is not built or not installed: {host}")
    done = subprocess.run([str(host), *map(str, args)], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if done.returncode:
        lines = (done.stderr or done.stdout).strip().splitlines()
        raise ValueError(lines[-1] if lines else "The RUT host could not read the package")
    return done.stdout


def package_entries(package, wanted):
    """Entries of a VPK directory tree that wanted(folder, suffix) accepts, as dicts of name, crc, preload bytes and chunks
    (archive number, offset, stored size, decoded size), plus the offset of data kept in the directory file itself.
    Reads the directory file only. Layout as in formats/vpk.cpp."""

    data = package.read_bytes()
    try:
        _magic, version, tree = struct.unpack_from("<III", data)
        respawn = version == VPK["respawn_version"]
        header = VPK["header_bytes"].get(str(version))
        if header is None:
            raise ValueError("Unsupported VPK version %#x" % version)
        at, end, out = header, header + tree, []

        def text():
            nonlocal at
            stop = data.index(b"\0", at, end)
            value, at = data[at:stop], stop + 1
            return value.decode("utf-8", "surrogateescape")

        while extension := text():
            while folder := text():
                chosen = wanted(folder, "." + extension)
                while name := text():
                    crc, preload, archive = struct.unpack_from("<IHH", data, at)
                    at += 8
                    chunks = []
                    if respawn:
                        while True:
                            offset, stored, decoded = struct.unpack_from("<QQQ", data, at + 6)
                            chunks.append((archive, offset, stored, decoded))
                            archive = struct.unpack_from("<H", data, at + 30)[0]
                            at += 32
                            if archive == _END:
                                break
                    else:
                        offset, stored, stop = struct.unpack_from("<IIH", data, at)
                        if stop != _END:
                            raise ValueError("Invalid VPK entry terminator")
                        chunks.append((archive, offset, stored, stored))
                        at += 10
                    if chosen:
                        out.append(dict(name="%s/%s.%s" % (folder, name, extension), crc=crc, preload=data[at : at + preload], chunks=chunks))
                    at += preload
                    if at > end:
                        raise ValueError("VPK directory tree is truncated")
        return out, end
    except struct.error as error:
        raise ValueError("VPK directory tree is truncated") from error


def package_part(package, archive):
    """Data archive of a directory VPK; Respawn directory names carry a language prefix their archives do not."""
    suffix = VPK["directory_suffix"]
    if not package.name.casefold().endswith(suffix):
        raise ValueError("VPK data archives need a directory file name ending in " + suffix)
    stem = package.name[: -len(suffix)]
    names = [stem]
    names += [stem[stem.index(c) :] for c in VPK["contexts"] if stem.find(c) > 0]
    for name in names:
        part = package.with_name("%s_%03d.vpk" % (name, archive))
        if part.is_file():
            return part
    raise ValueError("Missing VPK archive part: %s_%03d.vpk" % (names[-1], archive))


def package_chunks(package, entries, embedded):
    """Adds the stored bytes of every chunk to the entries; each archive is opened once and read only at those ranges."""
    wanted = {}
    for entry in entries:
        entry["stored"] = [b""] * len(entry["chunks"])
        for index, chunk in enumerate(entry["chunks"]):
            wanted.setdefault(chunk[0], []).append((chunk[1], chunk[2], entry, index))
    for archive, ranges in wanted.items():
        inside = archive == _EMBEDDED
        path, base = (package, embedded) if inside else (package_part(package, archive), 0)
        with open(path, "rb") as handle:
            for offset, size, entry, index in sorted(ranges, key=lambda r: r[0]):
                handle.seek(base + offset)
                entry["stored"][index] = handle.read(size)
                if len(entry["stored"][index]) != size:
                    raise ValueError("VPK chunk exceeds " + path.name)


def decode_entries(entries, cache):
    """Decoded bytes of package entries by key. Stored chunks are joined here; compressed ones are gathered into one
    small directory VPK that a single RUT host process decodes, whatever number of packages they came from."""

    decoded, packed = {}, []
    for key, entry in entries.items():
        if any(stored != size for _, _, stored, size in entry["chunks"]):
            packed.append((key, entry))
            continue
        data = entry["preload"] + b"".join(entry["stored"])
        if zlib.crc32(data) == entry["crc"]:
            decoded[key] = data
    if not packed:
        return decoded, None
    # All of them as the chunks of 1 entry: 1 file to write, read and delete instead of thousands.
    sizes = [len(entry["preload"]) + sum(chunk[3] for chunk in entry["chunks"]) for _key, entry in packed]
    crc = 0
    for (_key, entry), size in zip(packed, sizes):
        crc = _joined_crc(crc, entry["crc"], size)
    (whole,), _error = _decoded_by_host([(crc, b"", [part for _key, entry in packed for part in _parts(entry)])], cache)
    if whole is not None and len(whole) == sum(sizes):
        whole, at = memoryview(whole), 0
        for (key, entry), size in zip(packed, sizes):
            data, at = bytes(whole[at : at + size]), at + size
            if zlib.crc32(data) == entry["crc"]:
                decoded[key] = data
        return decoded, None
    # 1 damaged entry refuses the whole: each on its own, so that the others are still read.
    rows = [(entry["crc"], entry["preload"], _parts(entry, False)) for _key, entry in packed]
    found, error = _decoded_by_host(rows, cache)
    decoded.update((key, data) for (key, _entry), data in zip(packed, found) if data is not None)
    return decoded, error


def _parts(entry, preload=True):
    """(stored bytes, decoded size) of the chunks of an entry, with its preload bytes as a stored chunk before them."""
    parts = [(entry["preload"], len(entry["preload"]))] if preload and entry["preload"] else []
    return parts + [(data, chunk[3]) for chunk, data in zip(entry["chunks"], entry["stored"])]


def _joined_crc(first, second, size):
    """zlib.crc32(a + b) from crc32(a), crc32(b) and len(b): the crc of a goes on over size zero bytes (zlib's crc32_combine)."""

    def times(matrix, vector):
        total = 0
        for row in matrix:
            if not vector:
                break
            if vector & 1:
                total ^= row
            vector >>= 1
        return total

    while len(_ZEROS) < size.bit_length():
        _ZEROS.append([times(_ZEROS[-1], row) for row in _ZEROS[-1]])
    for bit in range(size.bit_length()):
        if size >> bit & 1:
            first = times(_ZEROS[bit], first)
    return first ^ second


def _one_zero_byte(value):
    for _ in range(8):
        value = value >> 1 ^ (0xEDB88320 if value & 1 else 0)
    return value


_ZEROS = [[_one_zero_byte(1 << bit) for bit in range(32)]]  # for 1, 2, 4, 8 ... zero bytes: what each bit of a crc turns into


def _decoded_by_host(rows, cache):
    """([decoded bytes, None where it could not be read], error) of [(crc, preload, [(stored bytes, decoded size)])]."""
    extension = VPK["decode_suffix"].lstrip(".").encode("utf-8")
    tree, size = bytearray(extension + b"\0"), 0
    for number, (crc, preload, parts) in enumerate(rows):
        tree += b"%d\0entry\0" % number + struct.pack("<IH", crc, len(preload))
        for data, whole in parts:
            tree += struct.pack("<HIHQQQ", _EMBEDDED, 0, 0, size, len(data), whole)
            size += len(data)
        tree += struct.pack("<H", _END) + preload + b"\0"
    tree += b"\0\0"
    error = None
    with rut_scratch.TemporaryDirectory(dir=cache) as work:
        package, out = Path(work) / ("entries" + VPK["directory_suffix"]), Path(work) / "out"
        with package.open("wb") as file:
            file.write(MAGIC + struct.pack("<III", VPK["respawn_version"], len(tree), size) + tree)
            file.writelines(data for _crc, _preload, parts in rows for data, _whole in parts)
        try:
            run_host(["export", package, "--all", "--out", out])
        except (OSError, ValueError) as failure:
            error = str(failure)
        files = [out / str(number) / ("entry" + VPK["decode_suffix"]) for number in range(len(rows))]
        return [file.read_bytes() if file.is_file() else None for file in files], error
