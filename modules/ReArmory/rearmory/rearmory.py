"""ReArmory: weapon configuration editor backend.

Loads any weapon KeyValues configuration losslessly, derives its schema from the
data (and optionally from the engine binary's settings field names), edits by
node path with byte-exact preservation of everything that is not edited,
validates referenced assets against supplied roots/indexes/scripts, imports a
TF|2 weapon into a self-contained project and exports it to an installable mod
through the shared weapon port (modules/RePort/porting/weapon_port.py).

Parsing and reference rewriting reuse modules/ReInterface/rui/weapon_config.py; #base chains
reuse modules/RePort/porting/weapon_slots.py conventions. Nothing here writes into a
game install or an installed mod.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402
from rut_file_lock import file_lock  # noqa: E402


import bisect
import csv
import fnmatch
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import sys

TOOL = Path(__file__).resolve().parents[3]
if str(TOOL) not in sys.path:
    sys.path.insert(0, str(TOOL))
for _directory in ("porting", "packing", "rui"):
    _entry = str(rut_paths.folder(_directory))
    if _entry not in sys.path:
        sys.path.insert(0, _entry)

from formats.localization import language_sources  # noqa: E402
from formats.resource_kv.vpk_reader import decode_entries, package_chunks, package_entries  # noqa: E402
from universal_transactions import write_atomic  # noqa: E402
from weapon_config import _quoted, _tokens, parse_weapon_config, rewrite_weapon_config  # noqa: E402

# Weapon format and project conventions: weapon_format.json beside this module.
FORMAT = json.loads(Path(__file__).with_name("weapon_format.json").read_text(encoding="utf-8"))
CONFIG, LOCALIZATION, SCRIPTS, PROJECT, WRITE_GUARD = (FORMAT[k] for k in ("config", "localization", "scripts", "project", "write_guard"))
ROOT_BLOCK, MODS_BLOCK = CONFIG["root_block"], CONFIG["mods_block"]
_ROOT, _MODS, _DISPLAY = ROOT_BLOCK.casefold(), MODS_BLOCK.casefold(), CONFIG["display_name_key"].casefold()
_BOM = bytes.fromhex(CONFIG["bom"])
CONFIG_GLOB = "*" + CONFIG["suffix"]
PROJECT_FILE = PROJECT["manifest_file"]
PROJECT_SCHEMA = "resource-rearmory-project-v1"
NUMBER = r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?"
# Mod override operators observed in shipped weapon configurations.
MOD_OPERATORS = {"*": lambda a, b: a * b, "++": lambda a, b: a + b, "--": lambda a, b: a - b}
_MOD_OP = re.compile(r"(\*|\+\+|--)(" + NUMBER + r")")
_CONDITION = re.compile(r"[ \t]*(\[[^\]\r\n]*\])")
_SCRIPT_SUFFIXES = {suffix.casefold() for suffix in SCRIPTS["suffixes"]}
_WEAPON_NAME = PROJECT["weapon_name_pattern"]


def _config_route(weapon):
    """Project-relative route of a weapon's configuration file."""
    return PROJECT["config_folder"] + "/" + weapon + CONFIG["suffix"]


# ---------------------------------------------------------------- text i/o
def read_config(path):
    """Return (text, bom). Undecodable bytes survive through surrogateescape."""
    data = Path(path).read_bytes()
    bom = data.startswith(_BOM)
    return (data[len(_BOM) :] if bom else data).decode(CONFIG["encoding"], "surrogateescape"), bom


def write_config(path, text, bom):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    write_atomic(Path(path), (_BOM if bom else b"") + text.encode(CONFIG["encoding"], "surrogateescape"))


def _write_manifest(path, value):
    write_atomic(Path(path), json.dumps(value, indent=2).encode("utf-8"))


def _original_file(config, project):
    """Where the weapon file as it was before the first edit is kept: in the project, else in the cache."""
    if project is not None:
        return Path(project) / PROJECT["original_file"]
    name = hashlib.sha1(str(Path(config).resolve()).casefold().encode("utf-8")).hexdigest()
    return TOOL / Path(DISCOVERY["cache_folder"]).parent / PROJECT["originals_folder"] / name


def _write_edit(source_config, project, target, text, bom):
    """Write an edited weapon file. The bytes from before the first edit in place stay available to revert."""
    if Path(target).resolve() == Path(source_config).resolve():
        original = _original_file(source_config, project)
        if not original.is_file():
            original.parent.mkdir(parents=True, exist_ok=True)
            write_atomic(original, Path(source_config).read_bytes())
    write_config(target, text, bom)


def is_changed(source):
    config, _, _, project = resolve_source(source)
    original = _original_file(config, project)
    return original.is_file() and original.read_bytes() != config.read_bytes()


def revert(source):
    """Put the weapon file back, byte for byte, as it was before the first edit."""
    config, _, _, project = resolve_source(source)
    original = _original_file(config, project)
    if not original.is_file():
        raise ValueError("This weapon has no changes to revert.")
    assert_safe_target(config)
    before, _ = read_config(config)
    write_atomic(config, original.read_bytes())
    return dict(schema="resource-rearmory-edit-v1", status="complete", config=str(config), output=str(config), changes=diff_texts(before, read_config(config)[0])["changes"])


class ReadOnlyWeapon(ValueError):
    """The weapon belongs to the game or an installed mod; the page makes a copy of it and edits that."""


def assert_safe_target(path):
    """Refuse writes inside an installed mod or a game install (any ancestor)."""
    target = Path(path).expanduser().resolve()
    for folder in (target, *target.parents):
        if not folder.is_dir():
            continue
        if any((folder / marker).is_file() for marker in WRITE_GUARD["installed_mod_markers"]):
            raise ReadOnlyWeapon("This belongs to an installed mod, which ReArmory does not change. Use a folder outside it: " + str(folder))
        if any((folder / marker).is_file() for marker in WRITE_GUARD["read_only_markers"]):
            raise ReadOnlyWeapon("This weapon was read from a game package, which ReArmory does not change. Import it first: " + str(folder))
        if any((folder / name).is_dir() for name in WRITE_GUARD["game_install_folders"]) and any(
            any(folder.glob(pattern)) for pattern in WRITE_GUARD["game_install_files"]
        ):
            raise ReadOnlyWeapon("This belongs to an installed game, which ReArmory does not change. Use a folder outside it: " + str(folder))
    return target


# ---------------------------------------------------------------- values
def value_type(value):
    text = value.strip()
    if text == "":
        return "empty"
    if re.fullmatch(r"[-+]?\d+", text):
        return "int"
    if re.fullmatch(NUMBER, text):
        return "float"
    if _MOD_OP.fullmatch(text):
        return "mod_op"
    parts = text.split()
    if len(parts) > 1 and all(re.fullmatch(NUMBER, p) for p in parts):
        return "vector"
    if "/" in text or "\\" in text or re.search(r"\.[A-Za-z][A-Za-z0-9]*$", text):
        return "path"
    if re.fullmatch(r"[A-Za-z_][\w.\-]*", text):
        return "identifier"
    return "text"


def key_tokens(key):
    return re.findall(r"\d*[a-z]+", key.casefold())


def key_template(key):
    """Numbered slot keys share one template (bodygroup6_set -> bodygroupN_set)."""
    return re.sub(r"\d+", "N", key.casefold())


def apply_mod_operator(base, raw):
    match = _MOD_OP.fullmatch(raw.strip())
    if not match or base is None:
        return None
    try:
        return MOD_OPERATORS[match[1]](float(base), float(match[2]))
    except ValueError:
        return None


def reference_info(value):
    kind = value_type(value)
    if kind not in ("path", "identifier"):
        return None
    route = value.replace("\\", "/")
    info = dict(kind=kind)
    if kind == "path":
        suffix = Path(route).suffix.casefold().lstrip(".")
        info.update(extension=suffix, namespace=route.split("/", 1)[0].casefold() if "/" in route else "")
    return info


# ---------------------------------------------------------------- nodes
def _segment(key, occurrence):
    return key if occurrence == 1 else f"{key}#{occurrence}"


def split_path(path):
    if isinstance(path, (list, tuple)):
        return [str(p) for p in path]
    return [p for p in str(path).split("/") if p]


def _parse_segment(segment):
    match = re.fullmatch(r"(.+)#(\d+)", segment)
    return (match[1], int(match[2])) if match else (segment, 1)


def find_node(nodes, path):
    """Native first-match lookup by casefolded key; key#N selects the Nth duplicate."""
    path = split_path(path)
    node = None
    for segment in path:
        key, occurrence = _parse_segment(segment)
        matches = [n for n in nodes if n.key.value.casefold() == key.casefold()]
        if len(matches) < occurrence:
            return None
        node = matches[occurrence - 1]
        nodes = node.children
    return node


def _node_end(text, node):
    end = node.value.end if node.value is not None else node.close + 1
    match = _CONDITION.match(text, end)
    return (match[1], match.end()) if match else ("", end)


def _line_starts(text):
    return [0] + [m.end() for m in re.finditer(r"\n", text)]


