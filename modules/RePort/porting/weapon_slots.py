"""Rebind ported weapon mod switches to the slots their source config defined.

A weapon setting switch such as ``bodygroup6_set`` or ``ui8_enable`` only means
something together with the slot definition it addresses (``bodygroup6_name``,
``UiData8``). When a ported config keeps source switches but its slot is not
authored in the ported file itself, the destination ``#base`` chain supplies a
foreign definition (for example an R5 optic), so the switch shows that instead.

For every switch copied from the source config whose slot the ported file does
not define, this carries the source definition into a slot that is free across
the ported file and its destination inheritance chain (reusing an inherited slot
only when it binds the same bodygroup name or the same RUI and mesh), then
renames the switch. Switches whose slot the source never defined were inert in
the source and are removed. Slot capacity is read from the destination engine's
weapon settings field names when an engine binary is supplied.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shutil
import sys

TOOL = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'modules/ReInterface/rui'))
from weapon_config import adapt_s3_ui_sources, parse_weapon_config  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

_KEY = re.compile(r"(?:(bodygroup)(\d+)_(\w+)|(ui)(\d+)_(\w+)|(uidata)(\d+))", re.IGNORECASE)


def slot_of(key):
    """Return (kind, number, suffix) for slot-addressed weapon setting keys."""
    match = _KEY.fullmatch(key)
    if not match:
        return None
    if match[1]:
        return "bodygroup", int(match[2]), match[3]
    if match[4]:
        return "ui", int(match[5]), match[6]
    return "ui", int(match[8]), None


def slot_key(kind, number, suffix):
    if kind == "bodygroup":
        return f"bodygroup{number}_{suffix}"
    return f"UiData{number}" if suffix is None else f"ui{number}_{suffix}"


def _read(path):
    return Path(path).read_text(encoding="utf-8-sig", errors="replace")


def _write_like(original, path, text):
    """Write LF-normalized text with the original file's line endings, not the platform default."""
    newline = "\r\n" if b"\r\n" in Path(original).read_bytes() else "\n"
    Path(path).write_text(text, encoding="utf-8", newline=newline)


class Config:
    """One parsed weapon file plus its #base chain resolved in the given folders."""

    def __init__(self, path, folders, seen=(), cache=None, text=None):
        """``cache`` maps (resolved path, folders) to parsed bases shared by sibling configs.

        A cached base was built with its own full chain, so any cycle through it was already rejected then.
        ``text`` parses pending (not yet written) content for ``path``.
        """
        self.path = Path(path)
        resolved = self.path.resolve()
        if resolved in seen:
            raise ValueError("Cyclic weapon #base chain at " + str(self.path))
        self.text = _read(self.path) if text is None else text
        self.document = parse_weapon_config(self.text)
        self.weapon = self.document.weapon
        self.bases = []
        folders = tuple(map(Path, folders))
        for node in self.document.nodes:
            if node.key.value.casefold() == "#base" and node.value is not None:
                base = next((f / node.value.value for f in folders if (f / node.value.value).is_file()), None)
                if base is not None:
                    self.bases.append(Config.load(base, folders, (*seen, resolved), cache))

    @classmethod
    def load(cls, path, folders, seen=(), cache=None):
        if cache is None:
            return cls(path, folders, seen)
        key = (Path(path).resolve(), tuple(map(Path, folders)))
        if key[0] in seen:
            raise ValueError("Cyclic weapon #base chain at " + str(path))
        if key not in cache:
            cache[key] = cls(path, folders, seen, cache)
        return cache[key]

    def levels(self):
        """WeaponData-level nodes, including the multiplayer section used by source configs."""
        nodes = list(self.weapon.children)
        for node in self.weapon.children:
            if node.key.value.casefold() == "mp_base" and node.close is not None:
                nodes += node.children
        return nodes

    def definitions(self):
        """Slot bindings authored in this file: bodygroup name or (ui, mesh) per slot."""
        result = {}
        for node in self.levels():
            slot = slot_of(node.key.value)
            if not slot:
                continue
            kind, number, suffix = slot
            if kind == "bodygroup" and suffix.casefold() == "name" and node.value is not None:
                result[(kind, number)] = dict(binding=node.value.value.casefold(), node=node)
            elif kind == "ui" and suffix is None and node.close is not None:
                values = {
                    c.key.value.casefold(): c.value.value.casefold() for c in node.children if c.value is not None
                }
                result[(kind, number)] = dict(binding=(values.get("ui", ""), values.get("mesh", "")), node=node)
        return result

    def chain_definitions(self):
        result = {}
        for base in self.bases:
            for key, value in base.chain_definitions().items():
                result.setdefault(key, value)
        for key, value in self.definitions().items():
            result[key] = value
        return result

    def used(self):
        found = set()

        def visit(nodes):
            for node in nodes:
                slot = slot_of(node.key.value)
                if slot:
                    found.add(slot[:2])
                visit(node.children)

        visit(self.weapon.children)
        for base in self.bases:
            found |= base.used()
        return found

    def mods(self):
        result = {}
        for block in self.weapon.children:
            if block.key.value.casefold() == "mods" and block.close is not None:
                for mod in block.children:
                    result[mod.key.value.casefold()] = mod
        return result

    def merged_mods(self):
        """Mod names in the engine's merged order: this file's Mods first, then each #base's mods not yet present.

        KeyValues #base merging keeps the including file's keys in place and appends base-only keys, so
        the engine indexes inherited attachments after every mod the file itself declares.
        """
        order = list(self.mods())
        for base in self.bases:
            order += [name for name in base.merged_mods() if name not in order]
        return order


