"""Cache verified source silence without confusing a muted event with silent PCM."""

from collections import OrderedDict
from threading import RLock
from pathlib import Path
import re
from subprocess import TimeoutExpired

_CACHE = OrderedDict()
_LOCK = RLock()


def key_for(catalog, descriptor):
    bank = Path(catalog.bank).resolve()
    stat = bank.stat()
    pair = catalog.patches[descriptor.patch]
    stream = pair.base if descriptor.language == -1 else pair.localized
    stream_id = None
    if stream:
        stat_stream = Path(stream).stat()
        stream_id = (str(stream), stat_stream.st_size, stat_stream.st_mtime_ns)
    return str(bank), stat.st_size, stat.st_mtime_ns, catalog.language, descriptor, stream_id


def remember(catalog, descriptor, peak, channels, complete):
    # Mono/stereo is retained losslessly by preview channel conversion. A silent
    # multichannel downmix alone does not establish silence in the original.
    value = {
        'silent': peak == 0 and channels in (1, 2) and complete,
        'preview_peak': peak,
        'original_channels': channels,
        'complete': complete,
    }
    key = key_for(catalog, descriptor)
    with _LOCK:
        _CACHE[key] = value
        _CACHE.move_to_end(key)
        while len(_CACHE) > 512:
            _CACHE.popitem(last=False)
    return value


def inspect_event_sources(catalog, descriptors):
    result = {}
    for descriptor in descriptors:
        key = key_for(catalog, descriptor)
        with _LOCK:
            value = _CACHE.get(key)
        # A name only schedules confirmation; it never establishes silence.
        if value is None and {'silence', 'silent'} & set(re.split(r'[^a-z0-9]+', descriptor.name.casefold())):
            try:
                from reaudition_stock_workspace import preview_stock_source

                sdk = next(folder for folder in catalog.bank.parents if (folder / 'binkawin64.dll').is_file())
                preview_stock_source(catalog, descriptor, sdk, normalize=False)
                with _LOCK:
                    value = _CACHE.get(key)
            except (OSError, ValueError, StopIteration, TimeoutExpired):
                value = None
        if value is not None:
            result[descriptor.name] = dict(value)
    return result
