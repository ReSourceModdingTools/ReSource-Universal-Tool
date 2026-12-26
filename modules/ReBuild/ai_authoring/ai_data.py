"""NPC data editor core: settings, behavior selectors and schedules of a Season 3 game folder or mod.

Settings are KeyValues and use ReArmory's lossless KeyValues functions. Selector and schedule files use
line_text.py. Names, types, defaults and limits come from foundation/profiles/ai/schema.json; file layout and
grammar words from ai_format.json. Nothing here writes into a game install or an installed mod.
"""

import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
for _entry in (str(ROOT), str(Path(__file__).resolve().parent)):
    if _entry not in sys.path:
        sys.path.insert(0, _entry)

from line_text import LineText  # noqa: E402
from modules.ReArmory.rearmory import rearmory as kv  # noqa: E402
from weapon_config import parse_keyvalues  # noqa: E402  (path added by rearmory)

FORMAT = json.loads(Path(__file__).with_name("ai_format.json").read_text(encoding="utf-8"))
SCHEMA_PATH = ROOT / "foundation/profiles/ai/schema.json"
SETTINGS, BEHAVIOR, SELECTOR, SCHEDULE = (FORMAT[key] for key in ("settings", "behavior", "selector", "schedule"))
MESSAGES, COMMENT = FORMAT["messages"], FORMAT["comment"]
_schema = None


def schema():
    global _schema
    if _schema is None:
        _schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
    return _schema


def names(kind):
    return [row["name"] if isinstance(row, dict) else row for row in schema()[kind]]


def folded(kind):
    return {name.casefold(): name for name in names(kind)}


def setting_rows():
    return {row["name"].casefold(): row for row in schema()["settings"]}


# ---------------------------------------------------------------- files
def data_folders(root, folder):
    """Folders named folder under a game folder, a mod or a scripts tree, first match first."""
    root = Path(root)
    return [root / sub / folder for sub in FORMAT["game_subfolders"] if (root / sub / folder).is_dir()]


def find_file(roots, folder, name):
    """The first root that has the file wins, as a mod does over the game."""
    for root in roots:
        for found in data_folders(root, folder):
            if (found / name).is_file():
                return found / name
    return None


def required(roots, folder, name):
    path = find_file(roots, folder, name)
    if path is None:
        raise ValueError(f"{folder}/{name} was not found")
    return path


def index_names(roots):
    """Settings files in the order classes.txt imports them."""
    text, _ = kv.read_config(required(roots, SETTINGS["folder"], SETTINGS["index"]))
    return [
        node.value.value
        for top in parse_keyvalues(text).nodes
        for node in top.children
        if node.key.value.casefold() == SETTINGS["import_key"] and node.value is not None
    ]


def behavior_names(roots):
    document = LineText.read(required(roots, BEHAVIOR["folder"], BEHAVIOR["index"]), COMMENT)
    return [line.words[0] for line in document.lines if line.words]


