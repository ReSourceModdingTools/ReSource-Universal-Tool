"""Event variant sets: every name the Season 3 engine can pick in place of 1 event.

The engine joins event + team suffix + environment suffix. The environment suffixes are read from the
game's environments.rson; the facts fixed in the executable are in event_variants.json.
"""

import copy
import json
from pathlib import Path
import re

RULES = json.loads(Path(__file__).with_suffix(".json").read_text(encoding="utf-8"))
ENEMY = RULES["enemy_suffix"]
TOKEN = re.compile(r'\s+|//[^\n]*|/\*.*?\*/|"((?:\\.|[^"\\])*)"|([{}\[\]:,])|([^\s{}\[\]:,"]+)', re.S)


def _tokens(text):
    at, out = 0, []
    while at < len(text):
        match = TOKEN.match(text, at)
        if not match:
            raise ValueError(f"Unreadable text at line {text.count(chr(10), 0, at) + 1}")
        if match.group(1) is not None:
            out.append(("text", match.group(1)))
        elif match.group(2):
            if match.group(2) != ",":
                out.append(("mark", match.group(2)))
        elif match.group(3):
            out.append(("text", match.group(3)))
        at = match.end()
    return out


def parse_rson(text):
    """Top-level RSON objects as a list; every value stays text."""
    tokens = _tokens(text.lstrip("\ufeff"))
    at = 0

    def take(kind, mark=None):
        nonlocal at
        if at >= len(tokens) or tokens[at][0] != kind or (mark and tokens[at][1] != mark):
            found = tokens[at][1] if at < len(tokens) else "the end of the file"
            raise ValueError(f"Expected {mark or 'a name or value'}, found {found}")
        at += 1
        return tokens[at - 1][1]

    def peek(mark):
        return at < len(tokens) and tokens[at] == ("mark", mark)

    def value():
        if peek("{"):
            return block()
        if peek("["):
            take("mark", "[")
            rows = []
            while not peek("]"):
                rows.append(value())
            take("mark", "]")
            return rows
        return take("text")

    def block():
        take("mark", "{")
        row = {}
        while not peek("}"):
            key = take("text")
            take("mark", ":")
            row[key] = value()
        take("mark", "}")
        return row

    rows = []
    while at < len(tokens):
        rows.append(block())
    return rows


def environment_file(roots):
    """The first environments.rson of the given mod or game folders."""
    for root in roots:
        for base in (Path(root) / "platform", Path(root)):
            path = base / RULES["environments"]
            if path.is_file():
                return path
    raise ValueError("No " + RULES["environments"] + " in " + ", ".join(map(str, roots)))


def environment_table(text):
    """Environments with their inherited suffix lists, and the suffix catalog the engine builds from them."""
    default = RULES["default_environment"]
    limits, known, order, warnings = RULES["limits"], {}, [], []
    suffixes = {}
    for row in parse_rson(text):
        name = row.get("name")
        if not isinstance(name, str) or not name:
            raise ValueError("An environment has no name")
        if not order and name != default:
            raise ValueError(f'The first environment must be "{default}", found "{name}"')
        if name in known:
            raise ValueError(f'Environment "{name}" is defined twice')
        parent = row.get("inherit", default if order else None)
        if parent is not None and parent not in known:
            raise ValueError(f'Environment "{name}" inherits "{parent}", which is not defined before it')
        own = row.get("emitter_suffixes", known[parent] if parent else [])
        if not isinstance(own, list) or not all(isinstance(item, str) and item for item in own):
            raise ValueError(f'Environment "{name}" has an unreadable emitter_suffixes list')
        if len(own) > limits["suffixes_per_environment"]:
            raise ValueError(f'Environment "{name}" has {len(own)} suffixes, the engine reads {limits["suffixes_per_environment"]}')
        for item in own:
            if len(item.encode()) >= RULES["suffix_bytes"]:
                raise ValueError(f'Suffix "{item}" is longer than the engine keeps ({RULES["suffix_bytes"] - 1} characters)')
            suffixes.setdefault(item.casefold(), item)
        known[name] = own
        order.append(name)
    if not order:
        raise ValueError("The environment file is empty")
    for count, key in ((len(order), "environments"), (len(suffixes), "unique_suffixes")):
        if count > limits[key]:
            raise ValueError(f'The file has {count} {key.replace("_", " ")}, the engine reads {limits[key]}')
    catalog = [team + item for item in (*suffixes.values(), "") for team in ("", ENEMY)]
    shared = {}
    for index, item in enumerate(catalog):
        shared.setdefault(index % RULES["mask_bits"], []).append(item)
    clashes = [group for group in shared.values() if len(group) > 1]
    if clashes:
        warnings.append(
            f'{len(catalog)} name combinations share {RULES["mask_bits"]} bits in the engine, so these can be '
            "mistaken for each other: " + "; ".join(", ".join(item or "(plain)" for item in group) for group in clashes)
        )
    return {
        "environments": {name: known[name] for name in order},
        "suffixes": list(suffixes.values()),
        "catalog": catalog,
        "clashes": clashes,
        "warnings": warnings,
    }


def load_table(roots):
    path = environment_file(roots)
    try:
        table = environment_table(path.read_text(encoding="utf-8-sig", errors="replace"))
    except ValueError as error:
        raise ValueError(f"{path}: {error}") from error
    return {**table, "file": str(path)}