def engine_capacity(engine):
    """Highest slot number the engine registers per kind, from its settings field names."""
    data = Path(engine).read_bytes()
    capacity = {}
    for kind, pattern in (("bodygroup", rb"bodygroup(\d+)_set\x00"), ("ui", rb"ui(\d+)_enable\x00")):
        numbers = [int(m) for m in re.findall(pattern, data)]
        if numbers:
            capacity[kind] = max(numbers)
    return capacity


def mod_table_conflicts(config, destination, capacity):
    """Mods the engine's fixed-size weapon mod table cannot hold for ``config``.

    The engine keeps the first ``capacity`` merged mods and drops the rest, so a dropped mod cannot be
    applied at runtime. Returns the destination's own loadable mods the port evicts and the port's
    added mods that do not load, or None when the port loads everything the destination loads.
    """
    merged = config.merged_mods()
    loaded = set(merged[:capacity])
    original = destination.merged_mods() if destination else []
    evicted = [name for name in original[:capacity] if name not in loaded]
    unloaded = [name for name in merged[capacity:] if name not in original]
    if not evicted and not unloaded:
        return None
    return dict(capacity=capacity, mods=len(merged), evicted=evicted, unloaded=unloaded)


def ui_references(folders):
    """RUI and RUI mesh assets the destination already binds in its weapon settings."""
    found = set()
    for folder in folders:
        for path in Path(folder).glob("*.txt"):
            for match in re.finditer(r'"?(ui|mesh)"?\s+"([^"]+)"', _read(path), re.IGNORECASE):
                found.add(match[2].casefold())
    return found


