"""Where installed games lie, read from the discovery rows of game-profiles.json (the same rows as app/universal.cpp).

A row of libraryRoots or storeRoots is an environment folder (env), or the folder that a registry value names (key,
value), plus a relative path. A launcher that lets the user move its library names the folder in a settings file of its
own: file (relative to the folder) and setting. That folder comes before the other.
"""
import os
from pathlib import Path


def registry_values(discovery, hives):
    """What the registry rows of a game name, in every hive and for programs of 64 and 32 bits."""
    try:
        import winreg
    except ImportError:
        return
    for row in discovery.get('registry', ()):
        for hive in hives:
            for view in (winreg.KEY_WOW64_64KEY, winreg.KEY_WOW64_32KEY):
                for value in row.get('values', ()):
                    try:
                        with winreg.OpenKey(getattr(winreg, hive), row['key'], 0, winreg.KEY_READ | view) as key:
                            yield winreg.QueryValueEx(key, value)[0]
                    except OSError:
                        continue


def _setting(path, name):
    try:
        data = path.read_bytes()
    except OSError:
        return
    try:
        lines = data.decode('utf-8-sig').splitlines()
    except UnicodeDecodeError:  # the code page of Windows, as the old settings file calls write it
        lines = data.decode('mbcs', 'replace').splitlines()
    for line in lines:
        key, equals, value = line.partition('=')
        if equals and key == name and value.strip():
            yield Path(value.strip())


def roots(rows, hives):
    """The folders of the rows, each once, in order. They need not exist."""
    found = []
    for row in rows:
        bases = [Path(base)] if (base := os.environ.get(row.get('env', ''))) else []
        if row.get('key'):
            bases += map(Path, registry_values({'registry': [{'key': row['key'], 'values': [row.get('value', '')]}]}, hives))
        for base in bases:
            named = list(_setting(base / row['file'], row.get('setting', ''))) if row.get('file') else []
            found += [folder / row.get('path', '') for folder in (*named, base)]
    return list(dict.fromkeys(found))
