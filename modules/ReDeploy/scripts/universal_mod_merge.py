"""3-way merge of the overrides several enabled mods supply for the same file (ReDeploy).

The core_script_overrides plugin mounts whole files, so of 2 mods that change one file only the last one counts. This
module compares each mod's copy with the game's own file and writes the sum of the changes to 1 generated mod that is
mounted last. The mods and the game's own files are never edited. Names and rules: mod-system.json "overrides.merge".
"""

import functools
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)

for _folder in ('modules/ReInterface/rui', 'modules/ReArmory/rearmory'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / _folder))

from collections import Counter  # noqa: E402
from difflib import SequenceMatcher  # noqa: E402

import universal_mod_packs as packs  # noqa: E402
from rearmory import _node_end  # noqa: E402
from script_text import globals_first  # noqa: E402
from weapon_config import parse_keyvalues  # noqa: E402


def decode(raw):
    """(text, encoding) that encode() turns back into the same bytes."""
    if raw[:2] in (b'\xff\xfe', b'\xfe\xff'):
        name = 'utf-16-le' if raw[:2] == b'\xff\xfe' else 'utf-16-be'
        return raw[2:].decode(name, 'surrogatepass'), (raw[:2], name, 'surrogatepass')
    bom = raw[:3] if raw[:3] == b'\xef\xbb\xbf' else b''
    return raw[len(bom):].decode('utf-8', 'surrogateescape'), (bom, 'utf-8', 'surrogateescape')


def encode(text, encoding):
    bom, name, errors = encoding
    return bom + text.encode(name, errors)


# ---------------------------------------------------------------- KeyValues


def _identities(*versions):
    """Per version its [(identity, node)]. A key repeated with plain values is a list: each value is an entry."""
    repeated = set()
    for source, nodes in versions:
        counts = Counter((n.key.value.casefold(), _node_end(source, n)[0]) for n in nodes if n.value is not None)
        repeated |= {key for key, count in counts.items() if count > 1}
    out = []
    for source, nodes in versions:
        seen, rows = Counter(), []
        for node in nodes:
            key = (node.key.value.casefold(), _node_end(source, node)[0])
            if node.value is not None and key in repeated:
                key += (node.value.value,)
            seen[key] += 1
            rows.append(((*key, seen[key]), node))
        out.append(rows)
    return out


def _span(text, node):
    """The whole lines of an entry when it has them to itself, else just its characters."""
    start, end = node.key.start, _node_end(text, node)[1]
    line = text.rfind('\n', 0, start) + 1
    stop = text.find('\n', end)
    stop = len(text) if stop < 0 else stop + 1
    tail = text[end:stop].strip()
    if not text[line:start].strip() and (not tail or tail.startswith('//')):
        return line, stop
    return start, end


def _same(a_text, a, b_text, b):
    if (a.value is None) != (b.value is None):
        return False
    if a.value is not None:
        return a.value.value == b.value.value
    a_rows, b_rows = _identities((a_text, a.children), (b_text, b.children))
    b_nodes = dict(b_rows)
    return [k for k, _ in a_rows] == [k for k, _ in b_rows] and all(_same(a_text, n, b_text, b_nodes[k]) for k, n in a_rows)


