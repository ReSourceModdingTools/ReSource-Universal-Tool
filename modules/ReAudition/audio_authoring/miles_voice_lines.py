"""Recorded voice lines of a v13 game as 1 Season 3 bank and a catalog of what each line says.

A rules file decides everything about the content: how event names are read, which voices are wanted, what the words
of a line mean and where the results go. The words come from a transcripts file (file name, tags, words per line),
because RUT has no speech recognition. The stock Miles project is never changed: the bank's project is installed
beside it, for a plugin that loads it at run time (miles_s3_mod.export_mod with side_project). Everything written
is made from the user's own game files and stays on this computer.
"""

from collections import Counter, defaultdict
import fnmatch
import json
from pathlib import Path
import re
import shutil
import struct
import time

import rut_paths
from miles_s3_mod import game_running, install_files, uninstall_files
from miles_v13_import import LegacyBank, export_map_events
from reaudition_legacy_export import describe_source, open_sources, read_source
from universal_resources import file_threads

DEFAULT_RULES = ("profile", "voice-rules.json")
INDEX_FORMAT = "miles-voice-lines-index-v1"


def read_json_with_comments(path):
    source = path.read_text(encoding="utf-8-sig")
    # Text in quotes is kept as it is, comments outside of it go.
    pattern = re.compile(r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*.*?\*/', re.S)
    source = pattern.sub(lambda m: m[0] if m[0][0] == '"' else " ", source)
    source = re.sub(r",(\s*[}\]])", r"\1", source)
    return json.loads(source)


def load_rules(path=None):
    if path is None:
        folder, name = DEFAULT_RULES
        found = [p / name for p in rut_paths.folders(folder) if (p / name).is_file()]
        if len(found) != 1:
            raise ValueError(f"Name the rules file: {len(found)} plugins ship a {name}.")
        path = found[0]
    rules = read_json_with_comments(Path(path))
    missing = [k for k in ("cast", "names", "leave_out", "spelling", "kinds", "claims", "install") if k not in rules]
    if missing:
        raise ValueError(f"The rules file has no {', '.join(missing)}.")
    if rules.get("lines"):
        rules["lines"] = Path(path).parent / rules["lines"]
    return rules


# Words and their meaning


def normal(words, spelling):
    words = words.lower().replace("\u2019", "'")
    words = " ".join(re.sub(r"[^a-z0-9' ]+", " ", words.replace("-", " ")).split())
    for wrong, right in spelling.items():
        words = re.sub(r"(?<![a-z0-9'])" + re.escape(wrong) + r"(?![a-z0-9'])", right, words)
    return words


def compiled(rules, spelling):
    """The rules with their phrases in the spelling the lines are compared in."""
    return [
        {**rule, "words": [normal(w, spelling) for w in rule["words"]],
         "not": [normal(w, spelling) for w in rule.get("not", [])]}
        for rule in rules
    ]


def fits(rule, line):
    def says(phrase):
        return f" {phrase} " in f" {line} "

    if any(map(says, rule["not"])):
        return False
    return line in rule["words"] if rule.get("whole") else any(map(says, rule["words"]))


def read_transcripts(path):
    """Words by file name. The file may still be written: a last line without its end is left for the next run."""
    spoken, unfinished = {}, 0
    for line in path.read_text(encoding="utf-8-sig").splitlines(keepends=True):
        parts = line.rstrip("\r\n").split("\t")
        if not line.endswith("\n") or len(parts) < 3:
            unfinished += 1
            continue
        spoken[Path(parts[0]).stem] = parts[2]
    return spoken, unfinished


# The sound events


def name_parts(event, rules):
    for rule in rules["names"]:
        found = re.fullmatch(rule["pattern"], event, re.I)
        if found:
            parts = {k: v or "" for k, v in found.groupdict().items()}
            parts.update((k, parts[k].lower()) for k in rules.get("lower_case", ()) if k in parts)
            return {**{k: v for k, v in rule.items() if k != "pattern"}, **parts}
    return {}


def event_sources(bank, event):
    """(source names, whether a pool chooses between them) of an event and every event it calls."""
    sources, pooled, pending, seen = {}, False, [event], set()

    def visit(node):
        nonlocal pooled
        pooled |= node["kind"] in ("pool", "switch")
        if "name" in node:
            sources.setdefault(node["name"].casefold(), node["name"])
        for child in node.get("children", ()):
            visit(child)

    while pending:
        name = pending.pop()
        if name.casefold() in seen:
            continue
        seen.add(name.casefold())
        for action in bank.event(name)["actions"]:
            if "childEvent" in action:
                pending.append(action["childEvent"])
            elif "selector" in action:
                visit(action["selector"])
    return list(sources.values()), pooled


def is_silent(data):
    """True when every Bink packet repeats 1 payload. Sound never encodes to the same bits twice in a row throughout."""
    at, first, count = 24 + 2 * struct.unpack_from("<H", data, 20)[0], None, 0
    while at < len(data):
        size = struct.unpack_from("<H", data, at + 2)[0]
        at += 4
        if size == 0xFFFF:  # A short packet states its own size and sample count.
            size = struct.unpack_from("<H", data, at)[0]
            at += 4
        payload = data[at : at + size]
        if first is None:
            first = payload
        elif payload != first:
            return False
        at, count = at + size, count + 1
    return count > 1


def event_rows(bank, reader, catalog, events, rules):
    """Everything the cast rules can ask about each event, read from the bank and its recordings."""
    rows, wanted = {}, {}
    for event in events:
        row = name_parts(event, rules)
        rows[event] = row
        if not row:
            continue
        try:
            names, pooled = event_sources(bank, event)
            row["_sources"] = [describe_source(reader, name) for name in names]
        except (KeyError, ValueError) as error:
            row["unreadable"] = str(error)
            continue
        row["event_kind"] = "pool" if pooled else "take" if len(names) == 1 else "layers" if names else "none"
        row["sources"] = str(len(names))
        if not why_not_cast(row, rules["cast"], known=row):
            wanted.update((source.name, source) for source in row["_sources"])

    def heard_in(source):
        """(whether it is silent, why it cannot be read)"""
        try:
            return is_silent(read_source(catalog, source)[0]), None
        except (KeyError, ValueError, OSError, IndexError, struct.error) as error:
            return None, str(error) or type(error).__name__

    with file_threads() as pool:
        read = dict(zip(wanted, pool.map(heard_in, wanted.values())))
    silent = {name: quiet for name, (quiet, error) in read.items() if error is None}
    for row in rows.values():
        if bad := [f"{s.name}: {read[s.name][1]}" for s in row.get("_sources", ()) if s.name in read and read[s.name][1]]:
            row["unreadable"] = "; ".join(bad)
            continue
        heard = [s for s in row.get("_sources", ()) if not silent.get(s.name)]
        if all(s.name in silent for s in row.get("_sources", ())):
            row["silent_sources"] = str(len(row.get("_sources", ())) - len(heard))
        row["duration"] = round(max((s.decoded_frames / s.sample_rate for s in heard), default=0), 4)
    return rows


def why_not_cast(row, cast, known=None):
    """Empty when the row is a usable take of a wanted voice. known: test only the columns it has."""
    if not row:
        return "no sound event with a known name"
    if "unreadable" in row:
        return f"the event cannot be read: {row['unreadable']}"
    for column in cast["not_empty"]:
        if not row.get(column, "").strip():
            return f"{column} is empty"
    for column, accepted in cast["equal"].items():
        if (known is None or column in known) and row.get(column, "") not in accepted:
            return f"{column} is {row.get(column) or 'empty'}"
    if [row["faction"], row["speaker_set"]] not in cast["voice_sets"]:
        return "not one of the wanted voice sets"
    if known is None and row["duration"] <= 0:
        return "no length"
    return ""


# What a line means


def label_lines(rules, spoken):
    """What the rules make of each transcribed line, by event."""
    spelling = rules["spelling"]
    kind_rules, claim_rules = compiled(rules["kinds"], spelling), compiled(rules["claims"], spelling)
    labels = {}
    for event, words in spoken.items():
        line = normal(words, spelling)
        labels[event] = {
            "words": line,
            "kinds": [rule["kind"] for rule in kind_rules if line and fits(rule, line)],
            "claims": [rule["claim"] for rule in claim_rules if line and fits(rule, line)],
        }
    return labels


def write_index(path, labels):
    """The labels without the words, so that a game with the same sound events needs no transcripts."""
    claims, number, events = [], {}, []
    for event, label in sorted(labels.items()):
        if not label["kinds"]:
            continue
        at = []
        for claim in label["claims"]:
            key = json.dumps(claim, sort_keys=True)
            if key not in number:
                number[key] = len(claims)
                claims.append(claim)
            at.append(number[key])
        events.append(f"{json.dumps(event)}: {json.dumps([label['kinds'], at])}")
    with Path(path).open("w", encoding="utf-8", newline="\n") as out:
        out.write(f'{{"format": "{INDEX_FORMAT}",\n"claims": [\n' + ",\n".join(map(json.dumps, claims)))
        out.write('],\n"events": {\n' + ",\n".join(events) + "}}\n")
    return len(events)


def read_index(path):
    index = json.loads(Path(path).read_text(encoding="utf-8"))
    if index.get("format") != INDEX_FORMAT:
        raise ValueError(f"{Path(path).name} is not a voice line index.")
    return {
        event: {"words": None, "kinds": kinds, "claims": [index["claims"][at] for at in claims]}
        for event, (kinds, claims) in index["events"].items()
    }


# The catalog


def build_catalog(rules, labels, rows):
    """(catalog, lines without a kind, report). Lines are chosen by what is said, never by the event name."""
    cast = rules["cast"]
    left_out, unmapped, chosen = Counter(), defaultdict(list), []
    for event, label in sorted(labels.items()):
        row = rows.get(event)
        reason = why_not_cast(row, cast)
        if not reason and any(fnmatch.fnmatchcase(event, pattern) for pattern in rules["leave_out"]):
            reason = "left out by hand"
        line, kinds, claims = label["words"], label["kinds"], label["claims"]
        if not reason and line == "":
            reason = "no words"
        if reason:
            left_out[reason] += 1
            continue
        if not kinds:
            unmapped[line].append(event)
            continue
        chosen.append((event, "_".join(row[column] for column in cast["voice_id"]), row, line, kinds, claims))

    # Banks have a few events with a mistyped voice number. A voice with next to no takes is not a person.
    takes_of = Counter(voice for _, voice, *_ in chosen)
    needed = max(takes_of.values(), default=0) * cast["min_voice_share"]
    voices = sorted(name for name, count in takes_of.items() if count >= needed)

    claim_list, claim_index, takes, by_kind = [], {}, [], Counter()
    for event, voice, row, line, kinds, claims in chosen:
        if voice not in voices:
            left_out["a voice with next to no takes"] += 1
            continue
        numbers = []
        for claim in claims:
            key = json.dumps(claim, sort_keys=True)
            if key not in claim_index:
                claim_index[key] = len(claim_list)
                claim_list.append(claim)
            if claim_index[key] not in numbers:
                numbers.append(claim_index[key])
        by_kind.update(kinds)
        take = {"event": event, "voice": voices.index(voice), "line": row["alias"] + "_" + row["variant"],
                "duration": row["duration"], "kinds": kinds, "claims": numbers}
        if line is not None:
            take["words"] = line
        takes.append(take)
    catalog = {"format": rules["install"]["catalog_format"], "voices": voices, "claims": claim_list, "takes": takes}
    report = {
        "takes": len(takes), "voices": len(voices), "leftOut": dict(left_out.most_common()),
        "withoutKind": sum(map(len, unmapped.values())), "kinds": dict(sorted(by_kind.items())),
        "kindsWithoutTake": [rule["kind"] for rule in rules["kinds"] if not by_kind[rule["kind"]]],
    }
    return catalog, unmapped, report


def write_catalog(path, catalog, steps=()):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as out:
        out.write(f'{{"format": {json.dumps(catalog["format"])},\n"voices": {json.dumps(catalog["voices"])},\n')
        out.write(f'"steps": {json.dumps(list(steps))},\n')
        out.write('"claims": [\n' + ",\n".join(map(json.dumps, catalog["claims"])) + '],\n"takes": [\n')
        out.write(",\n".join(map(json.dumps, catalog["takes"])) + "]}\n")


def write_reports(folder, catalog, unmapped):
    folder.mkdir(parents=True, exist_ok=True)
    wordings = defaultdict(dict)
    for take in catalog["takes"]:
        for kind in take["kinds"]:
            wordings[kind].setdefault(take["words"], [catalog["claims"][at]["fact"] for at in take["claims"]])
    with (folder / "intent-map.tsv").open("w", encoding="utf-8", newline="\n") as out:
        out.write("kind\twords\tfacts it needs\n")
        for kind in sorted(wordings):
            for words, facts in sorted(wordings[kind].items()):
                out.write(f"{kind}\t{words}\t{', '.join(facts)}\n")
    with (folder / "unmapped.tsv").open("w", encoding="utf-8", newline="\n") as out:
        for words, events in sorted(unmapped.items()):
            out.write(f"{len(events)}\t{words}\t{events[0]}\n")


# The step


def fits_any(patterns):
    """Whether a text fits one of these file name patterns, as 1 question for all of them."""
    return re.compile('|'.join(map(fnmatch.translate, patterns)) or r'(?!)').match


def lines_beside(bank, reader, catalog, rules, chosen):
    """(events, unusable) of the patterns in "also": lines no voice is cast for, which scripts or settings name."""
    asked, left_out = fits_any([pattern.casefold() for pattern in rules.get("also", ())]), fits_any(rules["leave_out"])
    known, found, unusable = set(chosen), [], {}
    for event in sorted(catalog.events):
        if event in known or not asked(event.casefold()) or left_out(event):
            continue
        try:
            sources = [describe_source(reader, name) for name in event_sources(bank, event)[0]]
        except (KeyError, ValueError) as error:
            unusable[event] = str(error)
            continue
        if all(is_silent(read_source(catalog, source)[0]) for source in sources):
            unusable[event] = "silent"
        else:
            found.append(event)
    return found, unusable


def movement_sounds(events, stock, present, types, tag, heard):
    """What the soldiers of the source game sound like when they move, for the footstep types of the target.

    events: names in the source bank. stock: event keys of the target itself. present: keys of every bank it loads.
    Returns ({source event: its name in the bank}, [steps for the catalog], {type: why its steps stay as they are}).
    The target has steps of the same names that are another sound, so the steps get a new start and never hide them.
    Other movement sounds of a type are taken only where the target has none; animations ask for them by name.
    """
    _port_sounds()
    import port_sounds
    import sound_names

    known = {sound_names.event_key(name): name for name in events}
    families, others = port_sounds.footstep_families(known), port_sounds.footstep_families(stock)
    names = sound_names.new_names(known.values(), stock, tag, families)
    wanted, steps, kept = {}, [], {}
    for given in sorted(types):
        kind = sound_names.event_key(given)
        family = {key for key in families.get(kind, ()) if key.endswith(heard)}
        lost = {key for key in others.get(kind, ()) if key.endswith(heard)} - family
        if not family:
            kept[given] = "the source game has no such steps"
        elif lost:
            kept[given] = f"the source game lacks {len(lost)} of them, for example {min(lost)}"
        else:
            wanted.update((known[key], names[key]) for key in family)
            first = min(family)
            steps.append({"type": given, "name": names[first][: len(names[first]) - len(first) + len(kind)],
                          "event": names[first]})
        wanted.update((name, name) for key, name in known.items()
                      if key.startswith(kind + "_") and key not in families.get(kind, ()) and key not in present)
    return wanted, steps, kept


def movement_of(bank, bank_path, game, rules, own_name):
    """movement_sounds() of this bank for an installed game, without the names that cannot be brought."""
    rule = rules.get("movement")
    if not rule:
        return {}, {}, [], {}, {}
    port_sounds = _port_sounds()
    from sound_names import event_key
    from universal_map_audio_names import miles_inventory

    pattern = re.compile(r'"?' + re.escape(rule["key"]) + r'"?\s+"([^"]+)"', re.I)
    types = set()
    for path in sorted(game.glob(rule["settings"])):
        types.update(pattern.findall(re.sub(r"//[^\n]*", "", path.read_text(encoding="utf-8", errors="replace"))))
    ship = game / "audio/ship"
    banks = [path for path in port_sounds.loaded_banks(ship) if path.stem.casefold() != own_name.casefold()]
    own = {name.casefold() for name in port_sounds.own_banks(ship)}
    unread = {}
    present = {event_key(event): Path(owner).stem.casefold() for owner, event in miles_inventory(rut_paths.HOST, banks, unread)}
    if needed := [f"{path}: {cause}" for path, cause in unread.items() if path.stem.casefold() in own]:
        raise ValueError("Sound bank of the game not read: " + "; ".join(needed))
    port_sounds.tell_unread(unread, "the comparison with the sounds of other mods")
    stock = {key for key, owner in present.items() if owner in own}
    wanted, steps, kept = movement_sounds(bank.events, stock, present.keys(), types,
                                          port_sounds.source_tag(bank_path), rule["heard"])
    ready, blocked = port_sounds._importable(bank, wanted)
    # Steps with a hole would be silent on that ground, so then the type keeps those of the game.
    for row in list(steps):
        if holes := [name for name in blocked if event_key(wanted[name]).startswith(event_key(row["name"]) + "_")]:
            steps.remove(row)
            kept[row["type"]] = f"{len(holes)} of them cannot be brought, for example {min(holes)}"
            ready = [n for n in ready if not event_key(wanted[n]).startswith(event_key(row["name"]) + "_")]
    # What an event calls comes along, so it needs its new name too.
    renames = {old: new for old, new in _called_names(bank, ready, stock, port_sounds.source_tag(bank_path)).items()}
    renames.update((name, wanted[name]) for name in ready)
    return {name: wanted[name] for name in ready}, renames, steps, kept, blocked


def _called_names(bank, names, stock, tag):
    """{event: new name} for what these events call where the target has another sound of that name."""
    import sound_names
    from miles_v13_import import called

    seen, pending = set(), list(names)
    while pending:
        name = pending.pop()
        for child in called(bank.event(name)):
            if child.casefold() not in seen:
                seen.add(child.casefold())
                pending.append(child)
    clash = {sound_names.event_key(name): name for name in seen if sound_names.event_key(name) in stock}
    if not clash:
        return {}
    new = sound_names.new_names(clash.values(), stock | {sound_names.event_key(n) for n in bank.events} - clash.keys(), tag)
    return {name: new[key] for key, name in clash.items()}


def _port_sounds():
    import sys

    folder = str(rut_paths.ROOT / "modules/RePort/porting")
    if folder not in sys.path:
        sys.path.append(folder)
    import port_sounds

    return port_sounds


def game_folder(game=None):
    ship = _port_sounds().target_ship([game] if game else [])
    if ship is None or (game and ship.parents[1].resolve() != Path(game).resolve()):
        raise ValueError("No Season 3 install with audio/ship was found. Name it with --game.")
    return ship.parents[1].resolve()


def uninstall(rules_path=None, game=None):
    return uninstall_files(game_folder(game), load_rules(rules_path)["install"]["manifest"])


def settings_read(rules_path=None):
    """The files of the game, as patterns, that deliver() reads beside its sounds."""
    movement = load_rules(rules_path).get("movement")
    return [movement["settings"]] if movement else []


def install(result, rules_path=None, *, game):
    """Put a package that deliver(install=False) made into this game. The sound project must still be the one it was made for."""
    package, manifest = Path(result["package"]), load_rules(rules_path)["install"]["manifest"]
    install_files(game_folder(game), package, manifest, json.loads((package / manifest).read_text(encoding="utf-8")))
    shutil.rmtree(package)
    return {**result, "status": "installed", "package": None}


def deliver(transcripts=None, rules_path=None, *, bank=None, language=None, game=None, name=None, catalog_path=None,
            out=None, install=True):
    started = time.monotonic()
    rules, game = load_rules(rules_path), game_folder(game)
    places = rules["install"]
    name, catalog_path = name or places["bank"], catalog_path or places["catalog"]
    bank = bank or _port_sounds().source_install([])[1]
    if bank is None:
        raise ValueError("No installed game with a v13 bank was found. Name the bank with --bank.")
    out = Path(out or rut_paths.WORKSPACE / "voice-lines" / name).resolve()
    out.mkdir(parents=True, exist_ok=True)
    package = out / "package"
    if package.exists():
        if not (package / places["manifest"]).is_file():
            raise FileExistsError(f"{package} was not made by this step.")
        shutil.rmtree(package)

    spoken, unfinished = read_transcripts(Path(transcripts)) if transcripts else ({}, 0)
    if transcripts:
        labels = label_lines(rules, spoken)
    elif rules.get("lines"):
        labels = read_index(rules["lines"])
    else:
        raise ValueError("The rules name no line index. Name the transcripts file with --transcripts.")
    source, (catalog, reader) = LegacyBank(bank), open_sources(bank, language)
    spelled = {event.casefold(): event for event in catalog.events}
    labels = {spelled.get(event.casefold(), event): label for event, label in labels.items()}
    rows = event_rows(source, reader, catalog, [event for event in labels if event.casefold() in spelled], rules)
    lines, unmapped, report = build_catalog(rules, labels, rows)
    if not lines["takes"]:
        raise ValueError(f"The rules fit no line of this bank: {report['leftOut']}")
    if transcripts:
        write_reports(out, lines, unmapped)
    chosen = [take["event"] for take in lines["takes"]]
    beside, unusable = lines_beside(source, reader, catalog, rules, chosen)
    chosen += beside
    moves, renames, steps, kept, blocked = movement_of(source, bank, game, rules, name)
    chosen += [event for event in moves if event not in set(chosen)]
    seconds = {"catalog": round(time.monotonic() - started, 1)}

    packed = export_map_events(
        bank, chosen, game / "audio/ship", name, package, language=catalog.language, side_project=True,
        renames=renames,
    )
    absent = {renames.get(event, event) for event in chosen} - set(packed["events"])
    if absent:
        raise ValueError(f"{len(absent)} chosen events are not in the bank, for example {min(absent)}")
    write_catalog(package / catalog_path, lines, steps)

    def windows(path):
        return str(path).replace("/", "\\")

    files = [p.relative_to(package) for p in sorted(package.rglob("*")) if p.is_file()]
    manifest = {
        "format": places["manifest_format"],
        "project": windows(packed["project"]),
        "stock_project": {"file": windows("audio/ship/audio.mprj"), **packed["stockProject"]},
        "bank_list": windows(packed["bankList"]),
        "banks": [name],
        "files": [windows(p) for p in files],
    }
    staged = package / places["manifest"]
    staged.parent.mkdir(parents=True, exist_ok=True)
    staged.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    size = sum((package / p).stat().st_size for p in files)
    seconds["package"] = round(time.monotonic() - started, 1)

    if not install:
        status = "built, not installed"
    elif game_running(game):
        status = "install pending: the game is running, run this command again when it is closed"
    else:
        install_files(game, package, places["manifest"], manifest)
        shutil.rmtree(package)
        status = "installed"
    seconds["total"] = round(time.monotonic() - started, 1)
    return {
        "status": status, "game": str(game), "sourceBank": str(bank), "language": catalog.language, "bank": name,
        "transcripts": len(spoken), "linesKnown": len(labels), "unfinishedLines": unfinished, "alsoPacked": len(beside),
        "alsoUnusable": unusable,
        "movementPacked": len(moves), "steps": steps, "stepsKept": kept, "movementUnusable": blocked,
        "eventsAsked": len(chosen),
        "eventsPacked": len(packed["events"]), "sources": len(packed["sources"]), "bytes": size, "seconds": seconds,
        "package": str(package) if package.exists() else None, "reports": str(out), "catalog": report,
        "manifest": windows(places["manifest"]), "files": manifest["files"],
    }
