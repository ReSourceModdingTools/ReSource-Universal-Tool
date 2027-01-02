"""Journaled changes to game files, shared by every RUT module that edits an install (ReDeploy, RePlug).

A Store names where one module keeps its transactions. Each transaction holds byte-exact copies while it writes and undoes
itself when it fails. What happens to the copies after a change that worked is a setting ("keepInstallBackups", off):
- on: they are compressed, and the change can be rolled back later while its files are unchanged.
- off: they are deleted. Only a file RUT did not write itself, such as a file of the game or of the user's own mod, is kept,
  compressed; restore() puts it back.
Files that are made from other game files are never kept: a rollback makes them again.
"""

from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path, PurePosixPath
import errno
import hashlib
import itertools
import json
import os
import re
import shutil
import uuid

import rut_job_log
import rut_paths
import rut_scratch
from rut_pack import Packed, pack

KEEP = 'keepInstallBackups'  # in universal-settings.json
_HELD = 'held'  # a value of _KEEPING: see until_released()
_KEEPING = ContextVar('keeping', default=None)


@contextmanager
def keeping(value):
    """Keep backups, or not, whatever the setting says. For a caller that undoes its own changes."""
    token = _KEEPING.set(value)
    try:
        yield
    finally:
        _KEEPING.reset(token)


def until_released():
    """keeping(True) for a caller that undoes its own changes, or ends each with release(). The copies stay as they are until
    then: compressing what goes a moment later is lost time. When the program ends before, the next change compresses them."""
    return keeping(_HELD)


BACKUP_HELP = 'Keep a backup of this change, or not (default: the setting "Keep a backup of each install")'


def asked(choice):
    """keeping() for the word of a command line: on, off, or None for the setting."""
    return keeping(None if choice is None else choice == 'on')


def keeps_backups():
    """Whether the next change keeps a backup that a rollback can use."""
    value = _KEEPING.get()
    return bool(rut_paths.user_settings().get(KEEP) if value is None else value)


_hashes = {}  # (drive, file, size, time): the hash of a file that this run read or wrote
HEAD = 1 << 16  # what same_content() reads of 2 files before it reads them whole
_changed = itertools.count(1)
_last_change = 0


def _note_change():
    global _last_change
    _last_change = next(_changed)


def last_change():
    """A number that is another one after each change that this program made to a file through here."""
    return _last_change


def _content(stat):
    """What tells the content of a file apart: a second name of the file is the same one, and a new content has another time."""
    return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns


def sha256(path):
    """The hash of a file, which is read once for as long as it stays the same."""
    if (known := _hashes.get(_content(os.stat(path)))) is not None:
        return known
    digest = hashlib.sha256()
    with open(path, 'rb') as stream:
        before = os.fstat(stream.fileno())
        while chunk := stream.read(1 << 20):
            digest.update(chunk)
        after = os.fstat(stream.fileno())
    if before.st_ino and _content(before) == _content(after):  # one that changed while it was read is read again
        _hashes[_content(before)] = digest.hexdigest()
    return digest.hexdigest()


def same_content(one, other):
    """Whether 2 files hold the same. 2 names of 1 file, 2 sizes and 2 known hashes tell it without reading; else each file is read
    once, and its hash stays known for the change that follows and for the next question."""
    first, second = os.stat(one), os.stat(other)
    if first.st_ino and (first.st_dev, first.st_ino) == (second.st_dev, second.st_ino):
        return True
    if first.st_size != second.st_size:
        return False
    if _content(first) not in _hashes or _content(second) not in _hashes:
        with open(one, 'rb') as a, open(other, 'rb') as b:
            if a.read(HEAD) != b.read(HEAD):
                return False
            if first.st_size <= HEAD:
                return True
    return sha256(one) == sha256(other)


def inside(path, root, *, strict=False):
    """Whether path lies in root on disk, with links on both sides followed (the physical containment check)."""
    target, base = Path(path).resolve(), Path(root).resolve()
    return target.is_relative_to(base) and not (strict and target == base)


def rel(path, root):
    return path.relative_to(root).as_posix()


def _copy(source, path):
    """Copy a file, or unpack a compressed one."""
    if isinstance(source, Packed):
        source.copy_to(path)
    else:
        shutil.copyfile(source, path)


