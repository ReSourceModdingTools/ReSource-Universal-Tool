import argparse
import ctypes
import hashlib
import json
import math
import os
import random
import shutil
import struct
import subprocess
import tempfile
import time
from pathlib import Path

from verify_package import inspect

try:
    from compression import zstd  # Python 3.14
except ImportError:
    zstd = None


BUILT = "2020-01-01T00:00:00Z"  # a fixed time: equal inputs give equal files
TIME = slice(8, 16)  # the created time in the header


def undated(package):
    data = package if isinstance(package, bytes) else package.read_bytes()
    return data[: TIME.start] + data[TIME.stop :]


def invoke(exe, manifest, *args, success=True):
    result = subprocess.run([str(exe), str(manifest), *map(str, args)], capture_output=True, text=True, timeout=30)
    if (result.returncode == 0) != success:
        raise AssertionError(result.stdout + result.stderr)
    return result


def fixture(root):
    folder = root / "assets" / "texture"
    folder.mkdir(parents=True)
    words = [124, 0x100F, 2, 2, 8, 0, 0] + [0] * 11
    words += [32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000]
    words += [0x1000, 0, 0, 0, 0]
    rgba = bytes.fromhex("ff0000ff 00ff0080 0000ffff ffffff00")
    (folder / "test.dds").write_bytes(b"DDS " + struct.pack("<31I", *words) + rgba)
    manifest = root / "build.json"
    document = {
        "name": "atlas_test",
        "version": 8,
        "createdTime": BUILT,
        "assetsDir": "assets",
        "outputDir": "built",
        "keepDevOnly": True,
        "files": [
            {
                "_type": "uimg",
                "_path": "ui_image/test.rpak",
                "atlas": "texture/test.rpak",
                "images": [
                    {"path": "first", "posX": 0, "posY": 0, "width": 1, "height": 1},
                    {"path": "second", "posX": 1, "posY": 1, "width": 1, "height": 1},
                ],
            }
        ],
    }
    manifest.write_text(json.dumps(document), encoding="utf-8")
    return manifest, document


class Image:
    """Assets and memory of an uncompressed, standalone v8 package."""

    def __init__(self, package):
        self.data = data = package.read_bytes()
        self.created = struct.unpack_from("<q", data, 8)[0]
        mandatory, optional, segments, pages = struct.unpack_from("<4H", data, 72)
        relocations, assets = struct.unpack_from("<2I", data, 84)
        cursor = 128 + mandatory + optional + segments * 16
        sizes = [struct.unpack_from("<3I", data, cursor + i * 12)[2] for i in range(pages)]
        table = cursor + pages * 12 + relocations * 8
        self.pages = [len(data) - sum(sizes[i:]) for i in range(pages)]
        self.assets = {}
        for i in range(assets):
            at = table + i * 80
            guid = struct.unpack_from("<Q", data, at)[0]
            self.assets[data[at + 76 : at + 80].rstrip(b"\0").decode()] = (self.target(at + 16), guid)

    def u32(self, at):
        return struct.unpack_from("<I", self.data, at)[0]

    def u64(self, at):
        return struct.unpack_from("<Q", self.data, at)[0]

    def target(self, at):
        page, offset = struct.unpack_from("<2I", self.data, at)
        return self.pages[page] + offset

    def text(self, at):
        return self.data[at : self.data.index(b"\0", at)].decode()

    def rson(self, at):
        """(tag, value) of an RSON value, checking the counted strings and the field links on the way."""
        tag, count = self.u32(at), self.u32(at + 4)
        if tag == 8:
            return tag, self.fields(at + 8)
        if tag & 0x1000:
            data = self.target(at + 8) if count else 0
            if tag == 0x1004:
                return tag, [self.rson(data + i * 16) for i in range(count)]
            return tag, [self.scalar(tag & 0xFFF, data + i * 8) for i in range(count)]
        assert count == 1
        return tag, self.scalar(tag, at + 8)

    def scalar(self, tag, at):
        if tag == 2:
            text = self.text(self.target(at))
            counts = struct.unpack_from("<2I", self.data, self.target(at) - 8)
            assert counts == (1, len(text.encode()))
            return text
        if tag == 8:
            return self.fields(at)
        if tag in (0x20, 0x40):
            return struct.unpack_from("<q", self.data, at)[0]
        if tag == 0x100:
            return struct.unpack_from("<d", self.data, at)[0]
        return {1: None, 0x10: bool(self.u64(at)), 0x80: self.u64(at)}[tag]

    def fields(self, at):
        out, previous = {}, 0
        while self.u64(at):
            field = self.target(at)
            assert (self.target(field + 32) if self.u64(field + 32) else 0) == previous
            out[self.text(self.target(field))] = self.rson(field + 8)
            previous, at = field, field + 24
        return out


RSON_TEXT = """
name: "a\\n\\u00e9"
list: [ 5, -7 ]
words: [ "x", "y" ]
real: 2.5
yes: true
empty: {}
none: []
nested: { inner: { deep: 1 } }
mixed: [ 1, "two" ]
"""
RSON_VALUE = {
    "name": (2, "a\n\u00e9"),
    "list": (0x1040, [5, -7]),
    "words": (0x1002, ["x", "y"]),
    "real": (0x100, 2.5),
    "yes": (0x10, True),
    "empty": (8, {}),
    "none": (0x1004, []),
    "nested": (8, {"inner": (8, {"deep": (0x20, 1)})}),
    "mixed": (0x1004, [(0x20, 1), (2, "two")]),
}


