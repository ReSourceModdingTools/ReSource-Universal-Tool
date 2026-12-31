"""Writes foundation/profiles/rebuild/entity-key-use.json: how the maps of the game use each entity key.

Properties in ReBuild puts the keys people really set differently from object to object first. That order is measured
here: a key that most objects of a class share is set by a tool, a key whose value differs is set by a person.

    resource_universal.exe export <game>/vpk/<map>_dir.vpk --match *.ent --out <folder>      (for every map package)
    python app/scripts/entity_key_use.py <folder>

Only counts leave this script: no value, name or position of a map is written.
"""
import argparse
import collections
import json
import pathlib
import re

PAIR = re.compile(rb'"([^"]*)" "([^"]*)"')
NUMBER = re.compile(rb"[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?$")


def shape(values):
    """What every value of a key looks like: number, vector, or nothing in particular."""
    sizes = set()
    for value in values:
        parts = value.split()
        if not parts or not all(NUMBER.match(p) for p in parts):
            return ""
        sizes.add(len(parts))
    return {frozenset({1}): "number", frozenset({3}): "vector"}.get(frozenset(sizes), "")


def measure(folder):
    classes = collections.defaultdict(lambda: [0, collections.defaultdict(collections.Counter)])
    for path in sorted(pathlib.Path(folder).rglob("*.ent")):
        for block in path.read_bytes().split(b"\n}"):
            pairs = dict(PAIR.findall(block))
            name = pairs.pop(b"classname", None)
            if not name:
                continue
            seen = classes[name.decode("latin1")]
            seen[0] += 1
            for key, value in pairs.items():
                seen[1][key.decode("latin1")][value] += 1
    return classes


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", help="folder with the .ent files of the game's maps")
    root = pathlib.Path(__file__).resolve().parents[2]
    parser.add_argument("--out", default=root / "foundation/profiles/rebuild/entity-key-use.json")
    args = parser.parse_args()
    classes = measure(args.folder)
    if not classes:
        raise SystemExit(f"No entities found in {args.folder}")
    lines = []
    for name in sorted(classes):
        count, keys = classes[name]
        rows = []
        for key, values in keys.items():
            used = sum(values.values())
            varies = used - values.most_common(1)[0][1]
            row = [key, round(100 * used / count, 1), round(100 * varies / count, 1)]
            if kind := shape(values):
                row.append(kind)
            rows.append(row)
        rows.sort(key=lambda r: (-r[2], -r[1], r[0]))
        lines.append(f"  {json.dumps(name)}: {{\"count\": {count}, \"keys\": {json.dumps(rows)}}}")
    text = (
        '{\n "format": "rut-entity-key-use",\n "version": 1,\n'
        ' "meaning": "Written by app/scripts/entity_key_use.py from the maps of the game. keys: name, percent of the'
        ' objects of the class that set it, percent whose value differs from the most common one, and what every value'
        ' looks like (number, vector). Counts only.",\n "classes": {\n' + ",\n".join(lines) + "\n }\n}\n"
    )
    pathlib.Path(args.out).write_text(text, encoding="utf-8", newline="\n")
    print(f"{len(classes)} classes, {sum(len(k) for _, k in classes.values())} keys")


if __name__ == "__main__":
    main()
