"""ReAudition command-line authoring for Season 3 Apex Miles banks."""

import argparse
import json
import os
from pathlib import Path
from queue import Empty
import time
import wave
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

from miles_v40_game_bindings import GAME_CONTROLLERS, SCRIPT_SIGNALS, codevalue_route_gain
from miles_v40_pack import build, build_project, checked_name, pcm_info
from miles_s3_mod import export_mod
from reaudition_event_preview import build_stock_preview
import audio_profiles
from rut_scratch import TemporaryDirectory
from reaudition_stock_catalog import load_stock_catalog
from reaudition_stock_workspace import prepare_stock_import, rename_import

DEFAULT_SHIP = audio_profiles.default_banks()


def play_stock(catalog, event, sdk, seconds, silent):
    qualified = catalog.qualified_name(event)
    if not 0 < seconds:
        raise ValueError("Choose a playback limit greater than zero.")
    sdk = sdk or next(
        (folder for folder in catalog.bank.parents if (folder / "mileswin64.dll").is_file()), DEFAULT_SHIP.parent.parent
    )
    session = build_stock_preview(sdk, catalog, silent=silent)
    playing = False
    try:
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            try:
                message = session.messages.get(timeout=max(0, deadline - time.monotonic()))
            except Empty:
                break
            kind = message.get("type")
            if kind == "ready":
                session.send("play", event=event)
            elif kind in ("error", "exited"):
                raise ValueError(message.get("message", "The Miles preview process exited."))
            elif kind == "state" and message.get("event") == event:
                if message.get("state") == "playing":
                    playing = True
                    deadline = time.monotonic() + seconds
                elif message.get("state") == "stopped":
                    return {"event": qualified, "completed": bool(message.get("complete")), "silent": silent}
        if not playing:
            raise ValueError("Miles did not start the event before the startup deadline.")
        return {"event": qualified, "completed": False, "silent": silent}
    finally:
        session.close()


def import_stock(catalog, event, target, assets):
    target = target.resolve()
    initial = target.read_bytes() if target.exists() else None
    data = (
        json.loads(initial.decode("utf-8-sig"))
        if initial is not None
        else {
            "bank": "stock_edits",
            "sources": {},
            "events": {},
        }
    )
    if not isinstance(data, dict) or not all(isinstance(data.get(key), dict) for key in ("sources", "events")):
        raise ValueError("Choose an editable ReAudition project.")
    prepared = prepare_stock_import(catalog, event, assets or target.parent / "ReVerberate Imports")
    root, events, sources = rename_import(prepared, data["events"], data["sources"])
    data["events"].update(events)
    for key, filename in sources.items():
        try:
            data["sources"][key] = os.path.relpath(filename, target.parent)
        except ValueError:
            data["sources"][key] = filename
    target.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="reverberate-import-", dir=target.parent) as temp:
        staged = Path(temp) / "project.json"
        staged.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
        if initial is None:
            os.link(staged, target)
        elif target.read_bytes() == initial:
            rut_scratch.replace(staged, target)
        else:
            raise ValueError(f"The project changed during import. Files are in {prepared.report.parent}.")
    return {
        "project": str(target),
        "event": root,
        "events": len(events),
        "sources": len(sources),
        "reviewCount": prepared.warning_count,
        "report": str(prepared.report),
    }


