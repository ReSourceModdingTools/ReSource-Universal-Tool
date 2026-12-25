"""Incremental, crash-safe storage for ReSource project graphs.

The selected project path stays the user-facing identity. It holds a small,
stable manifest that names an SQLite (WAL) database beside it. Every graph
operation reads and writes only the artifact/job records it touches inside one
short transaction, so a job's cost follows what it changes, not the project's
history. Readers never block writers and never hold the manifest open while it
is replaced. Legacy whole-document projects are migrated by universal_project.
"""

from pathlib import Path
from contextlib import contextmanager
import json
import os
import re
import sqlite3
import time
import uuid

MANIFEST_SCHEMA = 'resource-project-store-v1'
GRAPH_SCHEMA = 'resource-project-v1'
# Same wait contract as the historic project lock: a writer queues behind
# another tool's transaction, which is now milliseconds, not a whole rewrite.
BUSY_SECONDS = 60

_TABLES = (
    'CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT NOT NULL)',
    'CREATE TABLE IF NOT EXISTS artifacts(seq INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT NOT NULL UNIQUE,'
    ' path_key TEXT NOT NULL, kind TEXT, status TEXT, producer TEXT, data TEXT NOT NULL)',
    'CREATE INDEX IF NOT EXISTS artifacts_path ON artifacts(path_key)',
    'CREATE INDEX IF NOT EXISTS artifacts_producer ON artifacts(producer)',
    'CREATE INDEX IF NOT EXISTS artifacts_kind ON artifacts(kind, status)',
    'CREATE TABLE IF NOT EXISTS edges(parent TEXT NOT NULL, child TEXT NOT NULL, PRIMARY KEY(parent, child)) WITHOUT ROWID',
    'CREATE INDEX IF NOT EXISTS edges_child ON edges(child)',
    'CREATE TABLE IF NOT EXISTS jobs(seq INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT NOT NULL UNIQUE,'
    ' module TEXT, action TEXT, status TEXT, data TEXT NOT NULL)',
    'CREATE INDEX IF NOT EXISTS jobs_module ON jobs(module, action, status)',
    'CREATE INDEX IF NOT EXISTS jobs_status ON jobs(status)',
    'CREATE TABLE IF NOT EXISTS job_inputs(artifact TEXT NOT NULL, job TEXT NOT NULL, PRIMARY KEY(artifact, job)) WITHOUT ROWID',
    'CREATE INDEX IF NOT EXISTS job_inputs_job ON job_inputs(job)',
)


def path_key(path):
    return os.path.normcase(str(path))


def _related(pins, path):
    """Whether path is one of pins, inside one or above one."""
    key = path_key(path)
    return any(key == p or key.startswith(p.rstrip(os.sep) + os.sep) or p.startswith(key.rstrip(os.sep) + os.sep) for p in map(path_key, pins))


def _dump(value):
    return json.dumps(value, separators=(',', ':'), ensure_ascii=True)


def _signature(value):
    return json.dumps(value, separators=(',', ':'), ensure_ascii=True, sort_keys=True)


def replace_file(temporary, destination):
    """Atomic replace that tolerates a reader briefly holding the destination."""
    deadline = time.monotonic() + BUSY_SECONDS
    try:
        while True:
            try:
                os.replace(temporary, destination)
                return
            except PermissionError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.05)
    finally:
        Path(temporary).unlink(missing_ok=True)