def flatten(text, nodes=None):
    document = None
    if nodes is None:
        document = parse_weapon_config(text)
        nodes = document.nodes
    lines = _line_starts(text)
    out = []

    def walk(children, prefix, depth):
        seen = {}
        for node in children:
            key = node.key.value
            seen[key.casefold()] = seen.get(key.casefold(), 0) + 1
            path = prefix + [_segment(key, seen[key.casefold()])]
            condition, _ = _node_end(text, node)
            entry = dict(id="/".join(path), path=path, key=key, depth=depth, line=bisect.bisect_right(lines, node.key.start))
            if condition:
                entry["condition"] = condition
            if node.value is None:
                entry.update(block=True, children=len(node.children))
                out.append(entry)
                walk(node.children, path, depth + 1)
            else:
                entry.update(value=node.value.value, type=value_type(node.value.value))
                if seen[key.casefold()] > 1:
                    entry["shadowed"] = True  # native FindKey returns the first match
                out.append(entry)

    walk(nodes, [], 0)
    return out


# ---------------------------------------------------------------- #base chain
def _bases(text, folders):
    found = []
    for node in parse_weapon_config(text).nodes:
        if node.key.value.casefold() == CONFIG["base_directive"].casefold() and node.value is not None:
            name = node.value.value
            path = next((Path(f) / name for f in folders if (Path(f) / name).is_file()), None)
            found.append(dict(name=name, path=str(path) if path else None, resolved=path is not None))
    return found


def _tree(nodes, origin):
    tree = {}
    for node in nodes:
        folded = node.key.value.casefold()
        if folded in tree:
            continue  # first match wins, as native FindKey
        if node.value is None:
            tree[folded] = dict(key=node.key.value, children=_tree(node.children, origin), origin=origin)
        else:
            tree[folded] = dict(key=node.key.value, value=node.value.value, origin=origin)
    return tree


def _merge_missing(target, base):
    """KeyValues #base merge: base keys are added only where the derived file has none."""
    for folded, item in base.items():
        if folded not in target:
            target[folded] = item
        elif "children" in item and "children" in target[folded]:
            target[folded] = dict(target[folded], children=dict(target[folded]["children"]))
            _merge_missing(target[folded]["children"], item["children"])


def effective_tree(path, folders, seen=()):
    """Merged WeaponData tree of a config and its resolved #base chain, with origins."""
    resolved = Path(path).resolve()
    if resolved in seen:
        raise ValueError("These weapon files are based on each other in a circle, so none can be read: " + str(path))
    text, _ = read_config(resolved)
    weapon = parse_weapon_config(text).weapon
    tree = _tree(weapon.children, str(resolved))
    for base in _bases(text, folders):
        if base["resolved"]:
            _merge_missing(tree, effective_tree(base["path"], folders, (*seen, resolved)))
    return tree


def scalar_sections(tree):
    """Root blocks whose children are all scalars (per-mode sections such as MP_BASE in the data)."""
    return [
        item["key"]
        for item in tree.values()
        if "children" in item and item["children"] and all("value" in c for c in item["children"].values())
    ]


def overlay_sections(tree, names):
    """Overlay the scalars of the selected root sections onto root values (selected section wins)."""
    tree = dict(tree)
    for name in names or []:
        section = tree.get(name.casefold())
        if section is None or "children" not in section:
            raise ValueError("Unknown section: " + name)
        for folded, item in section["children"].items():
            if "value" in item:
                tree[folded] = dict(item, origin=item["origin"] + "#" + section["key"])
    return tree


def _flatten_tree(tree, prefix=(ROOT_BLOCK,)):
    for item in tree.values():
        path = [*prefix, item["key"]]
        if "children" in item:
            yield dict(id="/".join(path), path=path, key=item["key"], block=True, origin=item["origin"])
            yield from _flatten_tree(item["children"], path)
        else:
            yield dict(id="/".join(path), path=path, key=item["key"], value=item["value"], type=value_type(item["value"]), origin=item["origin"])


def effective_paths(source, folders=None):
    """Every file reference a weapon sets after its #base chain, in the shape of the workspace row `paths` (key, value,
    extension) plus origin; `section` names the root block a value sits in, `mod` the mod that sets it. Callers pick
    by extension (model thumbnails, viewmodel, world model and companion models), never by key name."""
    config, folders, _, _ = resolve_source(source, folders)
    found = []
    for row in _flatten_tree(effective_tree(config, folders)):
        if row.get("block"):
            continue
        info = reference_info(str(row["value"]))
        if not info or info["kind"] != "path":
            continue
        item = dict(key=row["key"], value=row["value"], extension=info["extension"], origin=row["origin"])
        inner = row["path"][1:-1]
        if len(inner) >= 2 and inner[0].casefold() == MODS_BLOCK.casefold():
            item["mod"] = inner[1]
        elif inner:
            item["section"] = "/".join(inner)
        found.append(item)
    return found


def _mods(tree):
    mods_block = tree.get(_MODS)
    if not mods_block or "children" not in mods_block:
        return []
    result = []
    for mod in mods_block["children"].values():
        if "children" not in mod:
            continue
        overrides = []
        for folded, item in mod["children"].items():
            if "children" in item:
                overrides.append(dict(key=item["key"], block=True))
                continue
            base = tree.get(folded, {}).get("value")
            row = dict(key=item["key"], raw=item["value"], type=value_type(item["value"]), base=base)
            computed = apply_mod_operator(base, item["value"])
            if computed is not None:
                row["result"] = computed
            overrides.append(row)
        result.append(dict(name=mod["key"], origin=mod["origin"], overrides=overrides))
    return result


def apply_mods(tree, names):
    """Root scalar values after applying mods in order; returns (values, applied rows)."""
    values = {k: dict(key=v["key"], value=v["value"]) for k, v in tree.items() if "value" in v}
    block = tree.get(_MODS, {}).get("children") or {}
    applied = []
    for name in names or []:
        mod = block.get(name.casefold())
        if mod is None or "children" not in mod:
            raise ValueError("Unknown mod: " + name)
        for folded, item in mod["children"].items():
            if "value" not in item:
                continue
            base = values.get(folded, {}).get("value")
            computed = apply_mod_operator(base, item["value"])
            if _MOD_OP.fullmatch(item["value"].strip()) and computed is None:
                continue  # operator on a missing/non-numeric base leaves it unchanged
            new = _number_text(computed) if computed is not None else item["value"]
            values[folded] = dict(key=values.get(folded, item)["key"], value=new)
            applied.append(dict(mod=mod["key"], key=item["key"], raw=item["value"], before=base, after=new))
    return values, applied


def _number_text(value):
    return str(int(value)) if float(value).is_integer() else repr(round(value, 6))


def changed_by(tree):
    result = {}
    for mod in _mods(tree):
        for row in mod["overrides"]:
            if "raw" in row:
                result.setdefault(row["key"].casefold(), []).append(dict(mod=mod["name"], raw=row["raw"]))
    return result


def load_localization(roots, wanted=(), search=False, language=None, progress=lambda *_: None):
    """Language text found in game or mod folders (or single files) by RUT's shared finder; never fails on missing or
    damaged ones. search: open packages not looked into before when a wanted token has no text yet."""
    return language_sources.load(roots, language, wanted, search, progress)


def localize(value, tokens):
    """Text of a #token, None when no source has it; any other value as it is."""
    prefix = LOCALIZATION["token_prefix"]
    if isinstance(value, str) and value.startswith(prefix):
        return tokens.get(value)
    return value


# ---------------------------------------------------------------- engine/index/scripts
def engine_field_names(engine):
    """NUL-terminated identifier strings in an engine binary (read-only)."""
    data = Path(engine).read_bytes()
    return {m.decode("ascii").casefold() for m in re.findall(rb"([A-Za-z_][A-Za-z0-9_]*)\x00", data)}


def load_index(paths):
    """Asset names from ReSearch inventory JSON/CSV, JSON name lists or plain text lists."""
    index = {}

    def add(name, kind, source):
        if not name:
            return
        route = str(name).replace("\\", "/").casefold()
        row = dict(name=str(name), type=kind or "", source=str(source))
        index.setdefault(route, row)
        stem = re.sub(r"\.[a-z0-9]+$", "", route)
        index.setdefault(stem, row)

    for path in paths or []:
        path = Path(path)
        text = path.read_text(encoding="utf-8-sig", errors="replace")
        stripped = text.lstrip()
        if stripped.startswith(("{", "[")):
            data = json.loads(text)
            rows = data.get("assets", []) if isinstance(data, dict) else data
            for row in rows:
                if isinstance(row, dict):
                    add(row.get("asset_name") or row.get("name"), row.get("type"), path)
                else:
                    add(row, "", path)
        elif stripped.casefold().startswith("type,") and "asset_name" in stripped.split("\n", 1)[0]:
            for row in csv.DictReader(io.StringIO(text)):
                add(row.get("asset_name"), row.get("type"), path)
        else:
            for line in text.splitlines():
                add(line.strip(), "", path)
    return index


def script_functions(paths):
    functions = {}
    for path in paths or []:
        path = Path(path)
        files = [path] if path.is_file() else sorted(p for p in path.rglob("*") if p.suffix.casefold() in _SCRIPT_SUFFIXES)
        for file in files:
            text = file.read_text(encoding="utf-8-sig", errors="replace")
            for name in re.findall(SCRIPTS["function_pattern"], text):
                functions.setdefault(name, str(file))
    return functions