def merge_keyvalues(base, ours, theirs):
    """(ours with what theirs changed from base, [paths both changed differently]); theirs wins those."""
    edits, clashes = [], []
    newline = '\r\n' if '\r\n' in ours else '\n'

    def copied(node):
        start, end = _span(theirs, node)
        text = theirs[start:end].replace('\r\n', '\n').replace('\n', newline)
        return text if text.endswith('\n') else text + newline

    def replace(old, new):
        start, end = old.key.start, _node_end(ours, old)[1]
        text = theirs[new.key.start:_node_end(theirs, new)[1]]
        edits.append((start, end, text.replace('\r\n', '\n').replace('\n', newline)))

    def level(base_nodes, our_nodes, their_nodes, opening, path):
        b_rows, o_rows, t_rows = _identities((base, base_nodes), (ours, our_nodes), (theirs, their_nodes))
        b_map, o_map, t_map = dict(b_rows), dict(o_rows), dict(t_rows)
        for key, old in b_rows:
            if key in t_map or key not in o_map:
                continue
            if not _same(base, old, ours, o_map[key]):
                clashes.append('/'.join([*path, old.key.value]))
            edits.append((*_span(ours, o_map[key]), ''))
        previous = None
        for key, node in t_rows:
            old, mine, where = b_map.get(key), o_map.get(key), [*path, node.key.value]
            if mine is None:
                if old is not None and _same(base, old, theirs, node):
                    continue  # ours removed it and theirs left it alone
                if old is not None:
                    clashes.append('/'.join(where))
                # After the entry theirs has it behind, so an ordered list keeps its order.
                spot = _span(ours, previous)[1] if previous is not None else opening
                text = copied(node)
                if spot and ours[spot - 1] != '\n':
                    text = newline + text
                edits.append((spot, spot, text))
                continue
            previous = mine
            if (old is not None and _same(base, old, theirs, node)) or _same(ours, mine, theirs, node):
                continue
            if node.value is None and mine.value is None:
                inner = old.children if old is not None and old.value is None else []
                level(inner, mine.children, node.children, ours.index('{', mine.key.end) + 1, where)
                continue
            if old is None or not _same(base, old, ours, mine):
                clashes.append('/'.join(where))
            replace(mine, node)

    level(parse_keyvalues(base).nodes, parse_keyvalues(ours).nodes, parse_keyvalues(theirs).nodes, 0, [])
    text = ours
    # Stable: insertions at one spot are applied last to first, so they read in the order they were made.
    for _, (start, end, new) in sorted(enumerate(edits), key=lambda e: (e[1][0], e[1][1], e[0]), reverse=True):
        text = text[:start] + new + text[end:]
    parse_keyvalues(text)
    return text, clashes


# ---------------------------------------------------------------- plain text


def _both(first, last):
    """Lines that 2 mods put in at the same place: what both have is there once."""
    for short, long in ((first, last), (last, first)):
        rest = iter(long)
        if all(line in rest for line in short):
            return long
    if any(c in line for line in first + last for c in '{}'):
        return first + last  # whole functions, which stay in 1 piece
    out = []
    for tag, i, j, x, y in SequenceMatcher(None, first, last, autojunk=False).get_opcodes():
        out += first[i:j] if tag == 'equal' else first[i:j] + last[x:y]
    return out


@functools.lru_cache(None)
def _changes(base, other):
    """What other changed in base, by lines. The same 2 texts are compared once in a job, however many steps ask."""
    b, o = ([line.rstrip('\r') for line in text.split('\n')] for text in (base, other))
    rows = SequenceMatcher(None, b, o, autojunk=False).get_opcodes()
    return tuple((i, j, tuple(o[x:y])) for tag, i, j, x, y in rows if tag != 'equal')


def _fuller(base, left, right):
    """Of 2 changes of the same lines the one that holds all of the other and only adds lines to it, else None."""
    short, long = sorted((left, right), key=len)
    kept = set(base)
    rest = iter(long)
    if all(line in kept for line in short) or not all(line in rest for line in short):
        return None
    return long if [x for x in short if x in kept] == [x for x in long if x in kept] else None


def merge_lines(base, ours, theirs):
    """(merged text, [line ranges of base both changed differently]); theirs wins those."""
    text, clashes = _merged_lines(base, ours, theirs)
    return text, list(clashes)


@functools.lru_cache(None)
def _merged_lines(base, ours, theirs):
    text, clashes = _merge_lines(base, ours, theirs)
    return text, tuple(clashes)


