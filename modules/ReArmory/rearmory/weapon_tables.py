"""ReArmory weapon tables: the files the engine reads beside the weapon files.

Blast and recoil patterns, damage definitions and flags, impact tables, status effects, ammo pools, cooldown types and
ammo pickup rules. What each table is, its engine limits and who refers to it is data (weapon_tables.json). A table is
read from the ReArmory project when it has its own copy there, else from the game. Every edit goes to the project copy;
export puts the copies in the mod as file overrides. Game files are only read.

Also here, because they need the same tables: the reload commands for a running game.
"""

from __future__ import annotations

from collections import Counter
import json
from pathlib import Path
import re
import sys

if __package__ in (None, ""):
    import rearmory  # type: ignore
else:
    from . import rearmory

from weapon_config import _tokens, parse_keyvalues  # noqa: E402  (rearmory put the folder on the path)

DATA = json.loads(Path(__file__).with_name("weapon_tables.json").read_text(encoding="utf-8"))
TABLES = {table["id"]: table for table in DATA["tables"]}
_COMMENT = re.compile(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', re.S)


def _table(table_id):
    if table_id not in TABLES:
        raise ValueError("Unknown weapon table " + str(table_id) + ". Tables: " + ", ".join(TABLES))
    return TABLES[table_id]


def _parse(text):
    return parse_keyvalues(text)


# ---------------------------------------------------------------- files
def _game_path(game, relative):
    """The game's file for a game path, or None. Roots are searched in order."""
    for root in DATA["roots"] if game else ():
        path = Path(game) / root / relative
        if path.exists():
            return path
    return None


def _project(source):
    """The ReArmory project folder of a source, or None when it is a single weapon file."""
    return rearmory.resolve_source(source)[3] if source else None


def _relatives(table, record=None):
    if table.get("per_file"):
        if not record or not re.fullmatch(r"[^\\/:*?\"<>|]+", record) or record.strip(". ") != record:
            raise ValueError("Name the " + table["one"] + ": letters, digits and underscores.")
        return [table["folder"] + "/" + record + rearmory.CONFIG["suffix"]]
    return table["files"]


def locate(table, project, game, record=None):
    """(path, origin, game relative path) of a table file: the project copy first, then the game in engine order."""
    relatives = _relatives(table, record)
    for relative in relatives if project else ():
        path = Path(project) / DATA["project_folder"] / relative
        if path.is_file():
            return path, "project", relative
    for relative in relatives:
        path = _game_path(game, relative)
        if path and path.is_file():
            return path, "game", relative
    return None, "missing", relatives[0]


def _file_records(table, project, game):
    """Record name -> (path, origin) of a table that keeps one file per record."""
    out = {}
    folders = [(_game_path(game, table["folder"]), "game")]
    if project:
        folders.append((Path(project) / DATA["project_folder"] / table["folder"], "project"))
    for folder, origin in folders:
        if folder and folder.is_dir():
            for path in sorted(folder.glob(rearmory.CONFIG_GLOB)):
                out.pop(path.stem.casefold(), None)
                out[path.stem.casefold()] = (path.stem, path, origin)
    return {name: (path, origin) for name, path, origin in sorted(out.values(), key=lambda row: row[0].casefold())}


# ---------------------------------------------------------------- parsing
def _name_rows(text):
    """Name list files: one record per line, [name token, optional second token]."""
    rows, line_end = [], -1
    for token in _tokens(text):
        if token.start < line_end:
            rows[-1].append(token)
        else:
            rows.append([token])
            end = text.find("\n", token.end)
            line_end = len(text) if end < 0 else end
    return rows


def _root(table, text):
    nodes = _parse(text).nodes
    found = [n for n in nodes if n.key.value.casefold() == table["root"].casefold() and n.value is None]
    if not found:
        raise ValueError("The file has no " + table["root"] + " block.")
    return found[0]


def _is_entry(table, key):
    """The engine reads any key that starts with one of these letters as an entry."""
    if "entry" not in table or key.casefold() in {name.casefold() for name in table.get("fields", {})}:
        return False
    return key[:1] in set(table["entry"]["first_letters"])


def _numbers(value):
    out = []
    for part in value.split():
        match = re.match(rearmory.NUMBER, part)
        if not match:
            break
        out.append(float(match[0]))
    return out


def _points(table, rows):
    """Plot points of a pattern in file order: where each pellet lands, or the path the view climbs."""
    points, x, y = [], 0.0, 0.0
    for row in rows:
        numbers = _numbers(row["value"]) if row.get("entry") else []
        if len(numbers) < len(table["entry"]["columns"]):
            continue
        if table["plot"] == "path":
            x, y = x + numbers[0], y + numbers[1]
            points.append(dict(x=round(x, 5), y=round(y, 5), rx=numbers[2], ry=numbers[3]))
        else:
            points.append(dict(x=numbers[0], y=numbers[1], rx=numbers[2], ry=numbers[3]))
    return points


def _block_rows(table, text, block, prefix):
    rows = []
    for entry in rearmory.flatten(text, block.children):
        if entry.get("block"):
            continue
        rows.append(dict(id="/".join([*prefix, *entry["path"]]), key="/".join(entry["path"]), value=entry["value"], line=entry["line"]))
        if len(entry["path"]) == 1 and _is_entry(table, entry["key"]):
            rows[-1]["entry"] = True
    return rows


def parse_table(table, text, record=None):
    """Records of a table text: name, id, index, value (name lists) or rows (KeyValues)."""
    records, seen = [], Counter()

    def segment(name):
        seen[name.casefold()] += 1
        return rearmory._segment(name, seen[name.casefold()])

    first = table.get("first_index", 0)
    if table["kind"] == "names":
        for index, tokens in enumerate(_name_rows(text)):
            row = dict(name=tokens[0].value, id=segment(tokens[0].value), index=index + first)
            if "second_names" in table:
                row["value"] = tokens[1].value if len(tokens) > 1 else ""
            records.append(row)
        return records
    root = _root(table, text)
    if table.get("per_file"):
        return [dict(name=record, id=record, rows=_block_rows(table, text, root, [table["root"]]))]
    for node in root.children:
        if node.value is not None:
            continue
        name = node.key.value
        part = segment(name)
        row = dict(name=name, id=part, index=len(records) + first, rows=_block_rows(table, text, node, [table["root"], part]))
        if "plot" in table:
            row["points"] = _points(table, row["rows"])
        records.append(row)
    return records


# ---------------------------------------------------------------- checks inside one table
def _finding(level, message, record=None, key=None):
    row = dict(level=level, message=message)
    if record:
        row["record"] = record
    if key:
        row["key"] = key
    return row


def _split_flags(value):
    return [part for part in re.split(r"[|\s]+", value) if part]


def _check_field(table, record, row, spec, count, names):
    """One typed field. `names` gives the known names of another table, or None when that table is not there."""
    kind, value, label = spec["type"], row["value"], f"{record} {row['key']}"
    if kind in ("number", "integer", "switch"):
        if not re.fullmatch(rearmory.NUMBER, value.strip()):
            return [_finding("error", f"{label} needs a number, not {value or 'an empty value'}", record, row["key"])]
        if kind != "number" and float(value) != int(float(value)):
            return [_finding("warning", f"{label} is read as a whole number: {int(float(value))}", record, row["key"])]
        if kind == "switch" and value.strip() not in ("0", "1"):
            return [_finding("warning", f"{label} is a switch: use 0 or 1", record, row["key"])]
        if spec.get("within_entries") and not 0 <= int(float(value)) <= count:
            return [_finding("error", f"{label} jumps back {value} shots, but the pattern has {count}", record, row["key"])]
    elif kind == "flags":
        known = spec.get("names") or (names(spec["table"]) if names else None)
        unknown = [flag for flag in _split_flags(value) if known is not None and flag not in known]
        if unknown:
            return [_finding("error", f"{label} has unknown flags, which the engine ignores: {', '.join(unknown)}", record, row["key"])]
    elif kind == "record":
        known = names(spec["table"]) if names else None
        if value and known is not None and value.casefold() not in {name.casefold() for name in known}:
            return [_finding("error", f"{label} names {value}, which is not in {TABLES[spec['table']]['label']}", record, row["key"])]
    elif kind == "engine_name":
        if not re.fullmatch(spec["pattern"], value):
            return [_finding("error", f"{label} is not a valid engine name: {value}. The game stops while loading", record, row["key"])]
        known = names("engine:" + spec["pattern"]) if names else None
        if known and value not in known:
            return [_finding("error", f"{label} {value} is not known to the engine. The game stops while loading", record, row["key"])]
    return []


def _check_impact(table, record, rows):
    out = []
    sections = {name.casefold(): (name, spec) for name, spec in table["sections"].items()}
    surfaces = {name.casefold() for name in table["surface_names"]}
    for row in rows:
        parts = row["key"].split("/")
        name, occurrence = rearmory._parse_segment(parts[0])
        found = sections.get(name.casefold())
        if not found or len(parts) < 2:
            out.append(_finding("warning", f"{record} {row['key']} is in no section the engine reads", record, row["key"]))
            continue
        spec = found[1]
        key = rearmory._parse_segment(parts[-1])[0]
        if occurrence > spec.get("repeat", 1):
            out.append(_finding("warning", f"{record} has more {found[0]} blocks than the engine reads ({spec.get('repeat', 1)})", record, row["key"]))
        if "keys" in spec and key.casefold() not in {k.casefold() for k in spec["keys"]}:
            out.append(_finding("warning", f"{record} {row['key']} is not read by the engine", record, row["key"]))
        if spec.get("surfaces") and not re.fullmatch(table["surface_pattern"], key.upper()) and key.casefold() not in surfaces:
            out.append(_finding("warning", f"{record} {row['key']} is not a surface", record, row["key"]))
        limit = spec.get("value_bytes")
        if limit and len(row["value"].encode("utf-8", "surrogateescape")) >= limit:
            out.append(_finding("error", f"{record} {row['key']} is longer than {limit - 1} characters", record, row["key"]))
    return out


def check_table(table, records, names=None):
    """Findings from the table alone. `names(id)` gives other tables' names for the fields that point at them."""
    out = []
    label, one = table["label"], table["one"]
    ignored = {name.casefold() for name in table.get("ignored_records", [])}
    counted = [r for r in records if r["name"].casefold() not in ignored]
    limit = table.get("max_records")
    terminator = table.get("terminator")
    if terminator:
        ends = [i for i, r in enumerate(counted) if r["name"] == terminator]
        if ends and ends[0] != len(counted) - 1:
            out.append(_finding("error", f"{terminator} must be the last name", terminator))
    if limit and len(counted) > limit:
        out.append(_finding("error", f"{label} holds {len(counted)} entries and the engine takes {limit}. The next one {table['record_over']}"))
    size = table.get("name_bytes")
    for name, count in Counter(r["name"].casefold() for r in counted).items():
        if count > 1:
            shown = next(r["name"] for r in counted if r["name"].casefold() == name)
            text = "The repeat takes a place and can be replaced" if table["kind"] == "names" else "Only the first is found"
            out.append(_finding("warning", f"{shown} is listed {count} times. {text}", shown))
    present = {r["name"] for r in records}
    for name in table.get("required", []):
        if name not in present:
            out.append(_finding("error", f"{name} is missing. The engine looks it up by name", name))
    for record in counted:
        name = record["name"]
        if size and len(name.encode("utf-8", "surrogateescape")) >= size:
            out.append(_finding("error", f"{name} is longer than {size - 1} characters", name))
        prefix = table.get("name_prefix")
        if prefix and not name.startswith(prefix):
            out.append(_finding("error", f"{name} must start with {prefix}", name))
        if table["kind"] == "names" and not re.fullmatch(r"[A-Za-z_]\w*", name):
            out.append(_finding("error", f"{name} cannot be a script name: use letters, digits and underscores", name))
        if record.get("value") and record["value"] not in table.get("second_names", []):
            out.append(_finding("error", f"{name} has the unknown engine flag {record['value']}. The game stops while loading", name))
        rows = record.get("rows") or []
        if table.get("sections"):
            out += _check_impact(table, name, rows)
        entries = [row for row in rows if row.get("entry")]
        spec = table.get("entry")
        if spec:
            if len(entries) > spec["max"]:
                out.append(_finding("error", f"{name} has {len(entries)} shots and the engine takes {spec['max']}. One more {spec['over']}", name))
            if not entries:
                out.append(_finding("warning", f"{name} has no {spec['prefix']}N lines", name))
            for row in entries:
                if len(_numbers(row["value"])) < len(spec["columns"]):
                    out.append(_finding("error", f"{name} {row['key']} needs {len(spec['columns'])} numbers: {', '.join(spec['columns'])}. The engine skips the line", name, row["key"]))
        fields = {key.casefold(): value for key, value in table.get("fields", {}).items()}
        for row in rows:
            if row.get("entry") or table.get("sections"):
                continue
            key, occurrence = rearmory._parse_segment(row["key"])
            field = fields.get(key.casefold())
            if field and occurrence > 1:
                out.append(_finding("warning", f"{name} sets {key} more than once. The engine reads the first", name, row["key"]))
            elif field:
                out += _check_field(table, name, row, field, len(entries), names)
            elif fields or spec:
                out.append(_finding("warning", f"{name} {row['key']} is not read by the engine", name, row["key"]))
    return out


# ---------------------------------------------------------------- who uses what
def _weapon_files(project, game):
    folder = _game_path(game, DATA["weapon_folder"])
    files = {p.stem.casefold(): p for p in sorted(folder.glob(rearmory.CONFIG_GLOB))} if folder else {}
    if project:
        config = rearmory.resolve_source(project)[0]
        files[config.stem.casefold()] = config
    return files


def weapon_values(project, game, keys):
    """(weapon, value) for every place a weapon file sets one of the keys, its mods included."""
    wanted = {key.casefold() for key in keys}
    probe = re.compile("|".join(map(re.escape, sorted(wanted))), re.I) if wanted else None
    out = []
    for path in _weapon_files(project, game).values() if wanted else ():
        text, _ = rearmory.read_config(path)
        if not probe.search(text):
            continue
        try:
            nodes = _parse(text).nodes
        except ValueError:
            continue  # the weapon's own checks report a file that does not parse
        weapon = next((n for n in nodes if n.key.value.casefold() == rearmory._ROOT), None)
        stack = [weapon] if weapon else []
        while stack:
            node = stack.pop()
            stack += node.children
            if node.value is not None and node.key.value.casefold() in wanted:
                out.append((path.stem, node.value.value))
    return out


def script_files(project, game):
    folder = _game_path(game, DATA["script_folder"])
    files = [p for p in sorted(folder.rglob("*")) if p.suffix.casefold() in rearmory._SCRIPT_SUFFIXES] if folder else []
    if project:
        files += [p for p in map(Path, rearmory.resolve_source(project)[2]) if p.is_file()]
    return files


def _script_text(path):
    """Script source without comments, lines kept."""
    text = Path(path).read_text(encoding="utf-8-sig", errors="replace")
    return _COMMENT.sub(lambda m: m[0] if m[0].startswith('"') else "\n" * m[0].count("\n") or " ", text)


def script_uses(project, game, pattern):
    """Name -> script files that use it."""
    out = {}
    if not pattern:
        return out
    compiled = re.compile(pattern)
    for path in script_files(project, game):
        raw = path.read_text(encoding="utf-8-sig", errors="replace")
        if compiled.search(raw):
            for name in sorted(set(compiled.findall(_script_text(path)))):
                out.setdefault(name, []).append(path.name)
    return out


def _enum(path, name):
    """Member -> value of a script enum."""
    match = re.search(r"\benum\s+" + re.escape(name) + r"\s*\{(.*?)\}", _script_text(path), re.S)
    out, value = {}, 0
    for member, given in re.findall(r"([A-Za-z_]\w*)\s*(?:=\s*(-?\d+))?", match[1]) if match else ():
        value = int(given) if given else value
        out[member] = value
        value += 1
    return out


def _script_enum(table, project, game):
    spec = table.get("script_enum")
    if not spec:
        return None, None
    path = next((p for p in script_files(None, game) if p.name.casefold() == spec["file"].casefold()), None)
    return (path, _enum(path, spec["name"])) if path else (None, None)


class _Names:
    """Names of other tables and of the engine, read once per call."""

    def __init__(self, project, game):
        self.project, self.game, self.cache = project, game, {}

    def __call__(self, key):
        if key not in self.cache:
            self.cache[key] = self._read(key)
        return self.cache[key]

    def _read(self, key):
        if key.startswith("engine:"):
            files = [p for p in sorted(Path(self.game).glob("*.exe"))] if self.game else []
            pattern = re.compile(key.partition(":")[2].encode() + rb"(?=\x00)")
            return {m.decode("ascii") for p in files for m in pattern.findall(p.read_bytes())}
        table = _table(key)
        if table.get("per_file"):
            return set(_file_records(table, self.project, self.game)) or None
        path, _, _ = locate(table, self.project, self.game)
        return {r["name"] for r in parse_table(table, rearmory.read_config(path)[0])} if path else None


def _cross_check(table, records, project, game, names):
    """Findings that need the weapon files and scripts; also fills used_by on every record."""
    out = []
    known = {}
    for record in records:
        record["used_by"] = []
        known.setdefault(record["name"].casefold() if table["kind"] != "names" else record["name"], record)
    find = (lambda n: known.get(n)) if table["kind"] == "names" else (lambda n: known.get(n.casefold()))
    missing = {}
    for weapon, value in weapon_values(project, game, table.get("weapon_keys", [])):
        for name in _split_flags(value) if table.get("flag_values") else [value]:
            record = find(name)
            if record is None:
                if name and name.casefold() not in {n.casefold() for n in table.get("ignored_records", [])}:
                    missing.setdefault(name, set()).add(weapon)
            elif weapon not in record["used_by"]:
                record["used_by"].append(weapon)
    for name, weapons in sorted(missing.items()):
        out.append(_finding("error", f"{name} is used by {', '.join(sorted(weapons))} but is not in {table['label']}", name))
    scripts = script_uses(project, game, table.get("script_pattern"))
    enum_path, enum = _script_enum(table, project, game)
    for name, files in sorted(scripts.items()):
        record = find(name)
        if record:
            record["used_by"] += [f for f in files if not enum_path or f != enum_path.name]
        elif not enum or name not in enum:
            out.append(_finding("warning", f"Scripts use {name}, which is not in {table['label']}: {', '.join(files)}", name))
    if enum:
        out += _check_enum(table, records, enum, enum_path.name)
    return out


def _check_enum(table, records, enum, file):
    """Damage definitions have a script enum that repeats the file order by hand."""
    out, name = [], table["script_enum"]["name"]
    owners = {value: member for member, value in reversed(list(enum.items()))}
    for record in records:
        value = enum.get(record["name"])
        if value is not None and value != record["index"]:
            out.append(_finding("error", f"{record['name']} is number {record['index']} here but {value} in {name} ({file}). Keep both in the same order", record["name"]))
        elif value is None:
            owner = owners.get(record["index"])
            clash = f". Its number {record['index']} belongs to {owner} there" if owner else ""
            out.append(_finding("warning", f"{record['name']} is not in {name} ({file}){clash}. Scripts must use the constant {record['name']}", record["name"]))
    return out


def surfaces(game):
    """Surface letter -> surface names that carry it, from the game's surface file."""
    path = _game_path(game, DATA["surface_file"])
    if not path:
        return {}
    own, base, current, depth = {}, {}, None, 0
    for line in _script_text(path).splitlines():
        stripped = line.strip()
        header = re.fullmatch(r'"?([\w.-]+)"?\s*:\s*(\{)?', stripped)
        if depth == 0 and header:
            current = header[1]
            own.setdefault(current, None)
        elif depth == 1 and current:
            pair = re.fullmatch(r'"?(\w+)"?\s*:\s*"?([^"\s]*)"?', stripped)
            if pair and pair[1].casefold() == "gamematerial":
                own[current] = pair[2].upper()
            elif pair and pair[1].casefold() == "base":
                base[current] = pair[2]
        depth += line.count("{") - line.count("}")
    out = {}
    for name in own:
        seen, at = set(), name
        while own.get(at) is None and at in base and at not in seen:
            seen.add(at)
            at = base[at]
        if own.get(at):
            out.setdefault(own[at], []).append(name)
    return out


# ---------------------------------------------------------------- read and edit
def _chosen(table, project, records):
    """The record the open weapon uses, so a page opens on it."""
    if project and table.get("weapon_keys"):
        config = rearmory.resolve_source(project)[0]
        used = [v for w, v in weapon_values(project, None, table["weapon_keys"]) if w == config.stem]
        names = {r["name"].casefold(): r["name"] for r in records}
        for value in used:
            if value.casefold() in names:
                return names[value.casefold()]
    return None


def load(source=None, game=None, table_id=None, record=None):
    """One table for display: records with their rows, plot points, users, limits and findings."""
    table = _table(table_id or DATA["tables"][0]["id"])
    project = _project(source)
    names = _Names(project, game)
    findings = []
    result = dict(
        schema="resource-rearmory-table-v1",
        status="complete",
        tables=[dict(id=t["id"], label=t["label"]) for t in DATA["tables"]],
        table=table["id"],
        label=table["label"],
        one=table["one"],
        kind=table["kind"],
        editable=project is not None,
        plot=table.get("plot", ""),
        columns=table.get("entry", {}).get("columns", []),
        entry_prefix=table.get("entry", {}).get("prefix", ""),
        max_records=table.get("max_records"),
        max_entries=table.get("entry", {}).get("max"),
        reload=live_reload(table["id"]),
        note=table.get("add_note", ""),
    )
    if table.get("per_file"):
        files = _file_records(table, project, game)
        records = [dict(name=name, id=name, origin=origin) for name, (_, origin) in files.items()]
        wanted = record or _chosen(table, project, records) or table["default_record"]
        shown = next((r for r in records if r["name"].casefold() == wanted.casefold()), None)
        path, origin, relative = locate(table, project, game, shown["name"] if shown else table["default_record"])
        if shown:
            letters = surfaces(game)
            shown.update(parse_table(table, rearmory.read_config(path)[0], shown["name"])[0])
            for row in shown["rows"]:
                row["hint"] = ", ".join(letters.get(row["key"].split("/")[-1].upper(), []))
        elif record:
            raise ValueError(f"There is no {table['one']} named {record}.")
    else:
        path, origin, relative = locate(table, project, game)
        records = parse_table(table, rearmory.read_config(path)[0]) if path else []
        shown = None
        wanted = record or _chosen(table, project, records)
    result["file"] = dict(path=str(path) if path else "", origin=origin, relative=relative)
    if path is None:
        findings.append(_finding("warning", f"{relative} is not in the project or the game folder"))
        records = []
    else:
        findings += check_table(table, records, names)
        findings += _cross_check(table, records, project, game, names)
    result.update(
        records=records,
        selected=shown["name"] if shown else wanted or "",
        findings=findings,
        errors=sum(f["level"] == "error" for f in findings),
        warnings=sum(f["level"] == "warning" for f in findings),
    )
    if table["kind"] == "names" and not table.get("weapon_keys") and any(r["used_by"] for r in records):
        required = set(table.get("required", []))
        result["unused"] = [r["name"] for r in records if not r["used_by"] and r["name"] not in required]
    result["ok"] = result["errors"] == 0
    return result


def _cut_line(text, start, end):
    """Remove start..end, with its whole line (and trailing comment) when nothing else is on it."""
    line = rearmory._line_start(text, start)
    eol = text.find("\n", end)
    eol = len(text) if eol < 0 else eol + 1
    rest = _COMMENT.sub(lambda m: m[0] if m[0].startswith('"') else "", text[end:eol])
    if not text[line:start].strip() and not rest.strip():
        head = text[:line]
        if eol == len(text) and not text.endswith("\n"):  # the file ends without a line break, and keeps doing so
            head = head[:-2] if head.endswith("\r\n") else head[:-1]
        return head + text[eol:]
    return text[:start] + text[end:]


def _edit_names(table, text, op):
    kind = op.get("op")
    rows = _name_rows(text)
    if kind == "add":
        name = _new_name(op)
        if any(r[0].value == name for r in rows):
            raise ValueError(f"{name} is already listed.")
        newline = "\r\n" if "\r\n" in text else "\n"
        at = next((r[0] for r in rows if r[0].value == table.get("terminator")), None)
        if at:
            start = rearmory._line_start(text, at.start)
            return text[:start] + text[start : at.start] + name + newline + text[start:]
        if not rows:
            return text + ("" if not text or text.endswith("\n") else newline) + name + newline
        last = rows[-1]
        start = rearmory._line_start(text, last[0].start)
        eol = text.find("\n", last[-1].end)
        line = text[start : last[0].start] + name
        return text + newline + line if eol < 0 else text[: eol + 1] + line + newline + text[eol + 1 :]
    wanted, occurrence = rearmory._parse_segment(str(op.get("record", "")))
    found = [r for r in rows if r[0].value.casefold() == wanted.casefold()]
    if len(found) < occurrence:
        raise ValueError(f"{wanted} is not listed.")
    row = found[occurrence - 1]
    if kind == "rename":
        name = _new_name(op)
        if any(r[0].value == name for r in rows):
            raise ValueError(f"{name} is already listed.")
        return text[: row[0].start] + name + text[row[0].end :]
    if kind == "delete":
        return _cut_line(text, row[0].start, row[-1].end)
    if kind == "set" and "second_names" in table:
        value = str(op["value"]).strip()
        if re.search(r'[\s"{}]', value):
            raise ValueError("The engine flag is a single name.")
        if len(row) > 1:
            return text[: row[1].start] + value + text[row[1].end :] if value else text[: row[0].end] + text[row[1].end :]
        return text[: row[0].end] + ("\t" + value if value else "") + text[row[0].end :]
    raise ValueError("Unknown table edit: " + str(kind))


def _new_name(op):
    name = str(op.get("name", "")).strip()
    if not name or re.search(r'[\s"{}/#\\]', name):
        raise ValueError("Give it a name without spaces, quotes, slashes or braces.")
    return name


def _record_node(table, text, record):
    node = rearmory.find_node(_root(table, text).children, [record])
    if node is None or node.value is not None:
        raise ValueError(f"There is no {table['one']} named {record}.")
    return node


def _edit_keyvalues(table, text, op):
    kind, record = op.get("op"), str(op.get("record", ""))
    if kind in ("set", "remove"):
        path = [table["root"]] + ([] if table.get("per_file") else [record]) + rearmory.split_path(op["key"])
        if len(path) < 2 or not rearmory.split_path(op["key"]):
            raise ValueError("Name the field to change.")
        if not table.get("per_file"):
            _record_node(table, text, record)
        change = dict(op=kind, path=path)
        if kind == "set":
            change["value"] = op["value"]
        return rearmory.apply_operation(text, change, _parse, table["root"])
    root = _root(table, text)
    if kind in ("add", "rename"):
        name = _new_name(op)
        if any(n.key.value.casefold() == name.casefold() for n in root.children):
            raise ValueError(f"{name} already exists.")
    if kind == "add":
        if not op.get("copy_of"):
            return rearmory._insert(text, root, name, None)
        node = _record_node(table, text, str(op["copy_of"]))
        start = rearmory._line_start(text, node.key.start)
        if text[start : node.key.start].strip():
            start = node.key.start
        newline = "\r\n" if "\r\n" in text else "\n"
        block = text[start : node.key.start] + rearmory._quoted(name) + text[node.key.end : node.close + 1] + newline
        end = rearmory._line_start(text, root.close)
        end = end if not text[end : root.close].strip() else root.close
        return text[:end] + block + text[end:]
    node = _record_node(table, text, record)
    if kind == "rename":
        return rearmory._replace_token(text, node.key, name)
    if kind == "delete":
        return _cut_line(text, node.key.start, node.close + 1)
    raise ValueError("Unknown table edit: " + str(kind))


def _next_entry(table, text, record):
    """Key for one more shot at the end of a pattern."""
    prefix = table["entry"]["prefix"]
    used = [int(n.key.value[len(prefix) :]) for n in _record_node(table, text, record).children if re.fullmatch(re.escape(prefix) + r"\d+", n.key.value)]
    return prefix + str(max(used, default=-1) + 1)


def edit(project, table_id, ops, game=None):
    """Apply edits to the project's copy of a table; the first edit copies the game's file into the project."""
    table = _table(table_id)
    folder = _project(project)
    if folder is None:
        raise ValueError("Open a ReArmory project to edit weapon tables.")
    store = folder / DATA["project_folder"]
    rearmory.assert_safe_target(store)
    written, pending, removed = [], {}, []
    selected = None

    def current(record=None):
        path, origin, relative = locate(table, folder, game, record)
        if relative in pending:
            return relative, *pending[relative]
        if path is None:
            raise ValueError(f"{relative} is not in the project or the game folder.")
        return relative, *rearmory.read_config(path)

    for op in ops:
        op = dict(op)
        kind, record = op.get("op"), op.get("record")
        if kind == "revert":
            for relative in _relatives(table, record):
                pending.pop(relative, None)
                removed.append(store / relative)
            continue
        if table.get("per_file") and kind in ("add", "rename", "delete"):
            if kind == "add":
                name = _new_name(op)
                if name.casefold() in {n.casefold() for n in _file_records(table, folder, game)}:
                    raise ValueError(f"{name} already exists.")
                _, text, bom = current(op.get("copy_of") or table["default_record"])
                pending[_relatives(table, name)[0]] = (text, bom)
                selected = name
                continue
            path, origin, relative = locate(table, folder, game, record)
            if origin != "project":
                raise ValueError(f"{record} belongs to the game. Add a copy under a new name instead.")
            if kind == "rename":
                name = _new_name(op)
                if name.casefold() in {n.casefold() for n in _file_records(table, folder, game)}:
                    raise ValueError(f"{name} already exists.")
                pending[_relatives(table, name)[0]] = rearmory.read_config(path)
                selected = name
            removed.append(path)
            continue
        relative, text, bom = current(record)
        if kind == "add_entry":
            op.update(op="set", key=_next_entry(table, text, record))
            op.setdefault("value", " ".join(["0"] * len(table["entry"]["columns"])))
        text = (_edit_names if table["kind"] == "names" else _edit_keyvalues)(table, text, op)
        parse_table(table, text, record)  # an edit never leaves a file that does not read
        pending[relative] = (text, bom)
        selected = None if kind == "delete" else op.get("name") or record or selected
    for path in removed:
        if path.is_file():
            path.unlink()
    for relative, (text, bom) in pending.items():
        rearmory.write_config(store / relative, text, bom)
        written.append(str(store / relative))
    return dict(schema="resource-rearmory-table-edit-v1", status="complete", table=table["id"], files=written, removed=[str(p) for p in removed], operations=len(ops), selected=selected or "")


def project_tables(project):
    """(table, record, path, game relative path) of every table file the project carries."""
    store = Path(project) / DATA["project_folder"]
    out = []
    for path in sorted(p for p in store.rglob("*") if p.is_file()) if store.is_dir() else ():
        relative = path.relative_to(store).as_posix()
        for table in DATA["tables"]:
            if relative.casefold() in {f.casefold() for f in table.get("files", [])}:
                out.append((table, None, path, relative))
            elif table.get("per_file") and relative.rpartition("/")[0].casefold() == table["folder"].casefold():
                out.append((table, path.stem, path, relative))
    return out


def project_findings(project, game=None):
    """Checks of the project's own tables, and of every table name its weapon uses."""
    out = []
    folder = _project(project)
    if folder is None:
        return out
    names = _Names(folder, game)
    for table, record, path, relative in project_tables(folder):
        try:
            records = parse_table(table, rearmory.read_config(path)[0], record)
        except ValueError as error:
            out.append(_finding("error", f"{relative}: {error}"))
            continue
        found = check_table(table, records, names if game else None)
        stock = _game_path(game, relative)
        if stock:  # what the game already ships with is reported, but never stops an export
            shipped = {f["message"] for f in check_table(table, parse_table(table, rearmory.read_config(stock)[0], record), names)}
            found = [dict(f, level="warning") if f["message"] in shipped else f for f in found]
        out += found
        if not table.get("per_file"):
            _, enum = _script_enum(table, folder, game)
            if enum:
                out += _check_enum(table, records, enum, table["script_enum"]["file"])
    for table in DATA["tables"]:
        whole = game or not table.get("per_file")  # own files alone do not tell which ones the game has
        known = names(table["id"]) if table.get("weapon_keys") and whole else None
        if known is None:
            continue
        fold = table["kind"] != "names"
        have = {n.casefold() for n in known} if fold else known
        ignored = {n.casefold() for n in table.get("ignored_records", [])}
        for _, value in weapon_values(folder, None, table["weapon_keys"]):
            for name in _split_flags(value) if table.get("flag_values") else [value]:
                if name and name.casefold() not in ignored and (name.casefold() if fold else name) not in have:
                    row = _finding("error", f"{name} is not in {table['label']}", name)
                    if row not in out:
                        out.append(row)
    return out


def finish_export(project, output, mod_id):
    """Add what the weapon port does not carry: the table overrides."""
    mod = Path(output) / "mods" / mod_id
    report = dict(tables=[])
    for _, _, path, relative in project_tables(Path(project)):
        target = mod / DATA["mod_folder"] / relative
        if target.exists():
            raise ValueError("A weapon table would replace another file of the mod: " + relative)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(path.read_bytes())
        report["tables"].append(relative)
    return report


# ---------------------------------------------------------------- running game
def _live():
    """The live reload shared with ReBuild: 1 row of commands per kind of file, and the send over the SDK console."""
    folder = str(rearmory.rut_paths.ROOT / "modules/ReBuild/ai_authoring")
    if folder not in sys.path:
        sys.path.insert(0, folder)
    import live_send

    return live_send


def _reload_result(kind):
    row = _live().reload_row(kind)
    paste = json.loads(Path(_live().TABLE).read_text(encoding="utf-8"))["paste"]
    return dict(paste=paste, schema="resource-rearmory-reload-v1", status="complete", kind=kind, server=row["server"], client=row["client"], restart=row["restart"], note=row["note"], sent=[])


def weapon_reload():
    """What makes a running game read the weapon files again."""
    return _reload_result(DATA["weapon_reload"])


def live_reload(table_id, details=None):
    """What makes a running game read a table again. With connection details the server commands are sent.

    The connection carries server commands only; client commands are returned to paste in the game console.
    """
    kind = _table(table_id)["reload"]
    result = _reload_result(kind)
    if details is not None:
        result["sent"] = _live().send(kind, details)["sent"]
    return result