# ---------------------------------------------------------------- project resolution
def resolve_source(source, folders=None, scripts=None):
    """CONFIG file or ReArmory project folder -> (config, folders, scripts, project)."""
    source = Path(source).expanduser().resolve()
    project = None
    if source.is_dir():
        manifest = source / PROJECT_FILE
        if not manifest.is_file():
            raise ValueError("Select a weapon configuration or a ReArmory project folder.")
        project = json.loads(manifest.read_text(encoding="utf-8"))
        if project.get("schema") != PROJECT_SCHEMA:
            raise ValueError("Expected " + PROJECT_SCHEMA)
        config = source / project["config"]
        folders = [*(folders or []), *(source / f for f in project.get("folders", []))]
        scripts = [*(scripts or []), *(source / s["path"] for s in project["request"].get("source_scripts", []))]
        return config, folders, scripts, source
    if not source.is_file():
        raise ValueError("Weapon configuration not found: " + str(source))
    return source, list(folders or []) or [source.parent], list(scripts or []), project


# ---------------------------------------------------------------- actions
def load_document(source, folders=None, engine=None, scripts=None, apply=None, localization=None, sections=None, language=None):
    config, folders, scripts, project = resolve_source(source, folders, scripts)
    text, bom = read_config(config)
    entries = flatten(text)
    merged = effective_tree(config, folders)
    tree = overlay_sections(merged, sections)
    effective = list(_flatten_tree(tree))
    modded, applied = apply_mods(tree, apply)
    changes = changed_by(tree)
    names = engine_field_names(engine) if engine else None
    tokens = load_localization(localization)
    for row in effective:
        folded = row["key"].casefold()
        root_scalar = "value" in row and len(row["path"]) == 2
        if root_scalar and folded in changes:
            row["changed_by"] = changes[folded]
        if root_scalar and folded in modded and modded[folded]["value"] != row["value"]:
            row["modded_value"] = modded[folded]["value"]
        if "value" in row and row["value"].startswith(LOCALIZATION["token_prefix"]):
            if (shown := localize(row["value"], tokens)) is not None:
                row["display"] = shown
        if names is not None and "value" in row and _settings_scope(row["path"]):
            row["engine_known"] = folded in names
    for row in modded.values():
        if row["key"].casefold() not in tree:
            effective.append(dict(id=ROOT_BLOCK + "/" + row["key"], path=[ROOT_BLOCK, row["key"]], key=row["key"], value=None, type="empty", modded_value=row["value"], origin="mod"))
    functions = script_functions(scripts)
    references = []
    for row in effective:
        if row.get("value") is None:
            continue
        info = reference_info(row["value"])
        if info:
            if row["value"] in functions:
                info = dict(kind="callback", script=functions[row["value"]])
            references.append(dict(id=row["id"], key=row["key"], value=row["value"], origin=row["origin"], **info))
    facets = {}
    for row in effective:
        for token in key_tokens(row["key"]):
            facets[token] = facets.get(token, 0) + 1
    result = dict(
        schema="resource-rearmory-document-v1",
        status="complete",
        config=str(config),
        project=str(project) if project else None,
        weapon=config.stem,
        bom=bom,
        newline="\r\n" if "\r\n" in text else "\n",
        bases=_bases(text, folders),
        entries=entries,
        effective=effective,
        mods=_mods(tree),
        sections=scalar_sections(merged),
        applied_sections=list(sections or []),
        applied_mods=list(apply or []),
        applied=applied,
        references=references,
        facets=dict(sorted(facets.items(), key=lambda item: (-item[1], item[0]))),
        counts=dict(
            keys=sum(1 for e in entries if "value" in e),
            effective_keys=sum(1 for e in effective if e.get("value") is not None),
            mods=len(_mods(tree)),
            applied=len(apply or []),
        ),
        text=text,
    )
    result["localization"] = dict(language=tokens.language, sources=len(tokens.sources), problems=tokens.problems)
    if (shown := localize(tree.get(_DISPLAY, {}).get("value"), tokens)) is not None:
        result["display_name"] = shown
    if names is not None:
        result["unknown_keys"] = _unknown_keys(entries, names)
    return result


def _settings_scope(path):
    """Root block scalars and <mods block>/<mod>/ overrides are engine weapon settings."""
    folded = [p.casefold() for p in path]
    return (len(path) == 2 and folded[0] == _ROOT) or (len(path) == 4 and folded[0] == _ROOT and folded[1] == _MODS)


def _unknown_keys(entries, names):
    return [e["id"] for e in entries if "value" in e and _settings_scope(e["path"]) and e["key"].casefold() not in names]


def infer_schema(inputs, engine=None):
    files = []
    for item in inputs:
        item = Path(item)
        files.extend(sorted(item.glob(CONFIG_GLOB)) if item.is_dir() else [item])
    names = engine_field_names(engine) if engine else None
    keys = {}
    skipped = []
    for file in files:
        try:
            text, _ = read_config(file)
            entries = flatten(text)
        except (ValueError, OSError) as error:
            skipped.append(dict(file=str(file), error=str(error)))
            continue
        for entry in entries:
            if entry["depth"] == 0:
                continue
            folded = [p.casefold() for p in entry["path"]]
            scope = "mod" if len(folded) >= 4 and folded[1] == _MODS else ("weapon" if entry["depth"] == 1 else "/".join(folded[1:-1]))
            row = keys.setdefault(
                entry["key"].casefold(),
                dict(key=entry["key"], template=key_template(entry["key"]), tokens=key_tokens(entry["key"]), count=0, files=set(), scopes=set(), types={}, values=set()),
            )
            row["count"] += 1
            row["files"].add(file.name)
            row["scopes"].add(scope)
            kind = "block" if entry.get("block") else entry["type"]
            row["types"][kind] = row["types"].get(kind, 0) + 1
            if "value" in entry:
                row["values"].add(entry["value"])
    schema = []
    for row in keys.values():
        numbers = []
        for value in row["values"]:
            if value_type(value) in ("int", "float"):
                numbers.append(float(value))
        base_types = {k for k in row["types"] if k not in ("empty", "mod_op")}
        if base_types == {"int"} and set(numbers) <= {0.0, 1.0}:
            inferred = "bool"
        elif base_types and base_types <= {"int"}:
            inferred = "int"
        elif base_types and base_types <= {"int", "float"}:
            inferred = "float"
        elif len(base_types) == 1:
            inferred = next(iter(base_types))
        elif base_types:
            inferred = max(base_types, key=lambda k: row["types"][k])
        else:
            inferred = next(iter(row["types"]), "empty")
        item = dict(
            key=row["key"],
            template=row["template"],
            tokens=row["tokens"],
            inferred=inferred,
            count=row["count"],
            files=len(row["files"]),
            scopes=sorted(row["scopes"]),
            types=row["types"],
            values=sorted(row["values"]),
        )
        if numbers:
            item.update(min=min(numbers), max=max(numbers))
        if names is not None:
            item["engine_known"] = row["key"].casefold() in names
        schema.append(item)
    schema.sort(key=lambda r: r["key"].casefold())
    return dict(schema="resource-rearmory-schema-v1", status="complete", files=len(files) - len(skipped), skipped=skipped, keys=schema)


def _lookup(value, roots, index):
    route = value.replace("\\", "/")
    hit = next((str(r / route) for r in roots if (r / route).is_file()), None)
    if hit:
        return dict(where=hit)
    found = index.get(route.casefold()) or index.get(re.sub(r"\.[a-z0-9]+$", "", route.casefold()))
    return dict(where=found["source"] + ":" + found["name"], asset_type=found["type"]) if found else None


def reference_class(value):
    """(kind, namespace) of a reference value: what a lookup of it can prove present or absent."""
    info = reference_info(value) or {}
    return info.get("kind", ""), info.get("namespace", "")


def asset_key_templates(values, roots, index):
    """(key template, reference class) pairs that hold assets: more of their distinct values in the given
    (key, value) rows resolve through the roots and index than not. One coincidental name match (an attachment
    point named like an effect) or a namespace the index does not list (UI atlas images, RUI meshes) is no evidence."""
    tally = {}
    for k, v in set(values):
        if v and reference_info(v):
            count = tally.setdefault((key_template(k), reference_class(v)), [0, 0])
            count[0 if _lookup(v, roots, index) else 1] += 1
    return {group for group, (hits, misses) in tally.items() if hits > misses}


