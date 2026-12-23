"""ReAudition mixer view for authored DSP buses."""

import math
import tkinter as tk
from tkinter import font as tkfont

import audio_profiles
from tkinter import ttk

from miles_v40_dsp_profiles import EFFECT_LABELS
from miles_v40_pack import number
from reaudition_tooltips import tip

MIN_GAIN_DB, MAX_GAIN_DB = audio_profiles.bank_format()["gain_db_range"]
# Give the gain range around unity more vertical travel than the bottom of the fader.
FADER_MARKS = ((0, MIN_GAIN_DB), (0.15, -48), (0.33, -24), (0.52, -12), (0.65, -6), (0.79, 0), (1, MAX_GAIN_DB))
METER_STEPS = 30
METER_FLOOR = -60
LOUDNESS_MODES = {
    "Peak": None,
    "Momentary LUFS": "momentary",
    "Short-term LUFS": "short_term",
    "Integrated LUFS": "integrated",
}
STRIP_WIDTH = 174
MASTER_WIDTH = 196
GUTTER = 8
PANEL = "#282a2d"
MASTER_PANEL = "#2d2c28"
INSET = "#1b1d1f"
RULE = "#393b3e"
TEXT = "#e7e5df"
MUTED = "#aaa9a1"
GOLD = "#d8ad55"


def gain_to_position(gain):
    for (a, low), (b, high) in zip(FADER_MARKS, FADER_MARKS[1:]):
        if gain <= high:
            return a + (b - a) * (max(low, gain) - low) / (high - low)
    return 1


def position_to_gain(position):
    for (a, low), (b, high) in zip(FADER_MARKS, FADER_MARKS[1:]):
        if position <= b:
            return low + (high - low) * (max(a, position) - a) / (b - a)
    return MAX_GAIN_DB


def peak_db(value):
    return 20 * math.log10(value) if value > 0 else None


def meter_color(fraction):
    low, middle, high = (49, 146, 104), (232, 183, 80), (236, 89, 61)
    if fraction < 0.8:
        start, end, amount = low, middle, fraction / 0.8
    else:
        start, end, amount = middle, high, (fraction - 0.8) / 0.2
    return "#{:02x}{:02x}{:02x}".format(*(round(a + (b - a) * amount) for a, b in zip(start, end)))


class LevelMeter(tk.Canvas):
    def __init__(self, parent, *, horizontal=False):
        size = (112, 16) if horizontal else (32, 187)
        super().__init__(parent, width=size[0], height=size[1], background=INSET, highlightthickness=0)
        self.horizontal = horizontal
        self.levels = (None,)
        self.bars = []
        self.bind("<Configure>", self.rebuild)

    def rebuild(self, _event=None):
        width, height = self.winfo_width(), self.winfo_height()
        geometry = (width, height, len(self.levels), self.horizontal)
        if getattr(self, "meter_geometry", None) == geometry:
            return
        self.meter_geometry = geometry
        self.delete("all")
        length, across = (width, height) if self.horizontal else (height, width)
        lane = (across - 6) / len(self.levels)
        step_size = (length - 6) / METER_STEPS
        self.bars = []
        for channel in range(len(self.levels)):
            segments = []
            for step in range(METER_STEPS):
                low, high = channel * lane + 4, (channel + 1) * lane + 2
                start = 3 + step * step_size
                end = start + step_size
                if self.horizontal:
                    bounds = (start, low, end - 1, high)
                else:
                    bounds = (low, height - end + 1, high, height - start)
                segments.append(self.create_rectangle(*bounds, outline="", fill="#333638"))
            self.bars.append(segments)
        self.paint()

    def set_levels(self, levels):
        levels = tuple(levels) or (None,)
        if levels == self.levels and self.bars:
            return
        self.levels = levels
        if len(self.bars) != len(levels):
            self.rebuild()
        else:
            self.paint()

    def paint(self):
        for level, segments in zip(self.levels, self.bars):
            fraction = 0 if level is None else min(1, max(0, (level - METER_FLOOR) / -METER_FLOOR))
            count = math.ceil(fraction * METER_STEPS)
            for index, item in enumerate(segments):
                self.itemconfigure(item, fill=meter_color(index / (METER_STEPS - 1)) if index < count else "#333638")