def reconcile(
    config_path,
    source_path,
    target_folders,
    source_folders=(),
    capacity=None,
    available=None,
    routes=None,
    *,
    base_cache=None,
):
    """Return (text, report) with source switches rebound to source slot definitions.

    ``available`` holds destination RUI/mesh names (casefolded); ``routes`` maps
    source RUI/mesh names to converted names. A source UiData whose RUI or mesh
    is unavailable after routing still gets its own free slot, so the switch can
    no longer show an unrelated inherited RUI, and is listed as needing RUI conversion.
    """
    routes = {str(k).casefold(): str(v) for k, v in (routes or {}).items()}
    unresolved_ui = []
    config_path = Path(config_path)
    # Only #base files are shared through base_cache; the reconciled configs themselves are always re-read.
    target = Config(config_path, [config_path.parent, *map(Path, target_folders)], cache=base_cache)
    source = Config(source_path, [Path(source_path).parent, *map(Path, source_folders)], cache=base_cache)
    own = target.definitions()
    inherited = target.chain_definitions()
    used = target.used()
    source_defs = source.chain_definitions()
    source_mods = source.mods()
    source_root = {n.key.value.casefold(): n for n in source.levels() if n.value is not None}
    target_root = {n.key.value.casefold(): n for n in target.weapon.children if n.value is not None}
    capacity = capacity or {}
    edits, mapping, removed, additions = [], {}, [], []
    newline = "\r\n" if "\r\n" in target.text else "\n"

    def destination(kind, number):
        if (kind, number) in mapping:
            return mapping[(kind, number)]
        found = source_defs.get((kind, number))
        if found is None:
            mapping[(kind, number)] = None
            return None
        binding = found["binding"]
        if kind == "ui":
            binding = tuple(routes.get(v, v).casefold() for v in binding)
        same = sorted(n for (k, n), d in inherited.items() if k == kind and d["binding"] == binding)
        if same:
            mapping[(kind, number)] = same[0]
            return same[0]
        slot = 1
        while (kind, slot) in used:
            slot += 1
        if kind in capacity and slot > capacity[kind]:
            raise ValueError(f"{config_path.name}: no free {kind} slot within the engine's {capacity[kind]} slots")
        used.add((kind, slot))
        mapping[(kind, number)] = slot
        node = found["node"]
        if kind == "bodygroup":
            additions.append(f'\t"bodygroup{slot}_name"\t"{node.value.value}"')
        else:
            if available is not None and any(v and v not in available for v in binding):
                unresolved_ui.append(dict(source=f"UiData{number}", slot=slot, ui=binding[0], mesh=binding[1]))
            else:
                block = found_text(found)
                for value in found["binding"]:
                    if value in routes:
                        block = re.sub(
                            r'"' + re.escape(value) + r'"',
                            lambda _m: '"' + routes[value] + '"',
                            block,
                            flags=re.IGNORECASE,
                        )
                additions.append("\t" + f"UiData{slot}" + block)
        for key, scalar in source_root.items():
            other = slot_of(scalar.key.value)
            if other and other[:2] == (kind, number) and other[2] is not None and other[2].casefold() != "name":
                renamed = slot_key(kind, number, other[2]).casefold()
                if renamed in target_root:
                    continue  # the ported file authors this default itself; it is renamed below
                additions.append(f'\t"{slot_key(kind, slot, other[2])}"\t"{scalar.value.value}"')
        return slot

    def found_text(found):
        node = found["node"]
        # Identity, not equality: equal nodes can exist in different files of the chain.
        owner = next(c for c in [source, *_all_bases(source)] if any(n is node for n in _walk(c.weapon.children)))
        return owner.text[node.key.end : node.close + 1]

    def rebind(node, origin):
        slot = slot_of(node.key.value)
        if not slot or (slot[0], slot[1]) in own or node.value is None:
            return
        if origin is None or node.key.value.casefold() not in origin:
            return  # authored for the destination, not copied from the source
        kind, number, suffix = slot
        target_slot = destination(kind, number)
        if target_slot is None:
            edits.append((node.key.start, node.value.end, ""))
            removed.append(node.key.value)
        elif target_slot != number:
            edits.append((node.key.start, node.key.end, '"' + slot_key(kind, target_slot, suffix) + '"'))

    for node in target.weapon.children:
        rebind(node, source_root)
    for name, mod in target.mods().items():
        source_mod = source_mods.get(name)
        origin = {c.key.value.casefold() for c in source_mod.children if c.value is not None} if source_mod else None
        for child in mod.children:
            rebind(child, origin)
    if additions:
        edits.append(
            (
                target.weapon.close,
                target.weapon.close,
                newline
                + "\t// Source slot bindings carried by RUT weapon_slots"
                + newline
                + newline.join(additions)
                + newline,
            )
        )
    text = target.text
    for start, end, value in sorted(edits, key=lambda e: (e[0], e[1]), reverse=True):
        text = text[:start] + value + text[end:]
    # Copied source blocks carry TF|2 data source names, which S3 rejects at load.
    text = adapt_s3_ui_sources(text)
    parse_weapon_config(text)
    report = dict(
        config=config_path.name,
        source=str(source_path),
        rebound={f"{k}{n}": m for (k, n), m in mapping.items() if m is not None and m != n},
        removed=removed,
        added=len(additions),
        unresolved_ui=unresolved_ui,
    )
    return text, report


