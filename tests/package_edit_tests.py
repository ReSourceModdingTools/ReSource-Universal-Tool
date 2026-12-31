"""RePackage -edit: assets of any type are replaced, added and taken out, and nothing else in the package changes.

package_edit_tests.py RePackage.exe [--packages FOLDER]
With a folder: every asset type that is found in its packages goes through every case. The packages are only read.
"""
import argparse
import bisect
import collections
import json
import random
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

NOWHERE = (0xFFFFFFFF, 0)


class Package:
    """The tables of an unpatched v8 package, read without the packer."""

    def __init__(self, path):
        self.path = path
        with path.open("rb") as file:
            head = file.read(128)
            self.patched = len(head) < 128 or head[:4] != b"RPak" or head[4] != 8 or head[80:82] != b"\0\0"
            self.packed = not self.patched and struct.unpack_from("<Q", head, 24) != struct.unpack_from("<Q", head, 48)
            if self.patched or self.packed:
                return
            sizes = struct.unpack_from("<4H", head, 72)
            pointers, assets, uses, dependents = struct.unpack_from("<4I", head, 84)
            spans = [sizes[0], sizes[1], sizes[2] * 16, sizes[3] * 12, pointers * 8, assets * 80, uses * 8, dependents * 4]
            parts = [file.read(span) for span in spans]
        self.length = struct.unpack_from("<Q", head, 24)[0]
        self.paths = [[name.decode() for name in part.split(b"\0") if name] for part in parts[:2]]
        self.segments = list(struct.iter_unpack("<IIq", parts[2]))
        self.pages = list(struct.iter_unpack("<III", parts[3]))
        self.pointers = list(struct.iter_unpack("<II", parts[4]))
        self.entries = [parts[5][at : at + 80] for at in range(0, len(parts[5]), 80)]
        self.uses = list(struct.iter_unpack("<II", parts[6]))
        self.dependents = [value for value, in struct.iter_unpack("<I", parts[7])]
        self.index = {self.guid(entry): number for number, entry in enumerate(self.entries)}
        self.data = None

    guid = staticmethod(lambda entry: struct.unpack_from("<Q", entry, 0)[0])
    kind = staticmethod(lambda entry: entry[76:80].rstrip(b"\0 ").decode())

    def used(self, entry):
        first, count = struct.unpack_from("<I", entry, 56)[0], struct.unpack_from("<H", entry, 64)[0]
        return self.uses[first : first + count] if count else []

    def names(self, entry):
        return [struct.unpack("<Q", self.at(place, 8))[0] for place in self.used(entry)]

    def load(self):
        """The memory, what points where, and where something begins."""
        if self.data is not None:
            return self
        self.data = self.path.read_bytes()
        assert len(self.data) == self.length
        at, self.starts = len(self.data) - sum(page[2] for page in self.pages), []
        for page in self.pages:
            self.starts.append(at)
            at += page[2]
        self.target = {place: struct.unpack("<II", self.at(place, 8)) for place in self.pointers}
        begins = collections.defaultdict(set)
        for entry in self.entries:
            for page, offset in (struct.unpack_from("<II", entry, 16), struct.unpack_from("<II", entry, 24)):
                if page != 0xFFFFFFFF:
                    begins[page].add(offset)
            page, offset = struct.unpack_from("<II", entry, 16)
            begins[page].add(offset + struct.unpack_from("<I", entry, 68)[0])
        for page, offset in self.target.values():
            if page != 0xFFFFFFFF:
                begins[page].add(offset)
        self.begins = {page: sorted(offsets) for page, offsets in begins.items()}
        self.held = collections.defaultdict(list)
        for page, offset in sorted(self.pointers):
            self.held[page].append(offset)
        return self

    def at(self, place, count):
        page, offset = place
        assert offset + count <= self.pages[page][2], (self.path.name, place, count)
        return self.data[self.starts[page] + offset : self.starts[page] + offset + count]

    def until(self, place):
        """Where the data at place ends."""
        offsets = self.begins.get(place[0], [])
        at = bisect.bisect_right(offsets, place[1])
        return offsets[at] if at < len(offsets) else self.pages[place[0]][2]

    def inside(self, page, start, end):
        held = self.held.get(page, [])
        return held[bisect.bisect_left(held, start) : bisect.bisect_left(held, end)]

    def streams(self, entry):
        out = []
        for kind, at in enumerate((32, 40)):
            offset = struct.unpack_from("<q", entry, at)[0]
            out.append(None if offset == -1 else (self.paths[kind][offset & 4095].lower(), offset & ~4095))
        return out