def _merge_lines(base, ours, theirs):
    newline = '\r\n' if '\r\n' in ours else '\n'
    b = [line.rstrip('\r') for line in base.split('\n')]

    def changes(other):
        return [(i, j, list(lines)) for i, j, lines in _changes(base, other)]

    def applied(rows, low, high):
        out, at = [], low
        for i, j, lines in rows:
            out += b[at:i] + lines
            at = j
        return out + b[at:high]

    mine, other = changes(ours), changes(theirs)
    out, clashes, at = [], [], 0
    while mine or other:
        low = min(rows[0][0] for rows in (mine, other) if rows)
        high, a_rows, b_rows, grew = low, [], [], True
        while grew:
            grew = False
            for rows, taken in ((mine, a_rows), (other, b_rows)):
                while rows and rows[0][0] <= high:
                    taken.append(rows.pop(0))
                    high, grew = max(high, taken[-1][1]), True
        out += b[at:low]
        left, right = applied(a_rows, low, high), applied(b_rows, low, high)
        if a_rows and b_rows and left != right:
            # Lines that are only put in before or after what the other one changed do not clash: both stay.
            first = [lines for i, j, lines in b_rows if i == j == low] if all(i == j and i in (low, high) for i, j, _ in b_rows) else None
            if first is not None:
                last = [lines for i, j, lines in b_rows if i == j == high != low]
                if all(i == j == low for i, j, _ in a_rows) and high == low:
                    right = _both(sum(first, []), left)
                else:
                    right = sum(first, []) + left + sum(last, [])
            elif all(i == j and i in (low, high) for i, j, _ in a_rows):
                right = (sum((lines for i, _, lines in a_rows if i == low), []) + right
                         + sum((lines for i, _, lines in a_rows if i == high != low), []))
            elif (fuller := _fuller(b[low:high], left, right)) is not None:
                left = right = fuller
            else:
                clashes.append(f'lines {low + 1} to {max(high, low + 1)}')
        out += right if b_rows else left
        at = high
    return newline.join(out + b[at:]), clashes


def merge_files(base, copies, keyvalues, script=False):
    """Merge [(mod, bytes)] in mount order onto base bytes: (bytes, [{mod, where}])."""
    base_text, _ = decode(base)
    text, encoding = decode(copies[0][1])
    clashes = []
    for mod, raw in copies[1:]:
        theirs, _ = decode(raw)
        merged = None
        if keyvalues:
            try:
                merged = merge_keyvalues(base_text, text, theirs)
            except ValueError:
                pass  # not KeyValues after all: merged by lines below
        before = text
        text, found = merged or merge_lines(base_text, text, theirs)
        if script:
            import universal_script_names  # noqa: PLC0415  it imports this module
            text = universal_script_names.joined(text, before, theirs)
        clashes += [{'mod': mod, 'where': where} for where in found]
    if script:
        import universal_script_names  # noqa: PLC0415  it imports this module
        newline = '\r\n' if '\r\n' in text else '\n'  # 2 mods can each open the same function to all scripts
        text = universal_script_names._shared_once(globals_first(text, base_text).replace('\r\n', '\n')).replace('\n', newline)
    return encode(text, encoding), clashes


# ---------------------------------------------------------------- the generated mod


def _files(folder):
    return {p.relative_to(folder).as_posix(): p for p in sorted(folder.rglob('*')) if p.is_file()} if folder.is_dir() else {}


MERGED_FOR = 'merged_for.vdf'  # in the generated mod: which mods each of its files was merged from. The game leaves out a merge of other mods.


def _shared(game, mods, rules):
    """(route, rows, copies, base, reason) of each file that several of these mounted mods have in different forms, in mount order."""
    import universal_mod_rebase  # noqa: PLC0415  it imports this module
    supplied = {}
    for mod in mods:
        for route, path in _files(packs.folder(game, mod['folder']) / rules['dir']).items():
            supplied.setdefault(route.casefold(), (route, []))[1].append((mod, path))
    for _, (route, rows) in sorted(supplied.items()):
        if len(rows) < 2:
            continue
        copies = [(mod['folder'], path.read_bytes()) for mod, path in rows]
        if len({raw for _, raw in copies}) < 2:
            continue
        base = next((p.read_bytes() for p in (game / r / route for r in rules['merge']['base_roots']) if p.is_file()), None)
        if base is None:  # a file of the game the mods were made for: they hold it
            held = {raw for mod, _ in rows if (raw := universal_mod_rebase.read_bases(packs.folder(game, mod['folder'])).get(route)) is not None}
            base = held.pop() if len(held) == 1 else None
        reason = None
        if base is None:
            reason = 'The game has no loose copy of this file to compare with'
        elif any(b'\0' in raw and raw[:2] not in (b'\xff\xfe', b'\xfe\xff') for raw in (base, *(raw for _, raw in copies))):
            reason = 'Not a text file'
        yield route, rows, copies, base, reason