def engine_types(exe, root):
    """wrap, hsys, subt, rson, font and the package creation time."""
    assets = root / "assets"
    for name in ("cfg", "highlight", "subtitles", "rson", "font"):
        (assets / name).mkdir(parents=True)
    manifest = root / "build.json"

    def build(entry, success=True, **options):
        document = {"name": "engine", "version": 8, "assetsDir": "assets", "outputDir": "built", "files": [entry]}
        manifest.write_text(json.dumps({**document, **options}), encoding="utf-8")
        result = invoke(exe, manifest, success=success)
        if not success:
            return result.stderr
        package = root / "built/engine.rpak"
        inspect(package)
        return Image(package)

    (assets / "cfg/test.txt").write_bytes(b"hello")
    wrap = {"_type": "wrap", "_path": "cfg/test.txt"}
    image = build(wrap)
    head = image.assets["wrap"][0]
    assert image.u32(head) == 5 and image.data[image.target(head + 8) :][:6] == b"hello\0"
    default = image.created
    now = time.time_ns() // 100 + 116444736000000000
    assert 0 <= now - default < 60 * 10**7  # Without a time of its own a package has the time it was built at.
    (assets / "cfg/empty.txt").write_bytes(b"")
    assert "empty" in build({"_type": "wrap", "_path": "cfg/empty.txt"}, success=False)

    slots = [None, "", "0x1122334455667788"] + [None] * 23
    table = assets / "highlight/test.json"
    table.write_text(json.dumps({"_type": "hsys", "version": 5, "slots": slots}), encoding="utf-8")
    hsys = {"_type": "hsys", "_path": "highlight/test.rpak"}
    image = build(hsys)
    head = image.assets["hsys"][0]
    assert [image.u64(head + i * 8) for i in range(26)] == [0, 0, 0x1122334455667788] + [0] * 23
    table.write_text(json.dumps({"_type": "hsys", "version": 5, "slots": slots[:-1]}), encoding="utf-8")
    assert "26 slots" in build(hsys, success=False)
    # Titanfall 2 reads version 2: 2 materials and 6 shaders.
    slots = [f"0x{0x1122334455667700 + i:x}" for i in range(8)]
    assert "version 2" in build(hsys, success=False, version=7)
    table.write_text(json.dumps({"_type": "hsys", "version": 2, "slots": slots}), encoding="utf-8")
    assert "version 5" in build(hsys, success=False)
    manifest.write_text(json.dumps({**json.loads(manifest.read_text(encoding="utf-8")), "version": 7}), encoding="utf-8")
    invoke(exe, manifest)
    inspect(root / "built/engine.rpak")
    assert struct.pack("<8Q", *(int(slot, 16) for slot in slots)) in (root / "built/engine.rpak").read_bytes()

    rows = {i * 7919 + 1: f"line {i % 40}, \u00e9" for i in range(100)}
    table = assets / "subtitles/subtitles_test.csv"
    text = "hash,subtitle\n" + "".join(f'{key:08x},"{value}"\n' for key, value in rows.items())
    table.write_text(text, encoding="utf-8", newline="\n")
    subt = {"_type": "subt", "_path": "subtitles/subtitles_test.rpak"}
    image = build(subt)
    head = image.assets["subt"][0]
    count, size = image.u32(head), image.u32(head + 4)
    slots, strings = image.target(head + 8), image.target(head + 16)
    assert count == len(rows) < size
    for key, value in rows.items():
        slot = key % size
        while image.u32(slots + slot * 8) != key:
            assert image.u32(slots + slot * 8), "a stored subtitle cannot be found"
            slot = (slot + 1) % size
        assert image.text(strings + image.u32(slots + slot * 8 + 4)) == value
    for bad, message in (("00000001,again\n", "repeats hash"), ("00000000,zero\n", "hash 0")):
        table.write_text(text + bad, encoding="utf-8", newline="\n")
        assert message in build(subt, success=False)

    source = assets / "rson/test.rson"
    source.write_text(RSON_TEXT, encoding="utf-8", newline="\n")
    rson = {"_type": "rson", "_path": "rson/test.rpak"}
    image = build(rson)
    assert image.rson(image.assets["rson"][0]) == (8, RSON_VALUE)
    source.write_text("name: [ 1, 2", encoding="utf-8")
    build(rson, success=False)
    source.unlink()
    export = {"schema": "resource-structured-asset-v1", "asset_type": "rson"}
    export["data"] = {"list": [5, -7], "one": {"$tag": 0x1004, "$values": [3]}, "big": 2**63, "none": None}
    source.with_suffix(".json").write_text(json.dumps(export), encoding="utf-8")
    image = build(rson)
    assert image.rson(image.assets["rson"][0]) == (
        8,
        {"list": (0x1040, [5, -7]), "one": (0x1004, [(0x20, 3)]), "big": (0x80, 2**63), "none": (1, None)},
    )

    native = {
        "schema": "resource-font-native-v1",
        "version": 7,
        "blocks": [{"hex": "00" * 40, "flags": 0, "alignment": 8}, {"hex": "2a" * 16, "flags": 1, "alignment": 16}],
        "relocations": [{"sourceBlock": 0, "sourceOffset": 0, "targetBlock": 1, "targetOffset": 8}],
    }
    (assets / "font/test.native.json").write_text(json.dumps(native), encoding="utf-8")
    font = {"_type": "font", "_path": "font/test.native.rpak", "atlas": {"$guid": "0x1122334455667788"}}
    image = build(font)
    head = image.assets["font"][0]
    assert image.u64(head + 32) == 0x1122334455667788
    assert image.data[image.target(head) - 8 :][:16] == b"\x2a" * 16

    package = root / "built/engine.rpak"
    older, newer = build(wrap), build(wrap)
    assert newer.created > older.created and undated(newer.data) == undated(older.data)
    first = build(wrap, createdTime=default).data
    assert build(wrap, createdTime=default).data == first
    assert build(wrap, createdTime=default + 5).created == default + 5
    newer = build(wrap, createdTime={"newerThan": ["built/engine.rpak"]})
    assert newer.created > default + 5 and undated(newer.data) == undated(first)
    ahead = default + 10**12  # a package from a clock that was ahead
    build(wrap, createdTime=ahead)
    assert build(wrap, createdTime={"newerThan": ["built/engine.rpak"]}).created == ahead + 1
    assert build(wrap, createdTime="2020-01-01T00:00:00Z").created == 132223104000000000
    assert "creation time" in build(wrap, success=False, createdTime="soon")
    subprocess.run([str(exe), "-created", str(package), str(default)], check=True, capture_output=True)
    assert package.read_bytes() == first


def sequence_order(exe, root):
    """Clips of a rig come out in the engine's order, with the transitions following them."""
    folder = root / "assets" / "animseq"
    folder.mkdir(parents=True)
    studio = bytearray(548 + 4 + 4 + 8)
    struct.pack_into("<4sI", studio, 0, b"IDST", 54)
    struct.pack_into("<I", studio, 80, len(studio))
    struct.pack_into("<i", studio, 252, 1)
    struct.pack_into("<i", studio, 268, 548)
    struct.pack_into("<iiHHHH", studio, 548, 552, 2, 1, 0, 1, 3)
    (root / "assets" / "test.rrig").write_bytes(studio)
    clips = ["animseq/walk.rseq", "animseq/Zebra.rseq", "0x1234", "animseq/aim_Satchel.rseq", "animseq/aim_cover.rseq"]
    rseq = bytearray(212)
    struct.pack_into("<2i", rseq, 4, 208, 208)
    for clip in clips:
        if clip.endswith(".rseq"):
            (root / "assets" / clip).write_bytes(rseq)
    document = {
        "name": "order_test", "version": 8, "createdTime": BUILT, "assetsDir": "assets", "outputDir": "built", "keepDevOnly": True,
        "files": [{"_type": "arig", "_path": "test.rrig", "$sequences": clips}],
    }
    manifest = root / "build.json"
    manifest.write_text(json.dumps(document), encoding="utf-8")
    invoke(exe, manifest)
    data = (root / "built/order_test.rpak").read_bytes()

    def guid(name):
        text = invoke(exe, "-pakguid", name).stdout.strip()
        return int(text, 16)

    order = [clips[4], clips[3], clips[2], clips[0], clips[1]]
    assert struct.pack("<5Q", *(0x1234 if name == "0x1234" else guid(name) for name in order)) in data
    # The first clip moved to place 3 and the fourth to place 1.
    assert struct.pack("<iHHHH", 2, 1, 3, 1, 1) in data
    sort_clips(exe, root, manifest, document, clips, guid)


