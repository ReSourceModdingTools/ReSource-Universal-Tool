"""A dialogue mod from 1 JSON document: tables, conversations, switched-off lines and the triggers that play them.

Every function, callback, enum value and constant is checked against the installed game scripts.
"""

import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import dialogue_tables as tables
from script_index import ScriptIndex

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "foundation/scripts"))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402
import rut_job_log  # noqa: E402
import universal_mod_files as modfiles  # noqa: E402
from universal_reconnect import lint_squirrel, sq_float, sq_str  # noqa: E402

RULES = tables.RULES
FORMAT = "resource-dialogue-v1"
MARKER = "rutdialogue.json"
PAK_FOLDER = "paks/Win64"
DOCUMENT_KEYS = {"schema", "mod", "name", "description", "author", "version", "tables", "conversations", "disabled_lines", "triggers"}
TRIGGER_KEYS = {"name", "callback", "side", "if", "chance", "cooldown", "per", "play"}
KEYWORDS = {"true", "false", "null", "in", "not", "expect", "string", "int", "float", "bool", "entity", "var", "vector", "asset"}


def new_document(mod):
    error = modfiles.mod_id_error(mod)
    if error:
        raise ValueError(error)
    return {"schema": FORMAT, "mod": mod, "tables": [], "conversations": [], "disabled_lines": [], "triggers": []}


def load_document(path):
    """The document with every table file read; table paths start from the document's folder."""
    path = Path(path)
    doc = json.loads(path.read_text(encoding="utf-8-sig"))
    if not isinstance(doc, dict) or doc.get("schema") != FORMAT:
        raise ValueError(f"{path} is not a {FORMAT} document")
    unknown = set(doc) - DOCUMENT_KEYS
    if unknown:
        raise ValueError("Unknown document keys: " + ", ".join(sorted(unknown)))
    error = modfiles.mod_id_error(doc.get("mod"))
    if error:
        raise ValueError(error)
    for key in ("tables", "conversations", "disabled_lines", "triggers"):
        if not isinstance(doc.setdefault(key, []), list):
            raise ValueError(f'"{key}" must be a list')
    loaded, routes = [], set()
    for row in doc["tables"]:
        if not isinstance(row, dict) or not isinstance(row.get("file"), str) or set(row) - {"file", "route"}:
            raise ValueError('A table needs "file" and can have "route"')
        file = path.parent / row["file"]
        route = row.get("route") or f"datatable/{modfiles.normalized_mod_id(doc['mod']).lower()}/{Path(row['file']).stem}.rpak"
        if not re.fullmatch(r"datatable/[\w./-]+\.rpak", route) or ".." in route.split("/"):
            raise ValueError(f'"{route}" is not a datatable path such as datatable/my_lines.rpak')
        if route.casefold() in routes:
            raise ValueError(f'2 tables use the path "{route}"')
        routes.add(route.casefold())
        loaded.append({"file": str(file), "route": route, "table": tables.read_table(file)})
    return doc, loaded


