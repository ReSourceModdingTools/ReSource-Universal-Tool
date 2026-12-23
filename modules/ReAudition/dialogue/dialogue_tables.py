"""Dialogue and comms tables of Season 3: read, edit, check and save them as RUT datatable CSV."""

import csv
import io
import json
from pathlib import Path
import re

RULES = json.loads(Path(__file__).with_name("dialogue_rules.json").read_text(encoding="utf-8"))
TYPES = set(RULES["column_types"])
NUMBERS = {"bool", "int", "float", "vector"}


def _text(value, kind):
    if kind == "bool":
        if isinstance(value, str) and value.strip().lower() in ("true", "false", "0", "1"):
            value = value.strip().lower() in ("true", "1")
        if not isinstance(value, (bool, int)) or value not in (0, 1):
            raise ValueError(f'"{value}" is not true or false')
        return "true" if value else "false"
    if kind == "int":
        if isinstance(value, bool) or not re.fullmatch(r"[+-]?\d+", str(value).strip()):
            raise ValueError(f'"{value}" is not a whole number')
        number = int(value)
        if not -(1 << 31) <= number < 1 << 31:
            raise ValueError(f'"{value}" does not fit in 32 bits')
        return str(number)
    if kind == "float":
        if isinstance(value, bool):
            raise ValueError(f'"{value}" is not a number')
        try:
            float(value)
        except (TypeError, ValueError):
            raise ValueError(f'"{value}" is not a number') from None
        return str(value).strip()
    if not isinstance(value, str) or "\0" in value:
        raise ValueError(f'"{value}" is not text')
    return value


def _empty(kind):
    return {"bool": "false", "int": "0", "float": "0", "vector": "<0,0,0>"}.get(kind, "")


def read_table(path):
    """{"columns": [{name, type}], "rows": [{column: text}]}. The last CSV row holds the types."""
    with Path(path).open(encoding="utf-8-sig", newline="") as file:
        rows = list(csv.reader(file))
    while rows and not rows[-1]:
        rows.pop()
    if len(rows) < 2 or any(len(row) != len(rows[0]) for row in rows):
        raise ValueError(f"{path}: every row needs the same number of cells, and the last row holds the column types")
    kinds = [kind.strip().lower() for kind in rows[-1]]
    if any(kind not in TYPES for kind in kinds):
        raise ValueError(f"{path}: the last row must hold column types ({', '.join(sorted(TYPES))})")
    if len(set(rows[0])) != len(rows[0]):
        raise ValueError(f"{path}: 2 columns have the same name")
    return {
        "columns": [{"name": name, "type": kind} for name, kind in zip(rows[0], kinds)],
        "rows": [dict(zip(rows[0], row)) for row in rows[1:-1]],
    }


def table_text(table):
    kinds = [column["type"] for column in table["columns"]]
    names = [column["name"] for column in table["columns"]]
    out = io.StringIO()

    def line(cells, quoted):
        out.write(",".join('"' + c.replace('"', '""') + '"' if q else c for c, q in zip(cells, quoted)) + "\n")

    line(names, [True] * len(names))
    for row in table["rows"]:
        line([row[name] for name in names], [kind not in NUMBERS or kind == "vector" for kind in kinds])
    line(kinds, [True] * len(kinds))
    return out.getvalue()


def new_table(kind):
    if kind not in RULES["tables"]:
        raise ValueError(f"Table kind is {' or '.join(RULES['tables'])}")
    columns = RULES["tables"][kind]["columns"]
    return {"columns": [{"name": c["name"], "type": c["type"]} for c in columns], "rows": []}


def table_kind(table):
    """The kind whose required columns are all there, or None for any other datatable."""
    names = {column["name"] for column in table["columns"]}
    for kind, rule in RULES["tables"].items():
        if all(column["name"] in names for column in rule["columns"] if column.get("required")):
            return kind
    return None


