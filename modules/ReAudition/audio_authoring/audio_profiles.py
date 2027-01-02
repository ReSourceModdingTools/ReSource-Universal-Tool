"""Game, bank-format and install profiles for ReAudition, loaded from audio_profiles.json."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import ctypes
from functools import lru_cache
import json
import os
from pathlib import Path

PROFILE_FILE = Path(__file__).with_name("audio_profiles.json")
SETTINGS_FILE = (rut_paths.WORKSPACE / 'universal-settings.json')


@lru_cache(maxsize=None)
def data():
    return json.loads(PROFILE_FILE.read_text(encoding="utf-8"))


def profiles():
    return data()["profiles"]


def labels():
    return tuple(row["label"] for row in profiles())


def profile(name):
    """Profile by id, label or alias (case-insensitive); the first profile when unknown."""
    folded = str(name or "").casefold()
    for row in profiles():
        names = (row["id"], row["label"], row.get("short_label", ""), *row.get("aliases", ()))
        if folded in {n.casefold() for n in names if n}:
            return row
    return profiles()[0]


def default_profile():
    return profiles()[0]


def bank_format():
    return data()["bank_format"]


def editable():
    return bank_format()["editable"]


def preview():
    return data()["preview"]


def fit_name(base, suffix=""):
    """Trim base so base+suffix fits the bank's identifier field."""
    return base[: max(0, bank_format()["name_max_chars"] - len(suffix))] + suffix


def available_ram():
    if os.name == "nt":

        class Status(ctypes.Structure):
            _fields_ = [
                ("length", ctypes.c_ulong),
                ("load", ctypes.c_ulong),
                ("total", ctypes.c_ulonglong),
                ("available", ctypes.c_ulonglong),
                ("total_page", ctypes.c_ulonglong),
                ("available_page", ctypes.c_ulonglong),
                ("total_virtual", ctypes.c_ulonglong),
                ("available_virtual", ctypes.c_ulonglong),
                ("extended", ctypes.c_ulonglong),
            ]

        status = Status(length=ctypes.sizeof(Status))
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            return int(status.available)
    try:
        return os.sysconf("SC_AVPHYS_PAGES") * os.sysconf("SC_PAGE_SIZE")
    except (AttributeError, ValueError, OSError):
        return 0


def preview_cache_bytes():
    """Preview/history cache budget: a fraction of the RAM available when the module loads."""
    return max(1, int(available_ram() * preview()["cache_ram_fraction"]))


def worker_timeout(kind, input_bytes=0):
    workers = data()["workers"]
    return workers["base_seconds"][kind] + workers["seconds_per_mib"] * max(0, input_bytes) / (1 << 20)


def _settings():
    try:
        return json.loads(SETTINGS_FILE.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def _libraries(row):
    """The launcher libraries of the game of a profile: RUT's one list of places (game-profiles.json, as every module)."""
    import game_libraries

    games = json.loads((Path(__file__).resolve().parents[3] / "foundation/runtime_diagnostics/game-profiles.json").read_text(encoding="utf-8"))
    discovery = (games["games"].get(row.get("game"), {})).get("discovery") or {}
    return game_libraries.roots(discovery.get("libraryRoots", ()), (games.get("discovery") or {}).get("registryHives", ()))


def bank_folder(row, install):
    """The first existing bank folder of a profile inside an install folder."""
    for name in row["bank_folders"]:
        if (Path(install) / name).is_dir():
            return Path(install) / name
    return None


def default_banks(name=None):
    """Bank folder for a profile: configured RUT folders first, then the launcher libraries of its game, then Steam."""
    row = profile(name) if name else default_profile()
    settings = _settings()
    configured = [Path(p) for p in settings.get("milesFolders", ()) if p]
    import target_games

    target = target_games.current()  # the game a job was started for, else the one in the settings
    if target.folder:
        folders = [target.folder, *target.folder.parents]
        configured = [*folders, *configured] if target.game else [*configured, *folders]
    for folder in configured:
        if folder.is_dir() and any(folder.glob("*.mbnk")) and _matches(row, folder):
            return folder
        found = bank_folder(row, folder)
        if found and _matches(row, found):
            return found
    if target.game and row.get("game") == target.game["profile"]:  # where they belong, never the banks of another game
        return (target.folder or Path()) / row["bank_folders"][0]
    found = []
    for base in _libraries(row):
        for build in (base.iterdir() if base.is_dir() else ()):
            if row.get("executable") and not (build / row["executable"]).is_file():
                continue
            bank = bank_folder(row, build)
            if bank:
                found.append(bank)
    if len(found) == 1:
        return found[0]
    if row.get("steam_app"):
        from reaudition_tf2 import steam_install

        install = steam_install(row["steam_app"])
        if install and bank_folder(row, install):
            return bank_folder(row, install)
    return Path(row["bank_folders"][0])


def _matches(row, folder):
    """True when the folder's banks carry the profile's bank version (or it has none to read)."""
    for bank in Path(folder).glob("*.mbnk"):
        try:
            with open(bank, "rb") as stream:
                head = stream.read(8)
        except OSError:
            continue
        if len(head) == 8 and head[:4] == b"KNBC":
            return int.from_bytes(head[4:], "little") == row["bank_version"]
    return True