def _replace(path, fill):
    """Put a complete new file at path, or leave path as it is and nothing beside it."""
    temp = path.with_name(path.name + '.rut-staged-' + uuid.uuid4().hex)
    try:
        temp.touch()
        rut_scratch.own(temp)  # a stopped program leaves it: the next one deletes it
        fill(temp)
        rut_scratch.replace(temp, path, patience=2)  # A game that runs keeps its files: say so soon.
    except BaseException:
        temp.unlink(missing_ok=True)
        raise
    finally:
        _note_change()


def write_atomic(path, data):
    _replace(path, lambda temp: temp.write_bytes(data))


def _staged(path):
    """A new empty file beside path, for its next content."""
    temp = path.with_name(path.name + '.rut-staged-' + uuid.uuid4().hex)
    temp.touch()
    return rut_scratch.own(temp)  # a stopped program leaves it: the next one deletes it


def _fill(path, want):
    """(hash, size) of the new content, written to path and hashed on the way."""
    if want.source is None:
        path.write_bytes(want.data)
        return hashlib.sha256(want.data).hexdigest(), len(want.data)
    if isinstance(want.source, Packed):
        want.source.copy_to(path)
        return want.source.sha256, path.stat().st_size
    digest, size = hashlib.sha256(), 0
    with open(want.source, 'rb') as stream, open(path, 'wb') as out:
        while chunk := stream.read(1 << 20):
            out.write(chunk)
            digest.update(chunk)
            size += len(chunk)
    if (stat := os.stat(path)).st_ino and stat.st_size == size:
        _hashes[_content(stat)] = digest.hexdigest()
    return digest.hexdigest(), size


def _keep(path, backup, gone):
    """Keep the old file. A deletion moves it; else it gets a 2nd name, which costs nothing, until the new one takes its place."""
    backup.parent.mkdir(parents=True, exist_ok=True)
    if gone:
        shutil.move(path, backup)
        return
    try:
        os.link(path, backup)
    except OSError:  # another drive, or one without links
        _replace(backup, lambda temp: shutil.copyfile(path, temp))


@contextmanager
def _quiet(kind, name):
    yield rut_job_log.Amount()


@dataclass(frozen=True)
class Change:
    """A wanted change of 1 file: see Transaction.change."""

    route: str
    data: bytes | None = None
    source: object = None
    made: bool = False
    edited: bool = False
    kept: bool = False


@dataclass
class _Work:
    path: Path
    want: Change
    row: dict | None
    before: str | None = None
    after: str | None = None
    again: bool = False
    gone: bool = False
    staged: Path | None = None


REPLACING = {}  # file ending: function(route, old file, new file) that gives a line for the user, or None, before the old file goes