class GainFader(tk.Canvas):
    def __init__(self, parent, maximum, move, commit):
        super().__init__(
            parent,
            width=80,
            height=196,
            background=INSET,
            highlightthickness=1,
            highlightbackground=INSET,
            highlightcolor=GOLD,
            takefocus=True,
        )
        self.top = gain_to_position(maximum)
        self.position = self.top
        self.move, self.commit = move, commit
        self.bind("<Configure>", self.draw)
        self.bind("<ButtonPress-1>", self.press)
        self.bind("<B1-Motion>", self.drag)
        self.bind("<ButtonRelease-1>", self.commit)
        self.bind("<Up>", lambda _: self.step(1))
        self.bind("<Down>", lambda _: self.step(-1))
        self.bind("<Home>", lambda _: self.nudge(self.top))
        self.bind("<End>", lambda _: self.nudge(0))

    def coordinates(self):
        return 12, max(13, self.winfo_height() - 12)

    def draw(self, _event=None):
        self.delete("all")
        start, end = self.coordinates()
        y = end - (end - start) * self.position / self.top
        self.create_rectangle(18, start, 26, end, outline="#4a4b4d", fill="#101214")
        self.create_rectangle(21, y, 23, end, width=0, fill="#876d40")
        label_font = ("Segoe UI", 9)
        line = tkfont.Font(font=label_font).metrics("linespace")
        visible = [
            (end - (end - start) * position / self.top, gain) for position, gain in FADER_MARKS if position <= self.top
        ]
        # The ends and unity are always labelled; other marks only where their label clears its neighbours.
        labelled = {
            gain: tick for index, (tick, gain) in enumerate(visible) if gain == 0 or index in (0, len(visible) - 1)
        }
        for tick, gain in visible:
            if gain not in labelled and all(abs(tick - other) >= line for other in labelled.values()):
                labelled[gain] = tick
        for tick, gain in visible:
            color = GOLD if gain == 0 else MUTED
            self.create_line(37, tick, 44, tick, fill=color)
            if gain in labelled:
                self.create_text(
                    48, tick, text=f"{gain:+g}" if gain > 0 else f"{gain:g}", fill=color, anchor=tk.W, font=label_font
                )
        self.create_rectangle(9, y - 7, 35, y + 7, fill="#58595b", outline="#77787b")
        self.create_line(11, y - 5, 33, y - 5, fill="#797a7b")
        self.create_line(13, y, 31, y, fill=GOLD, width=2)

    def set(self, position):
        self.position = min(self.top, max(0, position))
        self.draw()

    def press(self, event):
        self.focus_set()
        self.drag(event)

    def drag(self, event):
        start, end = self.coordinates()
        self.set((end - event.y) / (end - start) * self.top)
        self.move(self.position)

    def step(self, direction):
        return self.nudge(gain_to_position(position_to_gain(self.position) + direction))

    def nudge(self, position):
        self.set(position)
        self.move(self.position)
        return self.commit()


