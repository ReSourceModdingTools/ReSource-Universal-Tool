"""resource_universal ai-data: NPC settings, behavior selectors and schedules. JSON on stdout."""

import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ai_data  # noqa: E402
import live_send  # noqa: E402


def operations(args):
    if not args.ops:
        return []
    value = json.loads(Path(args.ops[1:]).read_text(encoding="utf-8") if args.ops.startswith("@") else args.ops)
    if not isinstance(value, list):
        raise ValueError("Edits must be a JSON list")
    return value


def run(args):
    roots = [Path(root) for root in args.root or ()]
    if args.action == "schema":
        return ai_data.schema()
    if args.action == "live-send":
        return live_send.send(args.kind, json.load(sys.stdin))
    if not roots:
        raise ValueError("Name at least 1 --root (a mod folder or the game folder)")
    if args.action == "list":
        return {
            "settings": [name[: -len(ai_data.SETTINGS["suffix"])] for name in ai_data.index_names(roots)],
            "selectors": ai_data.behavior_names(roots),
        }
    if args.action == "settings":
        view = ai_data.settings_view(roots, args.name, [Path(args.original)] if args.original else None)
        if args.ops:
            if not args.output:
                raise ValueError("Name the mod folder to save to with --output")
            view = {"written": ai_data.save_settings(roots, args.name, operations(args), args.output)}
        return view
    if args.action == "new-type":
        if not args.output:
            raise ValueError("Name the mod folder to save to with --output")
        return {"written": ai_data.new_type(roots, args.source, args.name, args.output, operations(args), args.selector, args.position)}
    if args.action == "choices":
        return {"selectors": ai_data.selector_choices(args.name or "")}
    return ai_data.line_view(args.action, roots, args.name, operations(args), args.output, args.target)


def main(argv=None):
    parser = argparse.ArgumentParser(prog="ai-data", description=__doc__)
    parser.add_argument("action", choices=["schema", "list", "settings", "new-type", "selector", "schedule", "choices", "live-send"])
    parser.add_argument("--root", action="append", help="mod or game folder; the first that has a file wins")
    parser.add_argument("--name", help="settings profile, selector or new NPC type")
    parser.add_argument("--source", help="profile a new NPC type is copied from")
    parser.add_argument("--selector", help="new-type: also copy the source's selector under this name")
    parser.add_argument("--position", type=int, help="new-type: import position in classes.txt")
    parser.add_argument("--original", help="compare settings with this game folder")
    parser.add_argument("--ops", help="JSON list of edits, or @file")
    parser.add_argument("--output", help="mod folder that receives the changed files")
    parser.add_argument("--target", choices=["mod", "map"], default="mod")
    parser.add_argument("--kind", help="live-send: file kind from live-reload.json")
    args = parser.parse_args(argv)
    if args.action in ("settings", "new-type", "selector") and not args.name:
        parser.error("--name is required")
    if args.action == "new-type" and not args.source:
        parser.error("--source is required")
    try:
        result = {"schema": "resource-ai-data-v1", "status": "complete", **run(args)}
    except (ValueError, KeyError, OSError) as error:
        print(json.dumps({"schema": "resource-ai-data-v1", "status": "error", "error": str(error)}))
        return 1
    print(json.dumps(result))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
