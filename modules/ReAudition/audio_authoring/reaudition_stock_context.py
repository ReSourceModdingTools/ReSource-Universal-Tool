"""Host-owned user volume initialization for native S3 project audition."""

from functools import lru_cache
from pathlib import Path
import struct
from reaudition_stock_catalog import u32, name_at, check_extent

# These user settings are supplied by the game host, not by individual events.
USER_VOLUME_CONTROLLERS = frozenset(
    ('SfxVolume', 'DialogueVolume', 'GameMusicVolume', 'LobbyMusicVolume', 'VoiceCommVolume')
)


def stock_volume_defaults(project):
    project = Path(project).resolve()
    stat = project.stat()
    return dict(_defaults(str(project), stat.st_mtime_ns, stat.st_size))


@lru_cache(maxsize=8)
def _defaults(path, modified, size):
    data = Path(path).read_bytes()
    legacy = u32(data, 4) == 13
    strings = u32(data, 0x10 if legacy else 0x18)
    start = u32(data, 8 if legacy else 0x10)
    count = u32(data, 0x94 if legacy else 0xE4)
    stride = 0x1C if legacy else 0x2C
    check_extent(data, start, count * stride, 'native controller directory')
    defaults = []
    for index in range(count):
        at = start + index * stride
        ref = u32(data, at)
        if ref == 0xFFFFFFFF:
            continue
        name = name_at(data, strings + ref, 'native controller name')
        if name not in USER_VOLUME_CONTROLLERS:
            continue
        minimum, maximum = struct.unpack_from('<ff', data, at + 4)
        if minimum == 0 and maximum == 100:
            defaults.append((name, maximum))
    return tuple(defaults)
