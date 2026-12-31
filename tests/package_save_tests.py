"""Changed packages are saved whole, over the opened file, or as the next patch file of their chain.

package_save_tests.py resource_universal.exe RePackage.exe
Everything happens in a made-up game folder with 2 mods.
"""
import hashlib
import json
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import package_edit_tests as edit

CATALOGUE = 0xCFEAD51C0F978EF7
name = lambda guid: f"0x{guid:016X}"
tree = lambda folder: {path.relative_to(folder).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
                       for path in folder.rglob("*") if path.is_file()}


def content(path):
    """The bytes without the time the package was made at."""
    data = bytearray(path.read_bytes())
    data[8:16] = bytes(8)
    return bytes(data)


def same(a, b):
    a, b = content(a), content(b)
    places = [at for at, (x, y) in enumerate(zip(a, b)) if x != y]
    assert a == b, f"{len(a)} and {len(b)} bytes, {len(places)} differ, first at {places[:12]}"


class Rut:
    def __init__(self, exe):
        self.exe = exe

    def __call__(self, *args, fails=None):
        result = subprocess.run([self.exe, *map(str, args)], capture_output=True, text=True, encoding="utf-8")
        said = result.stdout + result.stderr
        assert (result.returncode == 0) == (fails is None), said
        if fails is not None:
            assert fails in said, f"expected '{fails}' in: {said}"
            return said
        return json.loads(result.stdout.splitlines()[-1])


def catalogue(packer, folder, version, entries):
    source = folder / "catalogue.json"
    row = {"_type": "Ptch", "_path": "patches.rpak", "$guid": name(CATALOGUE), "entries": [{"name": key, "version": value} for key, value in entries.items()]}
    source.write_text(json.dumps({"version": version, "name": "patch_master", "assetsDir": ".", "outputDir": ".", "files": [row]}))
    subprocess.run([packer, source], check=True, capture_output=True)
    source.unlink()


def newest(rut, package, scratch):
    out = scratch / "catalogue-export"
    rut_result = subprocess.run([rut.exe, "export", str(package), "--guid", name(CATALOGUE), "--out", str(out)], capture_output=True, text=True)
    assert rut_result.returncode == 0, rut_result.stdout + rut_result.stderr
    found = [json.loads(path.read_text()) for path in out.rglob("*.json") if '"entries"' in path.read_text()]
    entries = [(row["name"], row["version"]) for row in found[0]["entries"]]
    assert [key for key, _ in entries] == sorted(key for key, _ in entries), "the game cannot search this order"
    for path in sorted(out.rglob("*"), reverse=True):
        path.unlink() if path.is_file() else path.rmdir()
    out.rmdir()
    return dict(entries)