class Writer:
    """Checks document values against 1 side of the scripts and turns them into Squirrel."""

    def __init__(self, index, lines, complete):
        self.index, self.lines, self.complete = index, lines, complete
        self.warnings = []

    def expression(self, text, names=()):
        """A script expression that only uses names the scripts or the callback know."""
        if not isinstance(text, str) or not text.strip():
            raise ValueError("An expression is empty")
        bare = re.sub(r'"(?:\\.|[^"\\\n])*"', '""', text)
        if re.search(r'[;{}\n\r]|//|/\*|#', bare) or bare.count('"') % 2 or lint_squirrel(text):
            raise ValueError(f'"{text}" is not a single expression')
        for match in re.finditer(r"(?<![\w.])([A-Za-z_]\w*)\s*(\()?(?:\.\s*(\w+))?", bare):
            name, call, member = match.groups()
            if name in names or name in KEYWORDS:
                continue
            if call:
                if name not in self.index.functions and name not in self.index.called:
                    raise ValueError(f"{name} is not a {self.index.side} function in the game scripts")
            elif name in self.index.enums:
                if member not in self.index.enums[name]:
                    raise ValueError(f"{name} has no value {member}")
            elif name not in self.index.words:
                raise ValueError(f"{name} is not known here")
        return text.strip()

    def value(self, value, param, names):
        kind = param.type
        if isinstance(value, dict):
            if set(value) != {"expr"}:
                raise ValueError(f'{param.name}: write {{"expr": "..."}}')
            return self.expression(value["expr"], names)
        if isinstance(value, bool):
            if kind not in ("bool", "var"):
                raise ValueError(f"{param.name} must be {kind}")
            return "true" if value else "false"
        if isinstance(value, (int, float)):
            if kind == "float":
                return sq_float(value)
            if kind not in ("int", "var") or value != int(value):
                raise ValueError(f"{param.name} must be {kind}")
            return str(int(value))
        if isinstance(value, list) and kind == "array<string>" and all(isinstance(v, str) for v in value):
            return "[ " + ", ".join(map(sq_str, value)) + " ]" if value else "[]"
        if not isinstance(value, str):
            raise ValueError(f"{param.name} must be {kind}")
        if kind == "string":
            if param.name in RULES["line_parameters"] and value not in self.lines:
                text = f'"{value}" is not a known line or conversation'
                if self.complete:
                    raise ValueError(text)
                self.warnings.append(text + ". Add the stock tables with --stock-table to check it.")
            return sq_str(value)
        if kind == "asset":
            return "$" + sq_str(value)
        return self.expression(value, names)

    def function(self, name):
        if name not in self.index.functions:
            raise ValueError(f"{name} is not a global {self.index.side} function in the game scripts")
        return self.index.functions[name]

    def arguments(self, function, given, names, skip=None):
        """Argument texts in order. skip: (parameter, text) already decided."""
        if not isinstance(given, dict):
            raise ValueError(f'{function.name}: "args" must be named by parameter')
        known = [row.name for row in function.params]
        unknown = [name for name in given if name not in known]
        if unknown:
            raise ValueError(f"{function.name} has no parameter {', '.join(unknown)}; it takes {', '.join(known)}")
        last = max((i for i, row in enumerate(function.params) if row.name in given or (skip and row is skip[0])), default=-1)
        out = []
        for index, row in enumerate(function.params):
            if skip and row is skip[0]:
                out.append((row, skip[1]))
            elif row.name in given:
                out.append((row, self.value(given[row.name], row, names)))
            elif row.default is None:
                raise ValueError(f"{function.name} needs {row.name} ({row.type})")
            elif index < last:
                out.append((row, row.default))
        return out


def _call(name, arguments):
    return f"{name}( {', '.join(arguments)} )" if arguments else f"{name}()"


def _trigger(writer, trigger, number, prefix):
    """(callback function text, registration line) of 1 trigger on the writer's side."""
    hook = trigger["callback"]
    callbacks = writer.index.callbacks()
    if hook["function"] not in callbacks:
        raise ValueError(f"{hook['function']} is not a {writer.index.side} callback in the game scripts")
    function, slot, params = callbacks[hook["function"]]
    names = {row.name for row in params}
    own = f"{prefix}_Trigger{number}"
    register = _call(
        function.name, [text for _, text in writer.arguments(function, hook.get("args", {}), (), (slot, own))]
    )
    body = []
    if trigger.get("if"):
        body += [f"\tif ( !( {writer.expression(trigger['if'], names)} ) )", "\t\treturn", ""]
    if "chance" in trigger:
        body += [f"\tif ( RandomFloat( 1.0 ) >= {sq_float(trigger['chance'])} )", "\t\treturn", ""]
    if trigger.get("cooldown"):
        key = sq_str(str(number))
        if trigger.get("per"):
            body += [f"\tentity owner_ = {writer.expression(trigger['per'], names)}", "\tif ( !IsValid( owner_ ) )", "\t\treturn"]
            key += ' + "_" + string( owner_.GetEncodedEHandle() )'
        body += [
            f"\tstring key_ = {key}",
            "\tif ( ( key_ in file.nextTime ) && Time() < file.nextTime[ key_ ] )",
            "\t\treturn",
            f"\tfile.nextTime[ key_ ] <- Time() + {sq_float(trigger['cooldown'])}",
            "",
        ]
    for step, play in enumerate(trigger["play"]):
        target = writer.function(play["function"])
        checks, values = [], []
        for at, (row, text) in enumerate(writer.arguments(target, play.get("args", {}), names)):
            if row.type == "entity" and text != "null":
                local = f"entity{step}_{at}"
                body.append(f"\tentity {local} = {text}")
                checks.append(f"IsValid( {local} )")
                if row.name in RULES["player_parameters"]:
                    checks.append(f"{local}.IsPlayer()")
                text = local
            values.append(text)
        call = ("thread " if play.get("thread") else "") + _call(target.name, values)
        body += [f"\tif ( {' && '.join(checks)} )", f"\t\t{call}"] if checks else [f"\t{call}"]
    signature = ", ".join(f"{row.type} {row.name}" for row in params)
    head = f"void function {own}( {signature} )" if signature else f"void function {own}()"
    return "\n".join([head, "{", *body, "}"]), register