def validate(source, folders=None, roots=None, indexes=None, scripts=None, engine=None, corpus=None):
    document = load_document(source, folders, engine, scripts)
    index = load_index(indexes)
    roots = [Path(r) for r in roots or []]
    rows = [(e["key"], e["value"]) for e in document["effective"] if e.get("value")]
    for item in corpus or []:
        item = Path(item)
        for file in sorted(item.glob(CONFIG_GLOB)) if item.is_dir() else [item]:
            try:
                rows += [(e["key"], e["value"]) for e in flatten(read_config(file)[0]) if e.get("value")]
            except ValueError:
                continue
    asset_keys = asset_key_templates(rows, roots, index) if (roots or index) else set()
    results = []
    findings = []
    for ref in document["references"]:
        row = dict(id=ref["id"], key=ref["key"], value=ref["value"], kind=ref["kind"])
        if ref["kind"] == "callback":
            row.update(status="found", where=ref["script"])
        else:
            hit = _lookup(ref["value"], roots, index)
            if hit:
                row.update(status="found", **hit)
            elif ref["kind"] == "path" and roots and not index:
                row["status"] = "missing"  # loose-root validation: the roots are the whole target
            elif (key_template(ref["key"]), reference_class(ref["value"])) in asset_keys:
                row["status"] = "missing"  # this key holds resolvable assets elsewhere
            else:
                row["status"] = "unverified"
        if row["status"] == "missing":
            findings.append(dict(level="error", id=row["id"], message=f"{row['key']} {row['value']} was not found in the game's files"))
        results.append(row)
    summary = {}
    for row in results:
        summary[row["status"]] = summary.get(row["status"], 0) + 1
    problems = [b for b in document["bases"] if not b["resolved"]]
    findings += [dict(level="error", id=CONFIG["base_directive"], message=f"{CONFIG['base_directive']} {b['name']} is not found") for b in problems]
    findings += [dict(level="warning", id=k, message=f"{k.split('/')[-1]} is unknown to the game, which ignores it") for k in document.get("unknown_keys", [])]
    bad_ops = 0
    for mod in document["mods"]:
        if not mod["overrides"]:
            findings.append(dict(level="warning", id=f"{ROOT_BLOCK}/{MODS_BLOCK}/{mod['name']}", message=f"Mod {mod['name']} sets no keys"))
        for row in mod["overrides"]:
            if row.get("type") == "mod_op" and "result" not in row:
                bad_ops += 1
                findings.append(dict(level="warning", id=f"{ROOT_BLOCK}/{MODS_BLOCK}/{mod['name']}/{row['key']}", message=f"Mod {mod['name']} applies {row['raw']} to {row['key']}, but the weapon sets no number there"))
    if Path(source).is_dir():
        game = next((r for r in roots if any(r.glob("*.exe"))), None)
        findings += [dict(level=f["level"], id="tables", message=f["message"]) for f in _tables().project_findings(source, game)]
    found = summary.get("found", 0)
    if found:
        findings.append(dict(level="ok", id="references", message=f"All {found} files and names this weapon uses were found"))
    if document["mods"] and not bad_ops:
        findings.append(dict(level="ok", id="mods", message="All mods can be applied"))
    result = dict(
        schema="resource-rearmory-validation-v1",
        status="complete",
        config=document["config"],
        summary=summary,
        errors=sum(f["level"] == "error" for f in findings),
        warnings=sum(f["level"] == "warning" for f in findings),
        findings=findings,
        missing_bases=[b["name"] for b in problems],
        references=results,
    )
    if "unknown_keys" in document:
        result["unknown_keys"] = document["unknown_keys"]
    result["ok"] = result["errors"] == 0
    return result


# ---------------------------------------------------------------- editing
def _bare(token_quoted, value):
    return not token_quoted and re.fullmatch(r'[^\s{}"]+', value) is not None


def _replace_token(text, token, value):
    replacement = value if _bare(token.quoted, value) else _quoted(value)
    return text[: token.start] + replacement + text[token.end :]


def _line_start(text, position):
    return text.rfind("\n", 0, position) + 1


def _indent_unit(text):
    return "\t" if re.search(r"^\t", text, re.MULTILINE) else "    "


def _insert(text, parent, key, value):
    """Insert a scalar (value str) or empty block (value None) at the end of parent."""
    newline = "\r\n" if "\r\n" in text else "\n"
    close = parent.close
    start = _line_start(text, close)
    own_line = text[start:close].strip() == ""
    if parent.children:
        last = parent.children[-1]
        last_start = _line_start(text, last.key.start)
        indent = text[last_start : last.key.start] if text[last_start : last.key.start].strip() == "" else ""
    else:
        indent = (text[start:close] if own_line else "") + _indent_unit(text)
    separator = "\t" if indent.startswith("\t") else " "
    if value is None:
        body = _quoted(key) + newline + indent + "{" + newline + indent + "}"
    else:
        body = _quoted(key) + separator + _quoted(value)
    if own_line:
        return text[:start] + indent + body + newline + text[start:]
    return text[:close] + " " + body.replace(newline, " ") + " " + text[close:]


def _ensure(text, path, parse=parse_weapon_config, root=ROOT_BLOCK):
    """Create missing blocks along path; return text."""
    path = split_path(path)
    for depth in range(1, len(path) + 1):
        document = parse(text)
        node = find_node(document.nodes, path[:depth])
        if node is None:
            if depth == 1:
                raise ValueError(f"Only the {root} root block exists at top level.")
            parent = find_node(document.nodes, path[: depth - 1])
            key, occurrence = _parse_segment(path[depth - 1])
            if occurrence != 1:
                raise ValueError("Cannot create a numbered duplicate: " + path[depth - 1])
            text = _insert(text, parent, key, None)
        elif node.value is not None:
            raise ValueError("Path crosses a scalar: " + "/".join(path[:depth]))
    return text


def apply_operation(text, op, parse=parse_weapon_config, root=ROOT_BLOCK):
    """One edit. `parse` and `root` let other KeyValues files (weapon_tables.py) use the same byte-exact edits."""
    kind = op.get("op")
    if kind == "routes":
        return rewrite_weapon_config(text, routes=op["routes"])
    path = split_path(op.get("path", ""))
    if not path:
        raise ValueError("Edit operation needs a path.")
    document = parse(text)
    node = find_node(document.nodes, path)
    if kind == "set":
        value = str(op["value"])
        if node is None:
            text = _ensure(text, path[:-1], parse, root)
            parent = find_node(parse(text).nodes, path[:-1])
            key, occurrence = _parse_segment(path[-1])
            if occurrence != 1:
                raise ValueError("Cannot create a numbered duplicate: " + path[-1])
            return _insert(text, parent, key, value)
        if node.value is None:
            raise ValueError("Cannot replace a block with a scalar: " + "/".join(path))
        return _replace_token(text, node.value, value)
    if kind == "block":
        return _ensure(text, path, parse, root)
    if node is None:
        raise ValueError("No such key: " + "/".join(path))
    if kind == "rename":
        return _replace_token(text, node.key, str(op["key"]))
    if kind == "remove":
        if len(path) == 1 and path[0].casefold() == root.casefold():
            raise ValueError(f"The {root} root cannot be removed.")
        start = node.key.start
        line = _line_start(text, start)
        if text[line:start].strip() == "":
            start = line
        _, end = _node_end(text, node)
        eol = text.find("\n", end)
        eol = len(text) if eol < 0 else eol + 1
        if text[end:eol].strip() == "" and start == line:
            end = eol
        return text[:start] + text[end:]
    raise ValueError("Unknown edit operation: " + str(kind))


def edit(source, ops, output=None, in_place=False):
    config, _, _, project = resolve_source(source)
    if project is not None:
        in_place = in_place or output is None
    if not in_place and output is None:
        raise ValueError("Choose --output FILE or --in-place.")
    target = config if in_place else Path(output).resolve()
    assert_safe_target(target)
    if not in_place and target == config:
        raise ValueError("Use --in-place to overwrite the loaded configuration.")
    text, bom = read_config(config)
    original = text
    for op in ops:
        text = apply_operation(text, op)
    parse_weapon_config(text)
    _write_edit(config, project, target, text, bom)
    return dict(
        schema="resource-rearmory-edit-v1",
        status="complete",
        config=str(config),
        output=str(target),
        operations=len(ops),
        changes=diff_texts(original, text)["changes"],
    )


def diff_texts(before, after):
    old = {e["id"]: e for e in flatten(before)}
    new = {e["id"]: e for e in flatten(after)}
    changes = []
    for key in old.keys() | new.keys():
        a, b = old.get(key), new.get(key)
        if a is None:
            changes.append(dict(id=key, change="added", value=b.get("value")))
        elif b is None:
            changes.append(dict(id=key, change="removed", value=a.get("value")))
        elif a.get("value") != b.get("value") or a.get("block") != b.get("block"):
            changes.append(dict(id=key, change="changed", before=a.get("value"), after=b.get("value")))
    changes.sort(key=lambda c: c["id"].casefold())
    return dict(schema="resource-rearmory-diff-v1", status="complete", changes=changes)


def diff(a, b):
    return diff_texts(read_config(resolve_source(a)[0])[0], read_config(resolve_source(b)[0])[0])


# ---------------------------------------------------------------- project: import / request / export
def _namespace(stem):
    name = "".join(part[:1].upper() + part[1:] for part in re.split(r"[^A-Za-z0-9]+", stem) if part)
    return name if re.match(r"[A-Za-z_]", name or "") else "W" + name


def _chain_files(config, folders, seen=None):
    seen = seen if seen is not None else {}
    text, _ = read_config(config)
    for base in _bases(text, folders):
        if base["resolved"] and Path(base["path"]).resolve() not in seen.values():
            seen[base["name"]] = Path(base["path"]).resolve()
            _chain_files(base["path"], folders, seen)
    return seen


def source_profile_of(config):
    """The profile of the game a weapon file comes from: a file inside a game that loads weapons of this format is its own."""
    own = any((folder / PROJECT["game_weapons_folder"]).is_dir() for folder in Path(config).resolve().parents)
    return PROJECT["game_source_profile" if own else "default_source_profile"]