class MixerStrip(ttk.Frame):
    def __init__(self, parent, mixer, name, bus=None):
        self.mixer, self.name = mixer, name
        self.stock = bus is None
        prefix = "MixerMaster" if self.stock else "MixerStrip"
        super().__init__(
            parent, padding=(11, 0, 11, 10), style=f"{prefix}.TFrame", width=MASTER_WIDTH if self.stock else STRIP_WIDTH
        )
        self.label_style = f"{prefix}.TLabel"
        self.caption_style = f"{prefix}.Caption.TLabel"
        self.maximum = 0 if self.stock else MAX_GAIN_DB
        self.pack_propagate(False)
        self.level = tk.StringVar(self)
        self.gain = None
        tk.Frame(self, height=2, background=GOLD if self.stock else RULE).pack(fill=tk.X)
        title = self.title = ttk.Label(self, text=name, style=self.label_style, font=("Segoe UI Semibold", 11))
        title.pack(fill=tk.X, pady=(9, 10))

        inserts = self.inserts_panel = ttk.Frame(self, height=97, style=f"{prefix}.TFrame")
        inserts.pack(fill=tk.X)
        inserts.pack_propagate(False)
        self.inserts = tk.StringVar(self)
        if self.stock:
            self.meter_caption = ttk.Label(inserts, text="Meter", style=self.caption_style)
            display = self.meter_display = ttk.Combobox(
                inserts, textvariable=mixer.mode, values=tuple(LOUDNESS_MODES), state="readonly", width=16
            )
            display.pack(fill=tk.X)
            tip(display, "Master meter", "Choose peak level or a loudness window for the master meter.")
            display.bind("<<ComboboxSelected>>", lambda _: mixer.update_meters(mixer.app.preview_meter))
            reset = ttk.Button(
                inserts, text="Reset LUFS", style="Mixer.TButton", command=mixer.app.reset_preview_loudness
            )
            reset.pack(fill=tk.X, pady=(5, 0))
            tip(reset, "Reset LUFS", "Restart the master loudness measurement.")
            mixer.bind_transport(reset)
        else:
            titlebar = ttk.Frame(inserts, style=f"{prefix}.TFrame")
            titlebar.pack(fill=tk.X, pady=(0, 4))
            ttk.Label(titlebar, text="Inserts", style=self.caption_style).pack(side=tk.LEFT)
            button = ttk.Button(
                titlebar, text="Edit", style="Mixer.TButton", command=lambda: self.mixer.open_chain(self.name)
            )
            tip(button, "Open Chain", "Inspect or edit the inserts on this bus in DSP Chains.")
            button.pack(side=tk.RIGHT)
            self.mixer.bind_transport(button)
            ttk.Label(inserts, textvariable=self.inserts, style="MixerInsert.TLabel", justify=tk.LEFT).pack(
                fill=tk.BOTH
            )
        tk.Frame(self, height=1, background=RULE).pack(fill=tk.X)
        self.output_caption = ttk.Label(self, text="Output", style=self.caption_style)
        self.output = tk.StringVar(self)
        route = self.route = ttk.Label(self, textvariable=self.output, style=self.label_style)
        route.pack(fill=tk.X, pady=(0, 8))
        tip(route, "Output", "Parent bus for this channel's output.")
        tip(title, name, lambda: f"{name}\nOutput: {self.output.get()}")
        self.make_fader()
        self.set_dock_density(mixer.docked)
        self.update_bus(bus)

    def set_dock_density(self, docked):
        self.inserts_panel.configure(height=74 if docked else 97)
        self.title.pack_configure(pady=(5, 6) if docked else (9, 10))
        self.route.pack_configure(pady=(3, 5) if docked else (0, 8))
        if docked:
            self.output_caption.pack_forget()
            if self.stock:
                self.meter_caption.pack_forget()
        else:
            self.output_caption.pack(fill=tk.X, pady=(7, 1), before=self.route)
            if self.stock:
                self.meter_caption.pack(fill=tk.X, pady=(0, 4), before=self.meter_display)

    def make_fader(self):
        prefix = "MixerMaster" if self.stock else "MixerStrip"
        info = ttk.Frame(self, style=f"{prefix}.TFrame")
        info.pack(side=tk.BOTTOM, fill=tk.X, pady=(8, 0))
        entry = ttk.Entry(info, textvariable=self.level, width=6, justify=tk.RIGHT)
        entry.pack(side=tk.LEFT)
        tip(
            entry,
            "Bus gain (dB)",
            (
                "Preview-only master trim."
                if self.stock
                else "Enter a bus gain in dB. The change applies live during preview and is saved to the project."
            ),
        )
        entry.bind("<Return>", self.commit_level)
        entry.bind("<FocusOut>", self.commit_level)
        ttk.Label(info, text="dB", style=self.caption_style).pack(side=tk.LEFT, padx=(3, 0))
        self.readout = tk.StringVar(self, value="— dBFS")
        ttk.Label(info, textvariable=self.readout, style=self.caption_style).pack(side=tk.RIGHT)
        controls = tk.Frame(self, background=INSET, padx=4, pady=4)
        controls.pack(fill=tk.BOTH, expand=True, pady=(2, 0))
        self.fader = GainFader(controls, self.maximum, self.adjust_level, self.commit_level)
        tip(
            self.fader,
            "Bus gain",
            "Trim the preview output." if self.stock else "Adjust this bus live during Miles preview.",
        )
        self.fader.pack(side=tk.LEFT, fill=tk.Y, expand=True)
        self.meter = LevelMeter(controls)
        self.meter.pack(side=tk.RIGHT, fill=tk.Y, padx=(3, 5))
        tip(
            self.meter,
            "Live meter",
            (
                "Master output after the preview gain."
                if self.stock
                else "Peak level on this Miles bus after its effects and fader."
            ),
        )
        self.mixer.bind_transport(self.fader)

    def adjust_level(self, position):
        gain = round(position_to_gain(float(position)), 1)
        self.level.set(f"{gain:.1f}")
        self.mixer.app.set_live_mixer_gain("" if self.stock else self.name, gain)

    def commit_level(self, _event=None):
        try:
            gain = number(float(self.level.get()), MIN_GAIN_DB, self.maximum, "Bus gain")
        except ValueError:
            self.mixer.status.set(f"Enter a bus gain between {MIN_GAIN_DB} and {self.maximum:+d} dB.")
            self.set_gain(self.gain)
            self.mixer.app.set_live_mixer_gain("" if self.stock else self.name, self.gain)
            return "break"
        if gain != self.gain:
            if self.stock:
                self.set_gain(gain)
                self.mixer.app.set_live_mixer_gain("", gain)
            else:
                self.mixer.set_gain(self.name, gain)
        return "break"

    def set_gain(self, gain):
        self.gain = gain
        self.level.set(f"{gain:g}")
        self.fader.set(gain_to_position(gain))

    def update_meter(self, levels, unit):
        self.meter.set_levels(levels)
        visible = [value for value in levels if value is not None]
        self.readout.set(f"{max(visible):.1f} {unit}" if visible else f"— {unit}")

    def update_bus(self, bus):
        if self.stock:
            self.output.set("Preview device")
            if self.gain is None:
                self.set_gain(self.mixer.app.preview_master_gain)
            return
        parent = bus.get("parent", 2)
        if type(parent) is int:
            self.output.set("Main Output (bus 0)" if parent == 0 else f"Stock bus {parent}")
        else:
            self.output.set(str(parent))
        effects = []
        main = bus.get("effects", [])
        paths = [main] if isinstance(main, list) else []
        branches = bus.get("parallel", [])
        if isinstance(branches, list):
            paths.extend(branch for branch in branches if isinstance(branch, list))
        for index, path in enumerate(paths, 1):
            for effect in path:
                if isinstance(effect, dict):
                    kind = effect.get("type", "")
                    name = EFFECT_LABELS.get(kind, kind)
                    effects.append(f"Path {index}: {name}" if len(paths) > 1 else name)
        lines = effects[: 2 if self.mixer.docked else 3]
        if len(effects) > len(lines):
            if self.mixer.docked:
                lines[-1] += f" +{len(effects)-len(lines)}"
            else:
                lines.append(f"{len(effects)-len(lines)} more")
        self.inserts.set("\n".join(lines) or "No effects")
        gain = bus.get("gain_db", 0)
        if type(gain) in (int, float) and MIN_GAIN_DB <= gain <= MAX_GAIN_DB and gain != self.gain:
            self.set_gain(gain)
        elif self.gain is None:
            self.set_gain(0)