def same_asset(old, old_guid, new, new_guid):
    """The asset is the same one, wherever its data lies: every byte, pointer, GUID and starpak place it reaches."""
    a, b = old.entries[old.index[old_guid]], new.entries[new.index[new_guid]]
    assert a[68:80] == b[68:80] and a[66:68] == b[66:68], "header length, version or type"
    assert old.streams(a) == new.streams(b), "starpak data"
    names = [new_guid if name == old_guid else name for name in old.names(a)]
    assert sorted(filter(None, names)) == sorted(filter(None, new.names(b))), "GUIDs"
    places = lambda entry, at: struct.unpack_from("<II", entry, at)
    work = [(places(a, 16), places(b, 16), struct.unpack_from("<I", a, 68)[0])]
    assert (a[24:28] == b"\xff" * 4) == (b[24:28] == b"\xff" * 4)
    if a[24:28] != b"\xff" * 4:
        work.append((places(a, 24), places(b, 24), None))
    seen = {}
    own, renamed = struct.pack("<Q", old_guid), struct.pack("<Q", new_guid)
    while work:
        x, y, count = work.pop()
        if seen.setdefault(x, y) == y and (x, None) in seen:
            continue
        assert seen[x] == y, "1 place became 2"
        seen[x, None] = True
        count = old.until(x) - x[1] if count is None else count
        left, right = bytearray(old.at(x, count)), bytearray(new.at(y, count))
        theirs = {offset - y[1] for offset in new.inside(y[0], y[1], y[1] + count)}
        for offset in old.inside(x[0], x[1], x[1] + count):
            at = offset - x[1]
            target = old.target[x[0], offset]
            if at in theirs:
                other = new.target[y[0], y[1] + at]
                assert (target == NOWHERE) == (other == NOWHERE)
                if target != NOWHERE:
                    work.append((target, other, None))
                theirs.discard(at)
            else:
                assert target == NOWHERE and right[at : at + 8] == bytes(8), "a pointer is gone"
            left[at : at + 8] = right[at : at + 8] = bytes(8)
        assert not theirs, "a pointer too many"
        if own != renamed:
            for at in range(-x[1] % 8, count - 7, 8):
                if left[at : at + 8] == own:
                    left[at : at + 8] = renamed
        assert left == right, f"{sum(p != q for p, q in zip(left, right))} bytes differ"


def sound(new):
    """What the game's loader needs of the tables."""
    assert new.pointers == sorted(set(new.pointers)) or len(set(new.pointers)) == len(new.pointers)
    assert len(new.index) == len(new.entries), "a GUID twice"
    headers, limit = collections.defaultdict(list), 0
    users = [set() for _ in new.entries]
    for number, entry in enumerate(new.entries):
        page, offset = struct.unpack_from("<II", entry, 16)
        headers[page].append(offset)
        end, waits = struct.unpack_from("<HH", entry, 48)
        assert max(limit, page + 1) <= end <= len(new.pages), "page limit"
        limit = end
        providers = {new.index[name] for name in new.names(entry) if name in new.index} - {number}
        assert waits == len(providers) + 1, "assets it waits for"
        for provider in providers:
            users[provider].add(number)
    for number, entry in enumerate(new.entries):
        first, count = struct.unpack_from("<I", entry, 52)[0], struct.unpack_from("<I", entry, 60)[0]
        assert set(new.dependents[first : first + count]) == users[number] and count == len(users[number]), "dependents"
    for page, (segment, alignment, size) in enumerate(new.pages):
        flags, most, _ = new.segments[segment]
        assert (size or flags & 3) and alignment <= most, "an empty header page, or a segment aligned less than its page"
        if flags & 3 == 0:
            assert min(headers[page], default=1) == 0, "a header page without a header at its start"
        else:
            assert page not in headers