def sort_clips(exe, root, manifest, document, clips, guid):
    """A finished package with clips out of order comes out as if it had been packed in order."""
    def run(*args, success=True):
        return invoke(exe, "-sort-clips", *args, success=success)

    files = document["files"]
    files[0]["$sequences"] = [clip for clip in clips if clip != "0x1234"]
    files.extend({"_type": "aseq", "_path": clip} for clip in files[0]["$sequences"])
    manifest.write_text(json.dumps(document), encoding="utf-8")
    invoke(exe, manifest)
    good = root / "built/order_test.rpak"
    data = good.read_bytes()
    run(good)

    order = [clips[4], clips[3], clips[0], clips[1]]
    listed = struct.pack("<4Q", *map(guid, order))
    mixed = struct.pack("<4Q", *(guid(order[i]) for i in (2, 3, 1, 0)))
    # Transitions through the first and the fourth clip of the manifest.
    links = struct.pack("<iHHHH", 2, 1, 2, 1, 0)
    assert data.count(listed) == 1 and data.count(links) == 1
    broken = root / "broken.rpak"
    broken.write_bytes(data.replace(listed, mixed).replace(links, struct.pack("<iHHHH", 2, 1, 0, 1, 3)))
    raw = broken.read_bytes()
    assert "1 out of order" in run(broken, success=False).stdout
    run(broken, "--output", root / "fixed.rpak")
    assert undated(root / "fixed.rpak") == undated(data) and broken.read_bytes() == raw
    assert Image(root / "fixed.rpak").created > Image(broken).created  # The changed copy is the newer one.
    run(broken, "--output", root / "fixed.rpak", success=False)

    # A compressed package stays compressed.
    invoke(exe, "-compress", broken)
    run(broken, "--output", root / "packed.rpak")
    assert (root / "packed.rpak").read_bytes()[7] & 0x80
    invoke(exe, "-decompress", root / "packed.rpak")
    assert undated(root / "packed.rpak") == undated(data)

    # The clips of another package are named by it.
    rig_file = files.pop(0)
    manifest.write_text(json.dumps(document), encoding="utf-8")
    invoke(exe, manifest, "--output", root / "clips")
    rig_file["$sequences"] = [hex(guid(clip)) for clip in order]
    files[:] = [rig_file]
    manifest.write_text(json.dumps(document), encoding="utf-8")
    assert "GUID alone" in invoke(exe, manifest, "--output", root / "rig").stderr
    rig = root / "rig/order_test.rpak"
    assert "--names" in run(rig, success=False).stderr
    run(rig, "--names", root / "clips/order_test.rpak")


def bind_physics(exe, root):
    """A finished package gets the physics its models were packed without, and nothing else in it changes."""
    assets = root / "assets"
    assets.mkdir()
    checksums = {"a": 0x11111111, "b": 0x22222222, "c": 0x33333333}
    for name, checksum in checksums.items():
        studio = bytearray(548)
        struct.pack_into("<4s2I", studio, 0, b"IDST", 54, checksum)
        struct.pack_into("<I", studio, 80, len(studio))
        # Some converters write the marker of external physics on every model.
        struct.pack_into("<i", studio, 460, -123456 if name == "b" else 0)
        (assets / f"{name}.rmdl").write_bytes(studio)
    document = {
        "name": "bind", "version": 8, "assetsDir": "assets", "outputDir": "built", "keepClientOnly": False,
        "files": [{"_type": "mdl_", "_path": f"{name}.rmdl"} for name in checksums],
    }
    manifest = root / "build.json"
    manifest.write_text(json.dumps(document), encoding="utf-8")
    invoke(exe, manifest)
    package = root / "built/bind.rpak"
    raw = package.read_bytes()
    files = {}
    for name, size, kind in (("a", 16, 0), ("b", 20, 1)):
        files[name] = root / f"{name}.phy"
        files[name].write_bytes(struct.pack("<4i", size, kind, 1, checksums[name]) + name.encode() * 333)

    def models(path):
        data = path.read_bytes()
        assert struct.unpack_from("<Q", data, 24)[0] == len(data) == struct.unpack_from("<Q", data, 48)[0]
        image, out = Image(path), []
        mandatory, optional, segments, pages = struct.unpack_from("<4H", data, 72)
        cursor = 128 + mandatory + optional + segments * 16 + pages * 12
        count = struct.unpack_from("<I", data, 84)[0]
        fields = [struct.unpack_from("<2I", data, cursor + i * 8) for i in range(count)]
        assert fields == sorted(set(fields))
        for i in range(len(checksums)):
            at = cursor + count * 8 + i * 80
            page, offset = struct.unpack_from("<2I", data, at + 16)
            head = image.target(at + 16)
            studio = bytearray(data[image.target(head) :][:548])
            gate, size = struct.unpack_from("<i", studio, 460)[0], struct.unpack_from("<i", studio, 476)[0]
            phy = None
            if size:
                assert gate == -123456 and (page, offset + 32) in fields
                assert image.u32(head + 32) < struct.unpack_from("<H", data, at + 48)[0]
                phy = data[image.target(head + 32) :][:size]
            struct.pack_into("<i", studio, 460, 0)
            struct.pack_into("<i", studio, 476, 0)
            limit = struct.unpack_from("<H", data, at + 48)[0]
            out.append((data[at : at + 8], image.text(image.target(head + 16)), bytes(studio), phy, limit))
        assert [row[4] for row in out] == sorted(row[4] for row in out)
        return [row[:4] for row in out]

    bound = root / "bound.rpak"
    invoke(exe, "-bind-physics", package, *files.values(), "--output", bound)
    before, after = models(package), models(bound)
    assert [row[:3] for row in before] == [row[:3] for row in after]
    assert [row[3] for row in before] == [None] * 3
    assert [row[3] for row in after] == [files["a"].read_bytes(), files["b"].read_bytes(), None]
    assert package.read_bytes() == raw
    inspect(bound)

    # Physics a model has is left alone, and a file that fits no model is an error.
    assert "has it already" in invoke(exe, "-bind-physics", bound, files["a"], "--output", root / "again.rpak").stdout
    assert not (root / "again.rpak").exists()
    other = root / "other.phy"
    other.write_bytes(files["a"].read_bytes() + b"x")
    assert "other physics" in invoke(
        exe, "-bind-physics", bound, other, "--output", root / "again.rpak", success=False).stderr
    other.write_bytes(struct.pack("<4i", 16, 0, 1, 0x44444444) + b"x" * 40)
    assert "no model" in invoke(
        exe, "-bind-physics", package, other, "--output", root / "again.rpak", success=False).stderr

    # A compressed package stays compressed.
    invoke(exe, "-compress", package)
    invoke(exe, "-bind-physics", package, *files.values(), "--output", root / "packed.rpak")
    assert (root / "packed.rpak").read_bytes()[7] & 0x80
    invoke(exe, "-decompress", root / "packed.rpak")
    assert undated(root / "packed.rpak") == undated(bound)