def variants(args):
    """List, build or resolve the names the engine can pick in place of 1 event."""
    import event_variants as sets

    table = sets.load_table(args.root or [DEFAULT_SHIP.parents[1]])
    result = {"environmentFile": table["file"], "suffixes": table["suffixes"], "warnings": table["warnings"]}
    if args.action == "suffixes":
        return {**result, "environments": table["environments"], "catalog": table["catalog"]}
    if not args.project or not args.event:
        raise ValueError("Name the project and the event.")
    original = args.project.read_bytes()
    data = json.loads(original.decode("utf-8-sig"))
    if not isinstance(data, dict) or not isinstance(data.get("events"), dict):
        raise ValueError("Choose an editable ReAudition project.")
    if args.action == "list":
        return {**result, **sets.variant_report(data["events"], args.event, table)}
    if args.action == "resolve":
        names = args.environment or list(table["environments"])
        rows = [
            sets.resolve(data["events"], args.event, table, name, enemy)
            for name in names
            for enemy in (False, True)
        ]
        return {**result, "picks": rows}
    chosen = sets.wanted_suffixes(
        table, args.environment, args.suffix, enemy=not args.no_enemy, friendly=not args.only_enemy
    )
    changes = json.loads(args.changes.read_text(encoding="utf-8-sig")) if args.changes else None
    data, report = sets.build_set(
        data, args.event, table, chosen, mode=args.mode, overrides=changes, replace=args.replace
    )
    target = (args.out or args.project).resolve()
    if target != args.project.resolve() and target.parent != args.project.resolve().parent:
        raise ValueError("Save beside the project, because its audio paths start from that folder.")
    if target != args.project.resolve() and target.exists():
        raise ValueError(f"{target} already exists.")
    with TemporaryDirectory(prefix="variants-", dir=target.parent) as temp:
        staged = Path(temp) / "project.json"
        staged.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8", newline="\n")
        if args.project.read_bytes() != original:
            raise ValueError("The project changed while the set was built. Run it again.")
        rut_scratch.replace(staged, target)
    return {**result, **report, "project": str(target)}