def import_weapon(config, project, folders=None, scripts=None, namespace=None, weapon=None, source_profile=None):
    """Copy a (TF|2) weapon configuration, its #base chain and callback scripts into a new project."""
    config = Path(config).resolve()
    folders = list(folders or []) or [config.parent]
    project = assert_safe_target(project)
    if project.exists() and any(project.iterdir()):
        raise ValueError("The workspace already has files in a folder of this name. Choose another name: " + str(project))
    parse_weapon_config(read_config(config)[0])
    weapon = weapon or config.stem
    namespace = namespace or _namespace(weapon)
    tree = effective_tree(config, folders)
    functions = script_functions(scripts)
    callbacks = sorted({row["value"] for row in _flatten_tree(tree) if "value" in row and row["value"] in functions})
    script_files = sorted({functions[name] for name in callbacks})
    config_folder = project / PROJECT["config_folder"]
    project.mkdir(parents=True, exist_ok=True)
    config_folder.mkdir()
    shutil.copy2(config, project / _config_route(weapon))
    bases = _chain_files(config, folders)
    for name, path in bases.items():
        target = (config_folder / name).resolve()
        if not target.is_relative_to(config_folder.resolve()):
            raise ValueError("#base name escapes the project: " + name)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
    copied = []
    for number, file in enumerate(script_files):
        name = f"{number}_{Path(file).name}"
        (project / PROJECT["scripts_folder"]).mkdir(exist_ok=True)
        shutil.copy2(file, project / PROJECT["scripts_folder"] / name)
        copied.append(dict(path=PROJECT["scripts_folder"] + "/" + name))
    globals_ = []
    for file in script_files:
        text = Path(file).read_text(encoding="utf-8-sig", errors="replace")
        globals_ += [g for g in re.findall(SCRIPTS["global_function_pattern"], text) if g not in callbacks]
    manifest = _manifest(weapon, namespace, source_profile or source_profile_of(config), str(config))
    manifest["request"]["source_scripts"] = copied
    if springs := next((path for folder in folders if (path := Path(folder) / PROJECT["springs"]).is_file()), None):
        # The weapon names its view kick spring; the port compares it with the one of the target game.
        shutil.copy2(springs, project / PROJECT["source_springs"])
        manifest["request"]["source_springs"] = PROJECT["source_springs"]
    _write_manifest(project / PROJECT_FILE, manifest)
    return dict(
        schema="resource-rearmory-import-v1",
        status="complete",
        project=str(project),
        weapon=weapon,
        namespace=namespace,
        bases=sorted(bases),
        callbacks=callbacks,
        scripts=copied,
        init_candidates=sorted(set(globals_)),
    )


_MANAGED = {"schema", "source_config"}


def project_info(project, merge=None):
    project = Path(project).resolve()
    manifest_path = project / PROJECT_FILE
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("schema") != PROJECT_SCHEMA:
        raise ValueError("Expected " + PROJECT_SCHEMA)
    if merge:
        if not isinstance(merge, dict) or _MANAGED & set(merge):
            raise ValueError("Request changes must be an object without schema/source_config.")
        manifest["request"].update(merge)
        _write_manifest(manifest_path, manifest)
    return dict(schema="resource-rearmory-project-info-v1", status="complete", project=str(project), manifest=manifest)


def _tables():
    if __package__:
        from . import weapon_tables
    else:
        import weapon_tables
    return weapon_tables


def export_mod(project, output, emit=None, cancel=None, game=None):
    """Assemble an installable mod through the shared weapon port. Output must be a fresh folder; game: the game it is for."""
    from weapon_port import assemble_weapon

    output = assert_safe_target(output)
    project = Path(project).resolve()
    tables = _tables()
    broken = [f["message"] for f in tables.project_findings(project) if f["level"] == "error"]
    if broken:
        raise ValueError("Fix the weapon tables first: " + "; ".join(broken))
    manifest = project_info(project)["manifest"]
    request = dict(manifest["request"], source_config=manifest["config"])
    if game:
        request["target_game"] = str(Path(game).resolve())
    origin = manifest.get("source_profile")
    if manifest.get("imported_from") and source_profile_of(manifest["imported_from"]) == PROJECT["game_source_profile"]:
        origin = PROJECT["game_source_profile"]  # also a project from before the profile was read from the file's place
    if origin == PROJECT["game_source_profile"]:
        request["source_is_target"] = True
    request_file = project / PROJECT["export_request_file"]
    request_file.write_text(json.dumps(request, indent=2), encoding="utf-8")
    report = assemble_weapon(request_file, output, emit=emit, cancel=cancel)
    text, _ = read_config(project / manifest["config"])
    report["bases_required_in_target"] = [b["name"] for b in _bases(text, [])]
    report["request"] = str(request_file)
    report["weapon_tables"] = tables.finish_export(project, output, report["mod_id"])
    return report


# ---------------------------------------------------------------- derived stats
import ast  # noqa: E402

_BINARY = {ast.Add: lambda a, b: a + b, ast.Sub: lambda a, b: a - b, ast.Mult: lambda a, b: a * b, ast.Div: lambda a, b: a / b if b else None}
_CALLS = {"min": min, "max": max}


def evaluate(expression, values, defaults=None):
    """Arithmetic over weapon keys (+ - * /, min, max). Returns (value or None, missing keys)."""
    missing = []

    def number(name):
        raw = values.get(name.casefold())
        if raw is None:
            raw = (defaults or {}).get(name)
        try:
            return float(raw)
        except (TypeError, ValueError):
            missing.append(name)
            return None

    def visit(node):
        if isinstance(node, ast.Expression):
            return visit(node.body)
        if isinstance(node, ast.Constant) and isinstance(node.value, (int, float)):
            return float(node.value)
        if isinstance(node, ast.Name):
            return number(node.id)
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub):
            value = visit(node.operand)
            return None if value is None else -value
        if isinstance(node, ast.BinOp) and type(node.op) in _BINARY:
            a, b = visit(node.left), visit(node.right)
            return None if a is None or b is None else _BINARY[type(node.op)](a, b)
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id in _CALLS and not node.keywords:
            args = [visit(a) for a in node.args]
            return None if any(a is None for a in args) else _CALLS[node.func.id](args)
        raise ValueError("A stat formula in stat_profiles.json cannot be read: " + expression)

    return visit(ast.parse(expression, mode="eval")), missing


def load_profile(path=None):
    path = Path(path) if path else Path(__file__).with_name("stat_profiles.json")
    profile = json.loads(path.read_text(encoding="utf-8"))
    if profile.get("schema") != "resource-rearmory-stats-v1":
        raise ValueError("Expected resource-rearmory-stats-v1")
    return profile


def _corpus_values(corpus):
    for item in corpus or []:
        item = Path(item)
        for file in sorted(item.glob(CONFIG_GLOB)) if item.is_dir() else [item]:
            try:
                weapon = parse_weapon_config(read_config(file)[0]).weapon
            except ValueError:
                continue
            yield {k: v["value"] for k, v in _tree(weapon.children, str(file)).items() if "value" in v}


def _range(values, quantiles):
    values = sorted(values)
    return tuple(values[round(q * (len(values) - 1))] for q in quantiles)


def _peers(samples, values, keys):
    """The weapons of the same kind: those sharing the value of the first of keys that this weapon sets."""
    key = next((k.casefold() for k in keys if values.get(k.casefold())), None)
    return [s for s in samples if s.get(key) == values[key]] if key else samples


def _observed(read, peers, samples):
    """What the weapons of the same kind have, else what all weapons have."""
    for group in (peers, samples):
        found = [v for v in map(read, group) if v is not None]
        if len(set(found)) > 1:
            return found
    return found


def _edit_rows(profile, base, modded, peers, samples, field):
    """The fields of the Edit weapon panel with their value, range and choices read from the weapons."""
    defaults = profile.get("defaults", {})
    quantiles = profile.get("range_quantiles", [0, 1])
    rows = []
    for item in profile.get("edit", []):
        folded = item["key"].casefold()
        row = dict({k: v for k, v in item.items() if k != "choices"}, **field(item["key"]))
        if item["control"] == "slider":
            seen = _observed(lambda s: evaluate(item["key"], s, defaults)[0], peers, samples)
            if seen:
                low, high = _range(seen, quantiles)
                row["range"] = dict(min=low, max=high, samples=len(seen))
        elif item["control"] == "choice":
            choices = [dict(c) for c in item.get("choices", [])]
            known = {str(c["set"].get(item["key"])) for c in choices}
            used = {s[folded] for s in [*samples, base] if s.get(folded)}
            choices += [dict(label=v, set={item["key"]: v}) for v in sorted(used - known)]
            for choice in choices:
                wanted = {k: str(v) for k, v in choice["set"].items()}
                has = {k: str(base.get(k.casefold(), defaults.get(k, ""))) for k in wanted}
                choice["set"] = {k: v for k, v in wanted.items() if has[k] != v}
                choice["selected"] = not choice["set"]
            row["choices"] = choices
        rows.append(row)
    return rows