def skin_names(exe, root):
    """Skins without names get them, when a package is made and in a finished one, and nothing else changes."""
    assets = root / "assets"
    assets.mkdir()
    skins = {"plain": 1, "lost": 5, "named": 3, "large": 9000, "last": 2}
    guids = {}
    for index, (name, count) in enumerate(skins.items()):
        studio = bytearray(548)
        struct.pack_into("<4sI", studio, 0, b"IDST", 54)
        guids[name] = [0xABC0000000000000 + index * 2, 0xABC0000000000001 + index * 2]
        texture = len(studio)
        for guid in guids[name]:
            studio += struct.pack("<iQ", 0, guid)
        table = len(studio)
        studio += struct.pack(f"<{count * 3}H", *(i % 2 for i in range(count * 3)))
        studio += bytes(-len(studio) % 4)
        if name == "named":
            at = len(studio) + 8
            studio += struct.pack("<2i", at, at + 6) + b"elite\0\0"
        elif count > 1:
            # What followed the skins in the models that lost their names: data that is no offset.
            studio += struct.pack("<4i", -5, 7, 1 << 28, 3) + b"tail" * index
        struct.pack_into("<i", studio, 80, len(studio))
        struct.pack_into("<2i", studio, 208, 2, texture)
        struct.pack_into("<3i", studio, 224, 3, count, table)
        (assets / f"{name}.rmdl").write_bytes(studio)
        (assets / f"{name}.vg").write_bytes(struct.pack("<4s3I", b"0tVG", 1, 0, 4096) + bytes(208) + name.encode() * 700 + bytes(4096))
    document = {
        "name": "skins", "version": 8, "assetsDir": "assets", "outputDir": "built", "keepClientOnly": True,
        "streamFileMandatory": "paks/Win64/skins.starpak",
        "files": [{"_type": "mdl_", "_path": f"{name}.rmdl"} for name in skins],
    }
    manifest = root / "build.json"
    manifest.write_text(json.dumps(document), encoding="utf-8")
    built = invoke(exe, manifest)
    assert built.stderr.count("had no names") == 3
    package = root / "built/skins.rpak"

    def models(path):
        data, image, out = path.read_bytes(), Image(path), {}
        assert struct.unpack_from("<Q", data, 24)[0] == len(data) == struct.unpack_from("<Q", data, 48)[0]
        mandatory, optional, segments, pages = struct.unpack_from("<4H", data, 72)
        pointers, count, uses = struct.unpack_from("<3I", data, 84)
        entry = 128 + mandatory + optional + segments * 16 + pages * 12 + pointers * 8
        used = {image.target(entry + count * 80 + i * 8) for i in range(uses)}
        for i in range(count):
            head = image.target(entry + i * 80 + 16)
            at = image.target(head)
            studio = data[at : at + struct.unpack_from("<i", data, at + 80)[0]]
            width, families, table = struct.unpack_from("<3i", studio, 224)
            texture = struct.unpack_from("<i", studio, 212)[0]
            names = []
            if families > 1:
                offsets = struct.unpack_from(f"<{families - 1}i", studio, (table + 2 * width * families + 3) & ~3)
                if all(548 <= offset < len(studio) for offset in offsets):
                    names = [studio[offset : studio.index(0, offset)].decode() for offset in offsets]
            assert {at + texture + 4, at + texture + 16} <= used
            out[image.text(image.target(head + 16))] = (
                names, studio[table : table + 2 * width * families], [struct.unpack_from("<Q", studio, texture + 4 + k)[0] for k in (0, 12)],
                data[head + 64 : head + 104], image.u32(head + 4) % 64)
        return out

    def check(path):
        for (route, found), (name, count) in zip(models(path).items(), skins.items()):
            expected = ["elite", ""] if name == "named" else [f"skin{i}" for i in range(1, count)]
            assert found[0] == expected and found[2] == guids[name] and found[4] == 0, route
            assert found[1] == struct.pack(f"<{count * 3}H", *(i % 2 for i in range(count * 3)))

    check(package)
    assert invoke(exe, "-name-skins", package).stdout == ""
    invoke(exe, "-name-skins", package, "--output", root / "none.rpak")
    assert not (root / "none.rpak").exists()

    # The same package as it was made before names were added.
    raw = bytearray(package.read_bytes())
    broken = root / "broken.rpak"
    image = Image(package)
    mandatory, optional, segments, pages = struct.unpack_from("<4H", raw, 72)
    entry = 128 + mandatory + optional + segments * 16 + pages * 12 + struct.unpack_from("<I", raw, 84)[0] * 8
    for i, (name, count) in enumerate(skins.items()):
        if name in ("plain", "named"):
            continue
        at = image.target(image.target(entry + i * 80 + 16))
        width, families, table = struct.unpack_from("<3i", raw, at + 224)
        struct.pack_into("<i", raw, at + ((table + 2 * width * families + 3) & ~3), 1 << 28)
    broken.write_bytes(raw)
    assert invoke(exe, "-name-skins", broken, success=False).stdout.count("without names") == 3
    before = models(broken)
    fixed = root / "fixed.rpak"
    assert invoke(exe, "-name-skins", broken, "--output", fixed).stdout.count("skins named") == 3
    check(fixed)
    assert [row[1:] for row in before.values()] == [row[1:] for row in models(fixed).values()]
    assert broken.read_bytes() == raw
    (root / "skins.starpak").write_bytes((root / "built/skins.starpak").read_bytes())
    inspect(fixed)

    # A compressed package stays compressed.
    invoke(exe, "-compress", broken)
    invoke(exe, "-name-skins", broken, "--output", root / "packed.rpak")
    assert (root / "packed.rpak").read_bytes()[7] & 0x80
    invoke(exe, "-decompress", root / "packed.rpak")
    assert undated(root / "packed.rpak") == undated(fixed)


def particle_textures(exe, root):
    """The textures of particle materials stay in memory whole, and the others stream their large mips."""
    manifest, document = fixture(root)
    source = (root / "assets/texture/test.dds").read_bytes()
    size = 256
    header = bytearray(source[:128])
    struct.pack_into("<2I", header, 12, size, size)
    struct.pack_into("<I", header, 28, 9)
    texels = b"".join(bytes([level]) * ((size >> level) ** 2 * 4) for level in range(9))
    materials = root / "assets/material"
    materials.mkdir()
    (materials / "test.uber").write_bytes(bytes(16))
    families = ("ptcu", "ptcs", "rgdp")
    for family in families:
        (root / f"assets/texture/{family}.dds").write_bytes(bytes(header) + texels)
        (materials / f"test_{family}.json").write_text(json.dumps(
            {"name": "test", "uber": "material/test", "shaderType": family, "shaderSet": "0xABC0000000000001",
             "width": size, "height": size, "textures": {"0": f"texture/{family}.rpak"}}
        ), encoding="utf-8")
    document.update(
        name="particles", keepClientOnly=True, streamFileMandatory="paks/Win64/particles.starpak",
        files=[{"_type": "matl", "_path": f"material/test_{family}.rpak"} for family in families],
    )
    manifest.write_text(json.dumps(document), encoding="utf-8")
    invoke(exe, manifest)
    data = (root / "built/particles.rpak").read_bytes()
    image = Image(root / "built/particles.rpak")
    mandatory, optional, segments, pages = struct.unpack_from("<4H", data, 72)
    pointers, count = struct.unpack_from("<2I", data, 84)
    table = 128 + mandatory + optional + segments * 16 + pages * 12 + pointers * 8
    placed = {}
    for at in range(table, table + count * 80, 80):
        if data[at + 76 : at + 80] == b"txtr":
            texture = image.target(at + 16)
            name = image.text(image.target(texture + 8))
            placed[name.split("/")[-1].split(".")[0]] = data[texture + 0x21], data[texture + 0x22]
    assert placed == {"ptcu": (9, 0), "ptcs": (9, 0), "rgdp": (7, 2)}, placed