def _all_bases(config):
    for base in config.bases:
        yield base
        yield from _all_bases(base)


def _walk(nodes):
    for node in nodes:
        yield node
        yield from _walk(node.children)


def destination(game_root, executables=None):
    """Destination weapon settings folder and engine binary inside a game root."""
    root = Path(game_root)
    weapons = root / "platform/scripts/weapons"
    if not weapons.is_dir():
        raise ValueError("Game root has no platform/scripts/weapons: " + str(root))
    names = executables or [p.name for p in root.glob("*.exe")]
    engine = next((root / n for n in names if (root / n).is_file() and engine_capacity(root / n)), None)
    return weapons, engine


def reconcile_folder(
    configs, source_weapons, target_weapons, output=None, engine=None, backup=None, ui_routes=None, mod_capacity=None
):
    """Reconcile every ported config that has a source config; write to output or in place with backup.

    With ``mod_capacity`` (the destination engine's weapon mod table size), every config is also checked
    against the destination config of the same name; conflicts are returned under ``mod_table``.
    """
    configs = Path(configs)
    capacity = engine_capacity(engine) if engine else {}
    routes = json.loads(_read(ui_routes)) if ui_routes else {}
    available = ui_references([configs, target_weapons]) | {str(v).casefold() for v in routes.values()}
    reports, outputs, bases = [], {}, {}
    for path in sorted(configs.glob("*.txt")):
        source = Path(source_weapons) / path.name
        if not source.is_file():
            reports.append(dict(config=path.name, skipped="no source config"))
            continue
        text, report = reconcile(
            path, source, [target_weapons], [source_weapons], capacity, available, routes, base_cache=bases
        )
        reports.append(report)
        if text != _read(path):
            outputs[path] = text
    mod_table = {}
    if mod_capacity:
        for path in sorted(configs.glob("*.txt")):
            ported = Config(path, [target_weapons], cache=bases, text=outputs.get(path))
            target = Path(target_weapons) / path.name
            original = Config.load(target, [target_weapons], cache=bases) if target.is_file() else None
            conflict = mod_table_conflicts(ported, original, mod_capacity)
            if conflict:
                mod_table[path.name] = conflict
    if output:
        output = Path(output)
        if output.exists():
            raise ValueError("Choose a fresh output directory")
        output.mkdir(parents=True)
        for path, text in outputs.items():
            _write_like(path, output / path.name, text)
    elif backup:
        backup = Path(backup)
        backup.mkdir(parents=True, exist_ok=True)
        for path, text in outputs.items():
            shutil.copy2(path, backup / path.name)
            temp = path.with_name(path.name + ".rut-tmp")
            _write_like(path, temp, text)
            rut_scratch.replace(temp, path)
    return dict(changed=sorted(p.name for p in outputs), reports=reports, capacity=capacity, mod_table=mod_table)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--configs", required=True, help="Ported weapon settings folder (overrides/scripts/weapons)")
    parser.add_argument("--source-weapons", required=True, help="Original source scripts/weapons folder")
    parser.add_argument(
        "--target-weapons", required=True, help="Destination game scripts/weapons folder resolving #base"
    )
    parser.add_argument("--engine", help="Destination engine binary; reads weapon slot capacity")
    parser.add_argument("--ui-routes", help="JSON map of source RUI/mesh names to converted destination names")
    parser.add_argument(
        "--mod-capacity", type=int, help="Destination engine weapon mod table size (destination profile weaponModTable)"
    )
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", help="Fresh folder for the reconciled configs")
    mode.add_argument("--in-place-backup", help="Rewrite --configs in place after copying originals here (game closed)")
    args = parser.parse_args(argv)
    result = reconcile_folder(
        args.configs,
        args.source_weapons,
        args.target_weapons,
        args.output,
        args.engine,
        args.in_place_backup,
        args.ui_routes,
        args.mod_capacity,
    )
    print(json.dumps(result, indent=1))


if __name__ == "__main__":
    main()