def run(rut, packer, root, version):
    edit.small(packer, root / "source", version)
    built = root / "source/built"
    game = root / "game"
    stock = game / "paks/Win64"
    mod, other = (game / f"mods/{folder}/paks/Win64" for folder in ("My.Mod", "Other"))
    for folder in (stock, mod, other):
        folder.mkdir(parents=True)
    catalogue(packer, stock, version, {"ui.rpak": 3, "common_mp.rpak": 7, "common.rpak": 2})
    for path in built.glob("first*"):
        path.rename(stock / path.name)
    before = tree(stock)
    first, second = stock / "first.rpak", built / "second.rpak"
    guids = {}
    for package in (first, second):
        listed = subprocess.run([rut.exe, "inspect", str(package)], check=True, capture_output=True, text=True, encoding="utf-8")
        for asset in assets_of(json.loads(listed.stdout)):
            guids.setdefault(package.stem, {}).setdefault(asset["type"], []).append(int(asset["guid"], 16))
    image = guids["first"]["uimg"][0]
    text = guids["first"].get("wrap", guids["first"]["txtr"][1:])[0]  # nothing uses it
    small, large = guids["second"]["txtr"]
    out = root / "out"

    # Whole: an asset replaced, one added that streams, one taken out.
    change = ["--put", f"{second}|{name(guids['second']['uimg'][0])}={name(image)},{name(small)},{name(large)}", "--take", name(text)]
    whole = Path(rut("patch", first, *change, "--out", out)["output"])
    assert whole.name == "first.rpak" and whole.parent.name.startswith("first_patched_")
    streams = {path.name for path in whole.parent.glob("*.starpak")}
    assert {"first.starpak", "second.starpak"} <= streams, streams
    for path in whole.parent.glob("*.starpak"):
        origin = (stock if path.name.startswith("first") else built) / path.name
        assert path.read_bytes() == origin.read_bytes()
    assert tree(stock) == before
    if version == 8:
        old, new, donor = (edit.Package(path).load() for path in (first, whole, second))
        edit.sound(new)
        assert set(new.index) == set(old.index) - {text} | {small, large}
        edit.same_asset(donor, large, new, large)
        for guid in set(old.index) - {text, image}:
            edit.same_asset(old, guid, new, guid)

    # A compressed package gives the same one.
    packed = root / "packed"
    packed.mkdir()
    for path in (first, *stock.glob("first*.starpak")):
        shutil.copy2(path, packed)
    subprocess.run([packer, "-compress", packed / first.name], check=True, capture_output=True)
    assert (packed / first.name).stat().st_size < first.stat().st_size
    same(Path(rut("patch", packed / first.name, *change, "--out", out)["output"]), whole)

    # The next file of the chain, in a mod. What the game has stays as it is.
    saved = rut("patch", first, *change, "--next-patch", "--out", mod)
    patch = Path(saved["output"])
    assert patch == mod / "first(01).rpak" and not saved["loads_after_mods"]
    assert tree(stock) == before
    lists = Path(saved["catalogue"])
    assert {path.name for path in mod.iterdir()} == {patch.name, lists.name, "preload.rson"} | {name for name in streams if name.startswith("second")}
    assert lists.name == "my_mod_patches.rpak" and f'"{lists.name}"' in (mod / "preload.rson").read_text()
    assert newest(rut, lists, root) == {"ui.rpak": 3, "common_mp.rpak": 7, "common.rpak": 2, "first.rpak": 1}
    same(Path(rut("flatten", patch, "--out", out)["output"]), whole)
    # 1 MB of the texture streams; the memory of the package that did not change is not in the patch.
    assert patch.stat().st_size < whole.stat().st_size

    # And the one after it, onto a chain of 2. The first one stays; the level list makes it a package of a level.
    settings = game / "platform/scripts/levels/settings"
    settings.mkdir(parents=True)
    (settings / "mp_any.kv").write_text('"LevelSet"\n{\n\t"PakList"\n\t{\n\t\t"first.rpak" "2"\n\t}\n}\n')
    kept = {path: digest for path, digest in tree(mod).items() if path not in (lists.name, "preload.rson")}
    more = ["--take", name(large)]
    whole = Path(rut("patch", patch, *more, "--out", out)["output"])
    saved = rut("patch", patch, *more, "--next-patch", "--out", mod)
    top = Path(saved["output"])
    assert top == mod / "first(02).rpak" and saved["loads_after_mods"] and Path(saved["catalogue"]) == lists
    assert kept.items() <= tree(mod).items()
    assert newest(rut, lists, root)["first.rpak"] == 2
    assert (mod / "preload.rson").read_text().count(lists.name) == 1
    same(Path(rut("flatten", top, "--out", out)["output"]), whole)
    rut("patch", patch, *more, "--next-patch", "--out", other, fails="first(02).rpak")

    # A chain of 3 and more, whose files lie in the game and in the mod.
    for number in range(3, 9):
        change = ["--put", f"{second}|{name(large)}"] if number % 2 else ["--take", name(large)]
        whole = Path(rut("patch", top, *change, "--out", out)["output"])
        top = Path(rut("patch", top, *change, "--next-patch", "--out", mod)["output"])
        assert top.name == f"first({number:02}).rpak"
        same(Path(rut("flatten", top, "--out", out)["output"]), whole)

    # A changed field, as ReSearch saves it: whole and as the next file give the same package.
    listed = json.loads(subprocess.run([rut.exe, "patch", str(top)], check=True, capture_output=True, text=True, encoding="utf-8").stdout)
    field = next(row for row in listed["fields"] if row["value"] == "5")
    edit_field = ["--set", f"{field['index']}={int(field['value']) + 1}"]
    whole = Path(rut("patch", top, *edit_field, "--out", out)["output"])
    changed = Path(rut("patch", top, *edit_field, "--next-patch", "--out", mod)["output"])
    assert changed.name == "first(09).rpak" and changed.stat().st_size < whole.stat().st_size
    same(Path(rut("flatten", changed, "--out", out)["output"]), whole)
    rut("patch", first, *edit_field, "--overwrite", fails="belongs to the game")

    # Refused, and nothing is left behind.
    state = tree(game)
    rut("patch", first, *more[:1], name(image ^ 1), "--out", out, fails=name(image ^ 1)[2:])
    rut("patch", first, "--take", name(guids["first"]["txtr"][0]), "--out", out, fails=name(image)[2:])
    rut("patch", first, "--take", name(text), "--overwrite", fails="belongs to the game")
    rut("patch", first, "--take", name(text), "--next-patch", "--out", stock, fails="game's own package folder")
    (other / "second.starpak").write_bytes(b"another file")
    put = ["--put", f"{second}|{name(large)}"]
    rut("patch", first, *put, "--next-patch", "--out", other, fails="second.starpak")
    (other / "second.starpak").unlink()
    (other / "preload.rson").write_text("Paks: broken")
    rut("patch", first, *put, "--next-patch", "--out", other, fails="preload.rson")
    (other / "preload.rson").unlink()
    assert tree(game) == state

    # Over the opened file, with a backup.
    own = other / "first.rpak"
    own.write_bytes(first.read_bytes())
    backup = Path(rut("patch", own, *put, "--overwrite")["backup"])
    assert backup.read_bytes() == first.read_bytes() and backup.parent == other
    assert (other / "second.starpak").exists() and own.read_bytes() != first.read_bytes()
    print(f"v{version}: whole, over the file, next patch on chains of 1 to 8, refusals", flush=True)
    return first


def assets_of(value):
    if isinstance(value, dict):
        if "guid" in value and "type" in value:
            yield value
        value = list(value.values())
    if isinstance(value, list):
        for part in value:
            yield from assets_of(part)


def main():
    rut, packer = Rut(Path(sys.argv[1]).resolve()), Path(sys.argv[2]).resolve()
    with tempfile.TemporaryDirectory(prefix="package-save-") as folder:
        root = Path(folder).resolve()
        new, old = (run(rut, packer, root / f"v{version}", version) for version in (8, 7))
        rut("patch", new, "--put", old, "--out", root / "out", fails="RePort")
    print("package save: passed")


if __name__ == "__main__":
    main()