def material_slots(exe, root):
    """A material that stores fewer texture slots than its shaders have gets the missing ones, empty."""
    manifest, document = fixture(root)
    folder = root / "assets/material"
    folder.mkdir()
    (folder / "test.uber").write_bytes(bytes(16))
    (folder / "test.json").write_text(json.dumps(
        {"name": "test", "shaderType": "rgdu", "shaderSet": "0xABC0000000000001", "width": 1, "height": 1, "textures": {}}
    ), encoding="utf-8")
    pixel_textures = 7
    shaders = b"MSW\3\1" + struct.pack("<2Q3H2B2I", 0xABC0000000000002, 0xABC0000000000003, pixel_textures, 0, 0, 0, 0, 0, 0)
    (folder / "shaders.msw").write_bytes(shaders)
    document.update(name="slots", keepClientOnly=True, files=[
        {"_type": "shds", "_path": "material/shaders.rpak", "$guid": "0xABC0000000000001"},
        {"_type": "matl", "_path": "material/test.rpak"},
    ])
    manifest.write_text(json.dumps(document), encoding="utf-8")
    invoke(exe, manifest)
    image = Image(root / "built/slots.rpak")
    header, _ = image.assets["matl"]
    assert image.target(header + 104) - image.target(header + 96) == pixel_textures * 8


def skin_mods(exe, root):
    """2 materials can replace the same one for different skin mods. For the same skin mod the game hangs, so that is refused."""
    manifest, document = fixture(root)
    folder = root / "assets/material"
    folder.mkdir()
    files = [{"_type": "matl", "_path": f"material/{name}.rpak"} for name in ("one", "two")]
    for second in ("art_b", "art_a"):
        for name, mod in (("one", "art_a"), ("two", second)):
            (folder / f"{name}.uber").write_bytes(bytes(16))
            (folder / f"{name}.json").write_text(json.dumps(
                {"name": name, "shaderType": "rgdu", "shaderSet": "0xABC0000000000001", "width": 1, "height": 1, "textures": {},
                 "skinModBase": "0xABC0000000000004", "skinMod": mod}
            ), encoding="utf-8")
        document.update(name=f"mods_{second}", keepClientOnly=True, files=files)
        manifest.write_text(json.dumps(document), encoding="utf-8")
        result = invoke(exe, manifest, success=second != "art_a")
        if second == "art_a":
            assert "both replace" in result.stdout + result.stderr, result


def material_without_family(exe, root):
    """The game's own TF|2 materials (code_private/ui) have no shader suffix. They keep their whole name."""
    manifest, document = fixture(root)
    (root / "assets/material/code_private").mkdir(parents=True)
    for name in ("ui", "ui_mrt"):
        (root / f"assets/material/code_private/{name}.uber").write_bytes(bytes(16))
        (root / f"assets/material/code_private/{name}.json").write_text(json.dumps(
            {"shaderType": "", "shaderSet": "0xABC0000000000001", "width": 1, "height": 1, "textures": {}}
        ), encoding="utf-8")
        document.update(name=name, version=7, files=[{"_type": "matl", "_path": f"material/code_private/{name}.rpak"}])
        manifest.write_text(json.dumps(document), encoding="utf-8")
        invoke(exe, manifest)
        assert f"\0code_private/{name}\0".encode() in b"\0" + bytes(Image(root / f"built/{name}.rpak").data), name


def settings_values(exe, root):
    """A value that does not fit is refused with the asset and the field that has it."""
    manifest, document = fixture(root)
    (root / "assets/settings").mkdir()
    kinds = {"speed": "int32", "scale": "float", "on": "bool", "where": "float3", "label": "string"}
    good = {"speed": 3, "scale": 1.5, "on": True, "where": [1, 2, 3], "label": "a"}
    offsets = {"speed": 0, "scale": 4, "on": 8, "where": 12, "label": 24}
    document.update(name="settings", files=[{"_type": "stgs", "_path": "settings/one.rpak"}])
    manifest.write_text(json.dumps(document), encoding="utf-8")

    def build(success=True, offset=0, **values):
        layout = {"name": "settings_layout/one.rpak", "array_count": 1, "stride": 32, "extra_index": 0, "fields": [
            {"name": name, "type": kind, "offset": offset if name == "speed" else offsets[name]} for name, kind in kinds.items()]}
        data = {"layout": layout, "layout_guid": "ABC0000000000001", "mod_name_count": 0, "mod_value_count": 0,
                "fields": [{"name": name, "value": value} for name, value in {**good, **values}.items()]}
        (root / "assets/settings/one.json").write_text(json.dumps(
            {"asset_type": "stgs", "name": "settings/one.rpak", "data": data}), encoding="utf-8")
        result = invoke(exe, manifest, success=success)
        return result.stdout + result.stderr

    build()
    for name, value in (("speed", 99999999999), ("speed", "x"), ("scale", "x"), ("on", 1), ("where", ["x", 1, 1]), ("label", 5)):
        said = build(False, **{name: value})
        assert "settings/one" in said and f"'{name}'" in said, said
    said = build(False, offset="x")
    assert "'offset'" in said, said


def read_only_output(exe, root):
    """A read-only package is neither replaced nor in the way of the next build."""
    manifest, document = fixture(root)
    invoke(exe, manifest)
    folder = (manifest.parent / document["outputDir"]).resolve()
    before = {path.name: path.read_bytes() for path in folder.iterdir()}
    for path in folder.iterdir():
        path.chmod(0o444)
        result = invoke(exe, manifest, success=False)
        path.chmod(0o666)
        assert f"{path.name} is read-only" in result.stdout + result.stderr, result.stderr
        assert {path.name: path.read_bytes() for path in folder.iterdir()} == before
    invoke(exe, manifest)