def _sources(rows):
    return '|'.join(mod['id'].casefold() for mod, _ in rows)


def unfit(game, mods, rules):
    """The files whose merge in the game was made from other mods than these, as plan() takes them. One without MERGED_FOR fits no mods."""
    record = packs.real(game, f"{rules['mods_dir']}/{rules['merge']['folder']}") / MERGED_FOR
    try:
        made = {row.key.value: row.value.value for node in parse_keyvalues(decode(record.read_bytes())[0]).nodes for row in node.children if row.value is not None}
    except (FileNotFoundError, ValueError):  # a merge from before this file, or a damaged one
        made = {}
    now = {route: _sources(rows) for route, rows, _, _, reason in _shared(game, mods, rules) if not reason}
    return sorted(route for route in {*made, *now} if made.get(route) != now.get(route))


def plan(game, mods, rules):
    """What the generated mod has to hold for these mounted mods.

    mods: [{folder, id, priority}] in mount order, without the generated mod. rules: profile "overrides".
    Returns {writes: {route: bytes | None}, enabled, files: [...]}; routes are relative to the game folder.
    """
    merge = rules['merge']
    root = f"{rules['mods_dir']}/{merge['folder']}"
    wanted, report, sources = {}, [], []
    import universal_mod_rebase  # noqa: PLC0415  it imports this module
    import universal_script_names  # noqa: PLC0415  it imports this module
    lists = {route.casefold() for route in universal_mod_rebase.script_lists(game, rules)}
    for route, rows, copies, base, reason in _shared(game, mods, rules):
        row = {'path': route, 'mods': [name for name, _ in copies], 'merged': False, 'clashes': []}
        report.append(row)
        if reason:
            row['reason'] = reason
            continue
        if rule := universal_mod_rebase.list_rule(route):  # lines without values: read as KeyValues, 2 names would be 1 pair
            data = universal_mod_rebase.joined_lists(base, copies, rule)
        else:
            data, row['clashes'] = merge_files(base, copies, Path(route).suffix.casefold() in merge['keyvalues'],
                                                Path(route).suffix.casefold() in merge['scripts'])
            if route.casefold() in lists:
                text, encoding = decode(data)
                data = encode(universal_script_names.listed_once(text, decode(base)[0], universal_mod_rebase._rules()['sides']), encoding)
        row['merged'] = True
        wanted[f"{root}/{rules['dir']}/{route}"] = data
        sources.append((route, _sources(rows)))
    if wanted:
        fields = {**merge['mod'], rules['priority_key']: str(max(m['priority'] for m in mods) + 1)}
        body = ''.join(f'\t"{key}"\t\t"{value}"\n' for key, value in fields.items())
        wanted[f"{root}/{rules['settings_file']}"] = f'"Mod"\n{{\n{body}}}\n'.encode()
        body = ''.join(f'\t"{route}"\t\t"{names}"\n' for route, names in sources)
        wanted[f'{root}/{MERGED_FOR}'] = f'"MergedFor"\n{{\n{body}}}\n'.encode()
    present = {f'{root}/{route}': path for route, path in _files(packs.real(game, root)).items()}
    writes = {route: None for route in present if route.casefold() not in {w.casefold() for w in wanted}}
    writes.update({r: d for r, d in wanted.items() if not packs.real(game, r).is_file() or packs.real(game, r).read_bytes() != d})
    return {'writes': writes, 'enabled': bool(wanted), 'known': bool(present or wanted), 'files': report}