def _mod_effect(tree, name, profile, base):
    """What 1 mod alone changes: the first stat of the profile it changes, else how many settings it sets."""
    values = {k: v["value"] for k, v in apply_mods(tree, [name])[0].items()}
    defaults = profile.get("defaults", {})
    for stat in profile.get("stats", []):
        value = evaluate(stat["expr"], values, defaults)[0]
        if value is not None and value != evaluate(stat["expr"], base, defaults)[0]:
            return dict(stat=stat["id"], value=value)
    return dict(settings=sum(1 for k in values.keys() | base.keys() if values.get(k) != base.get(k)))


def stats(source, folders=None, apply=None, profile=None, corpus=None, localization=None, sections=None, language=None):
    config, folders, _, _ = resolve_source(source, folders)
    tree = overlay_sections(effective_tree(config, folders), sections)
    profile = load_profile(profile)
    defaults = profile.get("defaults", {})
    base = {k: v["value"] for k, v in tree.items() if "value" in v}
    modded = {k: v["value"] for k, v in apply_mods(tree, apply)[0].items()}
    samples = list(_corpus_values(corpus))
    peers = _peers(samples, modded, profile.get("peer_keys", []))
    quantiles = profile.get("range_quantiles", [0, 1])
    tokens = load_localization(localization)
    rows = []
    for stat in profile.get("stats", []):
        value, missing = evaluate(stat["expr"], modded, defaults)
        base_value, _ = evaluate(stat["expr"], base, defaults)
        row = dict(stat, value=value, base_value=base_value, missing=missing)
        if value is not None and base_value is not None:
            row["delta"] = value - base_value
        observed = _observed(lambda s: evaluate(stat["expr"], s, defaults)[0], peers, samples)
        if observed:
            low, high = _range(observed, quantiles)
            row["range"] = dict(min=low, max=high, samples=len(observed))
            if value is not None and high > low:
                row["fraction"] = max(0.0, min(1.0, (value - low) / (high - low)))
        rows.append(row)
    curves = []
    for curve in profile.get("curves", []):
        points, base_points = [], []
        for distance, amount in curve["points"]:
            for values, out in ((modded, points), (base, base_points)):
                d, _ = evaluate(distance, values, defaults)
                a, _ = evaluate(amount, values, defaults)
                if d is not None and a is not None:
                    out.append(dict(distance=d, value=a))
        curves.append(dict(id=curve["id"], label=curve["label"], unit=curve.get("unit", ""), points=points, base_points=base_points))
    def field(key):
        folded = key.casefold()
        item = dict(key=tree.get(folded, {}).get("key", key), value=base.get(folded), present=folded in base or folded in modded)
        if modded.get(folded) != base.get(folded):
            item["modded_value"] = modded.get(folded)
        if isinstance(item["value"], str) and item["value"].startswith(LOCALIZATION["token_prefix"]):
            if (shown := localize(item["value"], tokens)) is not None:
                item["display"] = shown
        return item

    sections = []
    for section in profile.get("sections", []):
        # A section lists keys, or labelled rows of keys (with optional per-field tags).
        lines = section.get("rows") or [dict(label=key, keys=[key]) for key in section.get("keys", [])]
        out_lines, items = [], []
        for line in lines:
            tags = line.get("tags") or []
            fields = []
            for index, key in enumerate(line["keys"]):
                item = field(key)
                if index < len(tags):
                    item["tag"] = tags[index]
                fields.append(item)
                if item["present"]:
                    items.append({k: v for k, v in item.items() if k not in ("present", "tag")})
            out_lines.append(dict(label=line.get("label", ""), fields=fields))
        sections.append(dict(label=section["label"], references=bool(section.get("references")), rows=items, lines=out_lines))
    mod_names = [mod["key"] for mod in ((tree.get(_MODS) or {}).get("children") or {}).values() if "children" in mod]
    labels = profile.get("mod_labels", {})
    mods = []
    for name in mod_names:
        label = next((label for pattern, label in labels.items() if fnmatch.fnmatchcase(name.casefold(), pattern.casefold())), None)
        spaced = name.replace("_", " ").strip()
        mods.append(dict(name=name, label=label or spaced[:1].upper() + spaced[1:], effect=_mod_effect(tree, name, profile, base)))
    edit_rows = _edit_rows(profile, base, modded, peers, samples, field)
    return dict(schema="resource-rearmory-stats-result-v1", status="complete", config=str(config), applied_mods=list(apply or []), stats=rows, curves=curves, sections=sections, mods=mods, edit=edit_rows, changed=is_changed(source), reload=_tables().weapon_reload())


# ---------------------------------------------------------------- raw text, new, duplicate, workspace
def write_text(source, text, output=None, in_place=False):
    config, _, _, project = resolve_source(source)
    in_place = in_place or (project is not None and output is None)
    if not in_place and output is None:
        raise ValueError("Choose --output FILE or --in-place.")
    target = config if in_place else Path(output).resolve()
    assert_safe_target(target)
    parse_weapon_config(text)
    before, bom = read_config(config)
    _write_edit(config, project, target, text, bom)
    return dict(schema="resource-rearmory-edit-v1", status="complete", config=str(config), output=str(target), changes=diff_texts(before, text)["changes"])


def _manifest(weapon, namespace, source_profile, imported_from=None):
    return dict(
        schema=PROJECT_SCHEMA,
        weapon=weapon,
        source_profile=source_profile,
        imported_from=imported_from,
        config=_config_route(weapon),
        folders=[PROJECT["config_folder"]],
        request=dict(
            schema="resource-weapon-port-v1",
            namespace=namespace,
            weapon=weapon,
            source_scripts=[],
            init_functions={scope: [] for scope in PROJECT["init_scopes"]},
            asset_routes={},
            asset_packages=[],
        ),
    )


def _fresh_project(project):
    project = assert_safe_target(project)
    if project.exists() and any(project.iterdir()):
        raise ValueError("The workspace already has files in a folder of this name. Choose another name: " + str(project))
    return project


def new_project(project, weapon, namespace=None):
    if not re.fullmatch(_WEAPON_NAME, weapon):
        raise ValueError("A weapon name takes letters, digits and underscores only.")
    project = _fresh_project(project)
    (project / PROJECT["config_folder"]).mkdir(parents=True)
    write_config(project / _config_route(weapon), ROOT_BLOCK + "\n{\n}\n", False)
    manifest = _manifest(weapon, namespace or _namespace(weapon), PROJECT["new_source_profile"])
    _write_manifest(project / PROJECT_FILE, manifest)
    return dict(schema="resource-rearmory-project-info-v1", status="complete", project=str(project), manifest=manifest)


def duplicate_project(project, to, weapon, namespace=None):
    if not re.fullmatch(_WEAPON_NAME, weapon):
        raise ValueError("A weapon name takes letters, digits and underscores only.")
    source = Path(project).resolve()
    manifest = project_info(source)["manifest"]
    target = _fresh_project(to)
    if target.exists():
        target.rmdir()
    shutil.copytree(source, target, ignore=shutil.ignore_patterns(PROJECT["export_request_file"], PROJECT["original_file"]))
    old = target / manifest["config"]
    new = target / _config_route(weapon)
    old.rename(new)
    manifest.update(weapon=weapon, config=_config_route(weapon), duplicated_from=str(source))
    manifest["request"].update(weapon=weapon, namespace=namespace or _namespace(weapon))
    manifest["request"].pop("mod_id", None)
    _write_manifest(target / PROJECT_FILE, manifest)
    return dict(schema="resource-rearmory-project-info-v1", status="complete", project=str(target), manifest=manifest)


# ---------------------------------------------------------------- discovery
DISCOVERY = FORMAT["discovery"]
_VPK_MAGIC = bytes.fromhex(DISCOVERY["vpk_directory_magic"])
PACKAGES = FORMAT["packages"]


def _weapon_row(text):
    """Summary of one weapon configuration text; raises ValueError when the text is not one."""
    weapon = parse_weapon_config(text).weapon
    tree = _tree(weapon.children, "")
    printname = tree.get(_DISPLAY, {}).get("value")
    entries = [e for e in flatten(text) if "value" in e]
    # Every file reference the weapon sets (models, sounds, materials): callers pick by extension.
    paths = []
    for e in entries:
        info = reference_info(str(e["value"]))
        if info and info["kind"] == "path":
            paths.append(dict(key=e["key"], value=e["value"], extension=info["extension"]))
    return dict(
        printname=printname,
        keys=len(entries),
        mods=len((tree.get(_MODS) or {}).get("children") or {}),
        paths=paths,
    )


def _sniff(path):
    """'vpk' for a VPK directory file, 'text' for a file without NUL bytes in its head, else None."""
    try:
        with open(path, "rb") as handle:
            head = handle.read(DISCOVERY["binary_sniff_bytes"])
    except OSError:
        return None
    if head.startswith(_VPK_MAGIC):
        return "vpk"
    return "text" if head and b"\0" not in head else None


def _opens_weapon(path):
    """True when the first statement after comments and # directives opens the root block. Reads only as far as needed."""
    data, size = b"", DISCOVERY["binary_sniff_bytes"]
    try:
        with open(path, "rb") as handle:
            while True:
                chunk = handle.read(size)
                data, size = data + chunk, size * 2
                tokens, lead = [], 0
                try:
                    for token in _tokens(data.removeprefix(_BOM).decode(CONFIG["encoding"], "surrogateescape")):
                        tokens.append(token)
                        if len(tokens) == lead + 1 and token.value.startswith("#"):
                            lead += 2  # directive and its argument
                        elif len(tokens) == lead + 2:
                            key, brace = tokens[lead:]
                            return key.value.casefold() == _ROOT and brace.value == "{" and not brace.quoted
                except ValueError:
                    pass  # a comment or string continues past what has been read
                if not chunk:
                    return False
    except OSError:
        return False