def search_order(table, environment, enemy):
    """Suffixes in the order the engine tries them; the plain name is last."""
    names = {name.casefold(): name for name in table["environments"]}
    if environment.casefold() not in names:
        raise ValueError(f'No environment named "{environment}"')
    order = []
    for item in (*table["environments"][names[environment.casefold()]], ""):
        order += [ENEMY + item, item] if enemy else [item]
    return order


def resolve(names, event, table, environment, enemy):
    """The event the engine plays for an emitter in this environment."""
    present = {name.casefold(): name for name in names}
    if event.casefold() not in present:
        raise ValueError(f'No event named "{event}"')
    order = search_order(table, environment, enemy)
    return {
        "event": event,
        "environment": environment,
        "enemy": enemy,
        "tried": [event + item for item in order],
        "plays": next(present[(event + item).casefold()] for item in order if (event + item).casefold() in present),
    }


def wanted_suffixes(table, environments=None, suffixes=None, enemy=True, friendly=True):
    """Catalog suffixes for a set, limited to some environments or environment suffixes when given."""
    allowed = None
    if environments or suffixes:
        allowed = set()
        for name in environments or ():
            allowed.update(item.casefold() for item in search_order(table, name, False))
        known = {item.casefold() for item in table["suffixes"]}
        for item in suffixes or ():
            if item.casefold() not in known:
                raise ValueError(f'No environment uses the suffix "{item}"')
            allowed.add(item.casefold())
        allowed.add("")
    chosen = []
    for index, item in enumerate(table["catalog"]):
        is_enemy = bool(index % 2)
        environment = item[len(ENEMY):] if is_enemy else item
        if not item or not (enemy if is_enemy else friendly):
            continue
        if allowed is None or environment.casefold() in allowed:
            chosen.append(item)
    return chosen


def variant_report(names, event, table):
    """Which names of the full set exist, and names the engine never builds because the parts are swapped."""
    present = {name.casefold(): name for name in names}
    if event.casefold() not in present:
        raise ValueError(f'No event named "{event}"')
    full = [event + item for item in table["catalog"] if item]
    swapped = {
        (event + item + ENEMY).casefold(): event + ENEMY + item for item in table["suffixes"]
    }
    return {
        "event": present[event.casefold()],
        "present": [present[name.casefold()] for name in full if name.casefold() in present],
        "missing": [name for name in full if name.casefold() not in present],
        "neverPicked": [
            {"event": present[key], "rename": right} for key, right in swapped.items() if key in present
        ],
    }


def build_set(project, event, table, chosen=None, *, mode="copy", overrides=None, replace=False):
    """Add the variant events of 1 event to an editable project. Returns (new project, report).

    copy: every variant is a full copy that can be edited on its own. link: every variant calls the event.
    overrides: {suffix: {action field: value}} for the play actions of the variants whose name has that
    suffix; environment suffixes apply to their enemy variant too, and the full suffix wins.
    """
    if mode not in ("copy", "link"):
        raise ValueError("Mode is copy or link")
    events = project.get("events")
    if not isinstance(events, dict):
        raise ValueError("Choose an editable ReAudition project")
    lookup = {name.casefold(): name for name in events}
    base = lookup.get(event.casefold())
    if base is None:
        raise ValueError(f'The project has no event "{event}". Import a stock event with stock-import first.')
    for item in table["catalog"]:
        if item and base.casefold().endswith(item.casefold()) and base.casefold()[: -len(item)] in lookup:
            raise ValueError(f'"{base}" is already a variant ({item}). Choose the event without the suffix.')
    chosen = wanted_suffixes(table) if chosen is None else chosen
    known = {item.casefold(): item for item in table["catalog"] if item}
    patches = {}
    for suffix, fields in (overrides or {}).items():
        if suffix.casefold() not in known:
            raise ValueError(f'No variant uses the suffix "{suffix}"')
        if not isinstance(fields, dict) or {"layers", "event", "action"} & set(fields):
            raise ValueError(f'The changes for "{suffix}" must be play settings such as gain_db or bus')
        patches[suffix.casefold()] = fields
    if patches and mode == "link":
        raise ValueError("Linked variants play the event itself, so they have no settings of their own. Use copy.")
    result = copy.deepcopy(project)
    source = project["events"][base]
    added, replaced, kept = [], [], []
    for item in chosen:
        name = base + item
        existing = lookup.get(name.casefold())
        if existing and not replace:
            kept.append(existing)
            continue
        variant = {"actions": [{"event": base}]} if mode == "link" else copy.deepcopy(source)
        environment = item[len(ENEMY):] if item.casefold().startswith(ENEMY.casefold()) else item
        for key in dict.fromkeys((ENEMY, environment, item)):
            if key == ENEMY and not item.casefold().startswith(ENEMY.casefold()):
                continue
            for action in variant["actions"]:
                if isinstance(action, dict) and "layers" in action:
                    action.update(copy.deepcopy(patches.get(key.casefold(), {})))
        if existing:
            result["events"][existing] = variant
            replaced.append(existing)
        else:
            result["events"][name] = variant
            added.append(name)
    return result, {
        "event": base,
        "mode": mode,
        "added": added,
        "replaced": replaced,
        "kept": kept,
        "warnings": list(table["warnings"]),
    }
