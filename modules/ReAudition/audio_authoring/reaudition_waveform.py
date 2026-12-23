"""Source waveform, non-destructive fades, and loop audition."""

from array import array
import math
from pathlib import Path
import subprocess
import time
import tkinter as tk
from tkinter import ttk
import wave

import audio_profiles
from miles_v40_pack import pcm_info
from reaudition_preview import preview_source
from reaudition_stock_monitor import live_peak_frames
from reaudition_tooltips import tip
from reaudition_actions import mouse_behavior, scrub_mode

FADE_FIELDS = (
    ("fade_in_ms", "Fade in (ms)"),
    ("fade_out_ms", "Fade out (ms)"),
    ("loop_crossfade_ms", "Loop crossfade (ms)"),
)
BANK_PEAK_BINS = 8192
SOURCE_PEAK_BINS = 262144


def bank_peak_frames(frames):
    return max(1, (frames + BANK_PEAK_BINS - 1) // BANK_PEAK_BINS)


def audition_peaks(result):
    channels, _, samples, _ = result
    pcm = memoryview(samples).cast("h")
    step = bank_peak_frames(len(pcm) // channels) * channels
    peaks = []
    for start in range(0, len(pcm), step):
        block = pcm[start : start + step]
        peaks.append((min(block), max(block)))
    return peaks


class BankWaveform:
    """Timeline for the audio currently auditioned in the Bank Browser."""

    def __init__(self, parent, colors, seek, executor):
        self.window = ttk.Frame(parent)
        self.colors, self.seek, self.executor = colors, seek, executor
        self._views = []
        self.loop_enabled = tk.BooleanVar(value=False)
        self.reverse_enabled = tk.BooleanVar(value=False)
        self.selection = None
        self.selection_anchor = None
        self.app = getattr(seek, '__self__', None)
        self.title = tk.StringVar(value="Waveform")
        self.clock = tk.StringVar()
        header = ttk.Frame(self.window)
        header.pack(fill=tk.X, pady=(0, 3))
        ttk.Label(header, textvariable=self.clock, style="Meta.TLabel").pack(side=tk.RIGHT)
        ttk.Label(header, textvariable=self.title).pack(side=tk.LEFT)
        self.canvas = tk.Canvas(
            self.window,
            height=126,
            background=colors["input"],
            highlightthickness=1,
            highlightbackground=colors["line"],
        )
        self.canvas.pack(fill=tk.BOTH, expand=True)
        tip(self.canvas, "Waveform", "Click or drag to seek. The playhead follows the shared playback transport.")
        self.canvas.bind("<Configure>", lambda _: self.draw())
        self.window.bind('<Map>', lambda _: self.draw(), add='+')
        self.canvas.bind("<Button-1>", self.press)
        self.canvas.bind("<B1-Motion>", self.drag)
        self.canvas.bind("<ButtonRelease-1>", self.release)
        self.job = self.poll_tick = self.scrub_tick = self.animation_tick = None
        self.pcm = None
        self.navigation(self.window)
        self.clear()

    def navigation(self, parent):
        model = self._model if isinstance(self, WaveformMirror) else self
        bar = ttk.Frame(parent)
        bar.pack(fill=tk.X, before=self.canvas)
        for label, variable in (("Loop selection", model.loop_enabled), ("Reverse", model.reverse_enabled)):
            button = ttk.Checkbutton(bar, text=label, variable=variable, command=model.options_changed)
            button.pack(side=tk.LEFT, padx=(0, 5))
            tip(
                button,
                "Preview options",
                "Drag across the waveform to select a loop. Reverse plays PCM frames backwards. Requires a fully decoded source waveform; native mixed-event envelopes do not contain PCM.",
            )
        tip(ttk.Button(bar, text="Clear range", command=model.clear_selection), "Clear loop range").pack(
            side=tk.LEFT, padx=(0, 5)
        )
        self.navigation_buttons = []
        for label, action in (
            ("−", lambda: model.scale_zoom(0.5)),
            ("+", lambda: model.scale_zoom(2)),
            ("Fit", model.fit_waveform),
        ):
            button = ttk.Button(bar, text=label, width=4, command=action)
            button.pack(side=tk.LEFT)
            self.navigation_buttons.append(button)
        self.scrollbar = ttk.Scrollbar(bar, orient=tk.HORIZONTAL, command=model.scroll_view)
        self.scrollbar.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=(6, 0))
        self.canvas.bind('<MouseWheel>', self.wheel)
        self.canvas.bind('<Shift-MouseWheel>', self.wheel)
        self.canvas.bind('<Control-MouseWheel>', self.wheel)
        tip(self.canvas, "Waveform", "Drag: seek. Wheel: scroll. Ctrl+wheel: zoom.")

    def visible_span(self):
        return self.duration / self.zoom if self.duration else 0

    def update_scrollbar(self):
        for button in self.navigation_buttons:
            button.state(['!disabled' if self.full_waveform and self.duration else 'disabled'])
        if self.duration:
            self.scrollbar.set(
                self.view_start / self.duration, min(1, (self.view_start + self.visible_span()) / self.duration)
            )
        else:
            self.scrollbar.set(0, 1)

    def scroll_view(self, mode, amount, units=None):
        if mode == 'moveto':
            start = float(amount) * self.duration
        else:
            start = self.view_start + int(amount) * self.visible_span() * (0.85 if units == 'pages' else 0.1)
        self.view_start = max(0, min(max(0, self.duration - self.visible_span()), start))
        self.draw()

    def scale_zoom(self, factor, fraction=0.5):
        anchor = self.view_start + self.visible_span() * fraction
        self.zoom = max(1, min(4096, self.zoom * factor))
        self.view_start = max(
            0, min(max(0, self.duration - self.visible_span()), anchor - self.visible_span() * fraction)
        )
        self.draw()

    def fit_waveform(self):
        self.zoom, self.view_start = 1.0, 0.0
        self.draw()

    def wheel(self, event):
        model = self._model if isinstance(self, WaveformMirror) else self
        direction = 1 if event.delta > 0 else -1
        if event.state & 4:
            left, right, _ = self.axis()
            model.scale_zoom(2 ** (direction * 0.5), max(0, min(1, (event.x - left) / (right - left))))
        else:
            if model.zoom == 1 and model.duration > 0:
                model.scale_zoom(max(2, model.duration / 30), 0)
            model.scroll_view('scroll', -direction, 'units')
        return 'break'

    def clear(self, title="Waveform"):
        self.generation = getattr(self, 'generation', 0) + 1
        if self.job is not None:
            self.job.cancel()
        if self.poll_tick is not None:
            self.window.after_cancel(self.poll_tick)
        if self.scrub_tick is not None:
            self.window.after_cancel(self.scrub_tick)
        self.job = self.poll_tick = self.scrub_tick = None
        self.stop_animation()
        self.name = None
        self.pcm = None
        self.view_start, self.zoom = 0.0, 1.0
        self.full_waveform = False
        self.selection = None
        self.selection_anchor = None
        self.loop_enabled.set(False)
        self.preparing = False
        self.mix = False
        self.rate = self.first = self.rendered = 0
        self.bin_frames = 1
        self.duration = self.position = 0.0
        self.queued_offset = 0.0
        self.points = {}
        self.dragging = False
        self.title.set(title)
        self.draw()

    def show_pcm(self, name, result, peaks=None, *, mix=False):
        self.clear(f"Waveform — {name}")
        self.name = name
        self.pcm = result
        self.mix = mix
        channels, self.rate, samples, _ = result
        self.rendered = len(samples) // (channels * 2)
        self.bin_frames = bank_peak_frames(self.rendered)
        self.duration = self.rendered / self.rate
        self.full_waveform = True
        self.zoom = max(1, self.duration / 30)
        if peaks is None:
            self.job = self.executor.submit(audition_peaks, result)
            self.poll_tick = self.window.after(20, self.poll)
        else:
            self.points = dict(enumerate(peaks))
        self.draw()

    def show_levels(self, name, levels, duration, rate):
        """Reuse the source editor's peaks without decoding or copying PCM again."""
        if not levels or not rate:
            return
        self.clear(f"Waveform — {name}")
        self.name, self.rate, self.duration = name, rate, duration
        self.rendered = round(duration * rate)
        self.full_waveform = True
        self.zoom = max(1, self.duration / 30)
        self.bin_frames, bands = next(
            (level for level in levels if len(level[1][0]) // 2 <= BANK_PEAK_BINS), levels[-1]
        )
        self.points = {
            i: (min(band[2 * i] for band in bands), max(band[2 * i + 1] for band in bands))
            for i in range(len(bands[0]) // 2)
        }
        self.draw()

    def show_envelope(self, name, result):
        self.clear(f'Waveform — {name}')
        self.name, self.rate, self.rendered = name, result.rate, result.frames
        self.duration = result.frames / result.rate
        self.bin_frames, self.points = result.bin_frames, dict(result.points)
        self.full_waveform, self.mix = True, True
        self.zoom = max(1, self.duration / 30)
        self.draw()

    def poll(self):
        self.poll_tick = None
        if not self.job.done():
            self.poll_tick = self.window.after(20, self.poll)
            return
        self.points = dict(enumerate(self.job.result()))
        self.job = None
        self.draw()

    def update_mix(self, message):
        if self.full_waveform or self.preparing:
            return
        rate = message.get("sample_rate", 0)
        if not rate:
            return
        self.mix = True
        before = self.rate, self.first, self.rendered, self.duration
        self.rate = rate
        self.first = message.get("buffered_from", 0)
        self.rendered = message["rendered_frames"]
        end = self.rendered / rate
        estimate = message.get("duration_seconds") or 0
        span = max(5, math.ceil((end - self.first / rate) / 5) * 5)
        if message.get("complete"):
            self.duration = end
        elif estimate >= end and estimate:
            self.duration = estimate
        else:
            self.duration = self.first / rate + span
        points = message.get("waveform", ())
        live_frames = live_peak_frames(rate)
        bin_frames = max(self.bin_frames, live_frames)
        while self.rendered > bin_frames * BANK_PEAK_BINS:
            bin_frames *= 2
        if bin_frames != self.bin_frames:
            previous, self.points = self.points, {}
            for index, pair in previous.items():
                self.merge_peak(index * self.bin_frames // bin_frames, pair)
            self.bin_frames = bin_frames
        for index, pair in points:
            self.merge_peak(index * live_frames // self.bin_frames, pair)
        if points or before != (self.rate, self.first, self.rendered, self.duration):
            self.draw()

    def merge_peak(self, index, pair):
        low, high = self.points.get(index, pair)
        self.points[index] = min(low, pair[0]), max(high, pair[1])

    def axis(self):
        return 12, max(13, self.canvas.winfo_width() - 12), self.view_start

    def draw(self):
        self.update_scrollbar()
        for view in tuple(self._views):
            view.draw()
        if not self.canvas.winfo_ismapped():
            return
        canvas, colors = self.canvas, self.colors
        canvas.delete("!playhead")
        left, right, start = self.axis()
        span = self.visible_span()
        top, bottom = 23, max(24, canvas.winfo_height() - 9)
        if span <= 0 or not self.rendered:
            canvas.delete("playhead")
            canvas.create_text(
                (left + right) / 2,
                (top + bottom) / 2,
                fill=colors["muted"],
                text="Preparing the complete waveform…" if self.preparing else "Select a sound source or event.",
            )
            self.clock.set("")
            return
        self.update_scrollbar()
        rendered_x = max(left, left + (self.rendered / self.rate - start) / span * (right - left))
        if rendered_x < right:
            canvas.create_rectangle(rendered_x, top, right, bottom, fill=colors["background"], outline="")
        divisions = max(1, (right - left) // 105)
        for index in range(divisions + 1):
            fraction = index / divisions
            x = left + fraction * (right - left)
            canvas.create_line(x, top, x, bottom, fill=colors["panel"])
            canvas.create_text(
                x,
                12,
                text=f"{start+span*fraction:.2f} s",
                fill=colors["subtle"],
                anchor="e" if index == divisions else "w",
            )
        center = (top + bottom) / 2
        canvas.create_line(left, center, right, center, fill=colors["line"])
        bin_span = self.bin_frames / self.rate
        scale = (
            (bottom - top) * 0.47 / max(1, max((max(abs(lo), abs(hi)) for lo, hi in self.points.values()), default=0))
        )
        upper, lower = [], []
        for x in range(left, min(right, math.ceil(rendered_x))):
            a = (start + (x - left) * span / (right - left)) / bin_span
            b = (start + (x + 1 - left) * span / (right - left)) / bin_span
            peaks = [self.points[i] for i in range(int(a), math.ceil(b)) if i in self.points]
            if peaks:
                hi = max(peak for _, peak in peaks)
                lo = min(peak for peak, _ in peaks)
                upper.append((x, center - hi * scale))
                lower.append((x, center - lo * scale + 1))
        if upper:
            canvas.create_polygon(*upper, *reversed(lower), fill=colors["subtle"], outline="")
        if self.selection:
            a, b = self.selection
            x0 = max(left, left + (a - start) / span * (right - left))
            x1 = min(right, left + (b - start) / span * (right - left))
            if x1 > x0:
                canvas.create_rectangle(
                    x0, top, x1, bottom, fill=colors['accent'], stipple='gray25', outline=colors['accent']
                )
                canvas.create_text((x0 + x1) / 2, top + 9, text=f'{a:.2f}–{b:.2f} s', fill=colors['accent'])
        self.draw_cursor()
        canvas.tag_raise("playhead")

    def draw_cursor(self):
        for view in tuple(self._views):
            view.draw_cursor()
        if not self.canvas.winfo_ismapped():
            return
        left, right, start = self.axis()
        if not self.rendered or self.duration <= start:
            return
        if not start <= self.position <= start + self.visible_span():
            self.canvas.delete("playhead")
            self.clock.set(f"{self.position:.2f} / {self.duration:.2f} s")
            return
        x = left + (right - left) * (self.position - start) / self.visible_span()
        bottom = max(24, self.canvas.winfo_height() - 9)
        cursor = self.canvas.find_withtag("playhead")
        if cursor:
            self.canvas.coords(cursor[0], x, 20, x, bottom)
        else:
            self.canvas.create_line(x, 20, x, bottom, fill=self.colors["accent"], width=2, tags="playhead")
        self.clock.set(f"{self.position:.2f} / {self.duration:.2f} s")

    def update_cursor(self, seconds):
        if not self.dragging:
            self.position = seconds
            self.draw_cursor()

    def stop_animation(self):
        if self.animation_tick is not None:
            self.window.after_cancel(self.animation_tick)
        self.animation_tick = self.animation = None

    def follow(self, seconds, *, playing=True, reset=False):
        if not playing or reset or self.dragging:
            self.stop_animation()
            self.update_cursor(seconds)
        if not playing or self.dragging:
            return
        now = time.monotonic()
        if self.animation is not None:
            last_sample, _, _ = self.animation
            if seconds <= last_sample:
                return
            # Re-anchor gradually against the device clock's coarse position updates.
            phase = self.position + max(-0.012, min(0.012, (seconds - self.position) * 0.35))
        else:
            phase = seconds
        self.animation = seconds, phase, now
        if self.animation_tick is None:
            self.animate()

    def animate(self):
        self.animation_tick = None
        if self.animation is None or self.dragging:
            return
        observed, phase, now = self.animation
        elapsed = time.monotonic() - now
        limit = min(observed + 0.12, self.duration) if self.rate else observed
        self.update_cursor(max(self.position, min(limit, phase + elapsed)))
        self.animation_tick = self.window.after(16, self.animate)

    def place_cursor(self, x):
        self.position = self.position_at(x)
        self.draw_cursor()

    def position_at(self, x):
        left, right, start = self.axis()
        fraction = max(0, min(1, (x - left) / (right - left)))
        return min(max(0, self.duration - 1 / self.rate), start + fraction * self.visible_span()) if self.rate else 0

    def scrub(self, seconds, phase):
        if not self.rendered or (phase != "press" and not self.dragging):
            return
        if phase == "press":
            self.stop_animation()
            self.dragging = True
            self.last_seek = None
        self.position = seconds
        self.draw_cursor()
        if phase == "drag":
            if self.scrub_tick is None:
                self.scrub_tick = self.window.after(75, self.commit)
        else:
            if phase == "release":
                self.dragging = False
            self.commit()

    def options_changed(self):
        if self.app is not None:
            self.app.waveform_options_changed()
        self.draw()

    def clear_selection(self):
        self.selection = None
        self.loop_enabled.set(False)
        self.options_changed()

    def range_gesture(self, seconds, phase, event):
        if not self.full_waveform or not self.rate:
            return
        if phase == 'press':  # mouse modifier table, context "waveform.selection" (Alt scrubs by default)
            self.gesture = 'scrub' if scrub_mode() else mouse_behavior('waveform.selection', event.state)
        gesture = getattr(self, 'gesture', 'select_range')
        if gesture == 'scrub':
            self.scrub(seconds, phase)
            return
        if gesture != 'select_range':
            return
        if phase == 'press':
            self.selection_anchor = seconds
            self.selection_press_x = event.x
        elif self.selection_anchor is not None:
            if abs(event.x - self.selection_press_x) >= 3:
                self.selection = tuple(sorted((self.selection_anchor, seconds)))
                self.draw()
            if phase == 'release':
                if abs(event.x - self.selection_press_x) < 3:
                    self.scrub(seconds, 'press')
                    self.scrub(seconds, 'release')
                elif self.selection and self.selection[1] - self.selection[0] >= 1 / self.rate:
                    self.loop_enabled.set(True)
                    self.options_changed()
                self.selection_anchor = None

    def press(self, event):
        self.range_gesture(self.position_at(event.x), 'press', event)

    def drag(self, event):
        self.range_gesture(self.position_at(event.x), 'drag', event)

    def release(self, event):
        self.range_gesture(self.position_at(event.x), 'release', event)

    def commit(self):
        if self.scrub_tick is not None:
            self.window.after_cancel(self.scrub_tick)
            self.scrub_tick = None
        if self.rendered and self.last_seek != self.position:
            self.last_seek = self.position
            self.seek(self.position)


class WaveformMirror(BankWaveform):
    """A second canvas over the same waveform and device-backed transport state."""

    def __init__(self, parent, model, app):
        self._model, self._views = model, []
        self.window = ttk.Frame(parent, padding=8)
        self.colors, self.title, self.clock = model.colors, model.title, model.clock
        header = ttk.Frame(self.window)
        header.pack(fill=tk.X, pady=(0, 5))
        ttk.Label(header, textvariable=self.title).pack(side=tk.LEFT)
        ttk.Label(header, textvariable=self.clock, style="Meta.TLabel").pack(side=tk.RIGHT)
        toolbar = ttk.Frame(self.window)
        toolbar.pack(fill=tk.X, pady=(0, 6))
        tip(ttk.Button(toolbar, text="Play / Pause", command=app.toggle_preview), "Shared playback transport").pack(
            side=tk.LEFT
        )
        ttk.Button(toolbar, text="Stop", command=app.stop_active_preview).pack(side=tk.LEFT, padx=5)
        self.canvas = tk.Canvas(
            self.window,
            height=180,
            background=self.colors['input'],
            highlightthickness=1,
            highlightbackground=self.colors['line'],
        )
        self.canvas.pack(fill=tk.BOTH, expand=True)
        tip(
            self.canvas,
            "Waveform",
            "Click to seek. Drag to select a loop range. Alt+drag scrubs. All waveform views share the selection and Reverse setting.",
        )
        self.canvas.bind('<Configure>', lambda _: self.draw())
        self.window.bind('<Map>', lambda _: self.draw(), add='+')
        self.canvas.bind('<Button-1>', self.press)
        self.canvas.bind('<B1-Motion>', self.drag)
        self.canvas.bind('<ButtonRelease-1>', self.release)
        self.navigation(self.window)
        self.window.bind('<Destroy>', self.detach, add='+')
        model._views.append(self)
        self.draw()

    def __getattr__(self, name):
        return getattr(self._model, name)

    def detach(self, event):
        if event.widget is self.window and self in self._model._views:
            self._model._views.remove(self)

    def press(self, event):
        self._model.range_gesture(self.position_at(event.x), 'press', event)

    def drag(self, event):
        self._model.range_gesture(self.position_at(event.x), 'drag', event)

    def release(self, event):
        self._model.range_gesture(self.position_at(event.x), 'release', event)


def waveform_peaks(path, ship):
    def peak_levels(blocks, channels, bin_frames):
        bands = [array("h") for _ in range(channels)]
        step = channels * bin_frames
        for raw in blocks:
            if len(raw) % (channels * 2):
                raise ValueError("The WAV contains an incomplete audio frame.")
            samples = memoryview(raw).cast("h")
            for offset in range(0, len(samples), step):
                block = samples[offset : offset + step]
                for channel, band in enumerate(bands):
                    values = block[channel::channels]
                    band.extend((min(values), max(values)))
        levels = [(bin_frames, bands)]
        while len(bands[0]) > 2:
            reduced = []
            for band in bands:
                merged = array("h")
                for offset in range(0, len(band) - 3, 4):
                    merged.extend((min(band[offset], band[offset + 2]), max(band[offset + 1], band[offset + 3])))
                if len(band) % 4:
                    merged.extend(band[-2:])
                reduced.append(merged)
            bands = reduced
            bin_frames *= 2
            levels.append((bin_frames, bands))
        return levels

    if path.suffix.casefold() == ".wav":
        with wave.open(str(path), "rb") as wav:
            frames, rate, channels = wav.getnframes(), wav.getframerate(), wav.getnchannels()
            if not frames or channels not in (1, 2) or wav.getsampwidth() != 2:
                raise ValueError("The waveform requires mono or stereo 16-bit PCM.")
            bin_frames = max(1, math.ceil(frames / SOURCE_PEAK_BINS))
            block = max(1, 65536 // bin_frames) * bin_frames
            levels = peak_levels(iter(lambda: wav.readframes(block), b""), channels, bin_frames)
            if wav.tell() != frames:
                raise ValueError("The WAV contains missing audio frames.")
        return levels, frames / rate, rate, False

    channels, rate, samples, limited = preview_source(path, ship)
    frames = len(samples) // (2 * channels)
    bin_frames = max(1, math.ceil(frames / SOURCE_PEAK_BINS))
    levels = peak_levels((samples,), channels, bin_frames)
    return levels, frames / rate, rate, limited


class SourceWaveform:
    def __init__(self, app, parent, colors):
        self.app, self.colors = app, colors
        self.window = ttk.Frame(parent, padding=(9, 5))
        self.name = None
        self.path = None
        self.use_position = False
        self.duration = self.cursor = self.view_start = self.preview_trim = 0.0
        self.zoom = 1
        self.levels = []
        self.drag_field = None
        self.drag_loop_marker = None
        self.loop_regions = {}
        self.loop_markers = [0.0, 0.0]
        self.loop_enabled = tk.BooleanVar()
        self.rate = 0
        self.job = None
        self.summary = tk.StringVar(value="Waveform")
        self.time_label = tk.StringVar()
        header = ttk.Frame(self.window)
        header.pack(fill=tk.X, pady=(0, 3))
        ttk.Label(header, textvariable=self.time_label).pack(side=tk.RIGHT, padx=(4, 0))
        ttk.Label(header, textvariable=self.summary, style="Section.TLabel").pack(side=tk.LEFT, fill=tk.X, expand=True)
        navigation = ttk.Frame(self.window)
        navigation.pack(fill=tk.X, pady=(0, 3))
        play = ttk.Button(navigation, text="▶", command=self.toggle_play, width=0)
        tip(play, "Play or pause waveform preview").pack(side=tk.LEFT, padx=(0, 4))
        self.fades_visible = tk.BooleanVar()
        toggle = ttk.Checkbutton(navigation, text="Fades", variable=self.fades_visible, command=self.toggle_fades)
        tip(toggle, "Fade controls", "Show clip fade and loop crossfade settings.").pack(side=tk.RIGHT)
        self.loop_button = ttk.Checkbutton(
            navigation, text="Loop", variable=self.loop_enabled, command=self.toggle_loop, state=tk.DISABLED
        )
        tip(self.loop_button, "Loop Region", "Drag In and Out below the waveform. Press Space to audition the range.")
        self.loop_button.pack(side=tk.LEFT)
        for label, fn, help_text in (
            ("−", lambda: self.scale_zoom(0.5), "Zoom out"),
            ("+", lambda: self.scale_zoom(2), "Zoom in"),
            ("Fit", lambda: self.scale_zoom(1 / self.zoom), "Show the entire waveform"),
        ):
            tip(ttk.Button(navigation, text=label, command=fn, width=0), help_text).pack(side=tk.LEFT, padx=(4, 0))
        sheet = self.sheet = ttk.Frame(self.window)
        sheet.pack(fill=tk.BOTH, expand=True)
        self.canvas = tk.Canvas(
            sheet, background=colors["input"], highlightthickness=1, height=65, highlightbackground=colors["line"]
        )
        self.canvas.pack(fill=tk.BOTH, expand=True)
        self.scroll = ttk.Scrollbar(sheet, orient=tk.HORIZONTAL, command=self.scroll_view)
        self.scroll.pack(fill=tk.X)
        self.canvas.bind("<Configure>", lambda _: self.draw())
        self.canvas.bind("<Button-1>", self.press)
        self.canvas.bind("<B1-Motion>", self.drag)
        self.canvas.bind("<ButtonRelease-1>", self.release)
        self.canvas.bind("<Control-MouseWheel>", lambda event: self.scale_zoom(2 if event.delta > 0 else 0.5))
        bar = self.fade_bar = ttk.Frame(self.window)
        self.fades = {}
        self.fade_entries = []
        for column, (key, label) in enumerate(FADE_FIELDS):
            ttk.Label(bar, text=label.split(" (")[0]).grid(row=0, column=column, sticky=tk.W, padx=(0, 6))
            value = self.fades[key] = tk.StringVar(value="0")
            value.trace_add("write", lambda *_: self.draw())
            entry = ttk.Entry(bar, textvariable=value, width=6)
            entry.grid(row=1, column=column, sticky=tk.W, padx=(0, 6))
            entry.bind("<Return>", lambda _: self.apply())
            self.fade_entries.append(tip(entry, label, "Applied to the exported PCM copy."))
        self.apply_button = ttk.Button(bar, text="Apply", command=self.apply, width=0)
        self.apply_button.grid(row=1, column=len(FADE_FIELDS), sticky=tk.W)
        self.set_editable(False)

    def toggle_play(self):
        if self.levels:
            if self.app.preview_name == self.name:
                self.app.toggle_preview()
            else:
                self.play()

    def toggle_fades(self):
        if self.fades_visible.get():
            self.fade_bar.pack(fill=tk.X, pady=(0, 4), before=self.sheet)
        else:
            self.fade_bar.pack_forget()

    def show(self, name):
        path = Path(self.app.sources[name]) if name is not None else None
        if self.name == name and self.path == path:
            return
        if self.app.preview_loop_region:
            self.app.stop_preview()
        self.name = name
        self.path = path
        self.use_position = False
        self.levels = []
        self.cursor = self.duration = self.view_start = self.preview_trim = 0.0
        self.drag_field = None
        self.drag_loop_marker = None
        self.loop_enabled.set(False)
        self.loop_button.state(["disabled"])
        self.zoom = 1
        self.summary.set(f"Loading {name}" if name else "Waveform")
        self.time_label.set("")
        self.set_editable(False)
        settings = self.app.source_processing.get(name, {})
        for key, value in self.fades.items():
            value.set(str(settings.get(key, 0)))
        if self.job is not None:
            self.job.cancel()
            self.job = None
        self.draw()
        if path is None:
            return
        self.job = self.app.waveform_executor.submit(waveform_peaks, self.path, Path(self.app.ship.get()))
        self.window.after(30, self.poll, self.job)

    def poll(self, job):
        if self.job is not job:
            return
        if not job.done():
            self.window.after(30, self.poll, job)
            return
        self.job = None
        try:
            self.levels, self.duration, rate, limited = job.result()
        except (OSError, ValueError, wave.Error, subprocess.TimeoutExpired) as error:
            self.summary.set(self.name)
            self.app.status.set(str(error))
            return
        format_label = "Stereo" if len(self.levels[0][1]) == 2 else "Mono"
        suffix = "  |  Bink preview excerpt" if limited else ""
        self.summary.set(f"{self.name}  |  {format_label}  |  {rate / 1000:g} kHz{suffix}")
        self.rate = rate
        shared = getattr(self.app, 'preview_waveform', None)
        if (
            shared is not None
            and not self.app.preview_stock_key
            and not self.app.preview_stock_source
            and self.app.native_preview is None
        ):
            shared.show_levels(self.name, self.levels, self.duration, rate)
        self.loop_markers = list(self.loop_regions.get(self.path, (0.0, self.duration)))
        self.clamp_loop_region()
        self.loop_button.state(["!disabled"])
        fmt = audio_profiles.bank_format()
        editable = (
            self.path.suffix.casefold() == ".wav"
            and len(self.levels[0][1]) == fmt["authoring_channels"]
            and rate == fmt["mix_rate"]
        )
        editable = (
            editable
            and fmt["authoring_min_frames"] <= round(self.duration * rate) <= fmt["authoring_max_seconds"] * rate
        )
        self.set_editable(editable)
        self.update_cursor(0)
        self.draw()

    def set_editable(self, enabled):
        for widget in (*self.fade_entries, self.apply_button):
            widget.state(["!disabled" if enabled else "disabled"])

    def apply(self):
        if self.apply_button.instate(("disabled",)):
            return
        try:
            settings = dict(self.app.source_processing.get(self.name, {}))
            for key, value in self.fades.items():
                settings.pop(key, None)
                if length := float(value.get() or "0"):
                    settings[key] = length
            pcm_info(self.path, settings)
        except (OSError, ValueError, wave.Error) as error:
            self.app.status.set(str(error))
            return
        if settings:
            self.app.source_processing[self.name] = settings
        else:
            self.app.source_processing.pop(self.name, None)
        self.app.property_inspector.refresh()
        self.app.status.set(f"Fades applied to {self.name}.")

    def fade_seconds(self, key):
        try:
            return max(0, min(self.duration, float(self.fades[key].get()) / 1000))
        except ValueError:
            return 0

    def time_axis(self):
        left, right = 42, max(43, self.canvas.winfo_width() - 13)
        span = self.duration / self.zoom
        return left, right, span

    def clamp_loop_region(self):
        frame = 1 / self.rate
        start = min(self.duration - frame, max(self.loop_floor(), self.loop_markers[0]))
        end = min(self.duration, max(start + frame, self.loop_markers[1]))
        self.loop_markers[:] = start, end

    def loop_floor(self):
        if self.app.preview_name == self.name and self.app.preview_loop_region:
            return self.preview_trim
        return self.app.source_processing.get(self.name, {}).get("loop_crossfade_ms", 0) / 1000

    def toggle_loop(self):
        if self.loop_enabled.get():
            self.clamp_loop_region()
        self.draw()
        if self.app.preview_name == self.name:
            output = self.app.preview_output
            if output and output.paused:
                self.app.stop_preview()
            else:
                self.play()

    def loop_region(self):
        start, end = self.loop_markers
        return start - self.preview_trim, end - self.preview_trim

    def scale_zoom(self, factor):
        self.zoom = max(1, min(64, self.zoom * factor))
        self.move_view(self.cursor - self.duration / self.zoom / 2)

    def move_view(self, start):
        self.view_start = max(0, min(start, self.duration - self.duration / self.zoom))
        self.draw()

    def scroll_view(self, action, amount, units=None):
        span = self.duration / self.zoom
        if action == "moveto":
            self.move_view(float(amount) * self.duration)
        else:
            self.move_view(self.view_start + int(amount) * span * (0.85 if units == "pages" else 0.1))

    def draw(self):
        canvas, colors = self.canvas, self.colors
        canvas.delete("all")
        if not self.levels:
            if self.name is None:
                canvas.create_text(
                    canvas.winfo_width() / 2,
                    canvas.winfo_height() / 2,
                    text="Select a sound to view its waveform.",
                    fill=colors["subtle"],
                    width=max(25, canvas.winfo_width() - 12),
                )
            return
        left, right, span = self.time_axis()
        end = self.view_start + span
        start = self.view_start
        top, bottom = 24, max(25, canvas.winfo_height() - 23)

        def x_at(time):
            return left + (time - start) * (right - left) / span

        def within_x(time):
            return left <= x_at(time) <= right

        grid_steps = max(2, (right - left) // 110)
        digits = max(2, min(6, math.ceil(-math.log10(span / grid_steps)) + 1))
        for i in range(grid_steps + 1):
            seconds = start + i * span / grid_steps
            x = x_at(seconds)
            canvas.create_line(x, top, x, bottom, fill=colors["panel"])
            canvas.create_text(
                x,
                12,
                text=f"{seconds:.{digits}f} s",
                fill=colors["subtle"],
                anchor="e" if i and x >= right - 5 else "w",
            )
        fade_in, fade_out, overlap = (self.fade_seconds(key) for key, _ in FADE_FIELDS)
        if overlap and start < overlap:
            canvas.create_rectangle(left, top, min(right, x_at(overlap)), bottom, fill=colors["panel"], outline="")
        if overlap and end > self.duration - overlap:
            canvas.create_rectangle(
                max(left, x_at(self.duration - overlap)), top, right, bottom, fill=colors["panel"], outline=""
            )
        frames_per_column = span * self.rate / (right - left)
        bin_frames, bands = self.levels[0]
        for size, level in self.levels[1:]:
            if size > frames_per_column:
                break
            bin_frames, bands = size, level
        channel_height = (bottom - top) / len(bands)
        bins_per_column = frames_per_column / bin_frames
        first_bin = start * self.rate / bin_frames
        scale = channel_height * 0.46 / 32768
        for index, band in enumerate(bands):
            center = top + (index + 0.5) * channel_height
            canvas.create_line(left, center, right, center, fill=colors["line"])
            canvas.create_text(
                left - 12, center, text=("L", "R")[index] if len(bands) == 2 else "M", fill=colors["muted"]
            )
            upper, lower = [], []
            for column in range(right - left):
                position = first_bin + column * bins_per_column
                index = int(position)
                a = 2 * index
                if a >= len(band):
                    break
                if bin_frames == 1 and bins_per_column < 1:
                    # Connect actual samples when the view is wider than the visible frame count.
                    next_sample = min(a + 2, len(band) - 2)
                    lo = hi = band[a] + (band[next_sample] - band[a]) * (position - index)
                else:
                    b = min(len(band), 2 * math.ceil(position + bins_per_column))
                    lo = min(band[a:b:2])
                    hi = max(band[a + 1 : b : 2])
                upper.append((left + column, center - hi * scale))
                lower.append((left + column, center - lo * scale + 1))
            if upper:
                canvas.create_polygon(*upper, *reversed(lower), fill=colors["subtle"], outline="")
        floor = top + (bottom - top) * 0.34
        for t1, t2, falling in ((overlap, overlap + fade_in, False), (self.duration - fade_out, self.duration, True)):
            start_line, end_line = max(t1, start), min(t2, end)
            if t2 > t1 and start_line < end_line:

                def y_at(time):
                    fraction = (time - t1) / (t2 - t1)
                    return top + (floor - top) * (fraction if falling else 1 - fraction)

                canvas.create_line(
                    x_at(start_line), y_at(start_line), x_at(end_line), y_at(end_line), fill=colors["accent"], width=2
                )
        if not self.apply_button.instate(("disabled",)):
            for time in (overlap + fade_in, self.duration - fade_out):
                if within_x(time):
                    x = x_at(time)
                    canvas.create_rectangle(x - 4, top - 4, x + 4, top + 4, fill=colors["accent"], outline="")
        self.scroll.set(start / self.duration, end / self.duration)
        self.draw_loop_markers()
        self.draw_cursor()

    def draw_loop_markers(self):
        canvas = self.canvas
        canvas.delete("loop-markers")
        if not self.levels:
            return
        start, end = self.loop_markers
        left, right, span = self.time_axis()
        x1 = left + (start - self.view_start) * (right - left) / span
        x2 = left + (end - self.view_start) * (right - left) / span
        bottom = canvas.winfo_height() - 23
        color = self.colors["accent_hover"] if self.loop_enabled.get() else self.colors["muted"]
        if x1 <= right and x2 >= left:
            canvas.create_line(max(left, x1), bottom, min(right, x2), bottom, fill=color, width=3, tags="loop-markers")
        for x, label, direction in ((x1, "In", 1), (x2, "Out", -1)):
            if left <= x <= right:
                canvas.create_line(x, 32, x, bottom, fill=color, dash=(3, 5), tags="loop-markers")
                canvas.create_polygon(
                    x, bottom - 4, x + direction * 9, bottom, x, bottom + 4, fill=color, tags="loop-markers"
                )
                if x2 - x1 >= 35:
                    canvas.create_text(
                        x + direction * 2,
                        bottom + 10,
                        text=label,
                        fill=color,
                        anchor="w" if direction > 0 else "e",
                        tags="loop-markers",
                    )
        canvas.tag_raise("playhead")

    def draw_cursor(self):
        self.canvas.delete("playhead")
        left, right, span = self.time_axis()
        if span and self.view_start <= self.cursor <= self.view_start + span:
            x = left + (self.cursor - self.view_start) * (right - left) / span
            self.canvas.create_line(
                x, 20, x, self.canvas.winfo_height() - 10, fill=self.colors["accent"], tags="playhead"
            )

    def update_cursor(self, seconds):
        self.cursor = max(0, min(self.duration, seconds))
        self.time_label.set(f"{self.cursor:.3f} / {self.duration:.3f} s")
        self.draw_cursor()
        shared = getattr(self.app, 'preview_waveform', None)
        if shared is not None and shared.name == self.name and self.app.preview_name is None:
            shared.update_cursor(self.cursor)

    def pointer_time(self, x):
        left, right, span = self.time_axis()
        return max(0, min(self.duration, self.view_start + (x - left) * span / (right - left)))

    def press(self, event):
        if not self.levels:
            return
        time = self.pointer_time(event.x)
        left, right, span = self.time_axis()
        self.drag_loop_offset = None
        if event.y >= max(32, self.canvas.winfo_height() - 33):
            start, end = self.loop_markers
            nearest = 0 if abs(time - start) <= abs(time - end) else 1
            if abs(self.loop_markers[nearest] - time) <= 12 * span / (right - left):
                behavior = mouse_behavior("waveform.loop_edge", event.state)
                if behavior == "none":
                    return
                self.drag_loop_marker = nearest
                if behavior == "move_loop":  # drag the whole loop, keeping its length
                    self.drag_loop_offset = (time - start, end - start)
                return
        if abs(event.y - 25) <= 8 and not self.apply_button.instate(("disabled",)):
            handles = {
                "fade_in_ms": self.fade_seconds("loop_crossfade_ms") + self.fade_seconds("fade_in_ms"),
                "fade_out_ms": self.duration - self.fade_seconds("fade_out_ms"),
            }
            nearest = min(handles, key=lambda key: abs(handles[key] - time))
            if abs(handles[nearest] - time) <= 9 * span / (right - left):
                behavior = mouse_behavior("waveform.fade", event.state)
                if behavior == "remove_fade":
                    self.fades[nearest].set("0")
                    self.apply()
                elif behavior == "move_fade":
                    self.drag_field = nearest
                return
        self.body_gesture = mouse_behavior("waveform.body", event.state)
        if self.body_gesture == "none":
            return
        self.seek_on_release = self.app.preview_name == self.name or self.body_gesture == "move_cursor_play"
        if self.app.preview_name == self.name:
            self.app.stop_preview()
        self.use_position = True
        self.update_cursor(time)

    def drag(self, event):
        if not self.levels:
            return
        time = self.pointer_time(event.x)
        if self.drag_loop_marker is not None and getattr(self, "drag_loop_offset", None):
            grab, length = self.drag_loop_offset
            start = max(self.loop_floor(), min(self.duration - length, round((time - grab) * self.rate) / self.rate))
            self.loop_markers[:] = start, start + length
            self.loop_regions[self.path] = tuple(self.loop_markers)
            self.draw_loop_markers()
        elif self.drag_loop_marker is not None:
            gap = 1 / self.rate
            time = round(time * self.rate) / self.rate
            if self.drag_loop_marker == 0:
                self.loop_markers[0] = max(self.loop_floor(), min(time, self.loop_markers[1] - gap))
            else:
                self.loop_markers[1] = min(self.duration, max(time, self.loop_markers[0] + gap))
            self.loop_regions[self.path] = tuple(self.loop_markers)
            self.draw_loop_markers()
        elif self.drag_field:
            if self.drag_field == "fade_out_ms":
                time = self.duration - time
            else:
                time -= self.fade_seconds("loop_crossfade_ms")
            other = "fade_out_ms" if self.drag_field == "fade_in_ms" else "fade_in_ms"
            available = self.duration - self.fade_seconds(other) - self.fade_seconds("loop_crossfade_ms")
            self.fades[self.drag_field].set(f"{max(0, min(time, available))*1000:.2f}")
        elif getattr(self, "body_gesture", "move_cursor") != "none":
            self.update_cursor(time)

    def release(self, _):
        if self.drag_loop_marker is not None:
            self.drag_loop_marker = None
            self.drag_loop_offset = None
        elif self.drag_field:
            self.drag_field = None
        elif getattr(self, "seek_on_release", False):
            self.play()
        self.seek_on_release = False
        self.body_gesture = "move_cursor"

    def play(self):
        if self.levels:
            start = self.cursor if self.cursor < self.duration else 0
            settings = self.app.source_processing.get(self.name, {})
            self.preview_trim = settings.get("loop_crossfade_ms", 0) / 1000
            if self.loop_enabled.get():
                self.clamp_loop_region()
                self.draw_loop_markers()
                self.app.start_preview(
                    self.name, offset=max(0, start - self.preview_trim), loop_region=self.loop_region
                )
            else:
                self.app.start_preview(self.name, offset=max(0, start - self.preview_trim))