def _check_trigger(trigger):
    if not isinstance(trigger, dict) or set(trigger) - TRIGGER_KEYS:
        raise ValueError("known keys are " + ", ".join(sorted(TRIGGER_KEYS)))
    hook, plays = trigger.get("callback"), trigger.get("play")
    if not isinstance(hook, dict) or not isinstance(hook.get("function"), str) or set(hook) - {"function", "args"}:
        raise ValueError('"callback" needs a "function" and can have "args"')
    if not isinstance(plays, list) or not plays:
        raise ValueError('"play" needs at least 1 function')
    for play in plays:
        if not isinstance(play, dict) or not isinstance(play.get("function"), str) or set(play) - {"function", "args", "thread"}:
            raise ValueError('a "play" row needs a "function" and can have "args" and "thread"')
    for key, top in (("chance", 1), ("cooldown", float("inf"))):
        value = trigger.get(key, 0)
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not 0 <= value <= top or value == float("inf"):
            raise ValueError(f'"{key}" must be a number from 0' + (f" to {top}" if top == 1 else ""))
    if trigger.get("per") and not trigger.get("cooldown"):
        raise ValueError('"per" needs a "cooldown"')
    if trigger.get("side") not in (None, *RULES["sides"]):
        raise ValueError(f'"side" is {" or ".join(RULES["sides"])}')


def _sides(trigger, indexes):
    """Sides on which the callback and every played function exist."""
    wanted = [trigger["side"]] if trigger.get("side") else list(indexes)
    need = [play["function"] for play in trigger["play"]]
    fits = [
        side
        for side in wanted
        if trigger["callback"]["function"] in indexes[side].callbacks()
        and all(name in indexes[side].functions for name in need)
    ]
    if not fits:
        where = {
            name: [side for side in indexes if name in indexes[side].functions] or ["no side"]
            for name in (trigger["callback"]["function"], *need)
        }
        raise ValueError(
            "the callback and the functions are not on the same side: "
            + ", ".join(f"{name} is on {' and '.join(found)}" for name, found in where.items())
        )
    return fits


