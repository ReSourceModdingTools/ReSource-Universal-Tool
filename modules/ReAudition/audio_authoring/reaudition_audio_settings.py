"""Shared, bounded timing settings for event audition and its output queue."""

FIELDS = (
    ('buffer_ms', 'Playback buffer (ms)', 100, 10, 500),
    ('queue_ms', 'Queue capacity (ms)', 320, 20, 2000),
    ('lookahead_ms', 'Normalization lookahead (ms)', 34, 0, 250),
)
DEFAULTS = {key: default for key, label, default, low, high in FIELDS}
CHUNK_MS = 10


def checked_settings(values=None):
    if values is None:
        values = {}
    if not isinstance(values, dict):
        raise ValueError('Audio settings must be an object.')
    result = {}
    for key, label, default, low, high in FIELDS:
        value = values.get(key, default)
        if type(value) not in (int, float) or not low <= value <= high or int(value) != value:
            raise ValueError(f'{label}: enter a whole number from {low} to {high}.')
        result[key] = int(value)
    if result['queue_ms'] < result['buffer_ms']:
        raise ValueError('Queue capacity must be at least the playback buffer size.')
    return result
