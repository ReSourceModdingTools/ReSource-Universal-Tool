"""Prepare bank audio and waveforms near the Bank Browser viewport."""

from array import array
from base64 import b64decode
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from functools import partial
from queue import Empty
from subprocess import TimeoutExpired
from threading import Event
import time

from reaudition_event_preview import build_stock_preview, warm_stock_preview
from reaudition_stock_workspace import preview_quiet_event_source
from reaudition_preview import BANK_PREVIEW_CACHE_BYTES, SOURCE_PREVIEW_GAIN
from reaudition_waveform import audition_peaks


@dataclass(frozen=True)
class BankClip:
    pcm: tuple
    peaks: tuple
    mix: bool = False


def prepare_clip(builder, *args):
    pcm = builder(*args)
    return BankClip(pcm, tuple(audition_peaks(pcm)))


def render_bank_clip(session_job, name, normalize, request_id, cancelled):
    session = session_job.result()
    if cancelled.is_set():
        return None
    session.send("snapshot", event=name, normalize=normalize, level_db=-12, preview_id=request_id)
    deadline = time.monotonic() + 8
    samples = bytearray()
    scale = round(1 / SOURCE_PREVIEW_GAIN)
    while not cancelled.is_set() and time.monotonic() < deadline:
        try:
            row = session.messages.get(timeout=0.05)
        except Empty:
            continue
        if row.get("type") == "exited":
            raise ValueError("The bank preparation worker exited.")
        if row.get("preview_id") != request_id:
            continue
        if row["type"] == "error":
            raise ValueError(row["message"])
        if row["type"] == "snapshot_pcm":
            # Match the live bank baseline through the local PCM player's gain.
            pcm_chunk = array("h", b64decode(row["pcm"], validate=True))
            samples.extend(array("h", (max(-32768, min(32767, sample * scale)) for sample in pcm_chunk)).tobytes())
            if len(samples) > BANK_PREVIEW_CACHE_BYTES:
                session.send("stop")
                raise ValueError("The event exceeds the bank preview cache.")
            deadline = time.monotonic() + 8
        if row["type"] == "snapshot":
            pcm = row["channels"], row["sample_rate"], bytes(samples), False
            peaks = tuple(audition_peaks(pcm))
            if not any(low or high for low, high in peaks):
                raise ValueError("This event has no preview audio of its own.")
            return BankClip(pcm, peaks, mix=True)
    session.send("stop")
    if not cancelled.is_set():
        raise ValueError("Bank preparation timed out.")
    return None


@dataclass(frozen=True)
class EventWaveform:
    rate: int
    frames: int
    bin_frames: int
    points: tuple


def prepare_event_source_waveform(catalog, name, sdk, cached):
    """Fast source overview only for a single deterministic Play with unchanged timing."""
    from reaudition_native_events import inspect_stock_event
    from reaudition_stock_workspace import preview_stock_source

    imported = inspect_stock_event(catalog, name)
    if imported.unsupported or len(imported.events) != 1 or len(imported.sources) != 1:
        return None
    definition = imported.events.get(imported.root_event, {})
    actions = definition.get('actions', ())
    if any(row.get('action') not in ('play', 'event_settings') for row in actions):
        return None
    plays = [row for row in actions if row.get('action') == 'play']
    if len(plays) != 1:
        return None
    play = plays[0]
    if any(play.get(field, 0) for field in ('start_delay_ms', 'pitch_st', 'pitch_random_st')):
        return None
    groups = play.get('groups', ())
    if len(groups) != 1 or groups[0].get('plays', 1) != 1:
        return None
    layers = groups[0].get('layers', ())
    if len(layers) != 1 or layers[0].get('pitch_st', 0):
        return None
    selector = layers[0].get('selector', {})
    while selector.get('selection') in ('random', 'avoid_last', 'sequence', 'shuffle'):
        children = [child for child in selector.get('children', ()) if child.get('enabled', True)]
        if len(children) != 1:
            return None
        selector = children[0]
    if selector.get('selection') != 'source' or not selector.get('enabled', True):
        return None
    descriptor = next(iter(imported.sources.values()))
    key = catalog.bank, catalog.language, descriptor, False
    clip = cached.get(key)
    if clip is None:
        clip = prepare_clip(preview_stock_source, catalog, descriptor, sdk, False)
    if clip.pcm[3]:
        raise ValueError('The source decoder returned a truncated waveform.')
    return key, clip