def write_atomic(destination, payload):
    destination = Path(destination)
    temporary = destination.with_name(destination.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('xb') as stream:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        replace_file(temporary, destination)
    finally:
        temporary.unlink(missing_ok=True)


def read_manifest(path, ram_bytes):
    """Return ('manifest', value), ('legacy', document) or (None, None)."""
    try:
        size = path.stat().st_size
    except FileNotFoundError:
        return None, None
    if size > ram_bytes():
        raise ValueError('Project exceeds available RAM')
    value = json.loads(path.read_bytes().decode('utf-8-sig'))
    if isinstance(value, dict) and value.get('schema') == MANIFEST_SCHEMA:
        database = value.get('database')
        if not isinstance(database, str) or not re.fullmatch(
            re.escape(path.name) + r'\.[0-9a-f]{32}\.sqlite', database
        ):
            raise ValueError('Invalid project store manifest')
        return 'manifest', value
    return 'legacy', value


def connect(database):
    con = sqlite3.connect(str(database), timeout=BUSY_SECONDS, isolation_level=None, check_same_thread=False)
    try:
        con.execute('PRAGMA journal_mode=WAL')
        con.execute('PRAGMA synchronous=FULL')
        con.execute('PRAGMA foreign_keys=OFF')
    except BaseException:
        con.close()
        raise
    return con


def create_database(database, meta):
    con = connect(database)
    try:
        con.execute('BEGIN IMMEDIATE')
        for statement in _TABLES:
            con.execute(statement)
        con.executemany('INSERT OR REPLACE INTO meta VALUES(?,?)', [(k, _dump(v)) for k, v in meta.items()])
        con.execute('COMMIT')
    except BaseException:
        con.close()
        raise
    return con


def remove_database(database):
    for suffix in ('', '-wal', '-shm', '-journal'):
        try:
            Path(str(database) + suffix).unlink(missing_ok=True)
        except OSError:
            pass


class Session:
    """Lazy view over one transaction. Rows are expanded exactly like the
    historic document loader (inputJob -> producer inputs + own inputs).
    Mutate returned dicts in place; flush() writes only rows that changed."""

    def __init__(self, con, write):
        self.con = con
        self.write = write
        self._a = {}
        self._a_sig = {}
        self._a_core = {}
        self._a_own = {}
        self._a_new = []
        self._j = {}
        self._j_sig = {}
        self._j_core = {}
        self._j_new = []
        self._seq = {}
        self._created = {'artifacts': [], 'jobs': []}

    # ---- reads -------------------------------------------------------
    def meta(self, key, default=None):
        row = self.con.execute('SELECT value FROM meta WHERE key=?', (key,)).fetchone()
        return json.loads(row[0]) if row else default

    def all_meta(self):
        return {key: json.loads(value) for key, value in self.con.execute('SELECT key,value FROM meta ORDER BY rowid')}

    def set_meta(self, key, value):
        self.con.execute('INSERT OR REPLACE INTO meta VALUES(?,?)', (key, _dump(value)))

    def _fetch(self, table, ids):
        rows = self.con.execute(
            'SELECT id,seq,data FROM ' + table + ' WHERE id IN (SELECT value FROM json_each(?))', (_dump(list(ids)),)
        )
        result = {}
        for key, seq, data in rows:
            self._seq[(table, key)] = seq
            result[key] = json.loads(data)
        return result

    def jobs_by_id(self, ids):
        missing = [k for k in dict.fromkeys(ids) if isinstance(k, str) and k not in self._j]
        if missing:
            fetched = self._fetch('jobs', missing)
            for key in missing:
                row = fetched.get(key)
                self._j[key] = row
                if row is not None:
                    self._remember_job(row)
        return {k: self._j[k] for k in ids if isinstance(k, str) and self._j.get(k) is not None}

    def job(self, key):
        return self.jobs_by_id([key]).get(key) if isinstance(key, str) else None

    def _remember_job(self, row):
        self._j_sig[row['id']] = _signature(row)
        self._j_core[row['id']] = (
            row.get('status'),
            tuple(row.get('inputs', [])),
            _signature(row.get('inputSnapshots', {})),
        )

    def artifacts(self, ids):
        ids = list(ids)
        missing = [k for k in dict.fromkeys(ids) if isinstance(k, str) and k not in self._a]
        if missing:
            fetched = self._fetch('artifacts', missing)
            self.jobs_by_id({r['inputJob'] for r in fetched.values() if 'inputJob' in r})
            for key in missing:
                row = fetched.get(key)
                if row is not None:
                    own = list(row.get('inputs', []))
                    if 'inputJob' in row:
                        owner = row.pop('inputJob')
                        job = self._j.get(owner)
                        if owner != row.get('producer') or job is None or not isinstance(own, list):
                            raise ValueError('Invalid generated artifact input reference')
                        row['inputs'] = [k for k in job['inputs'] if k != key] + own
                    self._a_own[key] = own
                    self._remember_artifact(row)
                self._a[key] = row
        return {k: self._a[k] for k in ids if isinstance(k, str) and self._a.get(k) is not None}

    def artifact(self, key):
        return self.artifacts([key]).get(key) if isinstance(key, str) else None

    def _remember_artifact(self, row):
        self._a_sig[row['id']] = _signature(row)
        self._a_core[row['id']] = (
            row.get('status'),
            row.get('sha256'),
            tuple(row.get('inputs', [])),
            row.get('producer'),
        )

    def by_paths(self, paths):
        """normcase(path) -> artifact row for registered paths."""
        keys = list(dict.fromkeys(path_key(p) for p in paths))
        ids = [
            k
            for (k,) in self.con.execute(
                'SELECT id FROM artifacts WHERE path_key IN (SELECT value FROM json_each(?))', (_dump(keys),)
            )
        ]
        result = {path_key(r['path']): r for r in self.artifacts(ids).values()}
        wanted = set(keys)
        for key in self._a_new:
            row = self._a[key]
            if path_key(row['path']) in wanted:
                result[path_key(row['path'])] = row
        return result

    def under(self, roots):
        """Rows whose path is a root or lies inside one (indexed prefix range)."""
        ids = []
        keys = [path_key(r) for r in roots]
        for key in dict.fromkeys(keys):
            prefix = key.rstrip(os.sep) + os.sep
            upper = prefix[:-1] + chr(ord(os.sep) + 1)
            ids.extend(
                k
                for (k,) in self.con.execute(
                    'SELECT id FROM artifacts WHERE path_key=? OR (path_key>=? AND path_key<?) ORDER BY seq',
                    (key, prefix, upper),
                )
            )
        rows = self.artifacts(ids)
        result = [rows[k] for k in dict.fromkeys(ids) if k in rows]
        for key in self._a_new:
            pk = path_key(self._a[key]['path'])
            if key not in rows and any(pk == k or pk.startswith(k.rstrip(os.sep) + os.sep) for k in keys):
                result.append(self._a[key])
        return result

    def touches(self, paths):
        """Whether any stored row lies at, inside or above one of these paths (indexed, reads no row)."""
        for key in dict.fromkeys(map(path_key, paths)):
            prefix = key.rstrip(os.sep) + os.sep
            above, folder = [key], os.path.dirname(key)
            while folder != above[-1]:
                above.append(folder)
                folder = os.path.dirname(folder)
            if self.con.execute(
                'SELECT 1 FROM artifacts WHERE path_key IN (SELECT value FROM json_each(?)) OR (path_key>=? AND path_key<?) LIMIT 1',
                (_dump(above), prefix, prefix[:-1] + chr(ord(os.sep) + 1)),
            ).fetchone():
                return True
        return any(self._a[key]['path'] and _related([self._a[key]['path']], path) for key in self._a_new for path in paths)

    def children(self, ids):
        """Artifacts whose expanded inputs or producer inputs contain ids (flushed state)."""
        payload = (_dump(list(ids)),)
        return [
            k
            for (k,) in self.con.execute(
                'SELECT child FROM edges WHERE parent IN (SELECT value FROM json_each(?1)) '
                'UNION SELECT a.id FROM job_inputs ji JOIN artifacts a ON a.producer=ji.job '
                'WHERE ji.artifact IN (SELECT value FROM json_each(?1))',
                payload,
            )
        ]

    def produced_by(self, job_ids):
        return [
            k
            for (k,) in self.con.execute(
                'SELECT id FROM artifacts WHERE producer IN (SELECT value FROM json_each(?)) ORDER BY seq',
                (_dump(list(job_ids)),),
            )
        ]

    def ids_where(self, *, kind=None, status=None):
        clauses = []
        values = []
        for column, value in (('kind', kind), ('status', status)):
            if value is not None:
                clauses.append(column + '=?')
                values.append(value)
        sql = 'SELECT id FROM artifacts' + (' WHERE ' + ' AND '.join(clauses) if clauses else '') + ' ORDER BY seq'
        return [k for (k,) in self.con.execute(sql, values)]

    def jobs(self, *, module=None, action=None, status=None, input_artifact=None, reverse=False):
        clauses = []
        values = []
        for column, value in (('j.module', module), ('j.action', action), ('j.status', status)):
            if value is not None:
                clauses.append(column + '=?')
                values.append(value)
        source = 'jobs j'
        if input_artifact is not None:
            source += ' JOIN job_inputs ji ON ji.job=j.id AND ji.artifact=?'
            values.insert(0, input_artifact)
        sql = (
            'SELECT j.id FROM '
            + source
            + (' WHERE ' + ' AND '.join(clauses) if clauses else '')
            + ' ORDER BY j.seq'
            + (' DESC' if reverse else '')
        )
        ids = [k for (k,) in self.con.execute(sql, values)]
        rows = self.jobs_by_id(ids)
        return [rows[k] for k in ids if k in rows]

    def iter_documents(self, table, containing=None):
        where, values = (' WHERE instr(data,?)>0', (containing,)) if containing is not None else ('', ())
        for (data,) in self.con.execute('SELECT data FROM ' + table + where + ' ORDER BY seq', values):
            yield data

    def loaded(self):
        """Every row this transaction read or wrote, in project (insertion) order."""

        def ordered(table, rows):
            created = self._created[table]
            existing = sorted(
                (k for k, r in rows.items() if r is not None and (table, k) in self._seq),
                key=lambda k: self._seq[(table, k)],
            )
            return [rows[k] for k in existing] + [rows[k] for k in created if (table, k) not in self._seq]

        return ordered('artifacts', self._a), ordered('jobs', self._j)

    # ---- writes ------------------------------------------------------
    def add_artifact(self, row):
        if self.artifact(row['id']) is not None:
            raise ValueError('Duplicate or invalid project artifact')
        self._a[row['id']] = row
        self._a_new.append(row['id'])
        self._created['artifacts'].append(row['id'])

    def add_job(self, row):
        if self.job(row['id']) is not None:
            raise ValueError('Duplicate or invalid project job')
        self._j[row['id']] = row
        self._j_new.append(row['id'])
        self._created['jobs'].append(row['id'])

    def pack(self, row):
        """(inputJob or None, own inputs) exactly as the document format factored them."""
        owner = row.get('producer')
        job = self._j.get(owner) if owner else None
        if job is None and owner:
            job = self.job(owner)
        inputs = row.get('inputs', [])
        common = [k for k in job['inputs'] if k != row['id']] if job else []
        if common and inputs[: len(common)] == common:
            return owner, inputs[len(common) :]
        return None, inputs

    def flush(self):
        """Write changed rows. Returns (artifacts whose status/hash/edges/producer
        changed, jobs whose status/inputs/snapshots changed, artifacts with new
        or changed edges, existing jobs whose inputs changed)."""
        changed_a = []
        changed_j = []
        edges_a = []
        edges_j = []
        new_a = set(self._a_new)
        new_j = set(self._j_new)
        for key, row in self._j.items():
            if row is None:
                continue
            signature = _signature(row)
            if key not in new_j and signature == self._j_sig.get(key):
                continue
            core = (row.get('status'), tuple(row.get('inputs', [])), _signature(row.get('inputSnapshots', {})))
            previous = self._j_core.get(key)
            self.con.execute(
                'INSERT INTO jobs(id,module,action,status,data) VALUES(?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET '
                'module=excluded.module,action=excluded.action,status=excluded.status,data=excluded.data',
                (key, row.get('module'), row.get('action'), row.get('status'), _dump(row)),
            )
            if previous is None or previous[1] != core[1]:
                if previous is not None:
                    edges_j.append(key)
                self.con.execute('DELETE FROM job_inputs WHERE job=?', (key,))
                self.con.executemany(
                    'INSERT OR IGNORE INTO job_inputs VALUES(?,?)', [(k, key) for k in row.get('inputs', [])]
                )
            if previous is None or previous != core:
                changed_j.append(key)
            self._j_sig[key] = signature
            self._j_core[key] = core
        self._j_new = []
        for key, row in self._a.items():
            if row is None:
                continue
            signature = _signature(row)
            if key not in new_a and signature == self._a_sig.get(key):
                continue
            owner, own = self.pack(row)
            packed = dict(row, inputs=list(own))
            if owner is not None:
                packed['inputJob'] = owner
            self.con.execute(
                'INSERT INTO artifacts(id,path_key,kind,status,producer,data) VALUES(?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET '
                'path_key=excluded.path_key,kind=excluded.kind,status=excluded.status,producer=excluded.producer,data=excluded.data',
                (key, path_key(row['path']), row.get('kind'), row.get('status'), row.get('producer'), _dump(packed)),
            )
            if self._a_own.get(key) != list(own) or key in new_a:
                self.con.execute('DELETE FROM edges WHERE child=?', (key,))
                self.con.executemany('INSERT OR IGNORE INTO edges VALUES(?,?)', [(p, key) for p in own])
                self._a_own[key] = list(own)
            core = (row.get('status'), row.get('sha256'), tuple(row.get('inputs', [])), row.get('producer'))
            previous = self._a_core.get(key)
            if previous != core:
                changed_a.append(key)
            if previous is None or previous[2] != core[2]:
                edges_a.append(key)
            self._remember_artifact(row)
        self._a_new = []
        return changed_a, changed_j, edges_a, edges_j


@contextmanager
def session(database, *, write):
    con = connect(database)
    try:
        if write:
            try:
                con.execute('BEGIN IMMEDIATE')
            except sqlite3.OperationalError as error:
                raise ValueError('Project is busy in another tool') from error
        else:
            con.execute('BEGIN')
        view = Session(con, write)
        try:
            yield view
        except BaseException:
            con.execute('ROLLBACK')
            raise
        if write:
            view.set_meta('storeRevision', view.meta('storeRevision', 0) + 1)
            con.execute('COMMIT')
        else:
            con.execute('ROLLBACK')
    finally:
        con.close()


def import_document(con, document, ram_meta):
    """Bulk-load a validated, propagated graph document (packed or expanded)."""
    jobs = {row['id']: row for row in document['jobs']}
    con.execute('BEGIN IMMEDIATE')
    try:
        con.executemany('INSERT OR REPLACE INTO meta VALUES(?,?)', [(k, _dump(v)) for k, v in ram_meta.items()])
        con.executemany(
            'INSERT INTO jobs(id,module,action,status,data) VALUES(?,?,?,?,?)',
            ((r['id'], r.get('module'), r.get('action'), r.get('status'), _dump(r)) for r in document['jobs']),
        )
        con.executemany(
            'INSERT OR IGNORE INTO job_inputs VALUES(?,?)',
            ((k, r['id']) for r in document['jobs'] for k in r.get('inputs', [])),
        )

        def packed():
            for row in document['artifacts']:
                owner = row.get('producer')
                job = jobs.get(owner)
                common = [k for k in job['inputs'] if k != row['id']] if job else []
                inputs = row.get('inputs', [])
                if common and inputs[: len(common)] == common:
                    row = dict(row, inputs=inputs[len(common) :], inputJob=owner)
                yield row

        edges = []

        def rows():
            for row in packed():
                edges.extend((p, row['id']) for p in row.get('inputs', []))
                yield (
                    row['id'],
                    path_key(row['path']),
                    row.get('kind'),
                    row.get('status'),
                    row.get('producer'),
                    _dump(row),
                )

        con.executemany('INSERT INTO artifacts(id,path_key,kind,status,producer,data) VALUES(?,?,?,?,?,?)', rows())
        con.executemany('INSERT OR IGNORE INTO edges VALUES(?,?)', edges)
        con.execute('COMMIT')
    except BaseException:
        con.execute('ROLLBACK')
        raise