def full_drive(exe, root):
    """A drive that runs full at any moment is named, and leaves the package before it as it was."""
    (root / "texture").mkdir()
    source = root / "texture/big.dds"
    manifest, built = root / "build.json", root / "built"
    document = {"name": "full", "assetsDir": ".", "outputDir": "built", "createdTime": BUILT,
                "streamFileMandatory": "full.starpak", "streamFileOptional": "full.opt.starpak",
                "files": [{"_type": "txtr", "_path": "texture/big.rpak"}]}

    def build(room=None):
        environment = {**os.environ, **({} if room is None else {"REPACKAGE_TEST_DISK_BYTES": str(room)})}
        result = subprocess.run([exe, manifest], capture_output=True, text=True, timeout=30, env=environment)
        return result.returncode, result.stdout + result.stderr

    for version in (7, 8):
        source.write_bytes(mipmapped(512))
        manifest.write_text(json.dumps({**document, "version": version}), encoding="utf-8")
        code, said = build()
        assert code == 0, said
        before = {file.name: file.read_bytes() for file in built.iterdir()}
        source.write_bytes(mipmapped(1024))
        everything = {file for file in root.rglob("*")}
        room, failed = 0, 0
        while True:
            code, said = build(room)
            if code == 0:
                break
            failed += 1
            assert "is full" in said and "was not written" in said, said
            assert {file.name: file.read_bytes() for file in built.iterdir()} == before, room
            assert {file for file in root.rglob("*")} == everything, room
            room = room * 2 + 1000
        assert failed > 5
        assert {file.name: file.read_bytes() for file in built.iterdir()} != before


def renamed_source(exe, root):
    """$source names the file of an asset that has another name. The package is the one of a file with that name."""
    manifest, document = fixture(root)
    folder = (manifest.parent / document["assetsDir"]).resolve()
    (folder / "cfg").mkdir()
    (folder / "cfg/plain.txt").write_text("text", encoding="utf-8")
    files = [{"_type": "txtr", "_path": "texture/test.rpak"}, {"_type": "wrap", "_path": "cfg/plain.txt"}]
    document.update(createdTime="2026-01-01T00:00:00Z", files=files)
    package = (manifest.parent / document["outputDir"]).resolve() / f"{document['name']}.rpak"

    def build(success=True):
        manifest.write_text(json.dumps(document), encoding="utf-8")
        invoke(exe, manifest, success=success)
        return package.read_bytes()

    before = build()
    for file, new in zip(files, ("texture/elsewhere.dds", "cfg/other.cfg")):
        held = folder / new
        next(held.parent.glob(Path(file["_path"]).stem + ".*")).rename(held)
        file["$source"] = new
    assert build() == before
    files[0]["$source"] = "../elsewhere.dds"
    build(success=False)


def empty_image(exe, root):
    """An image without an area has infinite anchors and ratios in the game's own atlases. They are packed as they are."""
    manifest, document = fixture(root)
    infinite = {"startAnchorX": 0xFF800000, "startAnchorY": 0xFF800000, "scaleRatioX": 0x7F800000, "scaleRatioY": 0x7F800000}
    image = document["files"][0]["images"][1]
    image.update({key: f"nonfinite:0x{bits:08x}" for key, bits in infinite.items()}, uvRect=[0.5, 0.5, 0, 0])
    manifest.write_text(json.dumps(document), encoding="utf-8")
    invoke(exe, manifest)
    package = Image(root / "built/atlas_test.rpak")
    record = package.target(package.assets["uimg"][0] + 16) + 32
    assert [package.u32(record + 16 + i * 4) for i in range(4)] == list(infinite.values())
    image["posX"] = "nonfinite:0x7fc00000"
    manifest.write_text(json.dumps(document), encoding="utf-8")
    result = subprocess.run([exe, manifest], capture_output=True, text=True)
    assert result.returncode and "position" in result.stdout + result.stderr


def mipmapped(width):
    """A DDS with every mip level and no equal parts, large enough to stream."""
    levels = width.bit_length()
    words = [124, 0x2100F, width, width, width * 4, 0, levels] + [0] * 11
    words += [32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000]
    words += [0x401008, 0, 0, 0, 0]
    size = sum(max(1, width >> level) ** 2 * 4 for level in range(levels))
    return b"DDS " + struct.pack("<31I", *words) + random.Random(width).randbytes(size)


def outputs(folder):
    """The files of an output folder without the content of a package's created time."""
    return {file.name: undated(file) if file.suffix == ".rpak" else file.read_bytes() for file in folder.iterdir()}


def stream_files(exe, root):
    """The files beside a package are those it streams from, and a stopped build leaves the ones before it."""
    (root / "texture").mkdir()
    (root / "texture/big.dds").write_bytes(mipmapped(1024))
    manifest, built = root / "build.json", root / "built"

    def build(name, streaming, stream="first", **more):
        entry = {"_type": "txtr", "_path": "texture/big.rpak", "$disableStreaming": not streaming}
        names = {"streamFileMandatory": f"{stream}.starpak", "streamFileOptional": f"{stream}.opt.starpak"}
        document = {"name": name, "version": 8, "createdTime": BUILT, "assetsDir": ".", "outputDir": "built"}
        manifest.write_text(json.dumps({**document, **names, "files": [entry], **more}), encoding="utf-8")
        return invoke(exe, manifest).stdout

    build("first", True)
    before = outputs(built)
    assert {"first.starpak", "first.opt.starpak"} <= set(before)
    said = build("first", False)
    assert not list(built.glob("*.starpak")), "an old STARPAK stays beside a package that does not use it"
    assert "note: Removed the old first.opt.starpak" in said

    # A stopped build: 2 files are moved away, 1 new one is in place.
    shutil.rmtree(built)
    build("first", True)
    staging = built / ".repackage-batch-0"
    staging.mkdir()
    (built / "first.rpak").rename(staging / "backup-0")
    (built / "first.opt.starpak").rename(staging / "backup-1")
    (built / "first.rpak").write_bytes(b"new")
    (built / "extra.starpak").write_bytes(b"new")
    (staging / "first.starpak").write_bytes(b"new")
    lines = ["new\t0\\first.rpak\tfirst.rpak", "new\textra.starpak\textra.starpak"]
    lines += ["new\tfirst.starpak\tfirst.starpak", "old\tbackup-0\tfirst.rpak", "old\tbackup-1\tfirst.opt.starpak"]
    lines += ["old\tbackup-2\tfirst.starpak"]
    (staging / "publish.journal").write_text("\n".join(lines) + "\n")
    running = built / ".repackage-batch-0.repackage-lock"
    running.write_bytes(b"")
    invoke(exe, "-recover", built)
    assert staging.is_dir(), "a build that is still running is left alone"
    running.unlink()
    invoke(exe, "-recover", built)
    assert outputs(built) == before, "a stopped build leaves the outputs before it"

    # Another build holds the package: said in words. A lock file that a power cut left behind holds nothing.
    held = built / "first.rpak.repackage-lock"
    with held.open("wb"):
        said = invoke(exe, manifest, success=False).stderr
    assert "Another build is writing" in said and "repackage-lock" not in said, said
    assert held.is_file(), "the lock file of a program that was cut off"
    build("first", True)
    assert not held.exists()

    # A STARPAK that another package uses, or may use, stays.
    build("second", True)
    said = build("first", False)
    assert (built / "first.opt.starpak").is_file() and "because second.rpak uses it" in said
    build("first", True)
    data = bytearray((built / "second.rpak").read_bytes())
    data[7] |= 1
    (built / "second.rpak").write_bytes(data)
    said = build("first", False)
    assert (built / "first.opt.starpak").is_file() and "second.rpak cannot be read" in said

    for level in (-5, -1, 1, 22):
        build("packed", False, "packed", compressLevel=level)
        assert (built / "packed.rpak").read_bytes()[7] & 0x80, f"compressLevel {level} compresses"
    build("packed", False, "packed", compressLevel=0)
    assert not (built / "packed.rpak").read_bytes()[7] & 0x80