def render_event_waveform(session_job, name, request_id, cancelled, progress):
    session = session_job.result()
    if cancelled.is_set():
        return None
    session.send('snapshot', event=name, normalize=False, level_db=-12, preview_id=request_id, waveform_only=True)
    deadline = time.monotonic() + 8
    result = None
    try:
        while not cancelled.is_set() and time.monotonic() < deadline:
            try:
                row = session.messages.get(timeout=0.05)
            except Empty:
                continue
            if row.get('type') == 'exited':
                raise ValueError('The waveform worker exited.')
            if row.get('preview_id') != request_id:
                continue
            kind = row.get('type')
            if kind == 'error':
                raise ValueError(row['message'])
            if kind == 'snapshot_progress':
                progress['seconds'] = row['rendered_frames'] / row['sample_rate']
                deadline = time.monotonic() + 8
            elif kind == 'snapshot_waveform':
                result = EventWaveform(
                    row['sample_rate'],
                    row['rendered_frames'],
                    row['bin_frames'],
                    tuple((index, tuple(pair)) for index, pair in row['waveform']),
                )
                deadline = time.monotonic() + 8
            elif kind == 'snapshot':
                if result is None:
                    raise ValueError('Native waveform preparation returned no envelope.')
                return result
        if not cancelled.is_set():
            raise ValueError('Native waveform preparation timed out.')
    finally:
        if cancelled.is_set() or result is None:
            session.send('stop')
    return None


def inspect_event_mix(session, name):
    session.send("probe", event=name)
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        try:
            row = session.messages.get(timeout=max(0, deadline - time.monotonic()))
        except Empty:
            break
        if row.get("type") == "probe" and row.get("event") == name:
            return bool(row["quiet"])
        if row.get("type") == "error":
            raise ValueError(row.get("message", "The event mix could not be inspected."))
        if row.get("type") == "exited":
            raise ValueError("The silent preview worker exited.")
    raise ValueError("The event mix check timed out.")