def generate(doc, loaded, game, *, stock=(), events=None):
    """Files, tables to pack, errors and warnings of the mod. Writes nothing."""
    indexes = {side: ScriptIndex(game, side, RULES) for side in RULES["sides"]}
    first = indexes[RULES["sides"][0]]
    errors, warnings = [], []
    names = RULES["functions"]
    stock_lines = {}
    for path in stock:
        for row in tables.read_table(path)["rows"]:
            if row.get("name"):
                stock_lines[row["name"]] = Path(path).name
    taken, register = dict(stock_lines), []
    voices = None
    if events is not None:
        voices = tables.find_voices([tables.read_table(p) for p in stock] + [row["table"] for row in loaded], events)
    for row in loaded:
        report = tables.check_table(row["table"], index=first, events=events, voices=voices, taken=taken)
        label = Path(row["file"]).name
        errors += [f"{label}: {text}" for text in report["errors"]]
        warnings += [f"{label}: {text}" for text in report["warnings"]]
        if not row["table"]["rows"]:
            errors.append(f"{label}: the table has no rows")
        if report["kind"] and RULES["tables"][report["kind"]]["register"]:
            register.append(f"\t{names['register_table']}( ${sq_str(row['route'])} )")
            taken.update({line["name"]: label for line in row["table"]["rows"] if line["name"]})
        elif report["kind"]:
            warnings.append(
                f"{label}: the game loads this table by its own path, so it only works at the stock path "
                f"(now {row['route']}). Replacing a stock table from a mod is not tested."
            )
    conversations = set()
    for number, row in enumerate(doc["conversations"], 1):
        try:
            if not isinstance(row, dict) or not isinstance(row.get("name"), str) or not row["name"]:
                raise ValueError("needs a name")
            if row["name"] in conversations:
                raise ValueError(f'"{row["name"]}" is defined twice')
            if row["name"] in first.string_arguments(names["register_conversation"]):
                raise ValueError(f'"{row["name"]}" is already a game conversation')
            function = Writer(first, {}, False).function(names["register_conversation"])
            keys = [param.name for param in function.params]
            given = {keys[0]: row["name"], **{key: value for key, value in row.items() if key != "name"}}
            # The name is new here, so it is not looked up as a line.
            writer = Writer(first, {row["name"]}, True)
            values = [text for _, text in writer.arguments(function, given, ())]
            register.append("\t" + _call(function.name, values))
            conversations.add(row["name"])
        except ValueError as error:
            errors.append(f"Conversation {number}: {error}")
    lines = {*taken, *conversations, *first.string_arguments(names["register_conversation"])}
    if doc["disabled_lines"]:
        if not all(isinstance(line, str) and line for line in doc["disabled_lines"]):
            errors.append("Switched-off lines must be names")
        else:
            gone = [line for line in doc["disabled_lines"] if line not in lines]
            if gone:
                (errors if stock else warnings).append("Switched-off lines that are not known: " + ", ".join(gone))
            register.append(f"\t{names['disable_lines']}( [ {', '.join(map(sq_str, doc['disabled_lines']))} ] )")
    for name, used in ((names["register_table"], loaded), (names["disable_lines"], doc["disabled_lines"])):
        if used and any(name not in index.functions for index in indexes.values()):
            errors.append(f"{name} is not in the game scripts")
    prefix = "RUTDialogue_" + modfiles.normalized_mod_id(doc["mod"])
    blocks = {side: [] for side in indexes}
    hooks = {side: [] for side in indexes}
    for number, trigger in enumerate(doc["triggers"], 1):
        try:
            _check_trigger(trigger)
            for side in _sides(trigger, indexes):
                writer = Writer(indexes[side], lines, bool(stock))
                text, hook = _trigger(writer, trigger, number, prefix)
                blocks[side].append((f"// {' '.join(str(trigger['name']).split())}\n" if trigger.get("name") else "") + text)
                hooks[side].append("\t" + hook)
                warnings += [f"Trigger {number}: {text}" for text in writer.warnings if f"Trigger {number}: {text}" not in warnings]
        except ValueError as error:
            errors.append(f"Trigger {number}: {error}")
    script = ["// Generated by ReSource Universal Tool: dialogue tables, conversations and triggers."]
    for side in indexes:
        script += [f"#if {side}", f"global function {modfiles.mod_init_callback(doc['mod'], side)}", "#endif"]
    script += ["", "struct", "{", "\ttable< string, float > nextTime", "} file", ""]
    # Both sides register in the same order, because lines and conversations are sent by number.
    script += [f"void function {prefix}_Register()", "{", *register, "}", ""]
    for side in indexes:
        script += [f"#if {side}", f"void function {modfiles.mod_init_callback(doc['mod'], side)}()", "{", f"\t{prefix}_Register()"]
        script += [*hooks[side], "}", ""]
        for block in blocks[side]:
            script += [block, ""]
        script += ["#endif", ""]
    script = "\n".join(script)
    errors += ["Generated script: " + text for text in lint_squirrel(script)]
    name = modfiles.normalized_mod_id(doc["mod"]).lower()
    path = f"rut/sh_{name}_dialogue.gnut"
    files = {
        "mod.vdf": modfiles.mod_vdf(
            {
                "name": doc.get("name") or doc["mod"],
                "id": doc["mod"],
                "description": doc.get("description") or "Dialogue made with ReSource Universal Tool",
                "author": doc.get("author") or "ReSource",
                "version": doc.get("version") or "1.0.0",
            }
        ),
        f"{modfiles.SCRIPT_ROOT}/scripts.rson": modfiles.scripts_rson([(" || ".join(indexes), [path])]),
        f"{modfiles.SCRIPT_ROOT}/{path}": script,
    }
    if loaded:
        files[f"{PAK_FOLDER}/preload.rson"] = f"Paks:\n[\n    {name}_dialogue.rpak\n]\n"
    return {"ok": not errors, "errors": errors, "warnings": warnings, "files": files, "pak": f"{name}_dialogue"}


