"""Query an evidence database read-only (progress, packet, function, owner, search, xref) or record explicit findings."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import argparse, itertools, json, sys
from pathlib import Path
from native_evidence import EvidenceStore, consistent, load_names


def import_findings(store, source):
    source = Path(source)
    registry = json.loads(source.read_text(encoding='utf-8'))
    binary = registry['binarySha256']
    meta = store.get('artifact:' + binary, {})
    if not meta.get('imageBase'):
        raise ValueError('Artifact image base is not indexed')
    base = int(meta['imageBase'], 16)
    accepted = 0
    skipped = []
    notes = {r['id']: r for r in registry.get('findings', [])}
    for rva, row in registry.get('functions', {}).items():
        address = format(base + int(rva.removeprefix('0x'), 16), 'x')
        try:
            saved = store.db.execute(
                'SELECT f.source_sha,b.code FROM functions f LEFT JOIN blobs b ON b.sha=f.source_sha WHERE f.binary=? AND f.address=?',
                (binary, address),
            ).fetchone()
            if not saved:
                continue
            packet = dict(sourceSha256=saved[0], code=saved[1])
            if not packet['sourceSha256']:
                continue
            original = source.parent / 'bodies' / ('rva_' + rva.removeprefix('0x') + '.c')
            if not original.exists() or original.read_text(encoding='utf-8').replace('\r', '') != packet['code']:
                skipped.append(dict(address=address, reason='Retained body evidence differs'))
                continue
            if row.get('status') == 'resolved_static_contract':
                import hashlib

                if (
                    not original.exists()
                    or hashlib.sha256(original.read_bytes()).hexdigest() != row['reviewedSourceSha256']
                    or original.read_text(encoding='utf-8').replace('\r', '') != packet['code']
                ):
                    skipped.append(dict(address=address, reason='Resolved source evidence differs'))
                    continue
                store.finding(
                    binary,
                    address,
                    row['contract'],
                    status='resolved',
                    tags=row.get('tags', []),
                    evidence=[str(original)],
                    source_sha=packet['sourceSha256'],
                    refresh=False,
                )
                accepted += 1
            else:
                for note_id in row.get('findingIds', []):
                    note = notes[note_id]
                    if store.db.execute(
                        "SELECT 1 FROM findings WHERE binary=? AND address=? AND claim=? AND status='superseded'",
                        (binary, address, note['text']),
                    ).fetchone():
                        continue
                    store.finding(
                        binary,
                        address,
                        note['text'],
                        tags=note.get('tags', []),
                        scope='retained_observation',
                        evidence=[str(source)],
                        refresh=False,
                    )
                    accepted += 1
        except ValueError as error:
            skipped.append(dict(address=address, reason=str(error)))
    retired = store.retire_obsolete_observations()
    with store.db:
        store.progress()
    return dict(imported=accepted, skipped=skipped, obsoleteObservationsRetired=retired, progress=store.snapshot())


def answer(view, a, p):
    """Run one read-only query on an EvidenceView."""
    if a.action == 'progress':
        return view.progress()

    def prepare(image):
        if not a.database_only and (a.image or image):
            view.attach(a.image)
        if a.names:
            view.names = load_names(a.names, view.base, set(view.index()))

    if a.image and not a.binary:
        a.binary = a.image  # the file names its binary by content
    limit = a.limit if a.limit > 0 else None
    if a.action == 'search':
        if a.text is None and a.offset is None:
            p.error('search requires --text or --offset')
        rows = []
        for sha in [view.select(a.binary)] if a.binary else list(view.binaries()):
            view.select(sha)
            # Strings the database does not index are read from the binary file.
            prepare(image=a.offset is None and not a.code)
            starts = None
            if a.address:
                starts = [start for start in (view.owner(view.locate(text))[0] for text in a.address) if start is not None]
            if a.offset is not None:
                found = view.search_offset(a.offset, a.text, starts)
            elif a.code or starts is not None:
                found = view.search_code(a.text, a.regex, starts, a.lines)
            else:
                found = view.search_strings(a.text)
            module = view.binaries().get(sha, {}).get('name')
            rows += (
                {**row, 'module': module} if module and isinstance(row, dict) else row
                for row in itertools.islice(found, None if limit is None else limit + 1 - len(rows))
            )
        if not rows:
            view.notes.append('No match in ' + ', '.join(dict.fromkeys(view.searched)) + '.')
    else:
        view.select(a.binary)
        addresses = list(a.address or [])
        if a.rva:
            try:  # the older spelling: a base-prefixed integer, so plain digits are decimal
                addresses.append(hex(int(a.rva, 0)))
            except ValueError:
                addresses.append(a.rva)
        if not addresses:
            p.error(f'{a.action} requires --address')
        prepare(image=True)
        if a.action == 'packet':
            return view.packet(addresses[0])
        if a.action == 'function':
            rows = [view.function(view.locate(text), code=not a.brief) for text in addresses]
            return rows[0] if len(rows) == 1 else rows
        if a.action == 'owner':
            return [view.owner_row(text) for text in addresses]
        rows = [row for text in addresses for row in view.xref(view.locate(text), a.span, a.usage)]
    if limit is not None and len(rows) > limit:
        del rows[limit:]
        view.notes.append(f'Stopped at {limit} rows; --limit 0 returns all')
    return rows


def plain(action, result):
    """Readable text for a terminal; the JSON form stays the default."""

    def place(row):
        return row.get('address') or row.get('rva') or row.get('query')

    def named(row):
        # "name"+0x54: the address lies 0x54 bytes after the member that its only writer set to that string.
        found = [f'{json.dumps(item["string"])}{item["offset"]:+#x}' for item in row.get('initializedWith', [])]
        return '  initialized next to ' + ' | '.join(found) if found else ''

    lines = []
    rows = result if isinstance(result, list) else [result]
    if action in ('function', 'owner'):
        for row in rows:
            if row.get('indexed') is False:
                thunk = row.get('thunk')
                lines.append(
                    f'{row["query"]}: not indexed ({row["reason"]})'
                    + (f'; {thunk["form"]} to {place(thunk)} {thunk.get("name") or ""}' if thunk else '')
                    + (f'  {row["section"]}' if row.get('section') else '')
                    + (f'  {json.dumps(row["string"])}' if 'string' in row else '')
                    + named(row)
                )
            elif action == 'owner':
                lines.append(f'{row["query"]} -> {row["function"]} {row["name"]} +{row["offset"]:#x} ({row["evidence"]})')
            else:
                lines.append(f'// {place(row)} {row["name"]} ({row["status"]}; {row["ownerEvidence"]})')
                for title, key in (('callers', 'callers'), ('callees', 'callees')):
                    lines += [f'// {title}:'] + [
                        f'//   {place(item) or "?"} {item.get("name") or ""} {"/".join(item["kinds"])} x{item["sites"] if key == "callees" else len(item["sites"])}'
                        for item in row[key]
                    ]
                lines += ['// globals:'] + [
                    f'//   {place(item)} {"/".join(item["kinds"])} x{item["sites"]}'
                    + (f' {json.dumps(item["string"])}' if 'string' in item else '')
                    + named(item)
                    for item in row['globals']
                ]
                lines.append(row.get('pseudocode', ''))
    elif action == 'xref':
        for row in rows:
            if row['kind'] == 'PSEUDOCODE_LINE':
                lines.append(f'{row["function"]} {row["name"]}:{row["line"]}: {row["text"]}')
                continue
            who = (
                f'{row["function"]}+{row["offset"]:#x} {row["name"]}'
                if 'function' in row
                else f'{row["unindexedFunction"]}+{row["offset"]:#x} not indexed'
                if 'unindexedFunction' in row
                else row.get('section') or ''
            )
            lines.append(
                f'{row.get("source", row["sourceRva"])} {row["kind"]} -> {row.get("target", row["targetRva"])}  {who}  ({row["evidence"]})'
            )
    elif action == 'search':
        for row in rows:
            head = f'{place(row)} {row.get("name") or ""}'.rstrip()
            if 'line' in row:
                lines.append(f'{head}:{row["line"]}: {row["text"]}  ({row["form"]})')
            elif 'lines' in row:
                lines += [f'{head}:{item["line"]}: {item["text"]}' for item in row['lines']] or [head]
            elif 'pseudocode' in row:
                lines += [f'// {head} ({row["status"]})', row['pseudocode']]
            else:
                lines.append(f'{head} {json.dumps(row["text"])} ({row["source"]}) <- {row.get("function") or "no indexed reference"}')
    else:
        lines.append(json.dumps(result, indent=2))
    return '\n'.join(lines)


QUERIES = ('progress', 'packet', 'function', 'owner', 'search', 'xref')
WRITERS = ('finding', 'import-findings')
COMMANDS = ('evidence', *QUERIES, *WRITERS)


def read_only(argv):
    """True for a native-analysis command line that only queries an evidence database."""
    argv = list(argv)[1:] if list(argv)[:1] == ['evidence'] else list(argv)
    return bool(argv) and argv[0] in QUERIES


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if argv[:1] == ['evidence']:  # optional group name: "evidence packet" is "packet"
        argv = argv[1:]
    p = argparse.ArgumentParser(
        prog='native-analysis',
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog='progress, packet, function, owner, search and xref open the database read-only and create no file next to it; '
        'finding and import-findings write.\n'
        'function: pseudocode, callees, globals and callers of the function that holds --address.\n'
        'owner: the function that holds each --address.\n'
        'search: --text in strings, or with --code in pseudocode and names; --offset N finds structure member accesses.\n'
        'xref: references to --address (--span N for a structure or table), each with its containing function.',
    )
    p.add_argument('action', choices=[*QUERIES, *WRITERS])
    p.add_argument('--database', required=True)
    p.add_argument(
        '--binary',
        help='SHA-256, unique SHA-256 prefix, file name or file path of an indexed binary. Default: the only one; search covers all',
    )
    p.add_argument(
        '--address',
        action='append',
        help='Hexadecimal virtual address or RVA, 0x optional; va: or rva: in front forces the reading. Repeatable. For search: only these functions',
    )
    p.add_argument('--rva', help='xref: older spelling of --address')
    p.add_argument(
        '--image',
        help='Binary file for static bytes (strings, stored pointers, unwind chunks, thunks). Default: the path recorded with the database while its SHA-256 still matches',
    )
    p.add_argument('--database-only', action='store_true', help='Never read the binary file')
    p.add_argument(
        '--names',
        action='append',
        help='Names table (CSV with a header row, or JSON) joined on the function address; repeatable',
    )
    p.add_argument('--text', help='search: text to find, any case')
    p.add_argument('--code', action='store_true', help='search: in pseudocode and function names instead of strings')
    p.add_argument('--regex', action='store_true', help='search --code: --text is a regular expression, matched per line')
    p.add_argument('--lines', action='store_true', help='search --code: return the matching lines, not whole functions')
    p.add_argument('--offset', type=lambda x: int(x, 0), help='search: structure member byte offset to look for in pseudocode')
    p.add_argument('--span', type=lambda x: int(x, 0), default=1, help='xref: byte count of the target (structure, table)')
    p.add_argument('--usage', action='store_true', help='xref: add pseudocode lines that name the address (how a global or ConVar is registered and used)')
    p.add_argument('--brief', action='store_true', help='function: leave the pseudocode out')
    p.add_argument('--limit', type=int, default=100, help='search and xref: rows to return, 0 for all')
    p.add_argument('--plain', action='store_true', help='Print readable text instead of JSON')
    p.add_argument('--input', help='finding and import-findings: structured JSON (claim/status/tags/unresolved/evidence/scope)')
    p.add_argument('--out')
    a = p.parse_args(argv)
    if a.action in QUERIES:
        if a.span < 1:
            p.error('--span must be at least 1')
        result, notes = consistent(a.database, lambda view: answer(view, a, p))
        for note in notes:
            print(note, file=sys.stderr)
    else:
        store = EvidenceStore(Path(a.database).resolve(strict=True))
        try:
            if a.action == 'import-findings':
                if not a.input:
                    p.error('import-findings requires --input')
                result = import_findings(store, a.input)
            else:
                if not a.binary or not a.address or not a.input:
                    p.error('finding requires --binary, --address and --input')
                claim = json.loads(Path(a.input).read_text(encoding='utf-8'))
                text = claim.pop('claim')
                result = dict(
                    findingId=store.finding(a.binary, a.address[0], text, **claim), progress=store.snapshot()
                )
        finally:
            store.close()
    if a.out:
        from native_analysis import write

        write(a.out, result)
    print(plain(a.action, result) if a.plain else json.dumps(result))
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(2)