class StockPreloader:
    def __init__(self, source_executor):
        self.source_executor = source_executor
        self.executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="stock-mix-check")
        self.render_executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="stock-bank-render")
        self.session = self.cancelled = None
        self.key = self.catalog = None
        self.probe = self.source = None
        self.render_session = self.render_task = None
        self.render_id = 0
        self.normalize = True
        self.waveform_task = None
        self.waveform_cache = {}
        self.profiles = {}
        self.unavailable = set()
        self.unrenderable = set()

    def configure(self, key, catalog, normalize=True):
        if key == self.key and normalize == self.normalize:
            return
        self.clear()
        self.key, self.catalog = key, catalog
        self.normalize = normalize
        self.cancelled = Event()
        builder = partial(build_stock_preview, silent=True)
        if normalize:
            self.session = self.executor.submit(warm_stock_preview, builder, key[-1], catalog, self.cancelled)

    def poll(self, names, cache, remember):
        if self.probe and self.probe[1].done():
            name, job = self.probe
            self.probe = None
            try:
                self.profiles[name] = job.result()
            except (OSError, ValueError):
                self.profiles[name] = False
        if self.source and self.source[1].done():
            key, job = self.source
            self.source = None
            try:
                remember(key, job.result())
            except (OSError, ValueError, TimeoutError, TimeoutExpired):
                self.unavailable.add(key[1])
        rendering = self.poll_render(names, cache, remember)
        if not self.normalize:
            return rendering
        if not (names and self.session and self.session.done()) or self.session.exception() is not None:
            return rendering or bool(names and self.session and not self.session.done())
        if self.probe is None:
            name = next((name for name in names if name not in self.profiles), None)
            if name:
                worker = self.session.result()
                if worker.process.poll() is None:
                    self.probe = name, self.executor.submit(inspect_event_mix, worker, name)
        if self.source is None:
            name = next(
                (
                    name
                    for name in names
                    if self.profiles.get(name) and name not in self.unavailable and (self.key, name) not in cache
                ),
                None,
            )
            if name:
                self.start_source(name)
        return rendering or self.probe is not None or self.source is not None

    def poll_render(self, names, cache, remember, *, force=False):
        if self.waveform_task:
            return True
        first = names[0] if names else None
        if self.render_task:
            key, job, cancelled = self.render_task
            if not job.done():
                # The hovered row is first. Let it take over an older render once it is ready to prepare.
                if key[1] not in names or (key[1] != first and self.can_render(first, cache)):
                    cancelled.set()
                return True
            self.render_task = None
            if not cancelled.is_set():
                try:
                    clip = job.result()
                    if clip is not None:
                        remember(key, clip)
                except (OSError, ValueError):
                    self.unrenderable.add(key[1])
        for name in names:
            key = self.key, name, self.normalize
            if not self.can_render(name, cache, force=force):
                continue
            if self.render_session is None:
                builder = partial(build_stock_preview, silent=True)
                self.render_session = self.render_executor.submit(
                    warm_stock_preview, builder, self.key[-1], self.catalog, self.cancelled
                )
            self.render_id += 1
            cancelled = Event()
            job = self.render_executor.submit(
                render_bank_clip, self.render_session, name, self.normalize, self.render_id, cancelled
            )
            self.render_task = key, job, cancelled
            return True
        return False

    def prepare_waveform(self, name):
        if name in self.waveform_cache:
            return self.waveform_cache[name], None, None
        if self.waveform_task:
            previous, job, cancelled, progress = self.waveform_task
            if previous != name:
                cancelled.set()
            if not job.done():
                return None, None, progress
            self.waveform_task = None
            if not cancelled.is_set():
                try:
                    result = job.result()
                except (OSError, ValueError) as error:
                    return None, str(error), progress
                if result is not None:
                    self.waveform_cache[previous] = result
                    while len(self.waveform_cache) > 32:
                        self.waveform_cache.pop(next(iter(self.waveform_cache)))
                    if previous == name:
                        return result, None, progress
        if self.render_task:
            self.cancel_render()
            if not self.render_task[1].done():
                return None, None, None
            self.render_task = None
        if self.render_session is None:
            builder = partial(build_stock_preview, silent=True)
            self.render_session = self.render_executor.submit(
                warm_stock_preview, builder, self.key[-1], self.catalog, self.cancelled
            )
        self.render_id += 1
        cancelled, progress = Event(), {}
        job = self.render_executor.submit(
            render_event_waveform, self.render_session, name, self.render_id, cancelled, progress
        )
        self.waveform_task = name, job, cancelled, progress
        return None, None, progress

    def can_render(self, name, cache, *, force=False):
        return (
            name is not None
            and (self.key, name, self.normalize) not in cache
            and name not in self.unrenderable
            and (force or not self.normalize or self.profiles.get(name) is False or name in self.unavailable)
        )

    def cancel_render(self):
        if self.waveform_task and not self.waveform_task[1].done():
            self.waveform_task[2].set()
        if self.render_task and not self.render_task[1].done():
            self.render_task[2].set()

    def start_source(self, name):
        key = self.key, name
        if self.source and self.source[0] == key:
            return self.source[1]
        job = self.source_executor.submit(prepare_clip, preview_quiet_event_source, self.catalog, name, self.key[-1])
        if self.source is None:
            self.source = key, job
        return job

    def clear(self):
        if self.waveform_task:
            self.waveform_task[2].set()
            self.waveform_task = None
        self.waveform_cache.clear()
        if self.cancelled:
            self.cancelled.set()
        if self.session and not self.session.cancel():
            session = self.session

            def close_session():
                if session.exception() is None:
                    session.result().close()

            self.executor.submit(close_session)
        if self.probe:
            self.probe[1].cancel()
        if self.source:
            self.source[1].cancel()
        self.cancel_render()
        if self.render_session and not self.render_session.cancel():
            session = self.render_session
            self.render_executor.submit(self.close_session, session)
        self.render_task = self.render_session = None
        self.key = self.catalog = self.cancelled = self.session = self.probe = self.source = None
        self.profiles.clear()
        self.unavailable.clear()
        self.unrenderable.clear()

    @staticmethod
    def close_session(session):
        if not session.cancelled() and session.exception() is None:
            session.result().close()

    def close(self):
        self.clear()
        self.executor.shutdown(wait=False, cancel_futures=False)
        self.render_executor.shutdown(wait=False, cancel_futures=False)