@rut_job_log.tracked('dialogue tables', name=1)
def pack_tables(loaded, name, target):
    """Pack the tables into 1 RPak with RePackage."""
    packer = rut_paths.ROOT / "modules/RePackage/repackage/bin/RePackage.exe"
    if not packer.is_file():
        raise ValueError(f"RePackage not found: {packer}")
    with tempfile.TemporaryDirectory(prefix="rut-dialogue-") as temp:
        temp = Path(temp)
        for row in loaded:
            source = temp / "assets" / Path(row["route"]).with_suffix(".csv")
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_bytes(tables.table_text(row["table"]).encode("utf-8"))
        recipe = temp / "build.json"
        document = {
            "name": name,
            "version": 8,
            "keepDevOnly": True,
            "assetsDir": str(temp / "assets"),
            "outputDir": str(temp / "packed"),
            "files": [{"_type": "dtbl", "_path": row["route"]} for row in loaded],
        }
        recipe.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
        done = subprocess.run(
            [str(packer), str(recipe)],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            errors="replace",
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        packed = temp / "packed" / (name + ".rpak")
        if done.returncode or not packed.is_file():
            raise ValueError("The tables could not be packed: " + ((done.stderr + done.stdout).strip()[-2000:] or f"exit {done.returncode}"))
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(packed, target)


def export(doc, loaded, game, out, *, stock=(), events=None):
    """Write the mod to out/<mod id>. Replaces only the files an earlier export wrote."""
    result = generate(doc, loaded, game, stock=stock, events=events)
    if not result["ok"]:
        return {key: result[key] for key in ("ok", "errors", "warnings")} | {"written": []}
    root = Path(out).resolve() / doc["mod"]
    previous = []
    if root.exists() and any(root.iterdir()):
        try:
            marker = json.loads((root / MARKER).read_text(encoding="utf-8"))
            previous = marker["files"] if marker.get("format") == FORMAT else None
        except (OSError, ValueError, KeyError):
            previous = None
        if previous is None:
            raise ValueError(f"{root} has files that were not made here. Choose another folder or mod id.")
    root.parent.mkdir(parents=True, exist_ok=True)
    with rut_scratch.TemporaryDirectory(prefix=".rut-dialogue-", dir=root.parent) as stage:
        stage = Path(stage)
        modfiles.write_tree(stage, result["files"])
        if loaded:
            pack_tables(loaded, result["pak"], stage / PAK_FOLDER / (result["pak"] + ".rpak"))
        files = sorted(path.relative_to(stage).as_posix() for path in stage.rglob("*") if path.is_file())
        modfiles.write_tree(stage, {MARKER: json.dumps({"format": FORMAT, "files": files, "document": doc}, indent=2) + "\n"})
        for relative in previous:
            old = (root / relative).resolve()
            if old.is_relative_to(root) and old != root and relative not in files:
                old.unlink(missing_ok=True)
        for relative in (*files, MARKER):
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            os.replace(stage / relative, target)
    return {
        "ok": True,
        "errors": [],
        "warnings": result["warnings"],
        "mod": str(root),
        "written": [str(root / relative) for relative in files],
    }