def transfers(command):
    """Runs the command and returns the bytes it read from and wrote to files by calls."""
    class Counters(ctypes.Structure):
        _fields_ = [(name, ctypes.c_ulonglong) for name in ("reads", "writes", "others", "read", "written", "other")]
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as process:
        said = process.stdout.read()
        assert process.wait(timeout=60) == 0, said
        counters = Counters()
        assert ctypes.WinDLL("kernel32").GetProcessIoCounters(ctypes.c_void_p(int(process._handle)), ctypes.byref(counters))
    return counters.read, counters.written


def read_once(exe, root):
    """Streamed data is read once and is not read back for the StarMap; large files are not written by 1 call after another."""
    (root / "texture").mkdir()
    source = mipmapped(4096)
    for number in range(4):
        (root / f"texture/big{number}.dds").write_bytes(source[:-4] + struct.pack("<I", number))
    manifest = root / "build.json"
    manifest.write_text(json.dumps({
        "name": "once", "version": 8, "assetsDir": ".", "outputDir": "built", "createdTime": BUILT,
        "streamFileMandatory": "once.starpak", "streamFileOptional": "once.opt.starpak",
        "files": [{"_type": "txtr", "_path": f"texture/big{number}.rpak"} for number in range(4)]}), encoding="utf-8")
    read, written = transfers([str(exe), str(manifest)])
    assert read < 4 * len(source) * 1.25, (read, len(source))
    assert written < len(source) / 4, (written, len(source))
    stored = sum(file.stat().st_size for file in (root / "built").glob("*.starpak"))
    assert stored > len(source) / 2, stored


