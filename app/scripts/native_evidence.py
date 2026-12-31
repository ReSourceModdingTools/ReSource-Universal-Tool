"""Artifact-independent, incremental evidence and finding ledger.

One SQLite writer, concurrent WAL readers, content-addressed pseudocode,
indexed references/strings, and materialized progress. No target execution.
Resolved contracts are explicit author decisions, never decompiler successes.
EvidenceStore is the writer. Queries go through EvidenceView, which never
writes, creates no file next to the database and reads every evidence layout.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


from array import array
from pathlib import Path
import bisect, hashlib, itertools, json, re, sqlite3, time, os, tempfile


def address_key(value):
    value = str(value).lower().removeprefix('0x')
    try:
        return format(int(value, 16), 'x')
    except ValueError:
        return value


class EvidenceStore:
    def __init__(self, path):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.db = sqlite3.connect(self.path, timeout=60)
        self.on_update = None
        self._last_update = time.monotonic()
        self.db.executescript('''
        PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;
        PRAGMA cache_size=-262144; PRAGMA temp_store=MEMORY;
        CREATE TABLE IF NOT EXISTS blobs(sha TEXT PRIMARY KEY,code TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS functions(binary TEXT,address TEXT,name TEXT,status TEXT,
          source_sha TEXT,error TEXT,body_bytes INTEGER,shape_sha TEXT,PRIMARY KEY(binary,address));
        CREATE INDEX IF NOT EXISTS function_status ON functions(binary,status);
        CREATE INDEX IF NOT EXISTS function_shapes ON functions(binary,shape_sha);
        CREATE TABLE IF NOT EXISTS families(binary TEXT,address TEXT,shape TEXT,PRIMARY KEY(binary,address));
        CREATE INDEX IF NOT EXISTS family_shape ON families(binary,shape);
        CREATE TABLE IF NOT EXISTS refs(binary TEXT,owner TEXT,source TEXT,target TEXT,kind TEXT,
          PRIMARY KEY(binary,owner,source,target,kind));
        CREATE INDEX IF NOT EXISTS reference_target ON refs(binary,target);
        CREATE TABLE IF NOT EXISTS reference_inventory(binary TEXT,address TEXT,body_bytes INTEGER,PRIMARY KEY(binary,address));
        CREATE TABLE IF NOT EXISTS strings(binary TEXT,address TEXT,value TEXT,PRIMARY KEY(binary,address));
        CREATE TABLE IF NOT EXISTS ingested(path TEXT PRIMARY KEY,size INTEGER,mtime INTEGER);
        CREATE TABLE IF NOT EXISTS findings(id TEXT PRIMARY KEY,binary TEXT,address TEXT,source_sha TEXT,
          status TEXT,tags TEXT,claim TEXT,unresolved TEXT,evidence TEXT,scope TEXT);
        CREATE INDEX IF NOT EXISTS finding_function ON findings(binary,address);
        CREATE TABLE IF NOT EXISTS stages(binary TEXT,name TEXT,profile TEXT,status TEXT,detail TEXT,
          updated REAL,PRIMARY KEY(binary,name,profile));
        CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY,value TEXT);
        ''')

    def close(self):
        self.db.close()

    def get(self, key, default=None):
        r = self.db.execute('SELECT value FROM meta WHERE key=?', (key,)).fetchone()
        return json.loads(r[0]) if r else default

    def put(self, key, value):
        self.db.execute('INSERT OR REPLACE INTO meta VALUES(?,?)', (key, json.dumps(value)))

    def unchanged(self, path):
        path = Path(path)
        s = path.stat()
        row = self.db.execute('SELECT size,mtime FROM ingested WHERE path=?', (str(path.resolve()),)).fetchone()
        return row == (s.st_size, s.st_mtime_ns)

    def stamp(self, path):
        path = Path(path)
        s = path.stat()
        self.db.execute(
            'INSERT OR REPLACE INTO ingested VALUES(?,?,?)', (str(path.resolve()), s.st_size, s.st_mtime_ns)
        )

    def ingest_rows(self, binary, rows):
        count = 0
        for r in rows:
            address = address_key(r['address'])
            code = r.get('pseudocode', '').replace('\r', '')
            sha = hashlib.sha256(code.encode()).hexdigest() if code else None
            shape = (
                hashlib.sha256(
                    re.sub(
                        r'\s+',
                        '',
                        re.sub(
                            r'/\*.*?\*/', '', re.sub(r'FUN_' + re.escape(address) + r'\b', 'SELF', code), flags=re.S
                        ),
                    ).encode()
                ).hexdigest()
                if code
                else None
            )
            if code:
                self.db.execute('INSERT OR IGNORE INTO blobs VALUES(?,?)', (sha, code))
            if code and len(code) < 65536:
                skeleton = re.sub(r'/\*.*?\*/', '', code, flags=re.S)
                skeleton = re.sub(r'FUN_[a-f0-9]+', 'FUNCTION', skeleton)
                skeleton = re.sub(r'\b(?:_?DAT|PTR\w*)_[a-f0-9]+', 'GLOBAL', skeleton)
                skeleton = re.sub(r'"(?:\\.|[^"\\])*"', 'STRING', skeleton)
                skeleton = re.sub(r'\b0x[0-9a-f]+\b|(?<!\w)\d+(?:\.\d+)?(?!\w)', 'NUMBER', skeleton)
                skeleton = re.sub(r'\b([a-zA-Z]+Var|local_|param_)\d+\b', r'\1N', skeleton)
                family = hashlib.sha256(re.sub(r'\s+', '', skeleton).encode()).hexdigest()
                self.db.execute('INSERT OR REPLACE INTO families VALUES(?,?,?)', (binary, address, family))
            prior = self.db.execute(
                'SELECT source_sha FROM functions WHERE binary=? AND address=?', (binary, address)
            ).fetchone()
            # Inventory imports never downgrade a recovered body. Failed newer
            # attempts remain in stages while the last usable body stays cached.
            if not prior or code or not prior[0]:
                self.db.execute(
                    'INSERT OR REPLACE INTO functions VALUES(?,?,?,?,?,?,?,?)',
                    (
                        binary,
                        address,
                        r.get('name', ''),
                        r.get('status', 'indexed_only'),
                        sha,
                        r.get('error'),
                        r.get('bodyBytes', 0),
                        shape,
                    ),
                )
            complete = self.db.execute(
                'SELECT body_bytes FROM reference_inventory WHERE binary=? AND address=?', (binary, address)
            ).fetchone()
            body_bytes = r.get('bodyBytes', 0)
            if not complete or body_bytes and complete[0] != body_bytes:
                refs = [
                    (binary, address, address_key(x['from']), address_key(x['to']), x.get('type', ''))
                    for x in r.get('references', [])
                ]
                if refs:
                    self.db.executemany('INSERT OR IGNORE INTO refs VALUES(?,?,?,?,?)', refs)
                if r.get('status') == 'indexed_only' and r.get('referencesCapped') is False:
                    self.db.execute(
                        'INSERT OR REPLACE INTO reference_inventory VALUES(?,?,?)', (binary, address, body_bytes)
                    )
            count += 1
            if self.on_update and count % 256 == 0 and time.monotonic() - self._last_update > 1:
                self.db.commit()
                self.on_update()
                self._last_update = time.monotonic()
        return count

    def ingest(self, binary, path):
        path = Path(path)
        if self.unchanged(path):
            key = 'reference-inventory:' + str(path.resolve())
            if path.name == 'functions.jsonl' and not self.get(key):
                with path.open(encoding='utf-8') as stream:
                    first = stream.readline()
                if first and json.loads(first).get('status') == 'indexed_only':
                    with self.db:
                        with path.open(encoding='utf-8') as stream:
                            for line in stream:
                                row = json.loads(line)
                                if row.get('referencesCapped') is False:
                                    self.db.execute(
                                        'INSERT OR REPLACE INTO reference_inventory VALUES(?,?,?)',
                                        (binary, address_key(row['address']), row.get('bodyBytes', 0)),
                                    )
                        self.put(key, True)
            return 0
        with self.db:
            if path.name == 'strings.jsonl':
                count = 0
                with path.open(encoding='utf-8') as stream:
                    for line in stream:
                        r = json.loads(line)
                        self.db.execute(
                            'INSERT OR REPLACE INTO strings VALUES(?,?,?)',
                            (binary, address_key(r['address']), r['value']),
                        )
                        count += 1
            elif path.parent.name == 'completed':
                envelope = json.loads(path.read_text(encoding='utf-8'))
                payload = envelope['payload']
                if hashlib.sha256(payload.encode()).hexdigest() != envelope['sha256']:
                    raise ValueError('Incomplete function checkpoint')
                count = self.ingest_rows(binary, [json.loads(payload)])
            else:
                with path.open(encoding='utf-8') as stream:
                    count = self.ingest_rows(binary, (json.loads(line) for line in stream))
            self.stamp(path)
        return count

    def stage(self, binary, name, profile, status, detail=None):
        with self.db:
            self.db.execute(
                'INSERT OR REPLACE INTO stages VALUES(?,?,?,?,?,?)',
                (binary, name, profile, status, json.dumps(detail or {}), time.time()),
            )
            self.progress()

    def progress(self):
        counts = dict(self.db.execute('SELECT status,COUNT(*) FROM functions GROUP BY status'))
        recovered = counts.get('decompiled', 0)
        resolved = self.db.execute(
            "SELECT COUNT(DISTINCT f.binary||':'||f.address) FROM functions f JOIN findings r ON r.binary=f.binary AND r.address=f.address AND r.source_sha=f.source_sha WHERE r.status='resolved' AND r.scope='function_contract'"
        ).fetchone()[0]
        stale = self.db.execute(
            "SELECT COUNT(*) FROM findings r JOIN functions f ON r.binary=f.binary AND r.address=f.address WHERE r.status<>'superseded' AND r.source_sha IS NOT NULL AND r.source_sha<>f.source_sha"
        ).fetchone()[0]
        result = dict(
            schema='resource-investigation-progress-v1',
            knownFunctions=sum(counts.values()),
            recoveredBodies=recovered,
            failedBodies=counts.get('failed', 0),
            indexedOnly=counts.get('indexed_only', 0),
            resolvedLocalContracts=resolved,
            staleFindings=stale,
            findings=self.db.execute('SELECT COUNT(*) FROM findings').fetchone()[0],
            stages=dict(self.db.execute('SELECT status,COUNT(*) FROM stages GROUP BY status')),
            semanticCompletionInferred=False,
            updated=time.time(),
        )
        self.put('progress', result)
        for destination in self.get('progress-outputs', []):
            target = Path(destination)
            if not target.parent.is_dir():
                continue
            try:
                previous = json.loads(target.read_text(encoding='utf-8')) if target.exists() else {}
            except (OSError, ValueError):
                previous = {}
            previous.update(result)
            handle, name = tempfile.mkstemp(prefix=target.name + '.', suffix='.tmp', dir=target.parent)
            try:
                with os.fdopen(handle, 'w', encoding='utf-8') as output:
                    json.dump(previous, output, indent=2)
                rut_scratch.replace(name, target)
            finally:
                if os.path.exists(name):
                    os.unlink(name)
        return result

    def snapshot(self):
        return self.get('progress', {})

    def finding(
        self,
        binary,
        address,
        claim,
        *,
        status='partial',
        tags=(),
        unresolved=(),
        evidence=(),
        scope='function_contract',
        source_sha=None,
        refresh=True
    ):
        if status not in ('partial', 'resolved', 'out_of_scope', 'superseded'):
            raise ValueError('Unsupported finding status')
        if status == 'resolved' and unresolved:
            raise ValueError('Resolved finding still has unresolved requirements')
        address = address_key(address)
        current = self.db.execute(
            'SELECT source_sha FROM functions WHERE binary=? AND address=?', (binary, address)
        ).fetchone()
        if not current or not current[0]:
            raise ValueError('A body-backed finding requires a recovered function')
        if source_sha and source_sha != current[0]:
            raise ValueError('Finding evidence changed; reinterpret before tagging resolved')
        source_sha = source_sha or current[0]
        key = hashlib.sha256(json.dumps([binary, address, claim, scope], sort_keys=True).encode()).hexdigest()
        with self.db:
            self.db.execute(
                'INSERT OR REPLACE INTO findings VALUES(?,?,?,?,?,?,?,?,?,?)',
                (
                    key,
                    binary,
                    address,
                    source_sha,
                    status,
                    json.dumps(list(tags)),
                    claim,
                    json.dumps(list(unresolved)),
                    json.dumps(list(evidence)),
                    scope,
                ),
            )
            if refresh:
                self.progress()
        return key

    def retire_obsolete_observations(self):
        """Keep old-source notes historical only after an explicit current resolution.

        Never infer resolution or retire unresolved contracts/caller evidence. The
        original claim, digest and evidence remain available in interpretation packets.
        """
        rows = self.db.execute("""SELECT n.id,n.tags,n.evidence,f.source_sha,r.id
            FROM findings n JOIN functions f ON f.binary=n.binary AND f.address=n.address
            JOIN findings r ON r.binary=f.binary AND r.address=f.address
            WHERE n.status='partial' AND n.scope='retained_observation'
              AND n.source_sha<>f.source_sha AND r.status='resolved'
              AND r.scope='function_contract' AND r.source_sha=f.source_sha""").fetchall()
        updates = {}
        for identity, tags, evidence, current, resolution in rows:
            if identity in updates:
                continue
            tag_list = json.loads(tags)
            tag = 'superseded_by_current_review'
            if tag not in tag_list:
                tag_list.append(tag)
            history = json.loads(evidence)
            history.append(dict(supersededBy=resolution, reviewedSourceSha256=current))
            updates[identity] = (json.dumps(tag_list), json.dumps(history), identity)
        with self.db:
            self.db.executemany(
                "UPDATE findings SET status='superseded',tags=?,evidence=? WHERE id=?", updates.values()
            )
        return len(updates)

    def packet(self, binary, address):
        address = address_key(address)
        row = self.db.execute(
            'SELECT f.name,f.status,f.source_sha,b.code,f.error,f.shape_sha FROM functions f LEFT JOIN blobs b ON b.sha=f.source_sha WHERE binary=? AND address=?',
            (binary, address),
        ).fetchone()
        if not row:
            raise ValueError('Function not indexed')
        notes = [
            dict(
                id=r[0],
                status=r[1],
                tags=json.loads(r[2]),
                claim=r[3],
                unresolved=json.loads(r[4]),
                stale=r[5] != row[2],
            )
            for r in self.db.execute(
                'SELECT id,status,tags,claim,unresolved,source_sha FROM findings WHERE binary=? AND address=?',
                (binary, address),
            )
        ]
        refs = self.db.execute(
            'SELECT source,target,kind FROM refs WHERE binary=? AND owner=?', (binary, address)
        ).fetchall()
        callers = self.db.execute(
            "SELECT DISTINCT owner FROM refs WHERE binary=? AND target=? AND (kind LIKE '%CALL%' OR kind LIKE '%JUMP%')",
            (binary, address),
        ).fetchall()
        strings = self.db.execute(
            'SELECT DISTINCT s.address,s.value FROM refs r JOIN strings s ON s.binary=r.binary AND s.address=r.target WHERE r.binary=? AND r.owner=?',
            (binary, address),
        ).fetchall()
        code = row[3] or ''
        lines = code.splitlines()
        branches = [
            dict(line=k + 1, text=l) for k, l in enumerate(lines) if re.search(r'\b(if|switch|case|while|return)\b', l)
        ]
        duplicates = (
            [
                r[0]
                for r in self.db.execute(
                    'SELECT address FROM functions WHERE binary=? AND shape_sha=? AND address<>? LIMIT 32',
                    (binary, row[5], address),
                )
            ]
            if row[5]
            else []
        )
        family = self.db.execute(
            'SELECT shape FROM families WHERE binary=? AND address=?', (binary, address)
        ).fetchone()
        variants = (
            [
                r[0]
                for r in self.db.execute(
                    'SELECT address FROM families WHERE binary=? AND shape=? AND address<>? LIMIT 32',
                    (binary, family[0], address),
                )
            ]
            if family
            else []
        )
        callee_notes = [
            dict(address=a, status=s, claim=c, stale=p != q)
            for a, s, c, p, q in self.db.execute(
                'SELECT DISTINCT f.address,r.status,r.claim,r.source_sha,f.source_sha FROM refs x JOIN functions f ON f.binary=x.binary AND f.address=x.target JOIN findings r ON r.binary=f.binary AND r.address=f.address WHERE x.binary=? AND x.owner=?',
                (binary, address),
            )
        ]
        return dict(
            binarySha256=binary,
            address=address,
            name=row[0],
            status=row[1],
            sourceSha256=row[2],
            findings=notes,
            callers=[r[0] for r in callers],
            strings=[dict(address=a, value=v) for a, v in strings],
            references=[dict(source=s, target=t, kind=k) for s, t, k in refs],
            branchIndex=branches,
            exactNormalizedCandidates=duplicates,
            structuralComparisonCandidates=variants,
            calleeFindings=callee_notes,
            code=code,
            error=row[4],
            authority='Recovered code and explicit findings; shape matches and branches are navigation aids, not semantic equivalence',
        )

    def cached(self, binary):
        return {
            r[0]
            for r in self.db.execute("SELECT address FROM functions WHERE binary=? AND status='decompiled'", (binary,))
        }

    def failed(self, binary):
        return {
            a: e
            for a, e in self.db.execute(
                "SELECT address,error FROM functions WHERE binary=? AND status='failed'", (binary,)
            )
        }


def _hex_int(text):
    return int(str(text).strip().lower().removeprefix('0x'), 16)


def restates(name, *addresses):
    """True when a name only repeats an address of its own function (FUN_140001000, sub_1000)."""
    tail = str(name).lower().rsplit('_', 1)[-1].removeprefix('0x').lstrip('0')
    return any(tail == format(address, 'x') for address in addresses)


def load_names(paths, base, known=()):
    """Names tables -> {function RVA: name}.

    A table is CSV with a header row, or JSON: an object {address: name} or an array of objects.
    The address column is the one whose values hit the most known function addresses (virtual
    addresses or RVAs, hexadecimal, 0x optional). Names come from the columns whose header
    contains "name"; a value that only repeats the address (FUN_140001000) is skipped and
    distinct names of one function are joined with " / ".
    """
    import csv, io

    def rva_of(value):
        value = str(value).strip()
        if not re.fullmatch(r'(?:0[xX])?[0-9a-fA-F]+', value):
            return None
        number = int(value, 16)
        return number - base if base and number >= base else number

    names = {}
    for path in paths:
        path = Path(path).resolve(strict=True)
        text = path.read_text(encoding='utf-8-sig')
        if path.suffix.lower() == '.json':
            rows = json.loads(text)
            if isinstance(rows, dict):
                rows = [dict(address=key, name=value) for key, value in rows.items()]
        else:
            rows = list(csv.DictReader(io.StringIO(text, newline='')))
        rows = [row for row in rows if isinstance(row, dict)]
        columns = list(dict.fromkeys(key for row in rows for key in row if isinstance(key, str)))
        scores = dict.fromkeys(columns, 0)
        for row in rows:
            for column in columns:
                rva = rva_of(row.get(column) or '')
                if rva is not None and (not known or rva in known):
                    scores[column] += 1
        address = max(columns, key=scores.get, default=None)
        labels = [column for column in columns if column != address and 'name' in column.lower()]
        if address is None or not scores[address] or not labels:
            raise ValueError(
                f'{path}: a names table needs a column of function addresses of this binary and a column whose header contains "name"'
            )
        for row in rows:
            rva = rva_of(row.get(address) or '')
            if rva is None:
                continue
            for column in labels:
                value = str(row.get(column) or '').strip()
                if value and not restates(value, rva, rva + (base or 0)) and value not in names.setdefault(rva, []):
                    names[rva].append(value)
    return {rva: ' / '.join(found) for rva, found in names.items() if found}


class ReadOnly:
    """Read-only SQLite connection that leaves the database folder as it found it.

    sqlite3 mode=ro on a WAL database creates <db>-wal and <db>-shm, leaves them behind and cannot
    open such a database on read-only media at all. With no frames pending in a write-ahead log
    the main file is complete, so it is opened immutable: no lock, no side file. Pending frames (a
    live or interrupted writer) need the shared wal-index, so that state is read through mode=ro;
    a side file this connection had to create is removed on close where the platform refuses to
    delete a file another process holds open (Windows), so a writer that arrived meanwhile keeps it.
    """

    def __init__(self, path, shared=False):
        self.path = Path(path).resolve(strict=True)
        with self.path.open('rb') as stream:
            header = stream.read(20)
        if header[:16] != b'SQLite format 3\0':
            raise ValueError(f'Not an SQLite evidence database: {self.path}')
        self.side = [self.path.with_name(self.path.name + suffix) for suffix in ('-wal', '-shm')]
        self.created = [item for item in self.side if not item.exists()]
        # Header bytes 18 and 19 are the file format write and read versions; 2 selects the write-ahead log.
        self.immutable = not shared and 2 in header[18:20] and not self._pending()
        self.stamp = self._stamp()
        self.db = sqlite3.connect(
            self.path.as_uri() + ('?mode=ro&immutable=1' if self.immutable else '?mode=ro'), uri=True, timeout=60
        )

    def _pending(self):
        return self.side[0].exists() and self.side[0].stat().st_size > 0

    def _stamp(self):
        main = self.path.stat()
        return main.st_size, main.st_mtime_ns, self._pending()

    def changed(self):
        """True when a writer touched the database during a lock-free read: read again with shared=True."""
        return self.immutable and self._stamp() != self.stamp

    def close(self):
        self.db.close()
        if os.name == 'nt' and not self.immutable:
            for item in self.created:
                try:
                    if item.exists() and (item == self.side[1] or item.stat().st_size == 0):
                        item.unlink()
                except OSError:
                    pass  # held by another connection, which still needs it


def consistent(path, query):
    """(query(view), notes) from a read-only EvidenceView of the database at path.

    The first read takes no lock. When a writer changed the database meanwhile, or the read met a
    page the writer was replacing, the query runs once more through the shared wal-index.
    """
    for shared in (False, True):
        view = raced = None
        try:
            view = EvidenceView(path, shared)
            result = query(view)
        except sqlite3.DatabaseError as error:
            if shared or (view is not None and not view.source.immutable):
                raise ValueError(f'Evidence database {path} could not be read: {error}') from error
            raced = True
        finally:
            if view is not None:
                raced = view.close() or raced
        if not raced:
            return result, view.notes


# Native Analysis reads PE32+ (x64) images: a stored pointer fills 8 bytes.
POINTER_BYTES = 8


class EvidenceView:
    """Read-only queries that work on every evidence layout RUT has written.

    analyze: functions(binary,rva,name,bytes,sha256) strings(binary,rva,value) refs(binary,source,target,kind)
    ghidra:  pseudocode(binary,rva,name,status,code,error) refs(binary,source,target,kind)
    ledger:  functions(binary,address,..) blobs(sha,code) refs(binary,owner,source,target,kind) strings(binary,address,value)
    One file may hold several of them (empty ledger tables next to a filled ghidra export), so each
    query reads every table that has rows for the binary. Addresses are RVA integers inside this
    class: the integer tables store RVAs, the ledger stores hexadecimal virtual addresses.
    """

    FLOW = ('CALL', 'JUMP')

    def __init__(self, path, shared=False):
        self.source = ReadOnly(path, shared)
        self.db = self.source.db
        try:
            self.columns = {
                table: [row[1] for row in self.db.execute('PRAGMA table_info("%s")' % table.replace('"', '""'))]
                for (table,) in self.db.execute("SELECT name FROM sqlite_master WHERE type='table'").fetchall()
            }
        except sqlite3.Error:
            self.source.close()
            raise
        self.notes = []
        self.searched = []  # what the searches of this view read, for an answer without rows
        self.names = {}
        self.sha = self.base = self.image = self._binaries = self._index = None
        self.virtual = False
        self._starts = []
        self._code = []
        self._chunks = {}
        self._from = {}
        self._sources = None

    def close(self):
        """Close; True when the read raced a writer and must be repeated with shared=True."""
        changed = self.source.changed()
        self.source.close()
        return changed

    def has(self, table, *columns):
        return table in self.columns and all(column in self.columns[table] for column in columns)

    def binaries(self):
        """{sha256: {path, name, imageBase}} for every binary the database or its run folder names."""
        if self._binaries is None:
            found = {}
            for table in ('pseudocode', 'functions', 'strings', 'refs'):
                if self.has(table, 'binary') and not (table == 'refs' and found):
                    for (sha,) in self.db.execute(f'SELECT DISTINCT binary FROM {table}'):
                        found.setdefault(sha, {})
            if self.has('meta', 'key', 'value'):
                for key, value in self.db.execute("SELECT key,value FROM meta WHERE key LIKE 'artifact:%'"):
                    try:
                        info = json.loads(value)
                    except ValueError:
                        continue
                    if isinstance(info, dict):
                        found.setdefault(key.partition(':')[2], {}).update(
                            {field: info[field] for field in ('path', 'imageBase') if info.get(field)}
                        )
            # The analyze and ghidra commands write these next to the database.
            folder = self.source.path.parent
            for file in (folder / 'report.json', folder / 'export' / 'summary.json'):
                try:
                    report = json.loads(file.read_text(encoding='utf-8'))
                except (OSError, ValueError):
                    continue
                if not isinstance(report, dict):
                    continue
                nested = [row for value in report.values() if isinstance(value, list) for row in value]
                for row in [report, *(row for row in nested if isinstance(row, dict))]:
                    info = found.get(row.get('sha256') or row.get('executableSha256'))
                    if info is None:
                        continue
                    for field, target in (('binary', 'path'), ('program', 'name'), ('imageBase', 'imageBase')):
                        if row.get(field) is not None and isinstance(row[field], (str, int)):
                            info.setdefault(target, row[field])
            for info in found.values():
                base = info.get('imageBase')
                info['imageBase'] = base if type(base) is int else _hex_int(base) if base else None
                if not info.get('name') and info.get('path'):
                    info['name'] = re.split(r'[\\/]', info['path'])[-1]
            self._binaries = found
        return self._binaries

    def select(self, binary=None):
        """Choose the binary by SHA-256, unique SHA-256 prefix, file name, or a file on disk; returns its SHA-256."""
        known = self.binaries()
        listed = ', '.join(f'{sha} ({info.get("name") or "no file name recorded"})' for sha, info in known.items())
        if binary is None:
            if len(known) != 1:
                raise ValueError(f'--binary is required: this database indexes {len(known)} binaries: {listed or "none"}')
            hits = list(known)
        else:
            wanted = str(binary).strip().lower()
            parts = re.split(r'[\\/]', wanted)
            hits = [sha for sha in known if sha.lower() == wanted]
            # A path names one file, so its content decides; a bare name is the recorded file name.
            for by_content in (len(parts) > 1, False, True):
                if hits:
                    break
                if by_content and Path(binary).is_file():
                    with Path(binary).open('rb') as stream:
                        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
                    hits = [sha for sha in known if sha.lower() == digest]
                    if not hits and len(parts) > 1:
                        raise ValueError(f'{binary} (SHA-256 {digest}) is not indexed in this database. Indexed: {listed or "none"}')
                elif not by_content:
                    hits = [sha for sha, info in known.items() if (info.get('name') or '').lower() == parts[-1]]
                    if not hits and re.fullmatch('[0-9a-f]+', wanted):
                        hits = [sha for sha in known if sha.lower().startswith(wanted)]
        if len(hits) != 1:
            state = 'matches several indexed binaries' if hits else 'is not indexed in this database'
            raise ValueError(f'Binary {binary} {state}. Indexed: {listed or "none"}')
        if hits[0] != self.sha:
            self.sha = hits[0]
            self.base = known[self.sha]['imageBase']
            self.image = self._index = None
            self.virtual = False
            self._code = []
            self._chunks = {}
            self._from = {}
            self._sources = None
            self.index()
        return self.sha

    def attach(self, path=None):
        """Bind the binary file (given, or the path recorded with the database) when its SHA-256 matches."""
        if self.image is None:
            for candidate, explicit in ((path, True), (self.binaries()[self.sha].get('path'), False)):
                if not candidate:
                    continue
                import native_analysis

                if not Path(candidate).is_file() or native_analysis.digest(candidate) != self.sha:
                    if explicit:
                        raise ValueError(f'--image {candidate} is not the indexed binary {self.sha}')
                    self.notes.append(f'Static bytes not used: {candidate} is missing or no longer the indexed binary')
                    continue
                self.image = native_analysis.Image(candidate)
                self.reach = native_analysis.X86_MAX_INSTRUCTION - 4
                self._code = [
                    (start, start + size)
                    for start, size, _, flags in self.image.pe.sections
                    if flags & native_analysis.EXECUTABLE
                ]
                self._chunks = {}
                for low, high, _, root in self.image.unwind:
                    self._chunks.setdefault(root, []).append((low, high))
                if self.base is None:
                    self.base = self.image.pe.image_base
                break
        return self.image

    def index(self):
        """{rva: (name, status, bytes or None)} of every indexed function of the selected binary."""
        if self._index is None:
            rows = {}
            if self.has('functions', 'rva'):
                for rva, name, size in self.db.execute('SELECT rva,name,bytes FROM functions WHERE binary=?', (self.sha,)):
                    rows[rva] = (name, 'indexed', size or None)
            if self.has('pseudocode', 'rva'):
                for rva, name, status in self.db.execute(
                    'SELECT rva,name,status FROM pseudocode WHERE binary=?', (self.sha,)
                ):
                    rows[rva] = (name, status, rows[rva][2] if rva in rows else None)
            ledger = (
                self.db.execute('SELECT address,name,status,body_bytes FROM functions WHERE binary=?', (self.sha,)).fetchall()
                if self.has('functions', 'address')
                else []
            )
            if self.base is None:
                # A decompiler name carries the virtual address: FUN_<va> at a known RVA gives the image base.
                deltas = {
                    int(name[4:], 16) - rva for rva, (name, _, _) in rows.items() if re.fullmatch('FUN_[0-9a-f]+', name or '')
                }
                if len(deltas) == 1 and min(deltas) >= 0:
                    self.base = deltas.pop()
                elif ledger and rows:
                    raise ValueError('The image base of this binary is not recorded; pass --image BINARY')
                elif ledger:
                    self.base, self.virtual = 0, True  # only virtual addresses are known
            for address, name, status, size in ledger:
                rows[int(address, 16) - self.base] = (name, status, size or None)
            self._index = rows
            self._starts = sorted(rows)
        return self._index

    def stored(self, key):
        """The ledger's spelling of an address: hexadecimal virtual address without prefix."""
        return format(key + (self.base or 0), 'x')

    def where(self, key):
        if self.base is None:
            return dict(rva=hex(key))
        if self.virtual:
            return dict(address=hex(key))
        return dict(address=hex(key + self.base), rva=hex(key))

    def show(self, key):
        return hex(key + (self.base or 0))

    def locate(self, text):
        """Address text -> RVA: hexadecimal, 0x optional. va: or rva: in front forces the reading;
        without it a value at or above the image base is a virtual address."""
        kind, _, digits = str(text).strip().lower().rpartition(':')
        try:
            value = _hex_int(digits)
        except ValueError:
            value = None
        if value is None or kind not in ('', 'va', 'rva'):
            raise ValueError(f'{text} is not an address: hexadecimal, optionally with va: or rva: in front')
        if not self.base:
            return value
        if kind == 'va' or (not kind and value >= self.base):
            if value < self.base:
                raise ValueError(f'{text} is below the image base {self.base:#x}')
            return value - self.base
        return value

    def label(self, start):
        return self.names.get(start) or self.index().get(start, (None,))[0] or None

    NEAREST = 'nearest function start at or below the address'  # the only owner evidence that is an estimate

    def owner(self, key):
        """(start, evidence) of the indexed function that holds key, or (None, reason)."""
        index = self.index()
        if key in index:
            return key, 'function start'
        if self.image is not None:
            if not any(low <= key < high for low, high in self._code):
                return None, 'not in an executable section'
            entry = self.image.unwind_entry(key)
            if entry:
                for start, why in ((entry[0], 'exception directory entry'), (entry[3], 'chained unwind chunk')):
                    if start in index:
                        return start, why
                return None, f'in the function at {self.show(entry[3])}, which the database does not index'
        at = bisect.bisect_right(self._starts, key) - 1
        if at < 0:
            return None, 'below the first indexed function'
        start = self._starts[at]
        size = index[start][2]
        if size and key >= start + size:
            return None, f'after the {size} bytes of the function at {self.show(start)}'
        if size:
            return start, 'inside the indexed body size'
        if self.image is not None:
            # No entry holds the address, so only code without unwind data (a leaf function) can own it,
            # and an entry that begins between that function and the address ends it.
            unwind = self.image.unwind
            last = bisect.bisect_right(unwind, (key, float('inf'))) - 1
            if last >= 0 and unwind[last][0] >= start:
                return None, (
                    f'in no exception directory entry and after the one at {self.show(unwind[last][0])}: '
                    'padding or code the database does not index'
                )
        return start, self.NEAREST

    def ranges(self, start):
        """[(low, high)] of the code that belongs to the function at start.

        With the binary attached: the exception-directory entries chained to the function, since
        a cold or split part lies elsewhere in the image; for code without an entry the bytes up
        to the next function or entry. Without it: the indexed body size, else up to the next
        indexed function.
        """
        index = self.index()
        size = index[start][2]
        at = bisect.bisect_right(self._starts, start)
        stop = self._starts[at] if at < len(self._starts) else start + (1 << 32)
        if self.image is not None:
            # A chunk that the index lists as a function of its own keeps its references.
            chunks = [(low, high) for low, high in self._chunks.get(start, ()) if low == start or low not in index]
            if chunks:
                return chunks
            unwind = self.image.unwind
            following = bisect.bisect_right(unwind, (start, float('inf')))
            if following < len(unwind):
                stop = min(stop, unwind[following][0])
            stop = min([stop, *(high for low, high in self._code if low <= start < high)])
        return [(start, start + size if size else stop)]

    def code(self, start):
        """(name, status, pseudocode, error) of the function at start, or None."""
        row = None
        if self.has('functions', 'address') and self.has('blobs', 'sha', 'code'):
            row = self.db.execute(
                'SELECT f.name,f.status,b.code,f.error FROM functions f LEFT JOIN blobs b ON b.sha=f.source_sha WHERE f.binary=? AND f.address=?',
                (self.sha, self.stored(start)),
            ).fetchone()
        if not (row and row[2]) and self.has('pseudocode', 'rva', 'code'):
            error = 'error' if self.has('pseudocode', 'error') else 'NULL'
            row = (
                self.db.execute(
                    f'SELECT name,status,code,{error} FROM pseudocode WHERE binary=? AND rva=?', (self.sha, start)
                ).fetchone()
                or row
            )
        return row

    def entry(self, key):
        """Report row of the indexed function that provably holds key: its start, or a body whose
        extent is indexed or recorded in the exception directory. None when the nearest function
        start below the address would be the only evidence."""
        start, why = self.owner(key)
        if start is None or why == self.NEAREST:
            return None
        _, status, size = self.index()[start]
        row = dict(name=self.label(start), startRva=hex(start), status=status, evidence=why)
        if size:
            row['bytes'] = size
        body = self.code(start)
        if body and body[2]:
            row.update(status=body[1], pseudocode=body[2])
        return row

    def _numbers(self, rows):
        for source, target, kind in rows:
            try:
                yield int(source, 16) - self.base, int(target, 16) - self.base, kind
            except ValueError:
                continue

    def refs_to(self, low, high=None):
        """[(source, target, kind)] of the indexed references whose target lies in [low, high)."""
        high = low + 1 if high is None else high
        if self.has('refs', 'owner'):
            rows = []
            first, last = low + self.base, high - 1 + self.base
            # Hexadecimal text of equal length sorts like the numbers, so the range is asked per digit count.
            for digits in range(len(format(first, 'x')), len(format(last, 'x')) + 1):
                bounds = max(first, 16 ** (digits - 1) if digits > 1 else 0), min(last, 16**digits - 1)
                rows += self._numbers(
                    self.db.execute(
                        'SELECT source,target,kind FROM refs WHERE binary=? AND target BETWEEN ? AND ? AND length(target)=?',
                        (self.sha, format(bounds[0], 'x'), format(bounds[1], 'x'), digits),
                    )
                )
            return rows
        if not self.has('refs', 'source', 'target'):
            return []
        return self.db.execute(
            'SELECT source,target,kind FROM refs WHERE binary=? AND target>=? AND target<?', (self.sha, low, high)
        ).fetchall()

    def refs_from(self, start):
        """[(source, target, kind)] of the references made by the function at start."""
        if start not in self._from:
            rows = []
            if self.has('refs', 'owner'):
                rows = list(
                    self._numbers(
                        self.db.execute(
                            'SELECT source,target,kind FROM refs WHERE binary=? AND owner=?', (self.sha, self.stored(start))
                        )
                    )
                )
            elif self.has('refs', 'source', 'target'):
                spans = self.ranges(start)
                # 1 statement binds a limited number of values; every SQLite build accepts 999.
                for at in range(0, len(spans), 400):
                    chunk = spans[at : at + 400]
                    # +binary: the binary alone selects nearly every row, so it must not pull in a (binary, target)
                    # index; the source ranges are served by an index on source when there is one, else by 1 scan.
                    rows += self.db.execute(
                        'SELECT source,target,kind FROM refs WHERE +binary=? AND ('
                        + ' OR '.join(['source>=? AND source<?'] * len(chunk))
                        + ')',
                        (self.sha, *itertools.chain.from_iterable(chunk)),
                    ).fetchall()
            self._from[start] = rows
        return self._from[start]

    def sources(self):
        """Sorted addresses of every indexed reference source of the binary."""
        if self._sources is None:
            if self.has('refs', 'owner'):
                rows = self.db.execute("SELECT source,source,'' FROM refs WHERE binary=?", (self.sha,))
                values = (source for source, _, _ in self._numbers(rows))
            elif self.has('refs', 'source', 'target'):
                values = (row[0] for row in self.db.execute('SELECT source FROM refs WHERE +binary=?', (self.sha,)))
            else:
                values = ()
            self._sources = array('q', sorted(values))
        return self._sources

    def string(self, key):
        """The indexed or file-backed string that starts at key, or None."""
        for column, value in (('address', self.stored(key)), ('rva', key)):
            if self.has('strings', column, 'value'):
                row = self.db.execute(
                    f'SELECT value FROM strings WHERE binary=? AND {column}=?', (self.sha, value)
                ).fetchone()
                if row:
                    return row[0]
        return self.image.string_at(key) if self.image is not None else None

    def _static(self, row, key):
        """Describe code the database does not index from the file bytes: a 1-jump thunk names its target."""
        thunk = self.image.thunk(key) if self.image is not None else None
        if thunk:
            target = thunk.get('targetRva')
            row['thunk'] = dict(form=thunk['form'])
            if target is not None:
                row['thunk'].update(self.where(target), name=self.label(target))
            if 'slotRva' in thunk:
                row['thunk']['slot'] = self.show(thunk['slotRva'])

    def function(self, key, code=True):
        """Identity, callees, globals, callers and pseudocode of the function that holds key."""
        index = self.index()
        start, why = self.owner(key)
        if start is None:
            row = dict(query=self.show(key), indexed=False, reason=why, **self._unindexed(key))
            self._static(row, key)
            return row
        name, status, _ = index[start]
        spans = self.ranges(start)
        row = dict(self.where(start), name=self.label(start), status=status, ownerEvidence=why)
        row['ranges'] = [dict(start=self.show(low), end=self.show(high)) for low, high in spans]
        if name and name != row['name']:
            row['symbol'] = name
        if key != start:
            row.update(query=self.show(key), offset=key - start)
        calls, data = {}, {}
        for source, target, kind in self.refs_from(start):
            flow = any(word in (kind or '').upper() for word in self.FLOW)
            if flow and target not in index and any(low <= target < high for low, high in spans):
                continue  # a jump inside the function
            if target == start and 'CALL' not in (kind or '').upper():
                continue  # a loop back to the entry, not recursion
            item = (calls if target in index or flow else data).setdefault(target, [set(), 0])
            item[0].add(kind)
            item[1] += 1
        row['callees'] = []
        for target, (kinds, sites) in sorted(calls.items()):
            item = dict(self.where(target), name=self.label(target), kinds=sorted(kinds), sites=sites)
            if target not in index:
                item['indexed'] = False
                self._static(item, target)
            row['callees'].append(item)
        row['globals'] = []
        texts = {target: self.string(target) for target in data}
        named = self.initializers([target for target in sorted(data) if texts[target] is None])
        for target, (kinds, sites) in sorted(data.items()):
            item = dict(self.where(target), kinds=sorted(kinds), sites=sites)
            if texts[target] is not None:
                item['string'] = texts[target]
            if target in named:
                item['initializedWith'] = named[target]
            row['globals'].append(item)
        callers = {}
        for source, target, kind in self.refs_to(start):
            item = callers.setdefault(self.owner(source)[0], [set(), []])
            item[0].add(kind)
            item[1].append(source)
        row['callers'] = [
            dict(
                {} if owner is None else self.where(owner),
                name=None if owner is None else self.label(owner),
                kinds=sorted(kinds),
                sites=[self.show(site) for site in sorted(sites)],
            )
            for owner, (kinds, sites) in sorted(callers.items(), key=lambda item: (item[0] is None, item[0] or 0))
        ]
        if code:
            body = self.code(start)
            row['pseudocode'] = (body[2] or '') if body else ''
            if body and body[3]:
                row['error'] = body[3]
        return row

    def owner_row(self, text):
        key = self.locate(text)
        start, why = self.owner(key)
        row = dict(query=text, **self.where(key))
        if start is None:
            row.update(indexed=False, reason=why, **self._unindexed(key))
            self._static(row, key)
            if self.image is not None:
                row['section'] = self.image.section(key)
            text = self.string(key)
            if text is not None:
                row['string'] = text
            named = self.initializers([key]).get(key)
            if named:
                row['initializedWith'] = named
        else:
            row.update(function=self.show(start), name=self.label(start), offset=key - start, evidence=why)
        return row

    def _reference(self, source, target, kind, evidence):
        row = dict(sourceRva=hex(source), targetRva=hex(target), kind=kind, evidence=evidence)
        if self.base and not self.virtual:
            row.update(source=hex(source + self.base), target=hex(target + self.base))
        owner, why = self.owner(source)
        if owner is not None:
            row.update(function=self.show(owner), name=self.label(owner), offset=source - owner, ownerEvidence=why)
        elif self.image is not None:
            row['section'] = self.image.section(source)  # a stored pointer: the table or object lives here
            row.update(self._unindexed(source))
        return row

    def _unindexed(self, key):
        """The function start the binary itself records for code the database does not index."""
        entry = self.image.unwind_entry(key) if self.image is not None else None
        return dict(unindexedFunction=self.show(entry[3]), offset=key - entry[3]) if entry else {}

    def xref(self, key, span=1, usage=False):
        """References to [key, key + span): the indexed ones, then encodings found in the attached
        binary that the index lacks (stored pointers, image-relative values, undecoded rel32 fields)."""
        rows, sources = [], set()
        for source, target, kind in sorted(self.refs_to(key, key + span)):
            sources.add(source)
            rows.append(self._reference(source, target, kind, 'evidence database'))
        if self.image is not None:
            pending = []
            for ref in self.image.static_refs(key, key + span):
                if 'table' in ref:
                    continue  # the exception directory lists every function range
                in_code = ref['form'] == 'rel32' or ref['executable']
                # The index stores instruction addresses; a field starts 1..reach bytes into its instruction.
                if any(source in sources for source in range(ref['rva'] - self.reach * in_code, ref['rva'] + 1)):
                    continue
                pending.append((ref, in_code))
            known = self.sources() if any(in_code for _, in_code in pending) else ()
            for ref, in_code in pending:
                at = bisect.bisect_left(known, ref['rva'] - self.reach)
                if in_code and at < len(known) and known[at] <= ref['rva']:
                    # The index knows the instruction and its reference goes elsewhere: the bytes
                    # match this target only when a trailing immediate is assumed.
                    continue
                kind = ref['encoding'] if ref['form'] == 'rel32' else ref['form']
                evidence = 'file bytes, not decoded' if in_code else 'file bytes'
                row = self._reference(
                    ref['rva'], ref['targetRva'], 'STATIC_' + re.sub('[^A-Z0-9]', '_', kind.upper()), evidence
                )
                if ref.get('tail'):
                    row['immediateBytes'] = ref['tail']
                    row['evidence'] += f': a reference only if {ref["tail"]} immediate bytes follow the displacement'
                rows.append(row)
        if usage:
            rows += self.usage(key, span)
        if not rows:
            # A table or structure member is reached through the start of its object, not by its own address.
            near = self.nearest(key)
            if near is not None:
                self.notes.append(
                    f'No reference to {self.show(key)}. The closest referenced address below it is {self.show(near)}, '
                    f'{key - near} bytes lower: if the address is a member of the table or structure that starts there, '
                    f'query that address, or pass --span to cover the whole object'
                )
        return rows

    def nearest(self, key):
        """The highest indexed reference target below key, or None."""
        if self.has('refs', 'owner'):
            text = self.stored(key)
            for digits in range(len(text), 0, -1):
                # Text of equal length sorts like the numbers; every shorter number is lower, and g sorts after all digits.
                row = self.db.execute(
                    'SELECT max(target) FROM refs WHERE binary=? AND length(target)=? AND target<?',
                    (self.sha, digits, text if digits == len(text) else 'g'),
                ).fetchone()
                if row[0] is not None:
                    try:
                        return int(row[0], 16) - self.base
                    except ValueError:
                        return None
            return None
        if not self.has('refs', 'source', 'target'):
            return None
        return self.db.execute('SELECT max(target) FROM refs WHERE binary=? AND target<?', (self.sha, key)).fetchone()[0]

    def scan(self, needle=None):
        """(start, name, status, pseudocode) of every function whose pseudocode or name contains needle
        in any case; every function with pseudocode when needle is None."""
        seen = set()
        sources = []
        if self.has('functions', 'address') and self.has('blobs', 'sha', 'code'):
            sources.append(
                ('SELECT f.address,f.name,f.status,b.code FROM functions f JOIN blobs b ON b.sha=f.source_sha WHERE f.binary=?', 'b.code', 'f.name', True)
            )
        if self.has('pseudocode', 'rva', 'code'):
            sources.append(('SELECT rva,name,status,code FROM pseudocode WHERE binary=?', 'code', 'name', False))
        for sql, code_column, name_column, ledger in sources:
            args = [self.sha]
            if needle is not None:
                sql += f' AND (instr(lower({code_column}),lower(?))>0 OR instr(lower({name_column}),lower(?))>0)'
                args += [needle, needle]
            for address, name, status, text in self.db.execute(sql, args):
                start = int(address, 16) - self.base if ledger else address
                if start not in seen:
                    seen.add(start)
                    yield start, name, status, text or ''

    SYMBOL = re.compile(r'(?:\w*?_|\b0x)0*([0-9a-f]+)\b', re.IGNORECASE)
    ASSIGNED = re.compile(r'(?:\w*?_)0*([0-9a-f]+)\s*=\s*(?:\([^()]*\)\s*)?L?("(?:\\.|[^"\\])*")', re.IGNORECASE)

    def usage(self, key, span=1):
        """Pseudocode lines that mention an address of [key, key + span) as a symbol (DAT_<va>, FUN_<va>, 0x<va>)."""
        if self.base is None:
            self.notes.append('Pseudocode symbols need the image base; pass --image BINARY')
            return []
        first, last = self.stored(key), self.stored(key + span - 1)
        # Every address of the range starts with the digits both ends share: the database filters on those.
        shared = os.path.commonprefix([first, last]) if len(first) == len(last) else ''
        rows = []
        for start, _, _, code in self.scan(shared or None):
            for number, line in enumerate(code.splitlines(), 1):
                found = sorted(
                    {
                        int(m.group(1), 16) - self.base
                        for m in self.SYMBOL.finditer(line)
                        if key <= int(m.group(1), 16) - self.base < key + span
                    }
                )
                if found:
                    rows.append(
                        dict(
                            sourceRva=hex(start),
                            targetRva=hex(found[0]),
                            kind='PSEUDOCODE_LINE',
                            evidence='pseudocode text',
                            function=self.show(start),
                            name=self.label(start),
                            line=number,
                            text=line.strip(),
                        )
                    )
        return rows

    def initializers(self, keys):
        """{address: [string member]} for data addresses that exactly 1 function writes.

        An object a static initializer sets up (a console variable, a command, a registration
        record) carries its name as a string stored in one of its members. When a single function
        writes the address, the string literals that function assigns to globals are reported
        with the member that receives each and the distance from it: the closest member at or
        below the address with the members stored in the pointer slots next to it (a name beside
        its description), else the closest above. The distance tells whether the address and the
        member belong to one object; nothing is assumed about object sizes. An address several
        functions write is ordinary shared state and gets no entry.
        """
        writers = {}
        for key in keys:
            owners = {
                self.owner(source)[0] for source, _, kind in self.refs_to(key) if 'WRITE' in (kind or '').upper()
            } - {None}
            if len(owners) == 1:
                writers[key] = owners.pop()
        assigned = {}
        for start, _, _, code in self._bodies(sorted(set(writers.values()))):
            found = set()
            for match in self.ASSIGNED.finditer(code):
                member = int(match.group(1), 16) - (self.base or 0)
                if member >= 0:
                    found.add((member, match.group(2)[1:-1]))
            assigned[start] = sorted(found)
        result = {}
        for key, owner in writers.items():
            members = assigned.get(owner, [])
            below = [item for item in members if item[0] <= key]
            group = below[-1:]
            while len(group) < len(below) and group[0][0] - below[-len(group) - 1][0] == POINTER_BYTES:
                group.insert(0, below[-len(group) - 1])
            group = group or [item for item in members if item[0] > key][:1]
            if group:
                result[key] = [
                    dict(
                        string=text,
                        member=self.show(member),
                        offset=key - member,
                        function=self.show(owner),
                        name=self.label(owner),
                    )
                    for member, text in group
                ]
        return result

    def _bodies(self, starts):
        """(start, name, status, pseudocode) of the given functions, read in batches."""
        starts = list(starts)
        found = {}
        # 1 statement binds a limited number of values; every SQLite build accepts 999.
        for at in range(0, len(starts), 900):
            chunk = starts[at : at + 900]
            marks = ','.join('?' * len(chunk))
            if self.has('functions', 'address') and self.has('blobs', 'sha', 'code'):
                for address, name, status, code in self.db.execute(
                    'SELECT f.address,f.name,f.status,b.code FROM functions f JOIN blobs b ON b.sha=f.source_sha '
                    f'WHERE f.binary=? AND f.address IN ({marks})',
                    (self.sha, *map(self.stored, chunk)),
                ):
                    found[int(address, 16) - self.base] = (name, status, code or '')
            if self.has('pseudocode', 'rva', 'code'):
                for rva, name, status, code in self.db.execute(
                    f'SELECT rva,name,status,code FROM pseudocode WHERE binary=? AND rva IN ({marks})', (self.sha, *chunk)
                ):
                    if not found.get(rva, (None, None, ''))[2]:
                        found[rva] = (name, status, code or '')
        for start in starts:
            if start in found:
                yield (start, *found[start])

    def search_code(self, text, regex=False, starts=None, lines=False):
        """Functions whose pseudocode lines or names match text (any case; a regular expression on request)."""
        matcher = re.compile(text if regex else re.escape(text), re.IGNORECASE | re.MULTILINE)
        self.searched.append('the pseudocode and names of ' + ('every indexed function' if starts is None else f'{len(starts)} functions'))
        if starts is None:
            scanned = self.scan(None if regex else text)
            named = (start for start, name in self.names.items() if matcher.search(name))
            candidates = itertools.chain(scanned, self._bodies(named))
        else:
            candidates = self._bodies(starts)
        seen = set()
        for start, name, status, code in candidates:
            label = self.label(start)
            if start in seen or not (matcher.search(code) or matcher.search(name or '') or matcher.search(label or '')):
                continue
            seen.add(start)
            found = [(number, line) for number, line in enumerate(code.splitlines(), 1) if matcher.search(line)]
            row = dict(binary=self.sha, **self.where(start), name=label, status=status, hits=len(found))
            if name and name != label:
                row['symbol'] = name
            if lines:
                row['lines'] = [dict(line=number, text=line.strip()) for number, line in found]
            else:
                row['pseudocode'] = code
            yield row

    def search_strings(self, text):
        """Strings that contain text with the functions that reference them. A database without
        indexed strings is answered from the attached binary, else from pseudocode string literals."""
        rows, indexed = [], False
        for column in ('address', 'rva'):
            if self.has('strings', column, 'value'):
                indexed = indexed or bool(self.db.execute('SELECT 1 FROM strings WHERE binary=? LIMIT 1', (self.sha,)).fetchone())
                for address, value in self.db.execute(
                    f'SELECT {column},value FROM strings WHERE binary=? AND instr(lower(value),lower(?))>0',
                    (self.sha, text),
                ):
                    rows.append((address if column == 'rva' else int(address, 16) - self.base, value, 'strings table'))
        if indexed:
            self.searched.append('the strings table of the database')
        elif self.image is not None:
            rows = [(row['rva'], row['value'], 'binary file') for row in self.image.find_strings(text)]
            self.searched.append(f'the ASCII and UTF-16 strings stored in {self.image.path.name}')
        else:
            self.searched.append('the string literals of the pseudocode')
            self.notes.append(
                'No strings are indexed for this binary and no binary file was read: string literals of the pseudocode were searched instead (pass --image BINARY for every string)'
            )
            literal = re.compile(r'"(?:\\.|[^"\\])*"')
            for start, _, status, code in self.scan(text):
                found = list(dict.fromkeys(m.group()[1:-1] for m in literal.finditer(code) if text.lower() in m.group().lower()))
                if found:
                    yield dict(
                        binary=self.sha,
                        **self.where(start),
                        name=self.label(start),
                        function=self.label(start),
                        status=status,
                        hits=len(found),
                        text=' | '.join(found),
                        source='pseudocode string literal',
                    )
            return
        for key, value, source in rows:
            users = {}
            for site, _, _ in self.refs_to(key):
                users.setdefault(self.owner(site)[0], []).append(site)
            names = [self.label(owner) or self.show(owner) for owner in users if owner is not None]
            yield dict(
                binary=self.sha,
                **self.where(key),
                text=value,
                source=source,
                hits=sum(len(sites) for sites in users.values()),
                function=', '.join(names),
                references=[
                    dict(
                        function=None if owner is None else self.show(owner),
                        name=None if owner is None else self.label(owner),
                        sites=[self.show(site) for site in sorted(sites)],
                    )
                    for owner, sites in users.items()
                ],
            )

    def search_offset(self, offset, text=None, starts=None):
        """Pseudocode lines that may access a structure member at a byte offset. The decompiler writes
        one member as "+ offset", as an index of 1, 2, 4, 8 or 16-byte elements or as a field name,
        each in hexadecimal or decimal, so every form is a candidate and is labelled."""

        def number(value):
            return r'(?:0x0*%x|%d)' % (value, value)

        forms = [('byte offset', r'\+\s*' + number(offset) + r'\b')]
        forms.append(('field name', r'field\w*_0x0*%x\b|\._%d_\d+_' % (offset, offset)))
        for size in (1, 2, 4, 8, 16):
            if offset % size == 0:
                forms.append((f'index of {size}-byte elements', r'\[\s*' + number(offset // size) + r'\s*\]'))
                if size > 1:
                    forms.append((f'pointer step of {size}-byte elements', r'\+\s*' + number(offset // size) + r'\b'))
        forms = [(label, re.compile(pattern, re.IGNORECASE)) for label, pattern in forms]
        any_form = re.compile('|'.join(pattern.pattern for _, pattern in forms), re.IGNORECASE)
        self.searched.append('the pseudocode of ' + ('every indexed function' if starts is None else f'{len(starts)} functions'))
        for start, name, status, code in self.scan(text) if starts is None else self._bodies(starts):
            if (text and text.lower() not in code.lower()) or not any_form.search(code):
                continue
            for line_number, line in enumerate(code.splitlines(), 1):
                form = next((label for label, pattern in forms if pattern.search(line)), None) if any_form.search(line) else None
                if form:
                    yield dict(
                        binary=self.sha,
                        **self.where(start),
                        name=self.label(start),
                        status=status,
                        line=line_number,
                        text=line.strip(),
                        form=form,
                    )

    def packet(self, address):
        """Interpretation packet of the function that holds address, from whichever layout indexes it."""
        key = self.locate(address)
        if self.has('functions', 'address') and self.has('blobs', 'sha', 'code'):
            if self.db.execute(
                'SELECT 1 FROM functions WHERE binary=? AND address=?', (self.sha, self.stored(key))
            ).fetchone():
                return EvidenceStore.packet(self, self.sha, self.stored(key))
        detail = self.function(key)
        if detail.get('indexed') is False:
            raise ValueError(f'Function not indexed: {address} ({detail["reason"]})')
        start = key - detail.get('offset', 0)
        code = detail['pseudocode']
        digest = hashlib.sha256(code.encode()).hexdigest() if code else None
        notes = (
            self.db.execute(
                'SELECT id,status,tags,claim,unresolved,source_sha FROM findings WHERE binary=? AND address=?',
                (self.sha, self.stored(start)),
            ).fetchall()
            if self.has('findings', 'id', 'source_sha')
            else []
        )
        return dict(
            binarySha256=self.sha,
            address=self.stored(start),
            name=detail['name'],
            status=detail['status'],
            sourceSha256=digest,
            findings=[
                dict(id=r[0], status=r[1], tags=json.loads(r[2]), claim=r[3], unresolved=json.loads(r[4]), stale=r[5] != digest)
                for r in notes
            ],
            callers=sorted(
                {
                    self.stored(owner)
                    for owner in (
                        self.owner(source)[0]
                        for source, _, kind in self.refs_to(start)
                        if any(word in (kind or '').upper() for word in self.FLOW)
                    )
                    if owner is not None
                }
            ),
            strings=[
                dict(address=(row.get('address') or row['rva']).removeprefix('0x'), value=row['string'])
                for row in detail['globals']
                if 'string' in row
            ],
            references=[
                dict(source=self.stored(s), target=self.stored(t), kind=k) for s, t, k in self.refs_from(start)
            ],
            callees=detail['callees'],
            globals=detail['globals'],
            referrers=detail['callers'],
            branchIndex=[
                dict(line=number, text=line)
                for number, line in enumerate(code.splitlines(), 1)
                if re.search(r'\b(if|switch|case|while|return)\b', line)
            ],
            exactNormalizedCandidates=[],
            structuralComparisonCandidates=[],
            calleeFindings=[],
            code=code,
            error=detail.get('error'),
            authority='Recovered code and indexed references; shape and family candidates exist only in the ledger layout',
        )

    def progress(self):
        """Materialized progress when the ledger wrote one that covers the indexed functions, else counted from the tables."""
        stored = {}
        if self.has('meta', 'key', 'value'):
            row = self.db.execute("SELECT value FROM meta WHERE key='progress'").fetchone()
            stored = json.loads(row[0]) if row else {}
        counts, per_binary = {}, {}
        for sha, info in self.binaries().items():
            self.select(sha)
            per_binary[sha] = dict(name=info.get('name'), functions=len(self.index()))
            for _, status, _ in self.index().values():
                counts[status] = counts.get(status, 0) + 1
        if stored and stored.get('knownFunctions') == sum(counts.values()):
            return stored
        return dict(
            schema='resource-investigation-progress-v1',
            knownFunctions=sum(counts.values()),
            recoveredBodies=counts.get('decompiled', 0),
            failedBodies=counts.get('failed', 0),
            indexedOnly=counts.get('indexed_only', 0) + counts.get('indexed', 0),
            resolvedLocalContracts=stored.get('resolvedLocalContracts', 0),
            staleFindings=stored.get('staleFindings', 0),
            findings=self.db.execute('SELECT COUNT(*) FROM findings').fetchone()[0] if self.has('findings') else 0,
            stages=stored.get('stages', {}),
            semanticCompletionInferred=False,
            updated=stored.get('updated'),
            binaries=per_binary,
            source='Counted from the indexed tables; the ledger snapshot does not cover them',
        )