def apply_edits(table, edits):
    """Edits in order: add {row, at?}, set {at, values}, delete {at}, move {at, to}, column {name, type, default?}."""
    columns = [dict(column) for column in table["columns"]]
    rows = [dict(row) for row in table["rows"]]
    kinds = {column["name"]: column["type"] for column in columns}
    kind = table_kind(table)
    defaults = {c["name"]: c["default"] for c in RULES["tables"].get(kind, {}).get("columns", ()) if "default" in c}

    def cells(values):
        if not isinstance(values, dict):
            raise ValueError("Row values must be named by column")
        unknown = [name for name in values if name not in kinds]
        if unknown:
            raise ValueError("No such column: " + ", ".join(map(str, unknown)))
        out = {}
        for name, value in values.items():
            try:
                out[name] = _text(value, kinds[name])
            except ValueError as error:
                raise ValueError(f"{name}: {error}") from None
        return out

    def place(edit, key, end):
        value = edit.get(key)
        if type(value) is not int or not 0 <= value < end:
            raise ValueError(f'"{key}" must be a row from 0 to {end - 1}' if end else "The table has no rows")
        return value

    for number, edit in enumerate(edits, 1):
        try:
            if not isinstance(edit, dict):
                raise ValueError("An edit must be an object")
            op = edit.get("op")
            if op == "add":
                blank = {name: _text(defaults[name], t) if name in defaults else _empty(t) for name, t in kinds.items()}
                rows.insert(place(edit, "at", len(rows) + 1) if "at" in edit else len(rows), {**blank, **cells(edit.get("row", {}))})
            elif op == "set":
                rows[place(edit, "at", len(rows))].update(cells(edit.get("values")))
            elif op == "delete":
                del rows[place(edit, "at", len(rows))]
            elif op == "move":
                source, target = place(edit, "at", len(rows)), place(edit, "to", len(rows))
                rows.insert(target, rows.pop(source))
            elif op == "column":
                name, column_type = edit.get("name"), edit.get("type")
                if not isinstance(name, str) or not name or name in kinds or column_type not in TYPES:
                    raise ValueError("A new column needs an unused name and a type")
                cell = _text(edit["default"], column_type) if "default" in edit else _empty(column_type)
                kinds[name] = column_type
                columns.append({"name": name, "type": column_type})
                for row in rows:
                    row[name] = cell
            else:
                raise ValueError(f'Unknown edit "{op}"')
        except ValueError as error:
            raise ValueError(f"Edit {number}: {error}") from None
    return {"columns": columns, "rows": rows}


def alias_patterns(row, kind):
    """Event names a row can play, with the voice token kept."""
    rule = RULES["tables"][kind]
    if "alias_pattern" in rule:
        alias = row.get(rule["alias_column"], "")
        if not alias:
            return []
        names = [
            rule["alias_pattern"].replace("{alias}", alias).replace("{suffix}", suffix)
            for column, suffix in rule["alias_suffixes"].items()
            if row.get(column, "").lower() == "true"
        ]
        extra = ""
    else:
        names, extra = [row["alias"]] if row["alias"] else [], row.get("perspective", "")
    out = []
    for name in names:
        if RULES["perspective_token"] in name:
            views = [*RULES["perspectives"], *([extra] if extra else [])]
            out += [name.replace(RULES["perspective_token"], view) for view in views]
        else:
            out.append(name)
    return out


def find_voices(tables, events):
    """Voices for which the banks have at least 1 line of the given tables."""
    parts = set()
    for table in tables:
        kind = table_kind(table)
        for row in table["rows"] if kind else ():
            for name in alias_patterns(row, kind):
                if name.count(RULES["voice_token"]) == 1:
                    parts.add(tuple(name.casefold().split(RULES["voice_token"])))
    heads = {}
    for head, tail in parts:
        heads.setdefault(head, set()).add(tail)
    voices = set()
    for event in events:
        event = event.casefold()
        for head, tails in heads.items():
            if event.startswith(head):
                rest = event[len(head):]
                # The longest matching line name wins, so the voice is the shortest text in front of 1.
                cut = next((at for at in range(1, len(rest)) if rest[at:] in tails), None)
                if cut:
                    voices.add(rest[:cut])
    return sorted(voices)