def compressed_content(exe, root):
    """What is compressed comes back equal, and data with equal parts gets as small as with other encoders."""
    pick = random.Random(1)
    words = [pick.randbytes(pick.randint(2, 12)) for _ in range(300)]
    rows = "".join(f"row {i},{i * i % 1000},{i % 7}\n" for i in range(40000)).encode()
    contents = {
        "rows": rows,
        "words": b"".join(pick.choices(words, k=60000)),
        "numbers": struct.pack("<60000f", *(i * 0.25 for i in range(60000))),
        "skewed": bytes(min(255, int(pick.expovariate(0.08))) for _ in range(300000)),
        "all bytes": bytes(range(256)) * 700 + bytes(pick.randrange(200, 256) for _ in range(9000)),
        "random": pick.randbytes(200000),
        "zeros": bytes(400000),
        "mixed": bytes(5000) + pick.randbytes(3000) + rows[:9000] + bytes(140000) + pick.randbytes(70) + rows[:300],
        **{f"{size} bytes": bytes(pick.choices(b"aaaaaaabbbcd", k=size)) for size in (1, 15, 16, 31, 32, 33, 300, 1023, 1024, 5000, 131072, 131073)},
    }  # fmt: skip
    package = root / "content.rpak"
    sizes = {}
    for name, content in contents.items():
        header = bytearray(88)
        size = len(header) + len(content)
        struct.pack_into("<4sH", header, 0, b"RPak", 7)
        struct.pack_into("<Q", header, 24, size)
        struct.pack_into("<Q", header, 40, size)
        for level in (-5, 3, 22) if len(content) > 131073 else (3,):
            package.write_bytes(header + content)
            subprocess.run([str(exe), "-compress", str(package), str(level)], check=True, capture_output=True)
            data = package.read_bytes()
            sizes[name, level] = len(data)
            assert len(data) <= size + 14 + 3 * (len(content) // 131072 + 1), (name, level)
            if zstd:
                assert zstd.decompress(data[88:]) == content, (name, level)
            subprocess.run([str(exe), "-decompress", str(package)], check=True, capture_output=True)
            assert package.read_bytes() == header + content, (name, level)
        if len(content) > 131073:
            assert sizes[name, 22] <= sizes[name, 3] * 1.03 <= sizes[name, -5] * 1.06, (name, sizes)
    for name, most in {"rows": 106000, "words": 130000, "numbers": 165000, "skewed": 202000}.items():
        assert sizes[name, 3] <= most, (name, sizes[name, 3])


def model_files(meshes, bones=4, checksum=0x51, palette=(0, 1), most=None, order=None, rows=None):
    """A studio header, a VG and a PHY of 1 model. meshes: how many vertices each mesh has. order: the numbers of the
    meshes as the studio header lists them."""
    studio = bytearray(548)
    struct.pack_into("<4s2I", studio, 0, b"IDST", 54, checksum)
    struct.pack_into("<i", studio, 160, bones)
    struct.pack_into("<2i", studio, 236, 1, 548)
    studio += struct.pack("<4i", 0, 1, 1, 16)
    model = bytearray(136)
    struct.pack_into("<2i", model, 76, len(order or meshes), 136)
    studio += model
    for number in order or range(len(most or meshes)):
        mesh = bytearray(92)
        struct.pack_into("<i", mesh, 32, number)
        struct.pack_into("<i", mesh, 52, (most or meshes)[number])
        studio += mesh
    struct.pack_into("<I", studio, 80, len(studio))
    bones_at = 224
    meshes_at = bones_at + 8
    lod_at = meshes_at + 72 * len(meshes)
    rows_at = lod_at + 8
    rows = len(meshes) if rows is None else rows  # texture streaming rows, 1 for each mesh
    group = bytearray(224)
    struct.pack_into("<4s3I", group, 0, b"0tVG", 1, 0, 4096)
    struct.pack_into("<2q", group, 16, bones_at, len(palette))
    struct.pack_into("<2q", group, 32, meshes_at, len(meshes))
    struct.pack_into("<2q", group, 96, rows_at, rows)
    struct.pack_into("<2q", group, 112, lod_at, 1)
    group += bytes(palette).ljust(8, b"\0")
    for count in meshes:
        mesh = bytearray(72)
        struct.pack_into("<i", mesh, 16, count)
        group += mesh
    group += struct.pack("<2Hf", 0, len(meshes), 0)
    group += bytes(4096 + 224 - len(group))
    return bytes(studio), bytes(group), struct.pack("<4i", 20, 1, 1, checksum) + bytes(64)


def files_of_another_model(exe, root):
    """A VG or PHY that is not of its model is named. The studio header says what fits."""
    assets = root / "assets"
    assets.mkdir()
    studio, group, physics = model_files([10, 20])
    manifest = root / "build.json"
    document = {
        "name": "other", "version": 8, "assetsDir": "assets", "outputDir": "built", "keepClientOnly": True,
        "streamFileMandatory": "paks/Win64/other.starpak", "files": [{"_type": "mdl_", "_path": "one.rmdl"}],
    }
    manifest.write_text(json.dumps(document), encoding="utf-8")

    def build(success, **files):
        for extension, content in {"rmdl": studio, "vg": group, "phy": physics, **files}.items():
            (assets / f"one.{extension}").write_bytes(content)
        return invoke(exe, manifest, success=success)

    assert "note:" not in build(True).stdout
    assert "note:" not in build(True, rmdl=model_files([10, 20], order=(1, 0))[0]).stdout  # drawn in another order
    outside = bytearray(group)
    struct.pack_into("<q", outside, 32, 1 << 40)
    for other, reason in (
        (model_files([10], rows=2)[1], "it has 1 meshes and the model has 2"),
        (model_files([10, 21])[1], "mesh 1 has 21 vertices and the model has 20"),
        (model_files([10, 20], palette=(0, 4))[1], "it uses bone 4 and the model has 4"),
        (bytes(outside), "has a table outside the file"),
        (model_files([10, 20], rows=1)[1], "has 1 texture streaming rows for 2 meshes"),
    ):
        error = build(False, vg=other).stderr
        assert reason in error and "one.vg" in error, error
    assert "the model draws mesh 2" in build(False, rmdl=model_files([10, 20, 30], order=(0, 2))[0]).stderr
    assert "is not a PHY file" in build(False, phy=bytes(80)).stderr
    said = build(True, phy=model_files([10, 20], checksum=0x52)[2]).stdout
    assert "note: one.phy was made for another version of its model" in said, said


def compiled_shader(code):
    """A pixel shader container around `code`, with the checksum Direct3D compares."""
    chunk = b"SHEX" + struct.pack("<3I", len(code) + 8, 0x50, len(code) // 4 + 2) + code
    body = struct.pack("<4I", 1, 36 + len(chunk), 1, 36) + chunk
    turns = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21]
    bits, size = len(body) * 8, len(body) % 64
    rest = body[: len(body) - size]
    tail = body[len(body) - size :]
    if size >= 56:
        rest += (tail + b"\x80").ljust(64, b"\0")
        tail = b""
        rest += struct.pack("<I", bits).ljust(60, b"\0")
    else:
        rest += (struct.pack("<I", bits) + tail + b"\x80").ljust(60, b"\0")
    rest += struct.pack("<I", bits >> 2 | 1)
    state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476]
    for block in range(0, len(rest), 64):
        words = struct.unpack_from("<16I", rest, block)
        a, b, c, d = state
        for i in range(64):
            value, word = (
                (b & c | ~b & d, i), (d & b | ~d & c, 5 * i + 1), (b ^ c ^ d, 3 * i + 5), (c ^ (b | ~d & 0xFFFFFFFF), 7 * i)
            )[i // 16]
            value = (value + a + int(abs(math.sin(i + 1)) * 2**32) + words[word % 16]) & 0xFFFFFFFF
            turn = turns[i // 16 * 4 + i % 4]
            a, d, c, b = d, c, b, (b + (value << turn | value >> 32 - turn)) & 0xFFFFFFFF
        state = [(x + y) & 0xFFFFFFFF for x, y in zip(state, (a, b, c, d))]
    return b"DXBC" + struct.pack("<4I", *state) + body


def damaged_shader(exe, root):
    """1 wrong byte in the code of a shader is found: Direct3D would refuse it in the game."""
    assets = root / "assets"
    assets.mkdir()
    manifest = root / "build.json"
    document = {
        "name": "shader", "version": 8, "assetsDir": "assets", "outputDir": "built", "keepClientOnly": True,
        "files": [{"_type": "shdr", "_path": "one.rpak"}],
    }
    manifest.write_text(json.dumps(document), encoding="utf-8")

    def build(code, success):
        head = b"MSW\3\0" + bytes([1, 0, 0, 0, 0, 0, 0, 1]) + bytes(8)
        (assets / "one.msw").write_bytes(head + struct.pack("<2I16x", len(code), 24) + code)
        return invoke(exe, manifest, success=success)

    # The last block of the checksum is laid out by how much of it is left.
    for size in (4, 16, 24, 32, 64):
        code = compiled_shader(bytes(range(size)))
        build(code, True)
        broken = bytearray(code)
        broken[-1] ^= 1
        assert "does not fit its checksum" in build(bytes(broken), False).stderr


def main():
    parser = argparse.ArgumentParser(description="Exercise the packer with authored disposable inputs.")
    parser.add_argument("executable", type=lambda value: Path(value).resolve(strict=True))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        root = Path(directory)
        manifest, document = fixture(root)
        invoke(args.executable, manifest, "--check")
        assert not (root / "built").exists()
        invoke(args.executable, manifest)
        package = root / "built/atlas_test.rpak"
        assert package.is_file()
        report = inspect(package)
        assert report["counts"] == {"txtr": 1, "uimg": 1}
        first = hashlib.sha256(package.read_bytes()).digest()
        invoke(args.executable, manifest)
        assert hashlib.sha256(package.read_bytes()).digest() == first

        document["files"][0]["images"][1]["width"] = 2
        manifest.write_text(json.dumps(document), encoding="utf-8")
        error = invoke(args.executable, manifest, success=False)
        assert "Atlas rectangle" in error.stderr
        assert hashlib.sha256(package.read_bytes()).digest() == first

        document["files"][0]["images"][1]["width"] = 1
        document["version"] = 7
        document["keepDevOnly"] = False
        manifest.write_text(json.dumps(document), encoding="utf-8")
        invoke(args.executable, manifest, "--output", root / "legacy")
        legacy = root / "legacy" / "atlas_test.rpak"
        assert inspect(legacy)["version"] == 7
        raw = legacy.read_bytes()
        subprocess.run([str(args.executable), "-compress", str(legacy), "6", "2"], check=True, capture_output=True)
        assert legacy.read_bytes()[7] & 0x80
        subprocess.run([str(args.executable), "-decompress", str(legacy)], check=True, capture_output=True)
        assert legacy.read_bytes() == raw

        document["version"] = 6
        manifest.write_text(json.dumps(document), encoding="utf-8")
        error = invoke(args.executable, manifest, "--output", root / "rejected", success=False)
        assert "version 7 or 8" in error.stderr
        assert not (root / "rejected").exists()
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        engine_types(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        sequence_order(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        bind_physics(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        skin_names(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        particle_textures(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        stream_files(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        compressed_content(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        read_once(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        material_slots(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        skin_mods(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        settings_values(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        read_only_output(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        full_drive(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        empty_image(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        renamed_source(args.executable, Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        material_without_family(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        files_of_another_model(args.executable, Path(directory))
    with tempfile.TemporaryDirectory(prefix="repackage-") as directory:
        damaged_shader(args.executable, Path(directory))
    print("v7/v8 atlas, engine types, creation time, native structure, particle textures, material slots, settings values, a read-only package, a full drive, images without an area, stream files, a stopped build, repeat build, files of another model, damaged shaders, Zstandard roundtrip, and negative cases passed.")


if __name__ == "__main__":
    main()
