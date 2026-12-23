"""Relocate normalized S3 RPAK stream references without changing asset payloads."""

from pathlib import Path, PurePosixPath
import hashlib
import struct
import os
import re
import shutil
import subprocess


def relocate(data, engine_directory, supplied):
    """supplied: the stream files in that directory. Any other reference is a file of the game and stays."""
    supplied = {str(name).casefold() for name in supplied}
    data = bytes(data)
    directory = PurePosixPath(engine_directory.replace('\\', '/'))
    if directory.is_absolute() or any(x in ('.', '..') for x in directory.parts) or ':' in str(directory):
        raise ValueError('Expected an engine-relative mod directory')
    if len(data) < 128 or data[:6] != b'RPak\x08\x00' or struct.unpack_from('<H', data, 6)[0] & ~1:
        raise ValueError('Only normalized uncompressed S3 RPAK8 is supported')
    if struct.unpack_from('<H', data, 80)[0] or any(struct.unpack_from('<Q', data, i)[0] for i in (32, 40, 56, 64)):
        raise ValueError('Patched or auxiliary packages need their own relocation profile')
    if any(struct.unpack_from('<Q', data, i)[0] != len(data) for i in (24, 48)):
        raise ValueError('Declared RPAK sizes disagree')
    sizes = struct.unpack_from('<HH', data, 72)
    end = 128 + sum(sizes)
    if end > len(data):
        raise ValueError('Truncated streaming tables')
    tables = []
    old = []
    new = []
    at = 128
    for size in sizes:
        table = data[at : at + size]
        at += size
        if table and table[-1] != 0:
            raise ValueError('Unterminated stream table')
        names = [s.decode('utf-8') for s in table.split(b'\0') if s]
        encoded = []
        for name in names:
            leaf = PurePosixPath(name.replace('\\', '/')).name
            if not leaf.endswith('.starpak') or ':' in leaf:
                raise ValueError('Invalid stream filename')
            target = str(directory / leaf) if leaf.casefold() in supplied else name
            old.append(name)
            new.append(target)
            encoded.append(target.encode() + b'\0')
        tables.append(b''.join(encoded))
    # Match the native map publisher. Count only terminated names, never
    # manufacture an optional table containing alignment bytes alone.
    if any(len(x) > 65535 for x in tables):
        raise ValueError('Stream table exceeds RPAK field width')
    result = bytearray(data[:128] + b''.join(tables) + data[end:])
    struct.pack_into('<HH', result, 72, *map(len, tables))
    for offset in (24, 48):
        struct.pack_into('<Q', result, offset, len(result))
    assert result[128 + sum(map(len, tables)) :] == data[end:]
    return bytes(result), dict(
        oldReferences=old,
        newReferences=new,
        payloadSha256=hashlib.sha256(data[end:]).hexdigest(),
        assetPayloadUnchanged=True,
    )


def verify_installed(package, game_root):
    data = Path(package).read_bytes()
    if len(data) < 128 or data[:4] != b'RPak':
        raise ValueError('Not an RPAK package: ' + str(package))
    sizes = struct.unpack_from('<HH', data, 72)
    if 128 + sum(sizes) > len(data):
        raise ValueError('Truncated streaming tables')
    refs =[x.decode().replace('\\', '/') for x in data[128 : 128 + sum(sizes)].split(b'\0') if x]
    root = Path(game_root).resolve()
    for ref in refs:
        target = (root / ref).resolve()
        if not target.is_relative_to(root) or not target.is_file():
            raise ValueError('Missing installed stream: ' + ref)
    return refs


def grant_mod_read_access(mod_directory, principal):
    """Grant the intended game account read/traverse rights on owned deployment.

    Temporary conversion files can retain protected sandbox-only ACLs after a
    move. Inheritance-only grants do not repair those file ACLs: apply explicit
    RX rights recursively, confined to this caller-selected mod directory.
    """
    root = Path(mod_directory).resolve(strict=True)
    if not root.is_dir() or root.parent.name.casefold() != 'mods':
        raise ValueError('Permission repair must target one installed mod directory')
    if not re.fullmatch(r'[A-Za-z0-9_.\\-]{1,128}', principal):
        raise ValueError('Invalid Windows principal')
    if any(p.is_symlink() or p.is_junction() for p in (root, *root.parents)):
        raise ValueError('Mod permission repair cannot traverse reparse points')
    for folder, dirs, files in os.walk(root, followlinks=False):
        if any((Path(folder) / n).is_symlink() or (Path(folder) / n).is_junction() for n in dirs + files):
            raise ValueError('Mod permission repair cannot follow links')
    if os.name != 'nt':
        raise ValueError('Windows deployment permission profile required')
    found = shutil.which('icacls') or (
        os.environ.get('SystemRoot') and str(Path(os.environ['SystemRoot']) / 'System32/icacls.exe')
    )
    if not found or not Path(found).is_file():
        raise OSError('icacls.exe was not found on PATH or under SystemRoot')
    exe = Path(found)
    result = subprocess.run(
        [str(exe), str(root), '/grant', principal + ':RX', '/T', '/C'],
        capture_output=True,
        text=True,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if result.returncode:
        raise OSError('Mod read permission repair failed: ' + result.stdout[-2000:] + result.stderr[-2000:])
    return {'directory': str(root), 'principal': principal, 'access': 'ReadAndExecute', 'recursive': True}
