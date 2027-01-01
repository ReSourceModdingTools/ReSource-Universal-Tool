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
import hashlib
import json
import os
import re
import shutil
import uuid

import rut_paths
import rut_scratch
from rut_pack import Packed, pack

KEEP = 'keepInstallBackups'  # in universal-settings.json
_KEEPING = ContextVar('keeping', default=None)


@contextmanager
def keeping(value):
    """Keep backups, or not, whatever the setting says. For a caller that undoes its own changes."""
    token = _KEEPING.set(value)
    try:
        yield
    finally:
        _KEEPING.reset(token)


BACKUP_HELP = 'Keep a backup of this change, or not (default: the setting "Keep a backup of each install")'


def asked(choice):
    """keeping() for the word of a command line: on, off, or None for the setting."""
    return keeping(None if choice is None else choice == 'on')


def keeps_backups():
    """Whether the next change keeps a backup that a rollback can use."""
    value = _KEEPING.get()
    return bool(rut_paths.user_settings().get(KEEP)) if value is None else value


def sha256(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as stream:
        while chunk := stream.read(1 << 20):
            digest.update(chunk)
    return digest.hexdigest()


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


def write_atomic(path, data):
    _replace(path, lambda temp: temp.write_bytes(data))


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

    def _save(self):
        self.store._write(self.folder, self.journal)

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
        path = self.game / route
        if not inside(path, self.game, strict=True):
            raise ValueError('Path escapes the game folder: ' + route)
        row = next((r for r in self.journal['files'] if r['path'].casefold() == route.casefold()), None)
        again = row is not None  # the backup of the first change is the file as it was before the transaction
        if not again:
            row = {'path': route, 'existed': path.is_file(), 'sha256_before': None, 'sha256_after': None, 'dirs_created': []}
        gone, backup = data is None and source is None, self.folder / self.store.before / route
        if not again:
            row['sha256_before'] = sha256(path) if row['existed'] else None
            if made:
                row['made'] = True
            if edited:
                row['edited'] = True
            if kept:
                row['kept'] = True
            self.journal['files'].append(row)
        row['sha256_from'] = row['sha256_after'] if again else row['sha256_before']
        row['sha256_after'] = None if gone else source.sha256 if isinstance(source, Packed) else sha256(source) if source is not None else hashlib.sha256(data).hexdigest()
        folder = path.parent
        while not gone and not folder.exists():
            row['dirs_created'].append(rel(folder, self.game))
            folder = folder.parent
        self._save()
        if row['existed'] and not again:
            backup.parent.mkdir(parents=True, exist_ok=True)
            if gone:
                shutil.move(path, backup)  # deletion: the backup is the file itself
            else:
                _replace(backup, lambda temp: shutil.copyfile(path, temp))
        if gone:
            path.unlink(missing_ok=True)
            return
        path.parent.mkdir(parents=True, exist_ok=True)
        if source is not None:
            _replace(path, lambda temp: _copy(source, temp))
        else:
            write_atomic(path, data)

    def __exit__(self, kind, exc, tb):
        try:
            return self._end(exc)
        finally:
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
    path = game / row['path']
    if row['existed']:
        if path.is_file() and sha256(path) == row['sha256_before']:
            return  # never changed, for example because it is in use
        path.parent.mkdir(parents=True, exist_ok=True)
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

    def begin(self, game, action, target):
        self._finish_stopped(Path(game))
        return Transaction(self, game, action, target)

    def _journals(self, game):
        """(folder, journal) of every transaction of this store, oldest first."""
        folder = Path(game) / self.folder
        for path in sorted(folder.glob(self.prefix + '*/' + self.journal)) if folder.is_dir() else ():
            try:
                journal = json.loads(path.read_text(encoding='utf-8'))
            except (OSError, ValueError):
                continue
            if journal.get('schema') == self.schema:
                yield path.parent, journal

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

    def _mark_originals(self, game, folder, rows):
        """Mark the old files that stay also without a backup: those that RUT did not write."""
        ours = self._ours(game, folder.name) if rows else ()
        for row in rows:
            if row.get('kept') or not row.get('made') and not row.get('edited') and (row['path'].casefold(), row['sha256_before']) not in ours:
                row['original'] = True

    def release(self, game, transaction):
        """For a caller that kept a backup (keeping) to undo its own change, and is done: what stays of it is what the setting says."""
        if keeps_backups():
            return
        folder, journal = self._named(game, transaction)
        with self._held(folder) as held:
            if not held:
                raise ValueError(f'Transaction {transaction} is still running')
            journal['keep'] = False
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
        # A folder gets the cores its size is worth, so a folder with 1 big package does not wait on a single one.
        sizes = {}
        for row in rows:
            path = folder / self.before / row['path']
            sizes[path.parent] = sizes.get(path.parent, 0) + path.stat().st_size
        whole, cores = max(1, sum(sizes.values())), os.cpu_count() or 1

        def work(row):
            path = folder / self.before / row['path']
            copy = pack(path, folder / self.packed / row['path'], row['sha256_before'], round(cores * sizes[path.parent] / whole))
            return copy.path.relative_to(folder).as_posix(), copy.path.stat().st_size

        for row, (name, size) in zip(rows, rut_scratch.by_folder(work, rows, lambda row: folder / self.before / row['path'])):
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
            if 'keep' not in journal or not loose or open_end and not journal.get('rolled_back_by'):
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
            journal = json.loads((folder / self.journal).read_text(encoding='utf-8'))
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
        journal = json.loads((folder / self.journal).read_text(encoding='utf-8'))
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
            if not (folder / self.before).is_dir() or open_end and not journal.get('rolled_back_by'):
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
            for row in back:
                txn.change(row['path'], source=self._old(folder, row))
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
            for row in reversed(undo):
                txn.change(row['path'], source=self._old(folder, row) if row['existed'] else None, made=row.get('made', False),
                           edited=row.get('edited', False))
            if again:
                make(txn)
            _remove_dirs(game, journal['files'])
        journal['rolled_back_by'] = txn.id
        self._forget(journal)
        self._write(folder, journal)
        self._drop(folder)  # its files are in the game again
        return {'rolled_back': transaction, 'transaction': txn.id, 'files': [r['path'] for r in journal['files']]}
