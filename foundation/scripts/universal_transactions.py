"""Journaled changes to game files, shared by every RUT module that edits an install (ReDeploy, RePlug).

A Store names where one module keeps its transactions. Each transaction backs up byte-exact copies before it writes,
undoes itself when it fails, and can be rolled back later while its files are unchanged.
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
        fill(temp)
        os.replace(temp, path)
    except BaseException:
        temp.unlink(missing_ok=True)
        raise


def write_atomic(path, data):
    _replace(path, lambda temp: temp.write_bytes(data))


class Transaction:
    """Journaled change of game files with byte-exact backups in a store's folder."""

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
        self._save()
        return self

    def change(self, route, data=None, source=None):
        """Back up game/route, then write data or copy source (both None deletes)."""
        path = self.game / route
        if not inside(path, self.game, strict=True):
            raise ValueError('Path escapes the game folder: ' + route)
        row = next((r for r in self.journal['files'] if r['path'].casefold() == route.casefold()), None)
        again = row is not None  # the backup of the first change is the file as it was before the transaction
        if not again:
            row = {'path': route, 'existed': path.is_file(), 'sha256_before': None, 'sha256_after': None, 'dirs_created': []}
        if row['existed'] and not again:
            backup = self.folder / self.store.before / route
            backup.parent.mkdir(parents=True, exist_ok=True)
            row['sha256_before'] = sha256(path)
            if data is None and source is None:
                shutil.move(path, backup)  # deletion: the backup is the file itself
            else:
                shutil.copyfile(path, backup)
        if not again:
            self.journal['files'].append(row)
        self._save()
        if data is None and source is None:
            path.unlink(missing_ok=True)
            row['sha256_after'] = None
            return
        folder = path.parent
        while not folder.exists():
            row['dirs_created'].append(rel(folder, self.game))
            folder = folder.parent
        path.parent.mkdir(parents=True, exist_ok=True)
        self._save()
        if source is not None:
            _replace(path, lambda temp: shutil.copyfile(source, temp))
            row['sha256_after'] = sha256(path)
        else:
            write_atomic(path, data)
            row['sha256_after'] = hashlib.sha256(data).hexdigest()

    def __exit__(self, kind, exc, tb):
        if exc is None:
            self.journal['state'] = 'committed'
        else:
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
        self._save()
        return False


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

    def begin(self, game, action, target):
        return Transaction(self, game, action, target)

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
            journal['can_rollback'] = journal['state'] == 'committed' and not journal.get('rolled_back_by')
            journal['files'] = [r['path'] for r in journal['files']]
            out.append(journal)
        out.reverse()
        return out

    def rollback(self, game, transaction, game_closed):
        """Undo a committed transaction unless its files changed since; game_closed(game) raises while it runs."""
        if not re.fullmatch(re.escape(self.prefix) + r'[0-9A-Za-z-]+', transaction or ''):
            raise ValueError('Not a transaction id of this list: ' + str(transaction))
        folder = game / self.folder / transaction
        journal = json.loads((folder / self.journal).read_text(encoding='utf-8'))
        if journal.get('schema') != self.schema or journal.get('state') != 'committed':
            raise ValueError(f'Transaction {transaction} is not committed; nothing to roll back')
        if journal.get('rolled_back_by'):
            raise ValueError(f'Transaction {transaction} was already rolled back by {journal["rolled_back_by"]}')
        drift = []
        for row in journal['files']:
            path = game / row['path']
            if not PurePosixPath(row['path']).parts or '..' in PurePosixPath(row['path']).parts or not inside(path, game):
                raise ValueError('Unsafe path in journal: ' + row['path'])
            current = sha256(path) if path.is_file() else None
            if current != row['sha256_after']:
                drift.append(row['path'])
        if drift:
            raise ValueError('Files changed after the transaction; rollback would discard those changes: ' + ', '.join(drift))
        game_closed(game)
        with Transaction(self, game, 'rollback', journal['target'], rollback_of=transaction) as txn:
            for row in reversed(journal['files']):
                txn.change(row['path'], source=folder / self.before / row['path'] if row['existed'] else None)
            _remove_dirs(game, journal['files'])
        journal['rolled_back_by'] = txn.id
        write_atomic(folder / self.journal, (json.dumps(journal, indent=2) + '\n').encode('utf-8'))
        return {'rolled_back': transaction, 'transaction': txn.id, 'files': [r['path'] for r in journal['files']]}