def check_table(table, *, index=None, events=None, voices=None, taken=None):
    """Problems the game script would assert or warn about, plus missing Miles events when events are given."""
    errors, warnings = [], []
    kind = table_kind(table)
    if kind is None:
        return {"kind": None, "errors": ["The table has none of the known dialogue or comms column sets"], "warnings": []}
    rule = RULES["tables"][kind]
    kinds = {column["name"]: column["type"] for column in table["columns"]}
    for column in rule["columns"]:
        have = kinds.get(column["name"])
        assets = {"asset", "asset_noprecache"}
        if have and have != column["type"] and not {have, column["type"]} <= assets:
            errors.append(f'Column {column["name"]} must be {column["type"]}, not {have}')
    if errors:
        return {"kind": kind, "errors": errors, "warnings": warnings}
    present = {event.casefold() for event in events} if events is not None else None
    if present is not None and voices is None:
        voices = find_voices([table], events)
    missing = []
    seen, previous = set(), None
    where = RULES["perspective_list"]
    allowed = index.string_list(where["file"], where["name"]) if index else None
    for number, row in enumerate(table["rows"]):
        for name, column_type in kinds.items():
            try:
                _text(row[name], column_type)
            except ValueError as error:
                errors.append(f"Row {number}, {name}: {error}")
        if kind == "dialogue":
            name = row["name"]
            if not name or name.startswith(RULES["comment_prefix"]):
                continue
            label = f"Row {number}, {name}"
            if name in seen and name != previous:
                errors.append(f"{label}: rows with the same name must follow each other")
            if taken and name in taken:
                errors.append(f"{label}: the name is already used by {taken[name]}")
            seen.add(name)
            previous = name
            if re.fullmatch(r"-\d+", row["priority"].strip()):
                errors.append(f"{label}: priority must be 0 or more")
            if not row["alias"] and not row["dialogue"]:
                errors.append(f"{label}: needs an alias or a dialogue text")
            if row.get("vduVideo") and not row["radioDisplayName"]:
                errors.append(f"{label}: a video needs a radio display name")
            if row.get("voice") and row["radioDisplayName"]:
                warnings.append(f"{label}: has a voice and a radio display name, the game uses only the voice")
            if voices and row.get("voice") and row["voice"].casefold() not in {v.casefold() for v in voices}:
                warnings.append(f'{label}: no character has the voice "{row["voice"]}"')
            if allowed is not None and row.get("perspective", "") not in allowed:
                errors.append(f'{label}: perspective must be empty or {", ".join(p for p in allowed if p)}')
        else:
            label = f'Row {number}, {row[rule["enum"]["column"]]}'
            actions = index.enums.get(rule["enum"]["name"]) if index else None
            name = row[rule["enum"]["column"]]
            if actions is not None and name and name not in actions:
                errors.append(f'{label}: {rule["enum"]["name"]} has no such value')
        if present is not None:
            for alias in alias_patterns(row, kind):
                names = [alias.replace(RULES["voice_token"], v) for v in voices] if RULES["voice_token"] in alias else [alias]
                gone = [n for n in names if n.casefold() not in present]
                if gone:
                    missing.append({"row": number, "alias": alias, "events": gone})
    if missing:
        warnings.append(f"{sum(len(item['events']) for item in missing)} Miles events are not in the banks")
    return {"kind": kind, "errors": errors, "warnings": warnings, "missingEvents": missing, "voices": voices or []}


def priorities(index, use="dialogue"):
    prefix = RULES["priority_constants"][use]
    return {
        name: int(value) for name, value in index.constants.items() if name.startswith(prefix) and value.isdigit()
    }
