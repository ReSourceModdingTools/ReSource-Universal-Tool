"""resource_universal dialogue: dialogue tables, conversations and battle chatter triggers. JSON on stdout."""

import argparse
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dialogue_mod  # noqa: E402
import dialogue_tables as tables  # noqa: E402
from script_index import ScriptIndex  # noqa: E402

RULES = tables.RULES


def _host():
    return str(dialogue_mod.rut_paths.HOST)


def _run(arguments):
    done = subprocess.run(
        arguments,
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    )
    if done.returncode:
        raise ValueError((done.stderr or done.stdout).strip()[-2000:] or f"exit {done.returncode}")
    return done.stdout


def _edits(text):
    if not text:
        return []
    value = json.loads(Path(text[1:]).read_text(encoding="utf-8-sig") if text.startswith("@") else text)
    if not isinstance(value, list):
        raise ValueError("Edits must be a JSON list")
    return value


def _events(bank):
    if not bank:
        return None
    from universal_map_audio_names import bank_events

    return bank_events(_host(), bank)


def _game(args):
    if not args.game:
        raise ValueError("Name the game folder with --game")
    return Path(args.game)


def _need(args, *names):
    for name in names:
        if not getattr(args, name):
            raise ValueError(f"Name --{name}")


def stock_export(game, route, out):
    """Export a stock datatable by its path. RPaks keep only the hash of the path."""
    from universal_relocalize import string_to_guid

    guid = string_to_guid(route)
    # The common packages hold the shared tables, so they are read first. Every other package follows.
    packages = sorted((game / "paks/Win64").glob("*.rpak"), key=lambda p: (not p.name.startswith("common"), p.name))
    failed = []
    for package in packages:
        try:
            assets = json.loads(_run([_host(), "list", str(package), "--type", "dtbl"])).get("assets", [])
        except ValueError as error:
            failed.append(f"{package.name}: {error}")
            continue
        if any(int(row["guid"], 16) == guid for row in assets):
            _run([_host(), "export", str(package), "--guid", f"{guid:#x}", "--out", str(out)])
            found = sorted(Path(out).rglob("*.csv"))
            if not found:
                raise ValueError(f"{route} was exported from {package.name} without a CSV file")
            return {"route": route, "package": package.name, "file": str(found[0])}
    raise ValueError(f"No package has {route}" + (". Not readable: " + "; ".join(failed) if failed else ""))


def _signature(function):
    return [
        {"name": row.name, "type": row.type, **({"default": row.default} if row.default is not None else {})}
        for row in function.params
    ]


def catalog(game, find):
    """Everything a document can use, read from the installed scripts."""
    words = find.casefold().split()
    out = {"callbacks": {}, "play": {}, "priorities": {}}
    for side in RULES["sides"]:
        index = ScriptIndex(game, side, RULES)
        for name, (function, slot, params) in index.callbacks().items():
            if all(word in name.casefold() for word in words):
                row = out["callbacks"].setdefault(name, {"sides": [], "file": function.file})
                row["sides"].append(side)
                row["args"] = [item for item in _signature(function) if item["name"] != slot.name]
                row["gives"] = [{"name": item.name, "type": item.type} for item in params]
        for group, files in RULES["play_files"].items():
            for name, function in index.functions.items():
                if function.file in files and all(word in name.casefold() for word in words):
                    row = out["play"].setdefault(group, {}).setdefault(name, {"sides": [], "file": function.file})
                    row["sides"].append(side)
                    row["args"] = _signature(function)
        for use in RULES["priority_constants"]:
            out["priorities"].setdefault(use, {}).update(tables.priorities(index, use))
    return out


def run(args):
    if args.action == "schema":
        return {"document": dialogue_mod.FORMAT, "tables": RULES["tables"], "columnTypes": RULES["column_types"]}
    if args.action == "catalog":
        return catalog(_game(args), args.find)
    if args.action == "new":
        _need(args, "mod", "out")
        with Path(args.out).open("x", encoding="utf-8", newline="\n") as file:
            file.write(json.dumps(dialogue_mod.new_document(args.mod), indent=2) + "\n")
        return {"document": str(Path(args.out).resolve())}
    if args.action == "stock":
        _need(args, "file", "out")
        return stock_export(_game(args), args.file, args.out)
    if args.action == "table-new":
        _need(args, "out")
        table = tables.apply_edits(tables.new_table(args.kind), _edits(args.edits))
        with Path(args.out).open("x", encoding="utf-8", newline="") as file:
            file.write(tables.table_text(table))
        return {"file": str(Path(args.out).resolve()), **table}
    _need(args, "file")
    if args.action == "table":
        table = tables.read_table(args.file)
        if args.edits:
            table = tables.apply_edits(table, _edits(args.edits))
        index = ScriptIndex(_game(args), RULES["sides"][0], RULES) if args.game else None
        events, voices = _events(args.bank), None
        if events is not None:
            voices = tables.find_voices([table, *map(tables.read_table, args.stock_table or ())], events)
        report = tables.check_table(table, index=index, events=events, voices=voices)
        if args.out:
            if report["errors"]:
                raise ValueError("Not saved. " + "; ".join(report["errors"]))
            target = Path(args.out).resolve()
            if args.game and target.is_relative_to(Path(args.game).resolve()):
                raise ValueError("Save the table outside the game folder")
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(tables.table_text(table).encode("utf-8"))
            report["file"] = str(target)
        if index:
            report["priorities"] = tables.priorities(index)
        return {**table, **report}
    doc, loaded = dialogue_mod.load_document(args.file)
    options = {"stock": args.stock_table or (), "events": _events(args.bank)}
    if args.action == "check":
        result = dialogue_mod.generate(doc, loaded, _game(args), **options)
        return {key: result[key] for key in ("ok", "errors", "warnings", "files")}
    _need(args, "out")
    return dialogue_mod.export(doc, loaded, _game(args), args.out, **options)


def main(argv=None):
    parser = argparse.ArgumentParser(prog="dialogue", description=__doc__)
    parser.add_argument("action", choices=["schema", "catalog", "new", "stock", "table-new", "table", "check", "export"])
    parser.add_argument("file", nargs="?", help="table CSV, dialogue document, or for stock the datatable path")
    parser.add_argument("--game", help="game folder")
    parser.add_argument("--mod", help="new: mod id")
    parser.add_argument("--kind", choices=list(RULES["tables"]), default="dialogue", help="table-new: kind of table")
    parser.add_argument("--edits", help="JSON list of table edits, or @file")
    parser.add_argument("--bank", help="Miles bank or bank folder: also check that every line has its event")
    parser.add_argument("--stock-table", action="append", help="exported stock table: known lines and voices; repeatable")
    parser.add_argument("--find", default="", help="catalog: words in the function name")
    parser.add_argument("--out", help="file or folder to write")
    args = parser.parse_args(argv)
    try:
        result = {"schema": dialogue_mod.FORMAT, "status": "ok", **run(args)}
    except (OSError, ValueError) as error:
        result = {"schema": dialogue_mod.FORMAT, "status": "error", "error": str(error)}
    if result.get("ok") is False:
        result["status"] = "error"
    print(json.dumps(result, indent=2))
    return 0 if result["status"] == "ok" else 1


if __name__ == "__main__":
    raise SystemExit(main())