class Tester:
    def __init__(self, exe, root):
        self.exe, self.root = exe, root

    def edit(self, package, *args, success=True):
        output = self.root / "edited.rpak"
        output.unlink(missing_ok=True)
        lines = self.root / "arguments.txt"
        lines.write_text("\n".join(map(str, [package, *args, "--output", output])), encoding="utf-8")
        result = subprocess.run([self.exe, "-edit", f"@{lines}"], capture_output=True, text=True)
        said = result.stdout + result.stderr
        assert (result.returncode == 0) == success, said
        assert output.exists() == success and len(list(self.root.glob("edited*"))) == success, "files left behind"
        if not success:
            return said
        new = Package(output)
        if new.packed:
            subprocess.run([self.exe, "-decompress", output], check=True, capture_output=True)
            new = Package(output)
        sound(new.load())
        return new

    def rest(self, old, new, *changed):
        assert [guid for guid in old.index if guid not in changed] == [guid for guid in new.index if guid in old.index and guid not in changed]
        for guid in old.index:
            if guid not in changed:
                same_asset(old, guid, new, guid)

    def cases(self, old, guid, donor, other, home):
        """guid in old; other: an asset of the same type in donor; home: a package that gets the asset as a new one."""
        name = lambda value: f"0x{value:016X}"
        old.load(), donor.load(), home.load()
        new = self.edit(old.path, "--put", old.path, name(guid))
        assert list(new.index) == list(old.index)
        self.rest(old, new)
        yield "itself"
        new = self.edit(old.path, "--put", donor.path, f"{name(other)}={name(guid)}")
        assert list(new.index) == list(old.index)
        same_asset(donor, other, new, guid)
        self.rest(old, new, guid)
        yield "replace"
        fresh = guid ^ 0x5A5A5A5A5A5A5A5A
        new = self.edit(home.path, "--put", old.path, f"{name(guid)}={name(fresh)}")
        assert list(new.index) == [*home.index, fresh]
        same_asset(old, guid, new, fresh)
        self.rest(home, new)
        yield "add"
        free = [value for value in old.index if old.kind(old.entries[old.index[value]]) == old.kind(old.entries[old.index[guid]])]
        used = {value: [old.entries[at] for at, entry in enumerate(old.entries) if value in old.names(entry) and at != old.index[value]] for value in free}
        gone = next((value for value in free if not used[value]), None)
        if gone is not None:
            new = self.edit(old.path, "--take", name(gone))
            self.rest(old, new, gone)
            assert gone not in new.index
        needed = next((value for value in free if used[value]), None)
        if needed is not None:
            said = self.edit(old.path, "--take", name(needed), success=False)
            users = used[needed]
            assert all(name(old.guid(user)) in said for user in users), said
            everyone = {needed}
            while True:  # with everything that uses it
                more = {old.guid(entry) for entry in old.entries if everyone & set(old.names(entry))} | everyone
                if more == everyone:
                    break
                everyone = more
            if len(everyone) < 1000:
                new = self.edit(old.path, "--take", *map(name, everyone))
                self.rest(old, new, *everyone)
        yield "take out"