def _weapon_text(path):
    """Configuration text when the file's content is a weapon configuration, else None."""
    if not _opens_weapon(path):
        return None
    try:
        text, _ = read_config(path)
        parse_weapon_config(text)
    except (OSError, ValueError):
        return None
    return text


def _mod_of(path, root):
    """Name of the mod folder (any mod marker) holding path below root, else None."""
    for folder in Path(path).parents:
        if folder == root.parent or len(folder.parts) < len(root.parts):
            break
        if any((folder / marker).is_file() for marker in DISCOVERY["mod_markers"]):
            return folder.name
    return None


def _weapon_entry(folder, suffix):
    """True for the package folders and suffix the engine opens weapon files by."""
    return suffix.casefold() == CONFIG["suffix"].casefold() and folder.casefold() in {f.casefold() for f in PACKAGES["weapon_folders"]}


def _package_folder(package, cache):
    """Cache folder of one package state (path, size, modification time) and the entry rule in use."""
    import hashlib

    stat = package.stat()
    key = "%s|%d|%d|%s|%s" % (package.resolve(), stat.st_size, stat.st_mtime_ns, ",".join(PACKAGES["weapon_folders"]), CONFIG["suffix"])
    return cache / hashlib.sha1(key.encode("utf-8", "surrogateescape")).hexdigest()


def _packages_weapons(packages, cache, progress):
    """{package: ({entry: digest of its bytes}, error)}: weapon configurations inside directory VPKs. The directory
    trees name the entries; only those are read. The result is remembered per package state."""
    import hashlib

    out, pending, unique = {}, [], {}
    for done, package in enumerate(packages, 1):
        try:
            index = _package_folder(package, cache) / DISCOVERY["cache_marker"]
            known = _read_json(index, None)
            if known is not None:
                out[package] = (known, None)
                continue
            entries, embedded = package_entries(package, _weapon_entry)
            package_chunks(package, entries, embedded)
            for entry in entries:
                digest = hashlib.sha1(repr((entry["crc"], entry["preload"], [c[2:] for c in entry["chunks"]])).encode("ascii"))
                for data in entry["stored"]:
                    digest.update(data)
                entry["key"] = digest.hexdigest()
                unique.setdefault(entry["key"], entry)
            pending.append((package, index, entries))
        except (OSError, ValueError) as error:
            out[package] = ({}, str(error))
        progress("Reading packages", done, len(packages))
    decoded, failure = decode_entries(unique, cache)
    for package, index, entries in pending:
        found, error = {}, None
        try:
            for entry in entries:
                data = decoded.get(entry["key"])
                if data is None:
                    error = failure or "Could not read " + entry["name"]
                    continue
                target = (index.parent / entry["name"]).resolve()
                if not target.is_relative_to(index.parent.resolve()):
                    raise ValueError("Unsafe VPK entry name: " + entry["name"])
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                if _sniff(target) == "text" and _weapon_text(target) is not None:
                    found[entry["name"]] = hashlib.sha1(data).hexdigest()
                else:
                    target.unlink()
            if error is None:
                index.parent.mkdir(parents=True, exist_ok=True)
                _write_json(index, found)
        except (OSError, ValueError) as problem:
            error = str(problem)
        out[package] = (found, error)
    return out


def _walk(root, skip):
    """(path, size, modification time) of every file below root; links are not followed, unreadable folders are skipped."""
    pending = [str(root)]
    while pending:
        try:
            with os.scandir(pending.pop()) as entries:
                for entry in entries:
                    try:
                        if entry.is_dir(follow_symlinks=False) and not entry.is_junction():
                            if os.path.normcase(entry.path) not in skip:
                                pending.append(entry.path)
                        elif entry.is_file():
                            stat = entry.stat()
                            yield entry.path, stat.st_size, stat.st_mtime_ns
                    except OSError:
                        continue
        except OSError:
            continue


def _code_key(*parts):
    """Digest of the code and settings a cached result depends on: functions by source, modules by file bytes."""
    import hashlib
    import inspect

    digest = hashlib.sha1()
    for part in parts:
        if callable(part):
            digest.update(inspect.getsource(part).encode("utf-8"))
        elif isinstance(part, Path):
            digest.update(part.read_bytes())
        else:
            digest.update(json.dumps(part, sort_keys=True).encode("utf-8"))
    return digest.hexdigest()


def _scan_cache(cache):
    """File of remembered scan verdicts; its name changes only with the detection code and its settings, so edits
    elsewhere in this module keep the verdicts of every file already checked."""
    parser = Path(sys.modules[_tokens.__module__].__file__)
    key = _code_key(_sniff, _opens_weapon, _weapon_text, read_config, parser, [CONFIG, ROOT_BLOCK, DISCOVERY])
    return cache / ("scan-%s.json" % key)


def _summary_cache(cache):
    """File of remembered weapon summaries (see _summary); its name changes with this module, the parser and the format."""
    return cache / ("rows-%s.json" % _code_key(Path(__file__), Path(sys.modules[_tokens.__module__].__file__), FORMAT))


def _read_json(path, default):
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return default


def _write_json(path, value):
    """Atomic write (temporary file, then replace); a reader always sees a whole file. Returns False when the file is held."""
    if not path:
        return False
    path = Path(path)
    partial = path.with_name("%s.%d.tmp" % (path.name, os.getpid()))
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        partial.write_text(json.dumps(value), encoding="utf-8")
        rut_scratch.replace(partial, path, patience=2)
        return True
    except OSError:
        try:
            partial.unlink()
        except OSError:
            pass
        return False


def _drop_stale(current):
    """Remove the files of the same cache kind (name prefix before the key) written by other code versions."""
    prefix = current.name.split("-", 1)[0] + "-"
    for old in current.parent.glob(prefix + "*.json"):
        if old != current:
            try:
                old.unlink()
            except OSError:
                pass


class _Progress:
    """Current phase and count of a scan, written to a small JSON file the caller polls. Updates closer together than
    discovery.progress_interval_seconds are skipped unless forced."""

    def __init__(self, path):
        self.path, self.last = path, None

    def __call__(self, phase, done=0, total=0, force=False):
        import time

        now = time.monotonic()
        if not self.path or (not force and self.last is not None and now - self.last < DISCOVERY["progress_interval_seconds"]):
            return
        if _write_json(self.path, dict(phase=phase, done=done, total=total)):
            self.last = now


def _quiet(*_args, **_kwargs):
    pass


def discover(roots, cache=None, skip=(), progress=_quiet):
    """Every weapon configuration under roots: loose files of any extension in any subfolder (detected by content),
    files in mod folders, and the weapon scripts of every directory VPK found there (one row per distinct entry, with
    the packages that hold it). Read only; package entries are copied into cache.
    Files whose size and modification time match a remembered verdict are not opened again."""
    from universal_resources import file_threads

    cache = Path(cache) if cache else TOOL / DISCOVERY["cache_folder"]
    skip = {os.path.normcase(Path(p).resolve()) for p in (*skip, cache)}
    files = []
    for root in roots:
        root = Path(root).expanduser().resolve()
        if root.is_file():
            stat = root.stat()
            files.append((root, root.parent, stat.st_size, stat.st_mtime_ns))
            continue
        for path, size, mtime in _walk(root, skip):
            files.append((path, root, size, mtime))
            progress("Listing files", len(files))
        skip.add(os.path.normcase(root))  # A later folder around this one does not list its files again.
    progress("Listing files", len(files), len(files), force=True)
    verdicts = _scan_cache(cache)
    known = _read_json(verdicts, {})
    kinds, pending = [], []
    for index, (path, _root, size, mtime) in enumerate(files):
        old = known.get(str(path))
        if old and old[:2] == [size, mtime]:
            kinds.append(old[2])
        else:
            kinds.append(None)
            pending.append(index)

    def check(index):
        file = files[index][0]
        kind = _sniff(file)
        return "weapon" if kind == "text" and _weapon_text(file) is not None else kind

    if pending:
        with file_threads() as pool:
            for done, (index, kind) in enumerate(zip(pending, pool.map(check, pending)), 1):
                kinds[index] = kind
                progress("Checking files", done, len(pending))
        known.update({str(files[i][0]): [files[i][2], files[i][3], kinds[i]] for i in pending})
        if _write_json(verdicts, known):
            _drop_stale(verdicts)
    loose, packages, seen = [], [], set()
    for (path, root, _size, _mtime), kind in zip(files, kinds):
        if kind == "vpk":
            packages.append((Path(path), root))
        elif kind == "weapon":
            file = Path(path).resolve()
            if file in seen:
                continue
            seen.add(file)
            mod = _mod_of(file, root)
            loose.append(dict(file=file, root=root, origin="mod" if mod else "loose", origin_name=mod or root.name))
    errors, found, listed = [], [], {}
    if packages:
        cache.mkdir(parents=True, exist_ok=True)
        progress("Reading packages", 0, len(packages), force=True)
        contents = _packages_weapons([p for p, _ in packages], cache, progress)
        for package, root in packages:
            entries, error = contents[package]
            if error:
                errors.append(dict(package=str(package), error=error))
            for entry, digest in entries.items():
                same = listed.get((entry.casefold(), digest))
                if same:
                    same["packages"].append(package)
                    continue
                row = dict(file=_package_folder(package, cache) / entry, root=root, entry=entry, packages=[package], origin="vpk", origin_name=package.name, mod=_mod_of(package, root))
                listed[(entry.casefold(), digest)] = row
                found.append(row)
    return loose, found, errors