class Transaction:
    """Journaled change of game files with byte-exact backups in a store's folder.

    The journal names each change before it is made, so a change that is stopped at any point can still be undone."""

    def __init__(self, store, game, action, target, rollback_of=None):
        self.store, self.game = store, Path(game)
        self.id = store.prefix + datetime.now().strftime('%Y%m%d-%H%M%S-%f') + '-' + uuid.uuid4().hex[:8]
        self.folder = self.game / store.folder / self.id
        self.journal = {
            'schema': store.schema, 'id': self.id, 'action': action, 'target': target,
            'created': datetime.now().isoformat(timespec='seconds'), 'state': 'pending',
            'rollback_of': rollback_of, 'rolled_back_by': None, 'keep': keeps_backups(), 'files': [],
        }
        if _KEEPING.get() == _HELD:
            self.journal['held_by'] = [os.getpid(), rut_scratch._process_start()]
        self.said = []  # the lines of REPLACING
        self.rows, self.places = {}, {}  # route: its row; id of a row: its place in the journal

    def _save(self):
        self.store._write(self.folder, self.journal)
        (self.folder / self.store.added).unlink(missing_ok=True)

    def _add(self, rows):
        """Append rows to the journal. Writing all of it for each change makes an install of many files slow."""
        with (self.folder / self.store.added).open('ab') as out:
            out.write((json.dumps([[self.places[id(row)], row] for row in rows]) + '\n').encode('utf-8'))

    def __enter__(self):
        (self.folder / self.store.before).mkdir(parents=True)
        self.held = (self.folder / self.store.lock).open('w+b')
        rut_scratch.hold(self.held)
        self._save()
        return self

    def change(self, route, data=None, source=None, made=False, edited=False, kept=False):
        """Back up game/route, then write data or copy source (both None deletes).

        made: the file is made from other files of the game. Its backup goes when the transaction ends well.
        edited: the new file has what was in the old one, or the caller keeps the old one. It is not kept without a backup.
        kept: keep the old file also without a backup, because it belongs to something that stays in the game."""
        self._change([Change(route, data, source, made, edited, kept)])

    def changes(self, wanted):
        """The same for many files, side by side. wanted: Change rows. The result is that of 1 change after the other."""
        lot, routes = [], set()
        for want in wanted:
            if want.route.casefold() in routes:  # the same file again
                self._change(lot, told=True)
                lot, routes = [], set()
            lot.append(want)
            routes.add(want.route.casefold())
        if lot:
            self._change(lot, told=True)

    def _change(self, lot, told=False):
        """No file of the game changes before the journal has all that undoes it: first the hashes of the old files, then the
        new files beside them, then each takes its place."""
        step = rut_job_log.part if told else _quiet
        work = [_Work(self.game / want.route, want, self.rows.get(want.route.casefold())) for want in lot]
        home = self.game.resolve()

        def look(one):
            target = one.path.resolve()
            if target == home or not target.is_relative_to(home):
                raise ValueError('Path escapes the game folder: ' + one.want.route)
            if one.row is None and one.path.is_file():
                one.before = sha256(one.path)
                old.add(one.path.stat().st_size)

        with step('compare', 'hash the files that change') as old:
            rut_scratch.by_folder(look, work, lambda one: one.path / 'x')  # reading needs no thread of its own for a folder
        absent = {}
        for one in work:
            want, one.again = one.want, one.row is not None  # the backup of the first change is the file as it was before the transaction
            if not one.again:
                one.row = {'path': want.route, 'existed': one.before is not None, 'sha256_before': one.before, 'sha256_after': None,
                           'dirs_created': [], **{key: True for key in ('made', 'edited', 'kept') if getattr(want, key)}}
                self.rows[want.route.casefold()] = one.row
                self.places[id(one.row)] = len(self.journal['files'])
                self.journal['files'].append(one.row)
            one.row['sha256_from'] = one.row['sha256_after'] if one.again else one.before
            one.gone = want.data is None and want.source is None
            if not one.gone:
                folder = one.path.parent
                if folder not in absent:
                    absent[folder] = [rel(f, self.game) for f in (folder, *folder.parents) if f.is_relative_to(self.game) and not f.exists()]
                one.row['dirs_created'] += [f for f in absent[folder] if f not in one.row['dirs_created']]
        self._add([one.row for one in work])
        new = [one for one in work if not one.gone]
        try:
            def name(one):
                one.path.parent.mkdir(parents=True, exist_ok=True)
                one.staged = _staged(one.path)

            def fill(one):
                one.after, size = _fill(one.staged, one.want)
                amount.add(size)

            def place(one):
                if one.row['existed'] and not one.again:
                    _keep(one.path, self.folder / self.store.before / one.want.route, one.gone)
                if one.gone:
                    one.path.unlink(missing_ok=True)
                else:
                    rut_scratch.replace(one.staged, one.path, patience=2)  # A game that runs keeps its files: say so soon.

            with step('copy', 'write the new files') as amount:
                rut_scratch.by_folder(name, new, lambda one: one.path)
                rut_scratch.by_folder(fill, new, lambda one: one.path / 'x')
            for one in new:
                if (look_at := REPLACING.get(one.path.suffix.casefold())) and one.path.is_file() and not one.want.made:
                    if line := look_at(one.want.route, one.path, one.staged):
                        rut_job_log.warn(line)
                        self.said.append(line)
            for one in work:
                one.row['sha256_after'] = one.after
            self._add([one.row for one in work])
            with step('back up', 'keep the old files and put the new ones in their place') as amount:
                rut_scratch.by_folder(place, work, lambda one: one.path)
                amount.add(0, len(work))
        except BaseException:
            for one in new:
                if one.staged is not None:
                    one.staged.unlink(missing_ok=True)
            raise
        finally:
            _note_change()

    def __exit__(self, kind, exc, tb):
        try:
            return self._end(exc)
        finally:
            _note_change()
            self.held.close()

    def _end(self, exc):
        if exc is None:
            self.journal['state'] = 'committed'
            self._save()  # before the copies go
            self.store._settle(self.game, self.folder, self.journal)
            return False
        left = []  # a file that cannot be put back must not keep the others from it
        for row in reversed(self.journal['files']):
            try:
                _restore(self.game, self.folder / self.store.before, row)
            except OSError:
                left.append(row['path'])
        self.journal['state'] = 'aborted'
        self.journal['error'] = str(exc)
        self.journal['not_restored'] = left
        self._save()
        if left:
            raise RuntimeError(f'{exc}. Could not be put back: {", ".join(left)}. '
                               f'The copies are in {self.folder / self.store.before}') from exc
        self.store._drop(self.folder)
        return False


