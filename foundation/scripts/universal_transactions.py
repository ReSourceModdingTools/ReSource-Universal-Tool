"""Journaled changes to game files, shared by every RUT module that edits an install (ReDeploy, RePlug).

A Store names where one module keeps its transactions. Each transaction backs up byte-exact copies before it writes,
undoes itself when it fails, and can be rolled back later while its files are unchanged. Files that are made from other
game files are not kept after a change that worked: a rollback makes them again.
"""

from dataclasses import dataclass
from datetime import datetime
from pathlib import Path, PurePosixPath
import hashlib
import json
import os
import re
import shutil
import uuid

import rut_scratch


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


def _hold(stream):
    """Lock an open file until it is closed. The system also closes it when the program is stopped. False: another program holds it."""
    stream.seek(0)
    try:
        if os.name == 'nt':
            import msvcrt

            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl

            fcntl.flock(stream.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return False
    return True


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
            'rollback_of': rollback_of, 'rolled_back_by': None, 'files': [],
        }

    def _save(self):
        write_atomic(self.folder / self.store.journal, (json.dumps(self.journal, indent=2) + '\n').encode('utf-8'))

    def __enter__(self):
        (self.folder / self.store.before).mkdir(parents=True)
        self.held = (self.folder / self.store.lock).open('w+b')
        _hold(self.held)
        self._save()
        return self

    def change(self, route, data=None, source=None, made=False):
        """Back up game/route, then write data or copy source (both None deletes).

        made: the file is made from other files of the game. Its backup goes when the transaction ends well."""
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
            self.journal['files'].append(row)
        row['sha256_from'] = row['sha256_after'] if again else row['sha256_before']
        row['sha256_after'] = None if gone else sha256(source) if source is not None else hashlib.sha256(data).hexdigest()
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
            _replace(path, lambda temp: shutil.copyfile(source, temp))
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
            for row in self.journal['files']:
                if row.get('made'):
                    (self.folder / self.store.before / row['path']).unlink(missing_ok=True)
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

    def begin(self, game, action, target):
        return Transaction(self, game, action, target)

    def _open(self, folder, journal):
        """Whether changes of a transaction are in the game: it was finished, was stopped halfway, or could not undo all."""
        if journal.get('rolled_back_by'):
            return False
        if journal['state'] == 'pending':
            return not self._running(folder)
        return journal['state'] == 'committed' or bool(journal.get('not_restored'))

    @staticmethod
    def _kept(backup, row):
        return backup.is_file() and sha256(backup) == row['sha256_before']

    def _running(self, folder):
        try:
            with (folder / self.lock).open('r+b') as stream:
                return not _hold(stream)
        except FileNotFoundError:
            return False  # made before transactions were held

    def history(self, game):
        """Transactions of this store, newest first."""
        folder = game / self.folder
        out = []
        for path in sorted(folder.glob(self.prefix + '*/' + self.journal)) if folder.is_dir() else ():
            try:
                journal = json.loads(path.read_text(encoding='utf-8'))
            except (OSError, ValueError):
                continue
            if journal.get('schema') != self.schema:
                continue
            journal['can_rollback'] = self._open(path.parent, journal)
            journal['files'] = [r['path'] for r in journal['files']]
            out.append(journal)
        out.reverse()
        return out

    def rollback(self, game, transaction, game_closed, make=None):
        """Undo a transaction, also one that was stopped halfway, unless its files changed since; game_closed(game) raises while it runs.

        make(txn): make the files again that a transaction does not keep, from the files that are back in place."""
        if not re.fullmatch(re.escape(self.prefix) + r'[0-9A-Za-z-]+', transaction or ''):
            raise ValueError('Not a transaction id of this list: ' + str(transaction))
        folder = game / self.folder / transaction
        journal = json.loads((folder / self.journal).read_text(encoding='utf-8'))
        if journal.get('schema') != self.schema:
            raise ValueError(f'Transaction {transaction} is not from this list')
        if journal.get('rolled_back_by'):
            raise ValueError(f'Transaction {transaction} was already rolled back by {journal["rolled_back_by"]}')
        if journal['state'] == 'pending' and self._running(folder):
            raise ValueError(f'Transaction {transaction} is still running')
        if not self._open(folder, journal):
            raise ValueError(f'Transaction {transaction} changed nothing; nothing to roll back')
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
            elif row['existed'] and not self._kept(folder / self.before / row['path'], row):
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
                txn.change(row['path'], source=folder / self.before / row['path'] if row['existed'] else None, made=row.get('made', False))
            if again:
                make(txn)
            _remove_dirs(game, journal['files'])
        journal['rolled_back_by'] = txn.id
        write_atomic(folder / self.journal, (json.dumps(journal, indent=2) + '\n').encode('utf-8'))
        return {'rolled_back': transaction, 'transaction': txn.id, 'files': [r['path'] for r in journal['files']]}
