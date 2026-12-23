"""Bounded read-only particle-name discovery from original Source model events.

Only event metadata is read: geometry and animation streams are not decoded.
Names are matched against the supplied PCF inventory, not guessed by prefix.
No event, option string, script or analyzed program is executed.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
from resource_model.format_profiles import studio

_TOKEN = re.compile(r'[A-Za-z0-9_./\\-]+')


def _inspect(item):
    source, known = item
    from resource_model.animations import Reader, _name
    from resource_model.input_files import read_input

    try:
        raw = read_input(source, maximum=Path(source).stat().st_size)
        r = Reader(raw)
        if r.slice(0, 4) != b'IDST':
            raise ValueError('Expected an original Source studio model')
        version = r.i32(4)
        if version not in (48, 49, 52, 53):
            raise ValueError('Unsupported source event metadata version')
        count, table = r.unpack('<ii', studio('localseq_pair', version))
        if count < 0:
            raise ValueError('Negative source sequence count')
        stride = studio('seqdesc_stride', version)
        r.slice(table, count * stride)
        rows = []
        events = 0
        for index in range(count):
            base = table + index * stride
            n, offset = r.unpack('<ii', base + 24)
            # The model file itself is the scan budget: every event row must lie inside it.
            if n < 0 or (n and not 0 <= base + offset <= len(raw) - n * 80):
                raise ValueError('Source event count exceeds the model file scan budget')
            events += n
            if n and not offset:
                raise ValueError('Missing source event table')
            r.slice(base + offset, n * 80)
            for event_index in range(n):
                at = base + offset + 80 * event_index
                options = bytes(r.slice(at + 12, 64)).split(b'\0', 1)[0].decode('utf-8', errors='strict')
                names = sorted(
                    {
                        known[token.casefold()]
                        for token in _TOKEN.findall(options)
                        if token.casefold() in known
                    }
                )
                if not names:
                    continue
                name = _name(r, at, 76)
                rows.append(
                    {
                        'source': str(source),
                        'sequence': _name(r, base, 4),
                        'event': name,
                        'eventID': r.i32(at + 4),
                        'classification': (
                            'particle-event' if 'PARTICLE' in name.upper() else 'unclassified-event-reference'
                        ),
                        'effects': names,
                    }
                )
        return {'source': str(source), 'passed': True, 'eventsScanned': events, 'references': rows}
    except (ValueError, OSError, UnicodeError) as error:
        return {'source': str(source), 'passed': False, 'error': str(error), 'references': []}


def inventory(sources, known_names, *, workers=0):
    # workers=0: automatic, sized by the shared CPU/RAM allowance.
    if type(workers) is not int or workers < 0:
        raise ValueError('Event scan workers must be 0 (auto) or more')
    paths = sorted({Path(p).resolve(strict=True) for p in sources})
    if not paths:
        raise ValueError('Model event scan needs at least one source')
    if (
        not isinstance(known_names, list)
        or not known_names
        or any(not isinstance(n, str) or not n for n in known_names)
    ):
        raise ValueError('Known particle names required')
    from universal_resources import pool_workers

    known = {n.casefold(): n for n in known_names}
    count = pool_workers(workers, len(paths))
    with ThreadPoolExecutor(max_workers=count) as pool:
        files = list(pool.map(_inspect, ((p, known) for p in paths)))
    refs = [r for f in files for r in f['references']]
    return {
        'schema': 'resource-model-effect-references-v1',
        'scanComplete': all(f['passed'] for f in files),
        'files': files,
        'references': refs,
        'effects': sorted({n for r in refs for n in r['effects']}),
        'workers': count,
        'executedEvents': False,
    }