def _remove_staged(path):
    """Remove the half written copies of a file that a stopped program left beside it."""
    for other in path.parent.iterdir() if path.parent.is_dir() else ():
        if re.fullmatch(re.escape(path.name) + r'\.rut-staged-[0-9a-f]{32}', other.name):
            other.unlink()


def _remove_dirs(game, rows):
    """Remove folders a transaction created, deepest first, when they are empty."""
    for rel in sorted({d for r in rows for d in r.get('dirs_created', ())}, key=lambda d: d.count('/'), reverse=True):
        try:
            (game / rel).rmdir()
        except OSError:
            pass


def _restore(game, before, row):
    _note_change()
    path = game / row['path']
    if row['existed']:
        if path.is_file() and sha256(path) == row['sha256_before']:
            return  # never changed, for example because it is in use
        path.parent.mkdir(parents=True, exist_ok=True)
        try:
            rut_scratch.replace(before / row['path'], path, patience=2)
        except OSError as error:
            if getattr(error, 'winerror', None) != 17 and error.errno != errno.EXDEV:  # the folder of the file is on another drive
                raise
            _replace(path, lambda temp: shutil.copyfile(before / row['path'], temp))
    else:
        path.unlink(missing_ok=True)
    _remove_dirs(game, [row])


@dataclass(frozen=True)
class Store:
    """One module's transactions: a folder below the game, the id prefix and the journal schema."""

    folder: str
    prefix: str
    schema: str
    journal: str = 'journal.json'
    before: str = 'before'
    lock: str = 'running'
    packed: str = 'compressed'
    added: str = 'journal-added.jsonl'  # rows that came after the journal was written

    def begin(self, game, action, target):
        self._finish_stopped(Path(game))
        return Transaction(self, game, action, target)

    def _journals(self, game):
        """(folder, journal) of every transaction of this store, oldest first."""
        folder = Path(game) / self.folder
        for path in sorted(folder.glob(self.prefix + '*/' + self.journal)) if folder.is_dir() else ():
            try:
                journal = self._read(path.parent)
            except (OSError, ValueError):
                continue
            if journal.get('schema') == self.schema:
                yield path.parent, journal

    def _read(self, folder):
        """The journal of a transaction, with the rows that were appended since it was written."""
        journal = json.loads((folder / self.journal).read_text(encoding='utf-8'))
        added = folder / self.added
        if journal.get('state') == 'pending' and added.is_file():
            rows = dict(enumerate(journal['files']))
            for line in added.read_bytes().splitlines():
                try:
                    rows.update(json.loads(line))
                except ValueError:  # the program ended in the middle of it, so before it changed a file of the game
                    break
            journal['files'] = [rows[place] for place in sorted(rows)]
        return journal

    def _write(self, folder, journal):
        write_atomic(folder / self.journal, (json.dumps(journal, indent=2) + '\n').encode('utf-8'))

    @contextmanager
    def _held(self, folder):
        """Hold a transaction that has ended. False: another program is at it."""
        with (folder / self.lock).open('a+b') as stream:
            yield rut_scratch.hold(stream)

    def _ours(self, game, until=None):
        """(path, hash) of every file RUT wrote in the transactions before the one with the id until, without the files of
        others that it put back."""
        ours, others = set(), set()
        for folder, journal in self._journals(game):
            if folder.name == until:
                break
            for row in journal['files']:
                path = row['path'].casefold()
                if row['existed'] and (path, row['sha256_before']) not in ours:
                    others.add((path, row['sha256_before']))
                if row['sha256_after'] and journal['state'] != 'aborted' and (path, row['sha256_after']) not in others:
                    ours.add((path, row['sha256_after']))
        return ours

    def _drop(self, folder, packed=True):
        """Delete the copies of a transaction. What cannot be deleted now goes at the start of a later one."""
        for name in (self.before, self.packed) if packed else (self.before,):
            if (folder / name).is_dir():
                try:
                    rut_scratch.remove(folder / name)
                except OSError:
                    pass

    def _settle(self, game, folder, journal):
        """After a change that worked: compress the copies that stay, then delete the loose ones. The change itself is done, so
        a full disk here only leaves the loose copies for a later try."""
        if self._in_use(journal):
            return
        journal.pop('held_by', None)
        loose = [r for r in journal['files'] if r['existed'] and (folder / self.before / r['path']).is_file()]
        if not journal['keep']:
            self._mark_originals(game, folder, loose)
        wanted = [r for r in loose if not r.get('made') and (journal['keep'] or r.get('original'))]
        try:
            self._pack(folder, wanted)
        except (OSError, ValueError) as exc:
            journal['not_compressed'] = str(exc)
            self._write(folder, journal)
            return
        journal.pop('not_compressed', None)
        for row in journal['files']:
            if row['existed'] and not row.get('made') and not row.get('compressed'):
                row['dropped'] = True
        journal['settled'] = True
        self._write(folder, journal)  # before the loose copies go
        self._drop(folder, packed=False)

    @staticmethod
    def _in_use(journal):
        """Whether a program that runs still wants the copies as they are, to undo its own change: see until_released()."""
        return bool(journal.get('held_by')) and rut_scratch._runs(*journal['held_by'])

    def _mark_originals(self, game, folder, rows):
        """Mark the old files that stay also without a backup: those that RUT did not write."""
        ours = self._ours(game, folder.name) if rows else ()
        for row in rows:
            if row.get('kept') or not row.get('made') and not row.get('edited') and (row['path'].casefold(), row['sha256_before']) not in ours:
                row['original'] = True

    def release(self, game, transaction):
        """For a caller that kept a backup (keeping) to undo its own change, and is done: what stays of it is what the setting says."""
        folder, journal = self._named(game, transaction)
        if keeps_backups() and not journal.get('held_by'):
            return
        with self._held(folder) as held:
            if not held:
                raise ValueError(f'Transaction {transaction} is still running')
            journal['keep'] = keeps_backups()
            journal.pop('held_by', None)
            if not journal.get('settled'):
                self._settle(Path(game), folder, journal)
                return
            rows = [row for row in journal['files'] if row.get('compressed')]
            self._mark_originals(game, folder, rows)
            old = [row for row in rows if not row.get('original')]
            copies = [folder / row['compressed'] for row in old]
            for row in old:
                row['dropped'] = True
                del row['compressed'], row['compressed_size']
            self._write(folder, journal)  # before the copies go
            for path in copies:
                path.unlink(missing_ok=True)

    def _pack(self, folder, rows):
        if not rows:
            return
        # A file gets the cores its size is worth, so 1 big package does not wait on a single one.
        sizes = {row['path']: (folder / self.before / row['path']).stat().st_size for row in rows}
        whole, cores = max(1, sum(sizes.values())), os.cpu_count() or 1

        def work(row):
            path = folder / self.before / row['path']
            copy = pack(path, folder / self.packed / row['path'], row['sha256_before'], round(cores * sizes[row['path']] / whole))
            return copy.path.relative_to(folder).as_posix(), copy.path.stat().st_size

        # Each file is work of its own: compressing it takes longer than making it beside others.
        for row, (name, size) in zip(rows, rut_scratch.by_folder(work, rows, lambda row: folder / self.before / row['path'] / 'x')):
            row['compressed'], row['compressed_size'] = name, size

    @staticmethod
    def _forget(journal):
        """Note that the copies of a transaction are gone."""
        for row in journal['files']:
            if row['existed'] and not row.get('made'):
                row['dropped'] = True
            for key in ('compressed', 'compressed_size', 'original'):
                row.pop(key, None)

    def _finish_stopped(self, game):
        """Finish what a stopped program, or a full disk, left of transactions that worked."""
        for folder, journal in self._journals(game):
            loose = (folder / self.before).is_dir()
            open_end = journal['state'] == 'pending' or journal.get('not_restored')
            if 'keep' not in journal or not loose or open_end and not journal.get('rolled_back_by') or self._in_use(journal):
                continue
            with self._held(folder) as held:
                if not held:
                    continue
                if journal['state'] == 'aborted' or journal.get('rolled_back_by'):
                    self._drop(folder)
                elif journal.get('settled'):
                    self._drop(folder, packed=False)
                else:
                    self._settle(game, folder, journal)

    def _old(self, folder, row):
        """The copy of the file as it was before: a path, or a compressed copy."""
        if name := row.get('compressed'):
            return Packed(folder / name, row['sha256_before'])
        return folder / self.before / row['path']

    def can_undo(self, game, transaction):
        """Whether a transaction can still be rolled back, as far as its own copies go."""
        folder = Path(game) / self.folder / transaction
        try:
            journal = self._read(folder)
        except (OSError, ValueError):
            return False
        return self._undoable(folder, journal)

    def _undoable(self, folder, journal):
        return self._open(folder, journal) and not any(r.get('dropped') for r in journal['files'])

    def _backup(self, folder, journal):
        """What is kept of a transaction: files, bytes on the disk, whether all of it is compressed."""
        held = [r for r in journal['files'] if r.get('compressed')]
        loose = [p for p in (folder / self.before).rglob('*') if p.is_file()] if (folder / self.before).is_dir() else []
        return {'files': len(held) + len(loose), 'bytes': sum(r['compressed_size'] for r in held) + sum(p.stat().st_size for p in loose),
                'compressed': not loose}

    def _named(self, game, transaction):
        if not re.fullmatch(re.escape(self.prefix) + r'[0-9A-Za-z-]+', transaction or ''):
            raise ValueError('Not a transaction id of this list: ' + str(transaction))
        folder = Path(game) / self.folder / transaction
        journal = self._read(folder)
        if journal.get('schema') != self.schema:
            raise ValueError(f'Transaction {transaction} is not from this list')
        return folder, journal

    def delete_backup(self, game, transaction):
        """Delete the copies of 1 transaction. The list still names the change."""
        folder, journal = self._named(game, transaction)
        with self._held(folder) as held:
            if not held:
                raise ValueError(f'Transaction {transaction} is still running')
            if journal['state'] == 'pending' or journal.get('not_restored') and not journal.get('rolled_back_by'):
                raise ValueError('This change is not finished. Roll it back first, that needs its backup')
            size = self._backup(folder, journal)['bytes']
            self._forget(journal)
            journal['settled'] = True
            self._write(folder, journal)
            self._drop(folder)
        return {'transaction': transaction, 'bytes': size}

    def compress_backups(self, game):
        """Compress every backup that is not, also those of older versions, and delete the copies nothing can use any more."""
        before = after = count = 0
        problems = []
        for folder, journal in self._journals(game):
            open_end = journal['state'] == 'pending' or journal.get('not_restored')
            if not (folder / self.before).is_dir() or open_end and not journal.get('rolled_back_by') or self._in_use(journal):
                continue
            with self._held(folder) as held:
                if not held:
                    continue
                size = self._backup(folder, journal)['bytes']
                if journal['state'] == 'aborted' or journal.get('rolled_back_by'):
                    self._drop(folder)
                else:
                    journal['keep'] = journal.get('keep', True)
                    self._settle(game, folder, journal)
                    if journal.get('not_compressed'):
                        problems.append(f"{journal['id']}: {journal['not_compressed']}")
                count, before, after = count + 1, before + size, after + self._backup(folder, journal)['bytes']
        return {'backups': count, 'bytes_before': before, 'bytes_after': after, 'problems': problems}

    def restore(self, game, transaction, game_closed):
        """Put back the files of others that a transaction replaced and that were kept without a backup of the rest."""
        folder, journal = self._named(game, transaction)
        rows = [r for r in journal['files'] if r.get('original') and r.get('compressed')]
        if not rows:
            raise ValueError(f'Transaction {transaction} has no original files to put back')
        ours, drift, back = self._ours(game), [], []
        for row in rows:
            path = Path(game) / row['path']
            if not inside(path, game, strict=True):
                raise ValueError('Unsafe path in journal: ' + row['path'])
            current = sha256(path) if path.is_file() else None
            if current is not None and current != row['sha256_before'] and (row['path'].casefold(), current) not in ours:
                drift.append(row['path'])
            elif current != row['sha256_before']:
                self._old(folder, row).write()
                back.append(row)
        if drift:
            raise ValueError('Files changed after RUT wrote them; putting the originals back would discard that: ' + ', '.join(drift))
        game_closed(game)
        with self.begin(game, 'restore', journal['target']) as txn:
            txn.changes(Change(row['path'], source=self._old(folder, row)) for row in back)
        self.delete_backup(game, transaction)  # they are in the game again
        return {'restored': transaction, 'transaction': txn.id, 'files': [r['path'] for r in rows]}

    def _open(self, folder, journal):
        """Whether changes of a transaction are in the game: it was finished, was stopped halfway, or could not undo all."""
        if journal.get('rolled_back_by'):
            return False
        if journal['state'] == 'pending':
            return not self._running(folder)
        return journal['state'] == 'committed' or bool(journal.get('not_restored'))

    def _kept(self, folder, row):
        copy = self._old(folder, row)
        if not isinstance(copy, Packed):
            return copy.is_file() and sha256(copy) == row['sha256_before']
        try:
            copy.write()
        except ValueError:
            return False
        return True

    def _running(self, folder):
        try:
            with (folder / self.lock).open('r+b') as stream:
                return not rut_scratch.hold(stream)
        except FileNotFoundError:
            return False  # made before transactions were held

    def history(self, game):
        """Transactions of this store, newest first."""
        out = []
        for folder, journal in self._journals(game):
            stands = self._open(folder, journal)
            journal['can_rollback'] = self._undoable(folder, journal)
            journal['no_backup'] = stands and not journal['can_rollback']
            journal['can_restore'] = journal['no_backup'] and any(r.get('original') and r.get('compressed') for r in journal['files'])
            journal['backup'] = self._backup(folder, journal)
            journal['files'] = [r['path'] for r in journal['files']]
            out.append(journal)
        out.reverse()
        return out

    def rollback(self, game, transaction, game_closed, make=None):
        """Undo a transaction, also one that was stopped halfway, unless its files changed since; game_closed(game) raises while it runs.

        make(txn): make the files again that a transaction does not keep, from the files that are back in place."""
        folder, journal = self._named(game, transaction)
        if journal.get('rolled_back_by'):
            raise ValueError(f'Transaction {transaction} was already rolled back by {journal["rolled_back_by"]}')
        if journal['state'] == 'pending' and self._running(folder):
            raise ValueError(f'Transaction {transaction} is still running')
        if not self._open(folder, journal):
            raise ValueError(f'Transaction {transaction} changed nothing; nothing to roll back')
        if not self._undoable(folder, journal):
            raise ValueError(f'Transaction {transaction} has no backup, so it cannot be rolled back')
        drift, undo, again = [], [], False
        for row in journal['files']:
            path = game / row['path']
            if not PurePosixPath(row['path']).parts or '..' in PurePosixPath(row['path']).parts or not inside(path, game):
                raise ValueError('Unsafe path in journal: ' + row['path'])
            current = sha256(path) if path.is_file() else None
            if current == row['sha256_before']:
                continue  # as it was: not reached, or already put back
            if row.get('made') and row['existed'] and journal['state'] == 'committed':
                again = True
                continue
            if current != row['sha256_after'] and (journal['state'] == 'committed' or current != row.get('sha256_from')):
                drift.append(row['path'])
            elif row['existed'] and not self._kept(folder, row):
                raise ValueError('The copy of the old file is damaged: ' + row['path'])
            else:
                undo.append(row)
        if drift:
            raise ValueError('Files changed after the transaction; rollback would discard those changes: ' + ', '.join(drift))
        if again and make is None:
            raise ValueError(f'Transaction {transaction} changed files that have to be made again, and this program cannot make them')
        game_closed(game)
        if journal['state'] == 'pending':
            for row in journal['files']:
                _remove_staged(game / row['path'])
        with Transaction(self, game, 'rollback', journal['target'], rollback_of=transaction) as txn:
            txn.changes(Change(row['path'], source=self._old(folder, row) if row['existed'] else None, made=row.get('made', False),
                               edited=row.get('edited', False)) for row in reversed(undo))
            if again:
                make(txn)
            _remove_dirs(game, journal['files'])
        journal['rolled_back_by'] = txn.id
        self._forget(journal)
        self._write(folder, journal)
        self._drop(folder)  # its files are in the game again
        return {'rolled_back': transaction, 'transaction': txn.id, 'files': [r['path'] for r in journal['files']]}