def small(exe, root, version=8):
    """Packages of the packer itself: an image, its atlas, a texture that streams, a text."""
    (root / "texture").mkdir(parents=True)
    for name, width in (("one", 1), ("two", 1), ("big", 1024), ("large", 1024)):
        levels = width.bit_length()
        words = [124, 0x2100F, width, width, width * 4, 0, levels] + [0] * 11 + [32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000]
        words += [0x401008, 0, 0, 0, 0]
        size = sum(max(1, width >> level) ** 2 * 4 for level in range(levels))
        (root / f"texture/{name}.dds").write_bytes(b"DDS " + struct.pack("<31I", *words) + random.Random(name).randbytes(size))
        (root / f"{name}.txt").write_text(name * 50, encoding="utf-8")
        (root / f"{name}.csv").write_text("a,b\n5,text\nint,string\n", encoding="utf-8")
    packages = []
    for name, texture, stream in (("first", "one", "big"), ("second", "two", "large")):
        image = {"path": "a", "posX": 0, "posY": 0, "width": 1, "height": 1}
        files = [{"_type": "txtr", "_path": f"texture/{texture}.rpak"}, {"_type": "txtr", "_path": f"texture/{stream}.rpak"},
                 {"_type": "uimg", "_path": f"ui/{name}.rpak", "atlas": f"texture/{texture}.rpak", "images": [image]},
                 {"_type": "dtbl", "_path": f"{texture}.rpak"}, {"_type": "wrap", "_path": f"{texture}.txt"}]
        if version == 7:  # Titanfall 2 has no such asset
            files.pop()
        document = {"name": name, "version": version, "assetsDir": ".", "outputDir": "built", "keepDevOnly": True,
                    "streamFileMandatory": f"{name}.starpak", "streamFileOptional": f"{name}.opt.starpak",
                    "files": files}
        (root / "build.json").write_text(json.dumps(document), encoding="utf-8")
        built = subprocess.run([exe, root / "build.json"], capture_output=True, text=True)
        assert built.returncode == 0, built.stdout + built.stderr
        packages.append(Package(root / f"built/{name}.rpak"))
    return packages


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("--packages", type=Path)
    parser.add_argument("--types", nargs="*")
    args = parser.parse_args()
    failed = 0
    with tempfile.TemporaryDirectory(prefix="package-edit-") as folder:
        root = Path(folder)
        tester = Tester(args.exe.resolve(), root)
        first, second = small(tester.exe, root)
        home = first
        sources = [first, second]
        if args.packages:
            found = [Package(path) for path in sorted(args.packages.rglob("*.rpak"), key=lambda path: path.stat().st_size)]
            sources = [package for package in found if not package.patched and not package.packed]
            print(f"{len(found)} packages, {len(sources)} without a patch and not compressed")
        where = collections.defaultdict(lambda: collections.defaultdict(list))
        for package in sources:
            for entry in package.entries:
                where[package.kind(entry), struct.unpack_from("<I", entry, 72)[0]][package].append(package.guid(entry))
        for (kind, version), packages in sorted(where.items()):
            if args.types and kind not in args.types:
                continue
            ordered = sorted(packages, key=lambda package: package.length)
            # The smallest package with more than 1, and the smallest that has another one.
            old = next((package for package in ordered if len(packages[package]) > 1), ordered[0])
            guid = packages[old][0]
            donor, other = next(((package, value) for package in ordered for value in packages[package] if value != guid), (old, guid))
            done = []
            try:
                for case in tester.cases(old, guid, donor, other, home):
                    done.append(case)
                print(f"{kind} v{version}: {', '.join(done)} ({sum(map(len, packages.values()))} assets, {old.path.name})", flush=True)
            except AssertionError as error:
                failed += 1
                print(f"FAIL {kind} v{version} after {done}: {error} ({old.path.name}, {donor.path.name})", flush=True)
            for package in {old, donor} - {home}:
                package.data = package.target = package.begins = package.held = None
    print(f"package edit: {failed} failed" if failed else "package edit: passed")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