def write_target(output, folder, name):
    """The mod's own copy, else the folder it already keeps such files in, else a new folder."""
    folders = data_folders(output, folder)
    path = find_file([output], folder, name) or (folders[0] if folders else Path(output) / folder) / name
    kv.assert_safe_target(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def save_path(output, folder, name, source):
    """Where an edited copy of source goes. Edits made on another copy never replace the one the mod already has."""
    own = find_file([output], folder, name)
    if own is None:
        return write_target(output, folder, name)
    if own.resolve() != Path(source).resolve():
        raise ValueError(f"This mod already has its own {name}. Discard your changes, then edit that copy.")
    kv.assert_safe_target(own)
    return own


# ---------------------------------------------------------------- settings
def settings_block(text):
    blocks = [node for node in parse_keyvalues(text).nodes if node.close is not None]
    if not blocks:
        raise ValueError("The file has no settings block")
    return blocks[0]


def own_values(path, roots=()):
    """Unconditional scalar keys of a settings file and its #base files: key -> (name, value, file, line).

    roots: where a #base file is that is not next to the file, as with a mod's type on a type of the game.
    """
    values, seen = {}, set()

    def visit(file):
        if file.resolve() in seen or not file.is_file():
            return
        seen.add(file.resolve())
        text, _ = kv.read_config(file)
        nodes = parse_keyvalues(text).nodes
        block = next((node for node in nodes if node.close is not None), None)
        for node in block.children if block else []:
            condition, _ = kv._node_end(text, node)
            if node.value is None or condition:
                continue
            line = text.count("\n", 0, node.key.start) + 1
            values.setdefault(node.key.value.casefold(), (node.key.value, node.value.value, file, line))
        for node in nodes:
            if node.value is not None and node.key.value.casefold() == SETTINGS["base_directive"]:
                base = file.parent / node.value.value
                visit(base if base.is_file() else find_file(roots, SETTINGS["folder"], node.value.value) or base)

    visit(Path(path))
    return values


def settings_chain(roots, profile):
    """(profile name, values) for a profile and every profile its BaseClass leads to."""
    chain, seen = [], set()
    while profile and profile.casefold() not in seen:
        seen.add(profile.casefold())
        path = find_file(roots, SETTINGS["folder"], profile + SETTINGS["suffix"])
        if path is None:
            break
        values = own_values(path, roots)
        chain.append((profile, values))
        profile = values.get(SETTINGS["class_key"].casefold(), ("", ""))[1]
    if not chain:
        raise ValueError(f"No settings file for {profile}")
    return chain


def value_problem(row, value):
    kind = row["type"]
    try:
        if kind == "int":
            int(value, 10)
        elif kind == "float":
            float(value)
        elif kind == "bool" and value.strip() not in ("0", "1"):
            return "Use 0 or 1"
        elif kind == "vector":
            parts = value.split()
            if len(parts) != 3:
                return "Use 3 numbers"
            [float(part) for part in parts]
        elif kind == "string" and len(value.encode("utf-8", "surrogateescape")) >= row["size"]:
            return f"The game keeps at most {row['size'] - 1} characters"
    except ValueError:
        return "Use a whole number" if kind == "int" else "Use a number"
    return ""


def selector_problem(roots, name):
    """The settings loader looks the name up among the selectors that behaviors.txt lists."""
    if not name:
        return MESSAGES["no_selector"]
    if find_file(roots, BEHAVIOR["folder"], BEHAVIOR["index"]) is None:
        return ""  # a mod read without the game: nothing to compare with
    if name.casefold() in {item.casefold() for item in behavior_names(roots)}:
        return ""
    return MESSAGES["unlisted_selector"].format(name=name, index=BEHAVIOR["index"])


def check_selector_edit(roots, operations):
    for operation in operations:
        if operation["op"] == "set" and operation["key"].casefold() == SETTINGS["selector_key"].casefold():
            value = str(operation["value"])
            if value and (problem := selector_problem(roots, value)):
                raise ValueError(problem)


def settings_problems(roots, profile, rows, selector):
    problems = [
        {"line": row["line"], "level": "warning", "message": f"{row['key']} in {Path(row['file']).name}: {row['problem']}"}
        for row in rows
        if row.get("problem")
    ]
    if text := selector_problem(roots, selector):
        problems.append({"level": "error" if selector else "warning", "message": text})
    if find_file(roots, SETTINGS["folder"], SETTINGS["index"]):
        imported = {name.casefold() for name in index_names(roots)}
        if (profile + SETTINGS["suffix"]).casefold() not in imported:
            problems.append({"level": "warning", "message": MESSAGES["unlisted_type"].format(index=SETTINGS["index"])})
    return problems


def settings_view(roots, profile, original=None):
    chain, known, rows = settings_chain(roots, profile), setting_rows(), []
    before = {}
    if original:
        try:
            before = {key: value[1] for name, values in reversed(settings_chain(original, profile)) for key, value in values.items()}
        except ValueError:
            before = {}
    keys = dict.fromkeys(key for _, values in chain for key in values)
    keys.update(dict.fromkeys(known))
    for key in keys:
        row = known.get(key)
        found = next(((name, values[key]) for name, values in chain if key in values), None)
        entry = {"key": row["name"] if row else found[1][0], "known": row is not None}
        if row:
            entry.update(type=row["type"], scope=row["scope"], default=row["default"])
        else:
            entry["note"] = MESSAGES["unknown_key"]
        if found:
            owner, (_, value, file, line) = found
            entry.update(value=value, source=owner, file=str(file), line=line, own=owner == chain[0][0])
            if row and (problem := value_problem(row, value)):
                entry["problem"] = problem
        else:
            entry.update(value=row["default"], source="", own=False)
        if original and entry["value"] != (original_value := before.get(key, row["default"] if row else None)):
            entry["original"] = original_value
        rows.append(entry)
    rows.sort(key=lambda item: item["key"].casefold())
    path = find_file(roots, SETTINGS["folder"], profile + SETTINGS["suffix"])
    text, _ = kv.read_config(path)
    nested = [node.key.value for node in settings_block(text).children if node.close is not None]
    selector = next((row["value"] for row in rows if row["key"].casefold() == SETTINGS["selector_key"].casefold()), "")
    return {
        "profile": profile,
        "file": str(path),
        "chain": [name for name, _ in chain],
        "keys": rows,
        "blocks": nested,
        "selector": selector,
        "problems": settings_problems(roots, profile, rows, selector),
    }


def edit_settings(text, operations):
    """operations: {"op": "set", "key", "value"} or {"op": "remove", "key"}. Everything else stays byte for byte."""
    known = setting_rows()
    for operation in operations:
        key, block = operation["key"], settings_block(text)
        node = next((child for child in block.children if child.key.value.casefold() == key.casefold()), None)
        if node is not None and node.value is None:
            raise ValueError(f"{key} is a block, not a value")
        if operation["op"] == "remove":
            if node is None:
                raise ValueError(f"{key} is not set in this file")
            start = kv._line_start(text, node.key.start)
            _, end = kv._node_end(text, node)
            following = text.find("\n", end)
            following = len(text) if following < 0 else following + 1
            rest = text[end:following].strip()
            if text[start : node.key.start].strip() == "" and (not rest or rest.startswith(COMMENT)):
                text = text[:start] + text[following:]
            else:
                text = text[: node.key.start] + text[end:]
        elif operation["op"] == "set":
            value = str(operation["value"])
            row = known.get(key.casefold())
            if row and (problem := value_problem(row, value)):
                raise ValueError(f"{key}: {problem}")
            if node is None:
                text = kv._insert(text, block, key, value)
            else:
                text = kv._replace_token(text, node.value, value)
        else:
            raise ValueError(f"Unknown edit {operation['op']}")
    return text


def save_settings(roots, profile, operations, output):
    source = required(roots, SETTINGS["folder"], profile + SETTINGS["suffix"])
    check_selector_edit(roots, operations)
    text, bom = kv.read_config(source)
    text = edit_settings(text, operations)
    path = save_path(output, SETTINGS["folder"], profile + SETTINGS["suffix"], source)
    kv.write_config(path, text, bom)
    return [str(path)]


def new_type(roots, source, name, output, operations=(), selector=None, position=None):
    """A copied settings file, its classes.txt import and, when named, a copied selector and its behaviors.txt row.

    position: import index in classes.txt; the end when omitted. The game loads 1 list for server and client, so
    both get the same order.
    """
    for label, value in (("NPC type", name), ("selector", selector)):
        if value is not None and (not value or Path(value).name != value or len(value.split()) != 1):
            raise ValueError(f"The {label} name must be 1 word without folders")
    search = [Path(output), *map(Path, roots)]
    if find_file(search, SETTINGS["folder"], name + SETTINGS["suffix"]):
        raise ValueError(f"{name} already exists")
    check_selector_edit(search, operations)
    text, bom = kv.read_config(required(search, SETTINGS["folder"], source + SETTINGS["suffix"]))
    text = kv._replace_token(text, settings_block(text).key, name)
    planned = []
    if selector:
        current = settings_view(search, source)
        key = SETTINGS["selector_key"]
        old = next(row["value"] for row in current["keys"] if row["key"].casefold() == key.casefold())
        if not old:
            raise ValueError(f"{source} has no behavior selector to copy")
        if find_file(search, BEHAVIOR["folder"], selector + BEHAVIOR["suffix"]):
            raise ValueError(f"{selector} already exists")
        document = LineText.read(required(search, BEHAVIOR["folder"], old + BEHAVIOR["suffix"]), COMMENT)
        planned.append((BEHAVIOR["folder"], selector + BEHAVIOR["suffix"], document.data()))
        listing = LineText.read(required(search, BEHAVIOR["folder"], BEHAVIOR["index"]), COMMENT)
        listing.insert(len(listing.lines), selector)
        planned.append((BEHAVIOR["folder"], BEHAVIOR["index"], listing.data()))
        text = edit_settings(text, [{"op": "set", "key": key, "value": selector}])
    text = edit_settings(text, operations)
    index, index_bom = kv.read_config(required(search, SETTINGS["folder"], SETTINGS["index"]))
    index = add_import(index, name + SETTINGS["suffix"], position)
    written = []
    for folder, file, data in planned:
        path = write_target(output, folder, file)
        path.write_bytes(data)
        written.append(str(path))
    for file, body, marked in ((name + SETTINGS["suffix"], text, bom), (SETTINGS["index"], index, index_bom)):
        path = write_target(output, SETTINGS["folder"], file)
        kv.write_config(path, body, marked)
        written.append(str(path))
    return written


def add_import(text, file, position=None):
    block = settings_block(text)
    imports = [node for node in block.children if node.key.value.casefold() == SETTINGS["import_key"]]
    if any(node.value and node.value.value.casefold() == file.casefold() for node in imports):
        raise ValueError(f"{file} is already imported")
    if position is None or position >= len(imports):
        return kv._insert(text, block, SETTINGS["import_key"], file)
    if position < 0:
        raise ValueError("The import position cannot be negative")
    start = kv._line_start(text, imports[position].key.start)
    newline = "\r\n" if "\r\n" in text else "\n"
    indent = text[start : imports[position].key.start]
    if indent.strip():
        raise ValueError("The import list has 2 imports on 1 line; add the new one at the end")
    return text[:start] + indent + SETTINGS["import_key"] + " " + file + newline + text[start:]


# ---------------------------------------------------------------- selectors
def selector_rules(document):
    """States with their rules. Problems the loader treats as fatal are errors."""
    states, problems, current = [], [], None
    state_names, functions = folded("states"), folded("selectors")
    bases = {name.casefold() for name in names("selectors") if "::" not in name}

    def problem(line, text, level="error"):
        problems.append({"line": line + 1, "level": level, "message": text})

    for index, line in enumerate(document.lines):
        words = line.words
        if not words:
            continue
        if words[0] == SELECTOR["close"]:
            if current is None:
                problem(index, f"{SELECTOR['close']} without {SELECTOR['open']}")
            else:
                current["end"] = index
            current = None
        elif words[0] == SELECTOR["open"]:
            if current is not None:
                problem(index, f"{current['name']} has no {SELECTOR['close']}")
            name = words[1] if len(words) == 2 else ""
            current = {"name": name, "line": index, "end": None, "rules": []}
            states.append(current)
            if name.casefold() not in state_names:
                problem(index, f"The game has no state named {name or 'nothing'}")
        elif current is None:
            problem(index, "This line is outside a state")
        else:
            rule = {"line": index, "schedule": words[0], "text": " ".join(words)}
            function = words[0].casefold()
            if function not in functions:
                if "::" in function and function.rsplit("::", 1)[1] not in bases:
                    problem(index, f"{words[0]} is not in RUT's list. The game stops if no class has it", "warning")
                elif "::" not in function:
                    problem(index, f"The game has no schedule selector named {words[0]}")
            if len(words) > 1:
                low, high = SELECTOR["fraction"]
                try:
                    fraction = float(words[3]) if len(words) == 4 else None
                except ValueError:
                    fraction = None
                if len(words) != 4 or words[1].casefold() != SELECTOR["condition"] or words[2] not in SELECTOR["operators"]:
                    problem(index, f"Write a condition as {SELECTOR['condition']} {SELECTOR['opposite_operator']} 0.5")
                elif fraction is None or not low <= fraction <= high:
                    problem(index, f"{words[3]} is not a health fraction from {low} to {high}")
                else:
                    rule.update(operator=words[2], fraction=words[3])
                    if words[2] == SELECTOR["ignored_operator"]:
                        rule["never"] = True
                        problem(index, MESSAGES["never_picked"], "warning")
            current["rules"].append(rule)
    if current is not None:
        problem(len(document.lines) - 1, f"{current['name']} has no {SELECTOR['close']}")
    return states, problems


def rule_text(rule):
    text = rule["schedule"]
    if rule.get("operator"):
        text += f" {SELECTOR['condition']} {rule['operator']} {rule['fraction']}"
    return text


def edit_selector(document, operation):
    """Lines are 0-based indexes of the current document, as selector_rules reports them."""
    kind = operation["op"]
    if kind == "add":
        states, _ = selector_rules(document)
        state = next((item for item in states if item["name"].casefold() == operation["state"].casefold()), None)
        if state is None:
            name = folded("states").get(operation["state"].casefold())
            if not name:
                raise ValueError(f"The game has no state named {operation['state']}")
            document.insert(len(document.lines), f"{SELECTOR['open']} {name}")
            document.insert(len(document.lines), "\t" + rule_text(operation))
            document.insert(len(document.lines), SELECTOR["close"])
            return
        if state["end"] is None:
            raise ValueError(f"{state['name']} has no {SELECTOR['close']}")
        before = operation.get("before")
        at = state["end"] if before is None else before
        if not state["line"] < at <= state["end"]:
            raise ValueError("The new rule must be inside the state")
        near = state["rules"][-1]["line"] if state["rules"] else None
        document.insert(at, (document.indent(near) if near is not None else "\t") + rule_text(operation))
        return
    rule, state = _rule(document, operation["line"])
    if kind == "set":
        document.replace_words(rule["line"], rule_text(operation))
    elif kind == "remove":
        document.remove(rule["line"])
    elif kind == "move":
        target = operation["before"]
        states, _ = selector_rules(document)
        if not any(item["end"] is not None and item["line"] < target <= item["end"] for item in states):
            raise ValueError("Move the rule to a place inside a state")
        document.move(rule["line"], target)
    elif kind == "rewrite":
        # The opposite case first, then the rule without a condition: it is reached only when the first did not apply.
        if not rule.get("never"):
            raise ValueError("Only a rule the game never picks can be rewritten")
        if not operation.get("schedule"):
            raise ValueError("Choose what the NPC does in the opposite case")
        first = {"schedule": operation["schedule"], "operator": SELECTOR["opposite_operator"], "fraction": rule["fraction"]}
        indent, line = document.indent(rule["line"]), rule["line"]
        document.replace_words(line, rule["schedule"])
        document.insert(line, indent + rule_text(first))
    else:
        raise ValueError(f"Unknown edit {kind}")


def _rule(document, line):
    for state in selector_rules(document)[0]:
        for rule in state["rules"]:
            if rule["line"] == line:
                return rule, state
    raise ValueError(f"Line {line + 1} is not a rule")


# ---------------------------------------------------------------- schedules
def schedule_blocks(document):
    problems, blocks, current, section = [], [], None, None
    schedules, tasks, conditions = folded("schedules"), folded("tasks"), folded("conditions")
    limit, seen = schema()["schedule_format"]["max_tasks"], set()

    def problem(line, text):
        problems.append({"line": line + 1, "level": "error", "message": text})

    for index, line in enumerate(document.lines):
        words = line.words
        if not words:
            continue
        if words[0] == SCHEDULE["close"]:
            if current is None:
                problem(index, f"{SCHEDULE['close']} without {SCHEDULE['open']}")
            else:
                current["end"] = index
            current = section = None
        elif words[0] == SCHEDULE["open"]:
            if current is not None:
                problem(index, f"{current['name']} has no {SCHEDULE['close']}")
            current, section = {"name": "", "line": index, "end": None, "tasks": [], "interrupts": []}, None
            blocks.append(current)
            words = words[1:]
        elif current is None:
            problem(index, "This line is outside a schedule")
            continue
        elif words[0] == SCHEDULE["tasks"]:
            section, current["tasks_line"], words = "tasks", index, words[1:]
        elif words[0] == SCHEDULE["interrupts"]:
            section, current["interrupts_line"], words = "interrupts", index, words[1:]
        if not words or current is None:
            continue
        if not current["name"]:
            current["name"] = words[0]
            if words[0].casefold() not in schedules:
                problem(index, f"The game has no schedule named {words[0]}")
            if words[0].casefold() in seen:
                problem(index, f"{words[0]} is in the file 2 times")
            seen.add(words[0].casefold())
        elif section == "tasks":
            value = " ".join(words[1:])
            current["tasks"].append({"line": index, "task": words[0], "value": value})
            if words[0].casefold() not in tasks:
                problem(index, f"The game has no task named {words[0]}")
            if text := task_value_problem(value):
                problem(index, text)
            if len(current["tasks"]) == limit + 1:
                problem(index, f"{current['name']} has more than {limit} tasks. {schema()['schedule_format']['max_tasks_reason']}")
        elif section == "interrupts":
            for word in words:
                current["interrupts"].append({"line": index, "condition": word})
                if word.casefold() not in conditions:
                    problem(index, f"The game has no condition named {word}")
        else:
            problem(index, f"{words[0]} is before {SCHEDULE['tasks']}")
    if current is not None:
        problem(len(document.lines) - 1, f"{current['name']} has no {SCHEDULE['close']}")
    return blocks, problems


def task_value_problem(value):
    kinds = schema()["schedule_format"]["values"]
    if ":" not in value:
        try:
            float(value)
            return ""
        except ValueError:
            return f"{value or 'An empty value'} is not a number or a typed value"
    prefix, name = value.split(":", 1)
    if prefix.upper() not in kinds:
        return f"The game has no value type named {prefix}"
    table = kinds[prefix.upper()]
    if table and name.casefold() not in folded(table):
        return f"The game has no {prefix.lower()} named {name}"
    return ""


def edit_schedule(document, operation):
    kind, blocks = operation["op"], schedule_blocks(document)[0]
    if kind == "add_schedule":
        name = folded("schedules").get(operation["name"].casefold())
        if not name:
            raise ValueError(f"The game has no schedule named {operation['name']}")
        if any(block["name"].casefold() == name.casefold() for block in blocks):
            raise ValueError(f"{name} is already in the file")
        for text in ("", SCHEDULE["open"], "", "\t" + name, "", "\t\t" + SCHEDULE["tasks"], "\t\t" + SCHEDULE["interrupts"], SCHEDULE["close"]):
            document.insert(len(document.lines), text)
        return
    block = next((item for item in blocks if item["name"].casefold() == operation["schedule"].casefold()), None)
    if block is None or block["end"] is None:
        raise ValueError(f"{operation['schedule']} is not a complete schedule in this file")
    group = "interrupts" if kind.endswith("interrupt") else "tasks"
    rows, header = block[group], block.get(group + "_line")
    if header is None:
        raise ValueError(f"{block['name']} has no {SCHEDULE[group]} list")
    if kind in ("add_task", "add_interrupt"):
        text = operation["condition"] if group == "interrupts" else f"{operation['task']}\t{operation['value']}"
        end = rows[-1]["line"] + 1 if rows else header + 1
        at = operation.get("before", end)
        if not header < at <= end:
            raise ValueError("The new line must be inside the list")
        document.insert(at, (document.indent(rows[-1]["line"]) if rows else document.indent(header) + "\t") + text)
        return
    line = operation["line"]
    if not any(row["line"] == line for row in rows):
        raise ValueError(f"Line {line + 1} is not in this list")
    if kind == "set_task":
        document.replace_words(line, f"{operation['task']}\t{operation['value']}")
    elif kind == "remove_task":
        document.remove(line)
    elif kind == "remove_interrupt":
        left = [row["condition"] for row in rows if row["line"] == line and row["condition"].casefold() != operation["condition"].casefold()]
        document.replace_words(line, " ".join(left)) if left else document.remove(line)
    elif kind == "move_task":
        if not header < operation["before"] <= rows[-1]["line"] + 1:
            raise ValueError("Move the task to a place inside the list")
        document.move(line, operation["before"])
    else:
        raise ValueError(f"Unknown edit {kind}")


# ---------------------------------------------------------------- line files
EDITORS = {"selector": (selector_rules, edit_selector), "schedule": (schedule_blocks, edit_schedule)}


def line_file(kind, name=None):
    return BEHAVIOR["schedules"] if kind == "schedule" else name + BEHAVIOR["suffix"]


def line_view(kind, roots, name=None, operations=(), output=None, target="mod"):
    """The parsed file after operations; written to output only when nothing in it is fatal."""
    if kind == "schedule" and target == "map":
        raise ValueError(MESSAGES["schedule_map"])
    inspect, edit = EDITORS[kind]
    path = required(roots, BEHAVIOR["folder"], line_file(kind, name))
    document = LineText.read(path, COMMENT)
    before = {problem["message"] for problem in inspect(document)[1]}
    for operation in operations:
        edit(document, operation)
    items, problems = inspect(document)
    errors = [problem for problem in problems if problem["level"] == "error"]
    result = {"file": str(path), "items": items, "problems": problems, "changed": bool(operations)}
    result["new_problems"] = [problem for problem in problems if problem["message"] not in before]
    if kind == "schedule":
        used = {item["name"].casefold() for item in items}
        result.update(restart=MESSAGES["restart"], map_reason=MESSAGES["schedule_map"], free=[item for item in names("schedules") if item.casefold() not in used])
    else:
        result.update(condition=SELECTOR["condition"], operator=SELECTOR["opposite_operator"], fraction=SELECTOR["fraction"], states=names("states"))
    if output:
        if errors:
            raise ValueError(f"Line {errors[0]['line']}: {errors[0]['message']}. Not saved: the game would stop on this file.")
        saved = save_path(output, BEHAVIOR["folder"], line_file(kind, name), path)
        saved.write_bytes(document.data())
        result["written"] = [str(saved)]
    return result


def selector_choices(npc_class=""):
    """Selector names for a class: the ones every NPC has, then the class-qualified ones; those of npc_class first."""
    rows = [{"name": name, "class": name.split("::")[0] if "::" in name else ""} for name in names("selectors")]
    wanted = npc_class.casefold()
    return sorted(rows, key=lambda row: (row["class"].casefold() != wanted if row["class"] else False, bool(row["class"]), row["name"]))
