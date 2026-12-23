"""Writes foundation/profiles/ai/schema.json from the installed game and the Season 3 Compendium.

Every address, file and pattern comes from schema_sources.json beside this script.

    python generate_schema.py --game <game folder> --compendium <compendium folder> --output <schema.json>
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


class Image:
    """Read-only view of a 64-bit PE file by virtual address."""

    def __init__(self, path):
        self.data = Path(path).read_bytes()
        pe = struct.unpack_from("<I", self.data, 0x3C)[0]
        count = struct.unpack_from("<H", self.data, pe + 6)[0]
        optional = struct.unpack_from("<H", self.data, pe + 20)[0]
        self.base = struct.unpack_from("<Q", self.data, pe + 24 + 24)[0]
        self.sections = []
        for index in range(count):
            _, address, size, offset = struct.unpack_from("<4I", self.data, pe + 24 + optional + index * 40 + 8)
            self.sections.append((self.base + address, size, offset))

    def offset(self, address):
        for start, size, offset in self.sections:
            if start <= address < start + size:
                return offset + address - start
        raise ValueError(f"Address {address:#x} is not in the file")

    def read(self, form, address):
        return struct.unpack_from(form, self.data, self.offset(address))[0]

    def string(self, address):
        if not address:
            return ""
        start = self.offset(address)
        return self.data[start : self.data.index(b"\0", start)].decode("latin-1")


def settings_table(image, spec, table):
    at, field, rows = int(table["address"], 16), spec["fields"], []
    while True:
        kind = str(image.read("<I", at + field["type"]))
        if kind not in spec["types"]:
            raise ValueError(f"Unknown settings type {kind} at {at:#x}")
        rows.append(
            {
                "name": image.string(image.read("<Q", at + field["name"])),
                "type": spec["types"][kind],
                "default": image.string(image.read("<Q", at + field["default"])),
                "size": image.read("<I", at + field["size"]),
            }
        )
        if len(rows) == 1 and rows[0]["name"] != table["first"]:
            raise ValueError(f"The table at {table['address']} does not start with {table['first']}")
        if rows[-1]["name"] == table["last"]:
            return rows
        at += spec["stride"]


def settings_keys(image, spec):
    keys = {}
    for scope, table in spec["tables"].items():
        for row in settings_table(image, spec, table):
            if row["type"] != "string":
                row.pop("size")
            entry = keys.setdefault(row["name"].casefold(), {**row, "scope": []})
            if scope not in entry["scope"]:
                entry["scope"].append(scope)
            if entry["default"] != row["default"]:
                entry.setdefault("defaults", {})[scope] = row["default"]
    return sorted(keys.values(), key=lambda row: row["name"].casefold())


def pointer_names(image, spec):
    start = int(spec["address"], 16)
    names = [image.string(image.read("<Q", start + index * 8)) for index in range(spec["count"])]
    return [name for name in names if name != spec.get("end")]


def text_table(folder, spec):
    text = (folder / spec["file"]).read_text(encoding="utf-8")
    if "section" in spec:
        if spec["section"] not in text:
            raise ValueError(f"{spec['file']} has no section {spec['section']}")
        text = text.split(spec["section"], 1)[1].split("\n#", 1)[0]
    pattern, rows = re.compile(spec["pattern"]), []
    for line in text.splitlines():
        rows += [(m["name"], m["id"]) for m in pattern.finditer(line)]
    if not rows:
        raise ValueError(f"No names read from {spec['file']}")
    prefix = spec.get("prefix", "")
    return [(prefix + name, value) for name, value in rows]


def installed_selectors(folder):
    names = set()
    for path in sorted(folder.glob("*.txt")):
        for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
            names.update(re.findall(r"\w+::SelectSchedule_\w+", line.split("//", 1)[0]))
    return sorted(names)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("--compendium", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    sources = json.loads(Path(__file__).with_name("schema_sources.json").read_text(encoding="utf-8"))
    executable = args.game / sources["executable"]["file"]
    digest = hashlib.sha256(executable.read_bytes()).hexdigest()
    if digest != sources["executable"]["sha256"]:
        raise SystemExit(f"{executable.name} is a different build ({digest}); the addresses in schema_sources.json do not apply")
    image = Image(executable)
    names = {}
    for kind, spec in sources["text"].items():
        rows = text_table(args.compendium, spec)
        names[kind] = [name for name, _ in rows] if kind == "selectors" else [
            {"name": name, "id": int(value, 0)} for name, value in sorted(rows, key=lambda row: int(row[1], 0))
        ]
    names["selectors"] = sorted(set(names["selectors"]) | set(installed_selectors(args.game / sources["installed"]["selectors"])))
    schema = {
        "format": "rut-ai-schema",
        "generator": "modules/ReBuild/ai_authoring/generate_schema.py",
        "executable_sha256": digest,
        "settings": settings_keys(image, sources["settings"]),
        "states": pointer_names(image, sources["states"]),
        "flags": pointer_names(image, sources["flags"]),
        "schedule_format": sources["schedule_format"],
        **names,
    }
    schema["memory"] = schema["schedule_format"].pop("memory")
    args.output.write_text(json.dumps(schema, indent=1) + "\n", encoding="utf-8", newline="\n")
    print({key: len(value) for key, value in schema.items() if isinstance(value, list)})


if __name__ == "__main__":
    main()
