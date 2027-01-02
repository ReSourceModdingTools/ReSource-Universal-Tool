"""ReArmory CLI: `universal_worker.py rearmory <action> ...`, JSON on stdout."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import rearmory  # type: ignore
    import weapon_tables  # type: ignore
else:
    from . import rearmory, weapon_tables


def _json_arg(value):
    """Inline JSON or a path to a JSON file."""
    if not value.lstrip().startswith(("{", "[")) and Path(value).is_file():
        return json.loads(Path(value).read_text(encoding="utf-8-sig"))
    return json.loads(value)


def _pair(value):
    if "=" not in value:
        raise argparse.ArgumentTypeError("Expected LEFT=RIGHT")
    return tuple(value.split("=", 1))


def build_parser():
    parser = argparse.ArgumentParser(prog="rearmory", description="ReArmory weapon editor backend.")
    actions = parser.add_subparsers(dest="action", required=True)

    def source(p, scripts=True):
        p.add_argument("source", help="Weapon configuration .txt or ReArmory project folder")
        p.add_argument("--folder", action="append", default=[], help="Folder that resolves #base files (repeatable)")
        if scripts:
            p.add_argument("--scripts", action="append", default=[], help="Script file or folder that defines callbacks")

    def target(p):
        p.add_argument("--output", help="Write the configuration here")
        p.add_argument("--in-place", action="store_true", help="Overwrite the loaded configuration")

    p = actions.add_parser("load", description="Weapon document: entries, inherited values, mods, references, raw text.")
    source(p)
    p.add_argument("--engine", help="Target engine binary; mark keys it reads")
    p.add_argument("--apply", action="append", default=[], metavar="MOD", help="Apply mods in order (repeatable)")
    p.add_argument("--localization", action="append", default=[], help="Game or mod folder searched for the text of #tokens: loose files, VPKs and RPAKs (repeatable)")
    p.add_argument("--language", help="Language of the text (default: the finder's default, else one the folders have)")
    p.add_argument("--section", action="append", default=[], help="Overlay a root section such as MP_BASE (repeatable)")

    p = actions.add_parser("stats", description="Derived stats, falloff curves and stat bars with mods applied.")
    source(p, scripts=False)
    p.add_argument("--apply", action="append", default=[], metavar="MOD")
    p.add_argument("--profile", help="Stat profile JSON (default stat_profiles.json)")
    p.add_argument("--corpus", action="append", default=[], help="Weapon files/folders that set stat bar ranges")
    p.add_argument("--localization", action="append", default=[])
    p.add_argument("--language")
    p.add_argument("--section", action="append", default=[], help="Overlay a root section such as MP_BASE (repeatable)")

    p = actions.add_parser("schema", description="Derive the key schema from weapon configurations.")
    p.add_argument("inputs", nargs="+", help="Weapon .txt files or folders")
    p.add_argument("--engine", help="Engine binary; mark keys the engine reads")

    p = actions.add_parser("edit", description="Edit by node path, preserving all other bytes.")
    p.add_argument("source", help="Weapon configuration .txt or ReArmory project folder (edited in place)")
    target(p)
    p.add_argument("--ops", type=_json_arg, help="JSON list of operations (inline or file)")
    p.add_argument("--set", type=_pair, action="append", default=[], metavar="PATH=VALUE")
    p.add_argument("--remove", action="append", default=[], metavar="PATH")
    p.add_argument("--block", action="append", default=[], metavar="PATH", help="Create a block, e.g. WeaponData/Mods/NAME")
    p.add_argument("--route", type=_pair, action="append", default=[], metavar="OLD=NEW", help="Retarget a reference everywhere")

    p = actions.add_parser("write-text", description="Save raw weapon file text after a parse check.")
    p.add_argument("source")
    p.add_argument("--text-file", required=True)
    target(p)

    p = actions.add_parser("revert", description="Put the weapon file back, byte for byte, as it was before the first edit.")
    p.add_argument("source", help="Weapon configuration file or ReArmory project folder")

    p = actions.add_parser("diff", description="Compare two weapon configurations.")
    p.add_argument("before")
    p.add_argument("after")

    p = actions.add_parser("validate", description="Check references, #base files, engine keys and mod operators.")
    source(p)
    p.add_argument("--root", action="append", default=[], help="Loose asset root, e.g. an extracted game folder")
    p.add_argument("--index", action="append", default=[], help="ReSearch inventory JSON/CSV or a name list")
    p.add_argument("--corpus", action="append", default=[], help="Weapon files/folders that teach which keys hold assets")
    p.add_argument("--engine", help="Target engine binary; report keys it does not read")

    p = actions.add_parser("import", description="Import a TF|2 weapon into a new ReArmory project.")
    p.add_argument("config", help="Weapon configuration .txt")
    p.add_argument("--project", required=True, help="New or empty project folder")
    p.add_argument("--folder", action="append", default=[], help="Folder that resolves #base files")
    p.add_argument("--scripts", action="append", default=[], help="Script file or folder with the weapon callbacks")
    p.add_argument("--namespace", help="Port namespace (default from weapon name)")
    p.add_argument("--weapon", help="Target weapon name (default config file name)")
    p.add_argument("--source-profile", help="Source game profile id recorded in the project (default: read from where the file lies)")

    p = actions.add_parser("new", description="Create a project with an empty WeaponData configuration.")
    p.add_argument("--project", required=True)
    p.add_argument("--weapon", required=True)
    p.add_argument("--namespace")

    p = actions.add_parser("duplicate", description="Copy a project under a new weapon name.")
    p.add_argument("project")
    p.add_argument("--to", required=True, help="New project folder")
    p.add_argument("--weapon", required=True)
    p.add_argument("--namespace")

    p = actions.add_parser("workspace", description="List ReArmory projects and every existing weapon configuration (loose, mod folders, VPKs) in a workspace folder and source folders.")
    p.add_argument("folder")
    p.add_argument("--localization", action="append", default=[])
    p.add_argument("--language")
    p.add_argument("--source", action="append", default=[], help="Folder searched for existing weapon files (repeatable): game installs, mod folders, extracted trees")
    p.add_argument("--cache", help="Folder for weapon files read out of packages (default: RUT cache)")
    p.add_argument("--no-installed", action="store_true", help="Do not add the installed games found automatically (discovery.steam_apps)")
    p.add_argument("--exclude", action="append", default=[], help="Folder not searched even when found automatically (repeatable)")
    p.add_argument("--progress", help="File kept up to date with the scan phase and count (JSON: phase, done, total)")
    p.add_argument("--snapshot", help="File rewritten with the weapons found so far after each phase, then with the whole result")

    p = actions.add_parser("project", description="Show a project; optionally merge weapon port request fields.")
    p.add_argument("project")
    p.add_argument("--merge-request", type=_json_arg, help="JSON object merged into the weapon port request")

    p = actions.add_parser("export", description="Export a project to an installable mod through the weapon port.")
    p.add_argument("project")
    p.add_argument("--output", required=True, help="Fresh output folder")
    p.add_argument("--game", help="Game folder the mod is for: weapon slots, view kick springs and sounds are compared with it")

    tables = list(weapon_tables.TABLES)
    p = actions.add_parser("table", description="Read and check a weapon table: patterns, damage, impacts, status effects, ammo.")
    p.add_argument("source", nargs="?", help="ReArmory project folder or weapon file")
    p.add_argument("--table", choices=tables, default=tables[0])
    p.add_argument("--record", help="Entry to open; an impact table is read only when it is open")
    p.add_argument("--game", help="Game folder; read only")

    p = actions.add_parser("table-edit", description="Edit the project's copy of a weapon table.")
    p.add_argument("project")
    p.add_argument("--table", choices=tables, required=True)
    p.add_argument("--game", help="Game folder the first copy is taken from; read only")
    p.add_argument("--ops", type=_json_arg, required=True, help="JSON list: set, remove, add_entry (record, key, value), add (name, copy_of), rename (record, name), delete, revert")

    p = actions.add_parser("reload", description="Commands that make a running game read a table again.")
    p.add_argument("--table", choices=tables, required=True)
    p.add_argument("--send", action="store_true", help="Send the server commands; install, port, password and key arrive as JSON on standard input")
    return parser


def run(args):
    a = args.action
    if a == "load":
        return rearmory.load_document(args.source, args.folder, args.engine, args.scripts, args.apply, args.localization, args.section, args.language)
    if a == "stats":
        return rearmory.stats(args.source, args.folder, args.apply, args.profile, args.corpus, args.localization, args.section, args.language)
    if a == "schema":
        return rearmory.infer_schema(args.inputs, args.engine)
    if a == "edit":
        ops = list(args.ops or [])
        ops += [dict(op="block", path=path) for path in args.block]
        ops += [dict(op="set", path=path, value=value) for path, value in args.set]
        ops += [dict(op="remove", path=path) for path in args.remove]
        if args.route:
            ops.append(dict(op="routes", routes=dict(args.route)))
        if not ops:
            raise ValueError("No edit operations given.")
        return rearmory.edit(args.source, ops, args.output, args.in_place)
    if a == "write-text":
        text = Path(args.text_file).read_bytes().decode("utf-8-sig", "surrogateescape")
        return rearmory.write_text(args.source, text, args.output, args.in_place)
    if a == "revert":
        return rearmory.revert(args.source)
    if a == "diff":
        return rearmory.diff(args.before, args.after)
    if a == "validate":
        return rearmory.validate(args.source, args.folder, args.root, args.index, args.scripts, args.engine, args.corpus)
    if a == "import":
        return rearmory.import_weapon(
            args.config, args.project, args.folder, args.scripts, args.namespace, args.weapon, args.source_profile
        )
    if a == "new":
        return rearmory.new_project(args.project, args.weapon, args.namespace)
    if a == "duplicate":
        return rearmory.duplicate_project(args.project, args.to, args.weapon, args.namespace)
    if a == "workspace":
        return rearmory.workspace(args.folder, args.localization, args.source, args.cache, not args.no_installed, args.exclude, args.progress, args.snapshot, args.language)
    if a == "project":
        return rearmory.project_info(args.project, args.merge_request)
    if a == "export":
        return rearmory.export_mod(args.project, args.output, game=args.game)
    if a == "table":
        return weapon_tables.load(args.source, args.game, args.table, args.record)
    if a == "table-edit":
        return weapon_tables.edit(args.project, args.table, args.ops, args.game)
    if a == "reload":
        return weapon_tables.live_reload(args.table, json.load(sys.stdin) if args.send else None)
    raise ValueError("Unknown action")


def main(argv=None):
    args = build_parser().parse_args(argv)
    try:
        result = run(args)
    except (ValueError, OSError, KeyError, json.JSONDecodeError) as error:
        failure = dict(schema="resource-rearmory-error-v1", status="error", error=str(error))
        if isinstance(error, rearmory.ReadOnlyWeapon):
            failure["read_only"] = True
        print(json.dumps(failure, indent=2))
        return 1
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