class MixerWindow:
    def __init__(self, app):
        self.app = app
        self.docked = False
        self.window = ttk.Frame(app.main_view, style="MixerWindow.TFrame")
        self.configure_styles()
        self.window.bind("<FocusIn>", self.refresh)
        self.strips = {}
        self.status = tk.StringVar(self.window, value="")
        self.mode = tk.StringVar(self.window, value="Peak")
        self.preview_state = tk.StringVar(self.window, value="Preview idle")

        header = self.header = ttk.Frame(self.window, padding=(12, 9), style="MixerWindow.TFrame")
        header.pack(fill=tk.X)
        self.heading = ttk.Label(header, text="Mixer", style="MixerTitle.TLabel")
        self.actions = ttk.Frame(header, style="MixerWindow.TFrame")
        self.hide_button = ttk.Button(self.actions, text="Hide Mixer", style="Mixer.TButton", command=self.hide)
        self.hide_button.pack(side=tk.RIGHT)
        tip(self.hide_button, "Hide Mixer", "Close the mixer view and keep your mix settings.")
        self.dock_button = ttk.Button(
            self.actions, text="Expand Mixer", style="Mixer.TButton", command=self.toggle_dock
        )
        self.dock_button.pack(side=tk.RIGHT, padx=6)
        tip(
            self.dock_button,
            "Mixer layout",
            lambda: (
                "Expand the mixer to the full workspace."
                if self.docked
                else "Dock the mixer beside Authoring. Clicking the main Mixer tab always opens the full-size view."
            ),
        )
        self.bind_transport(self.hide_button)
        self.bind_transport(self.dock_button)
        add = ttk.Button(self.actions, text="Add Bus", style="Mixer.TButton", command=self.add_bus)
        add.pack(side=tk.RIGHT)
        tip(add, "Add DSP Bus", "Create a bus to route signals and build effects chains.")
        self.bind_transport(add)
        footer = self.footer = ttk.Frame(self.window, padding=(12, 6), style="MixerWindow.TFrame")
        footer.pack(side=tk.BOTTOM, fill=tk.X)
        ttk.Label(footer, textvariable=self.preview_state, style="MixerStatus.TLabel").pack(side=tk.LEFT)
        ttk.Label(footer, textvariable=self.status, style="MixerStatus.TLabel").pack(side=tk.RIGHT)

        self.stage = ttk.Frame(self.window, padding=(12, 0, 12, 0), style="MixerWindow.TFrame")
        self.stage.pack(fill=tk.BOTH, expand=True)
        self.channel_view = ttk.Frame(self.stage, style="MixerWindow.TFrame")
        self.canvas = tk.Canvas(self.channel_view, highlightthickness=0, background=INSET)
        self.scrollbar = ttk.Scrollbar(
            self.channel_view, orient=tk.HORIZONTAL, command=self.canvas.xview, style="Mixer.Horizontal.TScrollbar"
        )
        self.canvas.configure(xscrollcommand=self.scroll_status)
        self.canvas.pack(fill=tk.BOTH, expand=True)
        self.channels = ttk.Frame(self.canvas, style="MixerWindow.TFrame")
        content = self.canvas.create_window((0, 0), window=self.channels, anchor=tk.NW)
        self.channels.bind("<Configure>", lambda _: self.canvas.configure(scrollregion=self.canvas.bbox("all")))
        self.canvas.bind("<Configure>", lambda event: self.canvas.itemconfigure(content, height=event.height))
        self.window.bind("<Shift-MouseWheel>", lambda event: self.canvas.xview_scroll(-int(event.delta / 120), "units"))
        self.master = MixerStrip(self.stage, self, "Main Output")
        self.master.pack(side=tk.LEFT, fill=tk.Y)
        self.refresh()
        self.set_dock_density()
        self.update_meters(app.preview_meter)

    def show(self):
        self.refresh()
        if self.docked:
            self.app.show_docked_mixer(self.window)
        else:
            self.app.show_tool(self.window)

    def toggle_dock(self):
        if self.docked:
            self.app.hide_docked_mixer(self.window)
        self.docked = not self.docked
        self.set_dock_density()
        for strip in (self.master, *self.strips.values()):
            strip.set_dock_density(self.docked)
        self.show()

    def set_dock_density(self):
        self.header.configure(padding=(8, 6) if self.docked else (12, 9))
        self.stage.configure(padding=(8, 0) if self.docked else (12, 0, 12, 0))
        self.hide_button.configure(text="Hide" if self.docked else "Hide Mixer")
        self.dock_button.configure(text="Expand" if self.docked else "Dock at Right")
        self.heading.pack(side=tk.LEFT)
        self.actions.pack(side=tk.RIGHT)

    def hide(self):
        if self.docked:
            self.app.hide_docked_mixer(self.window)
        else:
            self.app.show_authoring()

    def configure_styles(self):
        style = ttk.Style(self.window)
        for prefix, color in (("MixerStrip", PANEL), ("MixerMaster", MASTER_PANEL), ("MixerWindow", INSET)):
            style.configure(f"{prefix}.TFrame", background=color)
            style.configure(f"{prefix}.TLabel", background=color, foreground=TEXT)
            style.configure(f"{prefix}.Caption.TLabel", background=color, foreground=MUTED, font=("Segoe UI", 9))
        style.configure("MixerTitle.TLabel", background=INSET, foreground=TEXT, font=("Segoe UI Semibold", 13))
        style.configure("MixerStatus.TLabel", background=INSET, foreground=MUTED, font=("Segoe UI", 9))
        style.configure("MixerInsert.TLabel", background=INSET, foreground=TEXT, padding=(5, 3), font=("Segoe UI", 9))
        style.configure("Mixer.TButton", background=RULE, bordercolor=RULE, padding=(8, 3), relief=tk.FLAT)
        bar_style = "Mixer.Horizontal.TScrollbar"
        style.layout(
            bar_style,
            [
                (
                    "Horizontal.Scrollbar.trough",
                    {"sticky": "ew", "children": [("Horizontal.Scrollbar.thumb", {"expand": "1", "sticky": "nsew"})]},
                )
            ],
        )
        style.configure(
            bar_style,
            background="#565756",
            troughcolor=INSET,
            lightcolor="#565756",
            darkcolor="#565756",
            bordercolor=INSET,
            borderwidth=0,
            arrowsize=8,
            relief=tk.FLAT,
        )
        style.map(
            bar_style,
            background=[("pressed", GOLD), ("active", "#73736c")],
            lightcolor=[("active", "#73736c")],
            darkcolor=[("active", "#73736c")],
        )

    def scroll_status(self, first, last):
        self.scrollbar.set(first, last)
        overflow = float(first) > 0.0001 or float(last) < 0.9999
        if overflow and not self.scrollbar.winfo_manager():
            self.scrollbar.pack(fill=tk.X)
        elif not overflow and self.scrollbar.winfo_manager():
            self.scrollbar.pack_forget()

    @staticmethod
    def bind_transport(widget):
        widget.bindtags(("PreviewTransport", *widget.bindtags()))

    def refresh(self, _event=None):
        buses = {name: bus for name, bus in self.app.dsp["buses"].items() if isinstance(bus, dict)}
        if sorted(buses) != list(self.strips):
            for strip in self.strips.values():
                strip.destroy()
            self.strips = {name: MixerStrip(self.channels, self, name, buses[name]) for name in sorted(buses)}
            for strip in self.strips.values():
                strip.pack(side=tk.LEFT, fill=tk.Y, padx=(0, GUTTER))
            if self.strips:
                self.channel_view.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
                self.master.pack_configure(side=tk.RIGHT)
            else:
                self.channel_view.pack_forget()
                self.master.pack_configure(side=tk.LEFT)
        else:
            for name, bus in buses.items():
                self.strips[name].update_bus(bus)

    def set_gain(self, name, gain):
        changed = False

        def change():
            nonlocal changed
            bus = self.app.dsp["buses"].get(name)
            if bus is None:
                raise ValueError(f"{name} is no longer in the project.")
            bus["gain_db"] = gain
            changed = True

        self.app.edit_dsp(change)
        self.status.set(f"Saved gain for {name}." if changed else self.app.status.get())
        if changed:
            self.app.set_live_mixer_gain(name, gain)
        self.refresh()
        if name in self.strips and not changed:
            self.strips[name].set_gain(self.strips[name].gain)

    def open_chain(self, name):
        if name in self.app.dsp["buses"]:
            self.app.show_authoring()
            self.app.selected_dsp.set(name)
            self.app.render_dsp_table()
            self.app.workspace_tabs.select(self.app.dsp_tab)
            self.app.bus_box.focus_set()

    def update_meters(self, frame):
        bus_levels = frame.get("buses", {})
        for name, strip in self.strips.items():
            strip.update_meter((peak_db(bus_levels.get(name, 0)),), "dBFS")
        loudness = frame.get("loudness", {})
        mode = LOUDNESS_MODES[self.mode.get()]
        if mode:
            self.master.update_meter((loudness.get(mode),), "LUFS")
        else:
            peaks = tuple(peak_db(value) for value in frame.get("master", ()))
            if len(peaks) > 2:
                peak = max((value for value in peaks if value is not None), default=None)
                peaks = (peak,)
            self.master.update_meter(peaks or (None,), "dBFS")
        state = self.app.native_preview_state
        self.preview_state.set({"playing": "Live preview", "paused": "Preview paused"}.get(state, "Preview idle"))

    def add_bus(self):
        self.app.add_dsp_bus()
        self.refresh()


def show_mixer(app):
    mixer = getattr(app, "mixer", None)
    if mixer is None:
        mixer = app.mixer = MixerWindow(app)
        from reaudition_actions_ui import register_mixer

        register_mixer(app, mixer)  # mixer-context shortcuts
    if mixer.docked:
        app.hide_docked_mixer(mixer.window)
        mixer.docked = False
        mixer.set_dock_density()
        for strip in (mixer.master, *mixer.strips.values()):
            strip.set_dock_density(False)
    mixer.show()
    return mixer