def main(argv=None):
    parser = argparse.ArgumentParser(prog="ReAuditionCLI", description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    maps = commands.add_parser("map-events", help="Export a v13 event inventory as an S3 audio mod")
    maps.add_argument("bank", type=Path)
    maps.add_argument("references", type=Path)
    maps.add_argument("--ship", type=Path, required=True)
    maps.add_argument("--name", required=True)
    maps.add_argument("--out", type=Path, required=True)
    legacy = commands.add_parser("source-export", help="Export original retail Miles v13 Bink sources")
    legacy.add_argument("bank", type=Path)
    legacy.add_argument("--out", type=Path, required=True)
    legacy.add_argument("--find", default="")
    legacy.add_argument("--names", type=Path, help="JSON list of exact source names")
    voice = commands.add_parser(
        "voice-lines",
        help="Bring recorded voice lines into Season 3 with a line catalog, beside the untouched stock files",
        description="Reads the source game's bank, picks the lines a rules file can use by what is said in them, "
        "and installs 1 voice bank and its line catalog. What each line says comes from the line index the "
        "rules name, or from --transcripts: this tool has no speech recognition.",
    )
    voice.add_argument("--rules", type=Path, help="Voice rules (default: the shipped voice-rules.json)")
    voice.add_argument("--transcripts", type=Path, help="Tab-separated file name, tags, words (default: the line index)")
    voice.add_argument("--write-index", type=Path, help="Only write a line index, without words, from --transcripts")
    voice.add_argument("--bank", type=Path, help="Source v13 .mbnk (default: the installed game's)")
    voice.add_argument("--language", help="Voice language (default: the first one installed)")
    voice.add_argument("--game", type=Path, help="Season 3 folder (default: the detected install)")
    voice.add_argument("--name", help="Name of the new bank (default: from the rules)")
    voice.add_argument("--catalog", help="Catalog path inside the game folder (default: from the rules)")
    voice.add_argument("--out", type=Path, help="Folder for the reports and a package that waits for its install")
    voice.add_argument("--no-install", action="store_true", help="Build and check only")
    voice.add_argument("--uninstall", action="store_true", help="Remove everything this command installed")
    init = commands.add_parser("init", help="Create an editable JSON project from a WAV")
    init.add_argument("project", type=Path)
    init.add_argument("--wave", type=Path, required=True)
    init.add_argument("--bank", default="custom_foley")
    init.add_argument("--event", default="custom_play")
    init.add_argument(
        "--codevalue-route-gain-db",
        nargs=2,
        type=float,
        metavar=("AT_0", "AT_100"),
        help="Bind game CodeValue to main route gain and generate script entry points",
    )
    for command, help_text in (
        ("export", "Build a project and its bank files"),
        ("package", "Export an installable S3 DEVSDK audio mod"),
        ("validate", "Compile a project into a temporary directory"),
    ):
        edit = commands.add_parser(command, help=help_text)
        edit.add_argument("project", type=Path, help="Same editable JSON project the GUI uses")
        edit.add_argument("--ship", type=Path, default=DEFAULT_SHIP)
        edit.add_argument("--stock-project", type=Path, help="Use an original audio.mprj backup as the export base")
        if command in ("export", "package"):
            edit.add_argument("--out", type=Path, required=True)
    one = commands.add_parser("wav", help="Export a single WAV as an event")
    one.add_argument("wave", type=Path)
    one.add_argument("--ship", type=Path, default=DEFAULT_SHIP)
    one.add_argument("--out", type=Path, required=True)
    one.add_argument("--bank", default="custom_foley")
    one.add_argument("--event", default="custom_play")
    sets = commands.add_parser("variants", help="Build every enemy and environment variant of 1 event")
    sets.add_argument("action", choices=["suffixes", "list", "build", "resolve"])
    sets.add_argument("project", type=Path, nargs="?", help="Editable JSON project")
    sets.add_argument("event", nargs="?", help="Event the set is built from")
    sets.add_argument("--root", action="append", help="Mod or game folder; the first with an environment file is used")
    sets.add_argument("--environment", action="append", help="Only the suffixes of this environment; repeatable")
    sets.add_argument("--suffix", action="append", help="Only this environment suffix; repeatable")
    side = sets.add_mutually_exclusive_group()
    side.add_argument("--no-enemy", action="store_true", help="Leave out the enemy variants")
    side.add_argument("--only-enemy", action="store_true", help="Build only the enemy variants")
    sets.add_argument("--mode", choices=["copy", "link"], default="copy", help="Copy the event or call it")
    sets.add_argument("--changes", type=Path, help="JSON file: suffix to changed play settings")
    sets.add_argument("--replace", action="store_true", help="Rebuild variants that already exist")
    sets.add_argument("--out", type=Path, help="Save as a new project beside this one")
    commands.add_parser("inputs", help="List built-in game RTPC inputs, script signals, and curve targets")
    stock_list = commands.add_parser("stock-list", help="List authored events in an existing Miles project and bank")
    stock_play = commands.add_parser("stock-play", help="Play an authored event through a local Miles preview session")
    stock_import = commands.add_parser("stock-import", help="Copy a stock event into an editable JSON project")
    for stock in (stock_list, stock_play, stock_import):
        stock.add_argument("project", type=Path, help="Miles .mprj file")
        stock.add_argument("bank", type=Path, help="Miles .mbnk file")
        stock.add_argument("--language", default="english")
    stock_list.add_argument("--find", default="", help="Case-insensitive event-name search")
    stock_play.add_argument("event", help="Exact name shown by stock-list")
    stock_play.add_argument("--sdk", type=Path, help="S3 installation folder with the Miles and Bink DLLs")
    stock_play.add_argument("--seconds", type=float, default=15, help="Limit audible preview duration")
    stock_play.add_argument("--silent", action="store_true", help="Use Miles Null Output and zero master volume")
    stock_import.add_argument("event", help="Exact name shown by stock-list")
    stock_import.add_argument("output_project", type=Path, help="Create or update this editable JSON project")
    stock_import.add_argument("--assets", type=Path, help="Directory for copied audio and the import report")
    args = parser.parse_args(argv)
    try:
        if args.command == "variants":
            result = variants(args)
        elif args.command == "map-events":
            from miles_v13_import import export_map_events

            doc = json.loads(args.references.read_text(encoding="utf-8-sig"))
            names = doc.get('events', doc) if isinstance(doc, dict) else doc
            args.out.parent.mkdir(parents=True, exist_ok=True)
            result = export_map_events(args.bank, names, args.ship, args.name, args.out)
        elif args.command == "voice-lines":
            import miles_voice_lines

            if args.uninstall:
                result = miles_voice_lines.uninstall(args.rules, args.game)
            elif args.write_index:
                if not args.transcripts:
                    raise ValueError("Name the transcripts file with --transcripts.")
                spoken, unfinished = miles_voice_lines.read_transcripts(args.transcripts)
                labels = miles_voice_lines.label_lines(miles_voice_lines.load_rules(args.rules), spoken)
                events = miles_voice_lines.write_index(args.write_index, labels)
                result = {"events": events, "unfinishedLines": unfinished, "index": str(args.write_index)}
            else:
                result = miles_voice_lines.deliver(
                    args.transcripts,
                    args.rules,
                    bank=args.bank,
                    language=args.language,
                    game=args.game,
                    name=args.name,
                    catalog_path=args.catalog,
                    out=args.out,
                    install=not args.no_install,
                )
        elif args.command == "source-export":
            from reaudition_legacy_export import export_sources

            names = (
                {name.casefold() for name in json.loads(args.names.read_text(encoding="utf-8-sig"))}
                if args.names
                else None
            )
            report = export_sources(args.bank, args.out, args.find, names)
            result = dict(output=str(args.out.resolve()), sources=len(report["sources"]), version=13)
            if report["failed"]:
                result["failed"] = report["failed"]
        elif args.command in ("stock-list", "stock-play", "stock-import"):
            catalog = load_stock_catalog(args.project, args.bank, args.language)
            if args.command == "stock-play":
                result = play_stock(catalog, args.event, args.sdk, args.seconds, args.silent)
            elif args.command == "stock-import":
                result = import_stock(catalog, args.event, args.output_project, args.assets)
            else:
                words = args.find.casefold().split()
                names = [name for name in catalog.events if all(word in name.casefold() for word in words)]
                result = {
                    "bank": catalog.bank_name,
                    "language": catalog.language,
                    "availableLanguages": catalog.available_languages,
                    "eventCount": len(catalog.events),
                    "events": sorted(names, key=str.casefold),
                }
        elif args.command == "inputs":
            result = dict(
                stockGameControllers=list(GAME_CONTROLLERS),
                gameplayHooks=list(SCRIPT_SIGNALS),
                targets=[
                    "distance_gain_db",
                    "distance_lowpass_hz",
                    "distance_spread",
                    "action gain_db",
                    "action pitch_st",
                    "layer gain_db",
                    "layer pitch_st",
                    "main gain_rtpc",
                    "send gain_rtpc",
                ],
            )
        elif args.command == "wav":
            result = build(args.ship, args.wave, args.out, args.event, args.bank)
        elif args.command == "init":
            bank, event = checked_name(args.bank), checked_name(args.event)
            pcm_info(args.wave)
            action = {"layers": ["source"], "bus": 23}
            manifest = dict(
                bank=bank, sources={"source": str(args.wave.resolve())}, events={event: {"actions": [action]}}
            )
            if args.codevalue_route_gain_db is not None:
                action["route_gain_rtpc"] = codevalue_route_gain(*args.codevalue_route_gain_db)
                manifest["game_bindings"] = {event: {"source": "custom_value"}}
            with args.project.open("x", encoding="utf-8") as file:
                file.write(json.dumps(manifest, indent=2) + "\n")
            result = dict(project=str(args.project.resolve()))
        else:
            data = json.loads(args.project.read_text(encoding="utf-8-sig"))
            if args.command in ("export", "package"):
                exporter = export_mod if args.command == "package" else build_project
                result = exporter(args.ship, data, args.project.parent, args.out, stock_project=args.stock_project)
            else:
                with TemporaryDirectory(prefix="s3-audio-validate-") as directory:
                    result = build_project(
                        args.ship, data, args.project.parent, Path(directory), stock_project=args.stock_project
                    )
                result["valid"] = True
    except (OSError, ValueError, wave.Error) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))
    if args.command == "source-export" and result.get("failed"):
        for row in result["failed"]:
            print(f"Not exported: {row['name']}: {row['error']}", file=sys.stderr)
        raise SystemExit(1)


if __name__ == "__main__":
    main()