def _summary(path):
    """Localization-free summary of one weapon file (see _weapon_row) plus the digest of its text, or None when the
    file is no longer a readable weapon configuration."""
    import hashlib

    try:
        text, _ = read_config(path)
        row = _weapon_row(text)
    except (OSError, ValueError):
        return None
    row.pop("display_name", None)
    row["sha1"] = hashlib.sha1(text.encode("utf-8", "surrogateescape")).hexdigest()
    try:
        config, folders, _, _ = resolve_source(path)
        row["effective_paths"] = effective_paths(config, folders)
        # the #base files and the folders they are looked up in: a change to any of them recomputes the summary
        row["depends"] = [_stamp(p) for p in (*_base_chain(config, folders), *folders)]
    except (OSError, ValueError):
        row.pop("effective_paths", None)
    return row


def _stamp(path):
    stat = Path(path).stat()
    return [str(path), stat.st_size, stat.st_mtime_ns]


def _base_chain(path, folders, seen=()):
    """Resolved files of a config's #base chain (see effective_tree), the config itself excluded."""
    resolved = Path(path).resolve()
    if resolved in seen:
        return []
    text, _ = read_config(resolved)
    chain = []
    for base in _bases(text, folders):
        if base["resolved"]:
            chain += [Path(base["path"]).resolve(), *_base_chain(base["path"], folders, (*seen, resolved))]
    return list(dict.fromkeys(chain))


def _current(summary):
    """True when every file a cached summary depends on is unchanged."""
    try:
        return all(_stamp(p) == [p, size, mtime] for p, size, mtime in (summary or {}).get("depends", []))
    except OSError:
        return False


def _summaries(paths, cache, progress=_quiet):
    """_summary of every path, remembered by path, size and modification time."""
    store = _summary_cache(cache)
    known = _read_json(store, {})
    out, stamps, missing = {}, {}, []
    for path in dict.fromkeys(paths):
        try:
            stat = path.stat()
        except OSError:
            continue
        stamps[path] = [stat.st_size, stat.st_mtime_ns]
        old = known.get(str(path))
        if old and old[:2] == stamps[path] and _current(old[2]):
            out[path] = old[2]
        else:
            missing.append(path)
    if missing:
        for done, path in enumerate(missing, 1):
            out[path] = _summary(path)
            progress("Reading weapons", done, len(missing))
        known.update({str(p): [*stamps[p], out[p]] for p in missing})
        if _write_json(store, known):
            _drop_stale(store)
    return out


def _row_fields(summary):
    """Weapon row fields of a summary."""
    return {k: v for k, v in summary.items() if k not in ("sha1", "depends")}


def _name_rows(rows, roots, language, progress, search):
    """Sets the display name of each weapon from the language text of the folder it was found in, then of the other
    folders. A name no source has stays unset. Returns the language texts used."""
    prefix = LOCALIZATION["token_prefix"]
    wanted = {}
    for row in rows:
        name = row.get("printname")
        if isinstance(name, str) and name.startswith(prefix):
            wanted.setdefault(row.get("root") or roots[0], []).append(name)
        elif name:
            row["display_name"] = name
    texts = {root: load_localization([root], names, search, language, progress) for root, names in wanted.items()}
    left = [n for root, names in wanted.items() for n in names if texts[root].get(n) is None]
    if left:
        for root in roots:
            if root not in texts:
                texts[root] = load_localization([root], left, search, language, progress)
    for row in rows:
        name = row.get("printname")
        if isinstance(name, str) and name.startswith(prefix):
            order = [texts[row.get("root") or roots[0]], *texts.values()]
            row["display_name"] = next((t for text in order if (t := text.get(name)) is not None), None)
    return texts


def installed_sources():
    """The folders chosen for the source games in the settings of RUT, then the installs of the Steam apps named in
    discovery.steam_apps, through RUT's shared Steam library lookup."""
    folder = str(Path(__file__).resolve().parents[3] / 'modules/ReAudition/audio_authoring')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    from reaudition_tf2 import steam_install
    import source_folders

    return [*source_folders.saved_all(), *(p for p in (steam_install(str(app)) for app in DISCOVERY.get("steam_apps", [])) if p)]


def workspace(folder, localization=None, sources=None, cache=None, installed=True, exclude=None, progress=None, snapshot=None, language=None):
    """ReArmory projects in folder, plus every existing weapon configuration found in folder and the source folders
    (see discover). Found weapons open read only; packaged copies with the same entry and content list once.
    progress: file kept up to date with the current phase and count. snapshot: file rewritten with the rows found so
    far after each phase (status "partial"), then with the whole result, so a caller can show content while it runs."""
    report = _Progress(progress)
    cache = Path(cache) if cache else TOOL / DISCOVERY["cache_folder"]
    rows, projects, errors, texts = [], [], [], {}
    found = [Path(p).expanduser().resolve() for p in (installed_sources() if installed else [])]
    dropped = {Path(p).expanduser().resolve() for p in exclude or []}
    roots = [Path(folder), *(Path(s) for s in sources or []), *found]
    roots = [r for r in dict.fromkeys(r.expanduser().resolve() for r in roots) if r not in dropped]
    searched = [dict(path=str(r), found=r in found and r not in {Path(s).expanduser().resolve() for s in sources or []}, exists=r.exists()) for r in roots]

    def result(status):
        counts = {}
        for r in rows:
            counts[r.get("origin", "project")] = counts.get(r.get("origin", "project"), 0) + 1
        return dict(schema="resource-rearmory-workspace-v1", status=status, folder=str(Path(folder).resolve()), weapons=rows, counts=counts, package_errors=errors, roots=searched, localization=dict(language=language or language_sources.DEFAULT_LANGUAGE, sources=sum(len(t.sources) for t in texts.values()), problems=list(dict.fromkeys(p for t in texts.values() for p in t.problems))))

    report("Reading projects", force=True)
    for manifest_path in sorted(Path(folder).glob("*/" + PROJECT_FILE)):
        project = manifest_path.parent
        projects.append(project)
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
            text, _ = read_config(project / manifest["config"])
            row = _weapon_row(text)
        except (ValueError, OSError, KeyError) as error:
            rows.append(dict(project=str(project), error=str(error)))
            continue
        rows.append(dict(project=str(project), weapon=manifest.get("weapon"), source_profile=manifest.get("source_profile"), origin="project", **row))
    _write_json(snapshot, result("partial"))
    # Several pages and command lines ask at the same time: 1 reads the files, the next takes what it kept in the cache.
    cache.mkdir(parents=True, exist_ok=True)
    lock = cache / ".scan.lock"
    if lock.exists():
        report("Waiting for another search", force=True)
    with file_lock(lock):
        loose, packaged, package_errors = discover([r for r in roots if r.exists()], cache, skip=projects, progress=report)
        summaries = _summaries([w["file"] for w in loose] + [w["file"] for w in packaged], cache, report)
    errors += package_errors
    read_only = {}
    for w in loose:
        summary = summaries.get(w["file"])
        if summary is None:
            continue
        holder = w["file"].parent  # the guard looks at folders only, and hundreds of weapons share 1
        if holder not in read_only:
            try:
                assert_safe_target(holder)
                read_only[holder] = False
            except ValueError:
                read_only[holder] = True
        rows.append(dict(project=str(w["file"]), weapon=w["file"].stem, origin=w["origin"], origin_name=w["origin_name"], root=str(w["root"]), read_only=read_only[holder], **_row_fields(summary)))
    _write_json(snapshot, result("partial"))
    listed = {}
    for w in packaged:
        summary = summaries.get(w["file"])
        if summary is None:
            continue
        same = (w["entry"].casefold(), summary["sha1"])
        if same in listed:
            listed[same]["packages"] += map(str, w["packages"])
            continue
        row = dict(project=str(w["file"]), weapon=Path(w["entry"]).stem, origin="vpk", origin_name=w["origin_name"], entry=w["entry"], root=str(w["root"]), packages=[str(p) for p in w["packages"]], read_only=True, **_row_fields(summary))
        if w["mod"]:
            row["mod"] = w["mod"]
        listed[same] = row
        rows.append(row)
    _write_json(snapshot, result("partial"))
    # Names last and quick sources first: opening every package of an install for the first time can take a while.
    text_roots = [str(p) for p in [*(Path(p).expanduser().resolve() for p in localization or []), *roots]]
    with language_sources.one_look():
        for search in (False, True):
            texts = _name_rows(rows, list(dict.fromkeys(text_roots)), language, report, search)
            _write_json(snapshot, result("partial"))
            if all(r.get("display_name") for r in rows if r.get("printname")):
                break
    out = result("complete")
    _write_json(snapshot, out)
    report("Done", len(rows), len(rows), force=True)
    return out
