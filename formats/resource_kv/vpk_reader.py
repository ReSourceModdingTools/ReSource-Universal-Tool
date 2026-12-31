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
    extension = VPK["decode_suffix"].lstrip(".").encode("utf-8")
    tree, body = bytearray(extension + b"\0"), bytearray()
    for number, (_key, entry) in enumerate(packed):
        tree += b"%d\0entry\0" % number + struct.pack("<IH", entry["crc"], len(entry["preload"]))
        for (_, _, stored, size), data in zip(entry["chunks"], entry["stored"]):
            tree += struct.pack("<HIHQQQ", _EMBEDDED, 0, 0, len(body), stored, size)
            body += data
        tree += struct.pack("<H", _END) + entry["preload"] + b"\0"
    tree += b"\0\0"
    error = None
    with rut_scratch.TemporaryDirectory(dir=cache) as work:
        package, out = Path(work) / ("entries" + VPK["directory_suffix"]), Path(work) / "out"
        package.write_bytes(MAGIC + struct.pack("<III", VPK["respawn_version"], len(tree), len(body)) + tree + body)
        try:
            run_host(["export", package, "--all", "--out", out])
        except (OSError, ValueError) as failure:
            error = str(failure)
        for number, (key, _entry) in enumerate(packed):
            file = out / str(number) / ("entry" + VPK["decode_suffix"])
            if file.is_file():
                decoded[key] = file.read_bytes()
    return decoded, error
