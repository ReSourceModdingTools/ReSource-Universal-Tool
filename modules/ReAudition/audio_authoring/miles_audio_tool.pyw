"""ReAudition desktop authoring for the installed Season 3 Apex Miles profile."""

import importlib
import json
import math
import os
from concurrent.futures import Future, ThreadPoolExecutor
from collections import OrderedDict
from copy import deepcopy
from pathlib import Path
from queue import Empty
from subprocess import TimeoutExpired
import sys
from tempfile import TemporaryDirectory
from threading import Event
import time
import tkinter as tk
from tkinter import filedialog, messagebox, simpledialog, ttk
import wave

from miles_v40_pack import (
    CONTAINER_TYPES,
    EFFECT_BUSES,
    PROJECT_SHA,
    bink_info,
    build_project,
    checked_event_name,
    checked_name,
    keys,
    number,
    pcm_info,
)
from miles_v40_dsp_profiles import EFFECT_DEFAULTS, EFFECT_FIELDS, EFFECT_LABELS, INTEGER_FIELDS, PARAMETERS
from miles_v40_game_bindings import GAME_CONTROLLERS
from miles_v40_switches import (
    BUILTIN_SWITCH_RANGES,
    CONTAINER_FIELDS,
    codevalue_state_centers,
    new_state_name,
    state_name,
    switch_band_edges,
    switch_input_range,
    validate_states,
)
import audio_profiles
from miles_s3_mod import export_mod, file_hash
from reaudition_inspector import CATEGORIES, LOOP_MODES, PropertyInspector, loop_mode_for_plays, plays_from_loop
from reaudition_preview import (
    BANK_PREVIEW_CACHE_BYTES,
    MAX_PREVIEW_TRIM_DB,
    MIN_PREVIEW_TRIM_DB,
    PREVIEW_SECONDS,
    LoopPreviewOutput,
    PreviewOutput,
    loop_preview_source,
    preview_source,
)
from reaudition_tooltips import HoverHelp, describe, tip, transport_icons
from reaudition_event_preview import build_preview, build_stock_preview, warm_stock_preview
from reaudition_stock_browser import StockBankBrowser
from reaudition_hierarchy import show_hierarchy
from reaudition_layout import PanelLayout
from reaudition_stock_monitor import OUTPUT_CEILING
from reaudition_audio_settings_ui import PreviewAudioSettings
from reaudition_stock_preload import BankClip, StockPreloader, prepare_clip
from reaudition_stock_workspace import preview_quiet_event_source, preview_stock_source
from miles_v40_preview_worker import ROOM_LABELS
from reaudition_routing_matrix import show_routing_matrix
from reaudition_mixer import LevelMeter, peak_db, show_mixer
from reaudition_apex_live import show_apex_live
from reaudition_projects import RecentProjects, show_project_overview, write_local_json
from reaudition_gainblock import PRESETS as GAINBLOCK_PRESETS, draw_transfer, level
from reaudition_waveform import SourceWaveform
from reaudition_actions_ui import install as install_actions
from reaudition_music_transitions import MusicTransitions

APP_NAME = "ReAudition"
MIXER_DOCK_DEFAULT = 520
EXPLORER_DEFAULT = 340
LAYOUT_DEFAULTS_VERSION = 2
MIXER_DOCK_MINIMUM = 300
PREVIEW_REFRESH_MS = 50
EARLY_QUIET_AUDITION_SECONDS = 0.30
AUTHORING_MINIMUM = 680
DEFAULT_SHIP = audio_profiles.default_banks()
COLORS = dict(
    background="#2e2e2e",
    panel="#383838",
    input="#212121",
    text="#e5e5e5",
    subtle="#b8b8b8",
    accent="#e2b764",
    hover="#414141",
    line="#464646",
    selection="#d8ad55",
    selection_text="#211709",
    accent_pressed="#bc9040",
    accent_hover="#efc477",
    muted="#8b8b8b",
    plot="#2b2b2b",
    curve="#30c62f",
)
CURVE_FIELDS = {
    "Distance gain (dB)": ("spatial", "distance_gain_db", [[0, 0], [512, -24]]),
    "Distance low-pass (Hz)": ("spatial", "distance_lowpass_hz", [[0, 20000], [512, 1000]]),
    "Distance spread (0 to 1)": ("spatial", "distance_spread", [[0, 1], [512, 0]]),
    "Action gain (dB)": ("rtpc", "gain_db", [[0, 0], [100, -12]]),
    "Action pitch (semitones)": ("rtpc", "pitch_st", [[0, 0], [100, 12]]),
    "Main route gain (dB)": (None, "route_gain_rtpc", [[0, 0], [100, -12]]),
    "Send gain (dB)": (None, "gain_rtpc", [[0, -96], [100, 0]]),
    "Layer gain (dB)": ("rtpc", "gain_db", [[0, 0], [100, -12]]),
    "Layer pitch (semitones)": ("rtpc", "pitch_st", [[0, 0], [100, 12]]),
}
EVENT_TEMPLATES = {
    "empty": "Empty Event",
    "play": "Play",
    "stop": "Stop",
    "break": "Break",
    "seek": "Seek To",
    "post": "Post Event",
    "loop_range": "Set Loop Range",
    "loop": "Loop Source",
    "transition": "Music Transition",
}
ORGANIZATION_COLORS = {
    "red": "#ff9c99",
    "orange": "#ffb678",
    "yellow": "#eed882",
    "green": "#9cd6a3",
    "teal": "#85d1ca",
    "blue": "#9abfff",
    "purple": "#cdb0f6",
    "pink": "#eeaaca",
}
VARIANT_MODES = {"Random": "random", "Avoid Last": "avoid_last", "Shuffle": "shuffle"}
AUDIO_CHILD_TYPES = {
    "work_unit": "Work Unit",
    "folder": "Virtual Folder",
    "property": "Property Container",
    "switch": "Switch Container",
    "random": "Random Container",
    "sequence": "Sequence Container",
    "blend": "Blend Container",
    "sfx": "Sound SFX",
    "voice": "Sound Voice",
}
GAME_INPUT_LABELS = {
    "custom_value": "Custom game parameter",
    "health_percent": "Health (%)",
    "shield_percent": "Shield (%)",
    "speed_units_per_second": "Speed (game units/s)",
}
ACTION_LABELS = {
    **EVENT_TEMPLATES,
    "set_controller": "Set Game Parameter",
    "marker": "Marker",
    "bus_disable": "Disable Bus",
    "bus_enable": "Enable Bus",
}


def numeric_input(value, minimum, maximum, label):
    try:
        value = float(value)
    except ValueError:
        raise ValueError(f"Enter a number for {label}.") from None
    return number(value, minimum, maximum, label)


def whole_input(value, minimum, maximum, label):
    if not value.isascii() or not value.isdecimal() or not minimum <= int(value) <= maximum:
        raise ValueError(f"{label} must be a whole number from {minimum} to {maximum}.")
    return int(value)


def loop_fields(plays, allow_inherit=False):
    choices = LOOP_MODES if allow_inherit else LOOP_MODES[1:]
    repeats = max(1, plays - 1) if type(plays) is int else 1
    return [
        ("loop_mode", "Playback", loop_mode_for_plays(plays), choices),
        ("repeats", "Repeats after first play", repeats, None),
    ]


class FieldsDialog(simpledialog.Dialog):
    def __init__(self, parent, title, fields, parse):
        self.fields, self.parse = fields, parse
        super().__init__(parent, title)

    def body(self, parent):
        self.configure(background=COLORS["background"])
        parent.configure(background=COLORS["background"])
        self.entries = {}
        first = None
        for row, (key, label, initial, choices) in enumerate(self.fields):
            ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w", padx=8, pady=4)
            value = tk.StringVar(self, value=initial)
            self.entries[key] = value
            field = (
                ttk.Entry(parent, textvariable=value, width=34)
                if choices is None
                else ttk.Combobox(parent, textvariable=value, values=choices, state="readonly", width=32)
            )
            tip(field, label)
            field.grid(row=row, column=1, sticky="ew", padx=8, pady=4)
            if first is None:
                first = field
                if choices is None:
                    field.selection_range(0, tk.END)
        self.error = ttk.Label(parent, wraplength=415, foreground="#ffb49a")
        self.error.grid(row=len(self.fields), columnspan=2, sticky="w", padx=8)
        return first

    def buttonbox(self):
        buttons = ttk.Frame(self, padding=(8, 3, 8, 8))
        buttons.pack(fill=tk.X)
        ttk.Button(buttons, text="Cancel", command=self.cancel).pack(side=tk.RIGHT)
        ttk.Button(buttons, text="Apply", style="Export.TButton", command=self.ok).pack(side=tk.RIGHT, padx=6)
        self.bind("<Return>", self.ok)
        self.bind("<Escape>", self.cancel)

    def validate(self):
        try:
            self.result = self.parse({key: value.get().strip() for key, value in self.entries.items()})
            return True
        except ValueError as error:
            self.error.configure(text=str(error))
            return False


def register_dsp_ir(library, path, key=None):
    base = key or audio_profiles.fit_name(
        "ir_" + "".join(c if c.isascii() and c.isalnum() else "_" for c in path.stem.lower())
    )
    name = checked_name(base)
    suffix = 2
    while name in library and library[name] != str(path):
        name = audio_profiles.fit_name(base, f"_{suffix}")
        suffix += 1
    library[name] = str(path)
    return name


class ConvolutionDialog(FieldsDialog):
    def __init__(self, parent, fields, parse, library, current, other_references):
        self.library = dict(library)
        self.current = current
        self.other_references = other_references
        super().__init__(parent, EFFECT_LABELS["convolver"], fields, parse)

    def body(self, parent):
        first = super().body(parent)
        ir = ttk.LabelFrame(parent, text=" Impulse Response ", padding=8)
        ir.grid(row=len(self.fields), column=0, columnspan=2, sticky="ew", padx=8, pady=(8, 4))
        self.error.grid_configure(row=len(self.fields) + 1, padx=8)
        self.ir_name = tk.StringVar(self, value=self.current)
        self.ir_box = ttk.Combobox(
            ir, textvariable=self.ir_name, values=sorted(self.library), state="readonly", width=33
        )
        tip(self.ir_box, "Impulse response", "Choose the WAV response for this Convolution effect.")
        self.ir_box.grid(columnspan=2, sticky="ew", pady=(0, 6))
        ir.columnconfigure(0, weight=1)
        ttk.Button(ir, text="Import WAV IR…", command=self.import_ir).grid(row=1, column=0, sticky="w")
        remove = ttk.Button(ir, text="Remove IR", command=self.remove_ir)
        tip(remove, "Remove IR", "Remove this IR from the project if it is unused by other effects.")
        remove.grid(row=1, column=1, sticky="e")
        return first

    def import_ir(self):
        from miles_v40_ir import _read_pcm

        name = filedialog.askopenfilename(
            parent=self, title="Import PCM impulse response", filetypes=[("Wave audio", "*.wav")]
        )
        if not name:
            return
        try:
            path = Path(name).resolve()
            _read_pcm(path)
            self.ir_name.set(register_dsp_ir(self.library, path))
            self.ir_box.configure(values=sorted(self.library))
            self.error.configure(text="")
        except (OSError, ValueError, wave.Error) as error:
            self.error.configure(text=str(error))

    def remove_ir(self):
        name = self.ir_name.get()
        if name in self.other_references:
            self.error.configure(text="Another Convolution effect uses this IR.")
        elif name in self.library:
            self.library.pop(name)
            self.ir_box.configure(values=sorted(self.library))
            self.ir_name.set("")
            self.error.configure(text="")

    def validate(self):
        if self.ir_name.get() not in self.library:
            self.error.configure(text="Select or import a WAV impulse response.")
            return False
        if super().validate():
            self.result["ir"] = self.ir_name.get()
            return True
        return False


class GainBlockDialog(FieldsDialog):
    def body(self, parent):
        first = super().body(parent)
        plot = ttk.Frame(parent, style="Card.TFrame", padding=6)
        plot.grid(row=0, column=2, rowspan=len(self.fields), sticky="nsew", padx=8)
        controls = ttk.Frame(plot, style="Card.TFrame")
        controls.pack(fill=tk.X)
        ttk.Label(controls, text="GainBlock Transfer", style="Card.TLabel").pack(side=tk.LEFT)
        choice = tk.StringVar(value="Curve Preset")
        menu = ttk.Combobox(controls, textvariable=choice, values=tuple(GAINBLOCK_PRESETS), state="readonly", width=14)
        menu.pack(side=tk.RIGHT)
        tip(menu, "Curve preset", "Apply a Soft Clip or Hard Clip-shaped GainBlock preset.")
        graph = tk.Canvas(plot, height=337, width=365, background=COLORS["plot"], highlightthickness=0)
        graph.pack(fill=tk.BOTH, expand=True, pady=(5, 0))
        tip(
            graph,
            "GainBlock transfer curve",
            "Drag a midpoint or endpoint to shape the response. Enable Negative Controls for separate negative handles.",
        )
        ttk.Label(plot, text="Input amplitude vs. output amplitude", style="Card.TLabel").pack(anchor="w")
        drawn, drag = None, None

        def redraw(*_):
            nonlocal drawn
            try:
                values = {key: float(value.get()) for key, value in self.entries.items()}
                if not all(math.isfinite(value) for value in values.values()):
                    return
                defaults = PARAMETERS["gain_block"][1]
                values = {key: min(hi, max(lo, values[key])) for key, (_, lo, hi) in defaults.items()} | {
                    key: min(12, max(-96, values[key])) for key in ("wet_db", "dry_db")
                }
                drawn = draw_transfer(
                    graph, COLORS, values, values["wet_db"], values["dry_db"], fixed_span=drag[1][4] if drag else None
                )
            except ValueError:
                pass

        def choose_preset(_):
            for key, value in (GAINBLOCK_PRESETS[choice.get()] | {"negative_controls": 0}).items():
                self.entries[key].set(str(value))

        def find_handle(event):
            nonlocal drag
            if not drawn:
                return
            bounds, handles = drawn
            for prefix, sign, field, x, y in handles:
                if math.hypot(event.x - x, event.y - y) <= 10:
                    drag = (prefix, bounds, sign, field)
                    break

        def move_handle(event):
            if drag is None:
                return
            prefix, (left, top, right, bottom, span), sign, field = drag
            if field == "midpoint_gain_db":
                x = (2 * (event.x - left) / (right - left) - 1) * sign
                magnitude = min(0.992, max(0.008, x))
                self.entries[prefix + "midpoint_db"].set(f"{20*math.log10(magnitude):.2f}")
            else:
                magnitude = 1
            y = span * (2 * (bottom - event.y) / (bottom - top) - 1)
            wet = level(float(self.entries["wet_db"].get()))
            dry = level(float(self.entries["dry_db"].get()))
            if not wet:
                return
            requested_gain = (y / (sign * magnitude) - dry) / wet
            _, low, high = PARAMETERS["gain_block"][1][prefix + field]
            gain = min(high, max(low, 20 * math.log10(max(1e-6, requested_gain))))
            self.entries[prefix + field].set(f"{gain:.2f}")

        def release_handle(_):
            nonlocal drag
            drag = None
            redraw()

        graph.bind("<Configure>", redraw)
        graph.bind("<ButtonPress-1>", find_handle)
        graph.bind("<B1-Motion>", move_handle)
        graph.bind("<ButtonRelease-1>", release_handle)
        menu.bind("<<ComboboxSelected>>", choose_preset)
        for value in self.entries.values():
            value.trace_add("write", redraw)
        return first


class DarkMenu:
    def __init__(self, owner):
        self.owner = owner
        self.entries = []
        self.popup_window = None
        self.child = None
        self.parent_menu = None

    def add_command(self, label, command=None, accelerator="", state=tk.NORMAL):
        self.entries.append((label, accelerator, state, command, None))

    def add_cascade(self, label, menu, state=tk.NORMAL):
        menu.parent_menu = self
        self.entries.append((label, "›", state, None, menu))

    def add_separator(self):
        self.entries.append(None)

    def destroy(self):
        if self.child:
            self.child.destroy()
            self.child = None
        if self.popup_window:
            self.popup_window.destroy()
            self.popup_window = None

    def root_menu(self):
        return self.parent_menu.root_menu() if self.parent_menu else self

    def invoke(self, index):
        entry = self.entries[index]
        if not entry or entry[2] == tk.DISABLED:
            return
        if entry[4]:
            self.highlight(index, expand=True)
            entry[4].popup_window.focus_set()
            entry[4].move(1)
        elif entry[3]:
            root = self.root_menu()
            root.destroy()
            root.owner.after_idle(entry[3])

    def highlight(self, index, expand=False):
        if self.entries[index][2] == tk.DISABLED:
            return
        if self.child is not None and self.child is not self.entries[index][4]:
            self.child.destroy()
            self.child = None
        self.index = index
        for i, (row, label, hint) in self.rows.items():
            active = i == index
            background = COLORS["selection"] if active else COLORS["input"]
            ink = COLORS["selection_text"] if active else None
            row.configure(background=background)
            label.configure(
                background=background,
                foreground=ink or (COLORS["muted"] if self.entries[i][2] == tk.DISABLED else COLORS["text"]),
            )
            hint.configure(background=background, foreground=ink or COLORS["subtle"])
        child = self.entries[index][4]
        if expand and child and self.child is not child:
            self.child = child
            child.tk_popup(
                self.popup_window.winfo_rootx() + self.popup_window.winfo_width() - 1, self.rows[index][0].winfo_rooty()
            )

    def move(self, direction):
        choices = [i for i in self.rows if self.entries[i][2] != tk.DISABLED]
        if choices:
            offset = choices.index(self.index) if self.index in choices else (-1 if direction > 0 else 0)
            self.highlight(choices[(offset + direction) % len(choices)])
        return "break"

    def tk_popup(self, x, y):
        if self.popup_window:
            self.destroy()
        anchor = self.parent_menu.popup_window if self.parent_menu else self.owner
        window = self.popup_window = tk.Toplevel(anchor, background=COLORS["line"], padx=1, pady=1)
        window.withdraw()
        window.overrideredirect(True)
        window.attributes("-topmost", True)
        body = tk.Frame(window, background=COLORS["input"], padx=2, pady=2)
        body.pack(fill=tk.BOTH, expand=True)
        self.rows, self.index = {}, None
        for index, entry in enumerate(self.entries):
            if entry is None:
                tk.Frame(body, background=COLORS["line"], height=1).pack(fill=tk.X, padx=4, pady=4)
                continue
            label, hint, state, _, _ = entry
            row = tk.Frame(body, background=COLORS["input"])
            row.pack(fill=tk.X)
            color = COLORS["text"] if state == tk.NORMAL else COLORS["muted"]
            left = tk.Label(
                row, text=label, background=COLORS["input"], foreground=color, font=("Segoe UI", 10), padx=8, pady=3
            )
            left.pack(side=tk.LEFT)
            right = tk.Label(
                row, text=hint, background=COLORS["input"], foreground=COLORS["subtle"], font=("Segoe UI", 9), padx=8
            )
            right.pack(side=tk.RIGHT)
            self.rows[index] = (row, left, right)
            actions = {
                "play": "Create a Play action for an audio source or container.",
                "stop": "Create a Stop action that ends a matching audio event.",
                "seek to": "Create an action that jumps to a specified position in an active event.",
                "post event": "Create an action that starts another event.",
            }
            description = actions.get(label.rstrip("… .").casefold(), describe(label))
            if hint and hint != "›" and "Shortcut:" not in description:
                description += f"  Shortcut: {hint}."
            for widget in self.rows[index]:
                tip(widget, label, description)
                widget.bind("<Enter>", lambda _, index=index: self.highlight(index, expand=True))
                widget.bind("<ButtonRelease-1>", lambda _, index=index: self.invoke(index))
        window.update_idletasks()
        width, height = window.winfo_reqwidth(), window.winfo_reqheight()
        left, top = window.winfo_vrootx(), window.winfo_vrooty()
        right, bottom = left + window.winfo_vrootwidth(), top + window.winfo_vrootheight()
        if x + width > right and self.parent_menu:
            x = self.parent_menu.popup_window.winfo_rootx() - width + 1
        x, y = max(left, min(x, right - width)), max(top, min(y, bottom - height))
        window.geometry(f"{width}x{height}{x:+d}{y:+d}")
        window.bind("<Up>", lambda _: self.move(-1))
        window.bind("<Down>", lambda _: self.move(1))
        window.bind("<Return>", lambda _: self.invoke(self.index) if self.index is not None else None)
        window.bind(
            "<Right>",
            lambda _: self.invoke(self.index) if self.index is not None and self.entries[self.index][4] else None,
        )
        window.bind("<Left>", lambda _: self.close_submenu())
        window.bind("<Escape>", lambda _: self.root_menu().destroy())
        window.deiconify()
        if not self.parent_menu:
            window.focus_set()
            window.grab_set()
            window.bind("<ButtonPress-1>", self.dismiss_outside)
            window.bind("<ButtonPress-3>", self.dismiss_outside)

    def close_submenu(self):
        if self.parent_menu:
            self.destroy()
            self.parent_menu.child = None
            self.parent_menu.popup_window.focus_set()

    def dismiss_outside(self, click):
        widget = self.owner.winfo_containing(click.x_root, click.y_root)
        if not widget or not str(widget).startswith(str(self.popup_window) + "."):
            self.destroy()


class VariantDialog(FieldsDialog):
    def __init__(
        self, parent, sources, action, layer, asset_name=None, controllers=GAME_CONTROLLERS, controller_ranges=None
    ):
        self.sources = sorted(sources)
        variants = layer["variants"]
        self.pool = dict(zip(variants, layer.get("weights", [100] * len(variants))))
        self.kind = layer.get("kind", "sequence" if layer.get("selection") == "sequence" else "random")
        self.states = dict(zip(variants, layer.get("states", variants)))
        self.controller_ranges = {**BUILTIN_SWITCH_RANGES, **(controller_ranges or {})}
        labels = {mode: label for label, mode in VARIANT_MODES.items()}
        fields = []
        if self.kind == "random":
            fields.append(("mode", "Selection", labels[layer.get("selection", "random")], tuple(VARIANT_MODES)))
        elif self.kind in ("switch", "blend"):
            fields.append(("controller", "Game parameter", layer.get("controller", "CodeValue"), controllers))
            fields += [
                ("input_min", "Input start (blank for default)", layer.get("input_min", ""), None),
                ("input_max", "Input end (blank for default)", layer.get("input_max", ""), None),
            ]
            if self.kind == "switch":
                fields.append(
                    (
                        "state_hooks",
                        "Named Apex state helper",
                        "Export" if layer.get("state_hooks") else "Off",
                        ("Off", "Export"),
                    )
                )
        elif self.kind == "property":
            fields.append(("gain", "Shared gain (dB)", layer.get("gain_db", 0), None))
        if asset_name:
            fields += loop_fields(layer.get("plays", 1))
        else:
            fields.extend(
                (
                    ("pitch", "Pitch variation (± semitones)", action.get("pitch_random_st", 0), None),
                    ("delay", "Start delay (ms)", action.get("start_delay_ms", 0), None),
                )
            )
        label = AUDIO_CHILD_TYPES[self.kind]
        super().__init__(parent, f"{label} ({asset_name})" if asset_name else label, fields, self.parse_pool)

    def body(self, parent):
        first = super().body(parent)
        frame = ttk.Frame(parent)
        frame.grid(row=len(self.fields) + 1, column=0, columnspan=2, sticky="ew", padx=8, pady=(8, 2))
        columns = {"random": ("sound", "weight"), "switch": ("sound", "state", "value")}.get(self.kind, ("sound",))
        self.pool_table = ttk.Treeview(frame, show="headings", selectmode="browse", height=7, columns=columns)
        self.pool_table.heading("sound", text="Sound", anchor="w")
        self.pool_table.column("sound", width=295)
        if self.kind == "random":
            self.pool_table.heading("weight", text="Weight", anchor="w")
            self.pool_table.column("weight", width=85)
        elif self.kind == "switch":
            self.pool_table.column("sound", width=195)
            self.pool_table.heading("state", text="State name", anchor="w")
            self.pool_table.column("state", width=145)
            self.pool_table.heading("value", text="Input value", anchor="w")
            self.pool_table.column("value", width=94)
        scrollbar = ttk.Scrollbar(frame, command=self.pool_table.yview)
        scrollbar.pack(side=tk.RIGHT, fill=tk.Y)
        self.pool_table.configure(yscrollcommand=scrollbar.set)
        self.pool_table.pack(fill=tk.BOTH, expand=True)
        tools = ttk.Frame(parent)
        tools.grid(row=len(self.fields) + 2, column=0, columnspan=2, sticky="ew", padx=8, pady=(2, 4))
        self.source = tk.StringVar(self, value=next(iter(self.sources), ""))
        self.weight = tk.StringVar(self, value="100")
        tip(
            ttk.Combobox(tools, textvariable=self.source, values=self.sources, state="readonly", width=25),
            "Source",
            "Choose a source to add to the sound pool.",
        ).pack(side=tk.LEFT)
        ttk.Button(tools, text="Add", command=self.add_source).pack(side=tk.LEFT, padx=4)
        if self.kind == "random":
            tip(
                ttk.Spinbox(tools, textvariable=self.weight, from_=1, to=255, width=5),
                "Weight",
                "Higher weights make this source more likely to play.",
            ).pack(side=tk.LEFT)
            ttk.Button(tools, text="Set Weight", command=self.set_weight).pack(side=tk.LEFT, padx=4)
        elif self.kind in ("sequence", "switch", "blend"):
            ttk.Button(tools, text="Up", command=lambda: self.move_source(-1)).pack(side=tk.LEFT, padx=4)
            ttk.Button(tools, text="Down", command=lambda: self.move_source(1)).pack(side=tk.LEFT, padx=(0, 4))
        ttk.Button(tools, text="Remove", command=self.remove_source).pack(side=tk.LEFT)
        if self.kind == "switch":
            state_tools = ttk.Frame(parent)
            state_tools.grid(row=len(self.fields) + 3, column=0, columnspan=2, sticky="ew", padx=8, pady=(0, 4))
            self.state_text = tk.StringVar(self)
            ttk.Label(state_tools, text="State name").pack(side=tk.LEFT)
            entry = tip(
                ttk.Entry(state_tools, textvariable=self.state_text),
                "State name",
                "Name the selected sound's switch state.",
            )
            entry.pack(side=tk.LEFT, padx=4)
            entry.bind("<Return>", self.apply_state_name)
            ttk.Button(state_tools, text="Set State", command=self.set_state).pack(side=tk.LEFT)
            for key in ("controller", "input_min", "input_max", "state_hooks"):
                self.entries[key].trace_add("write", self.refresh_switch_values)
        self.pool_table.bind("<<TreeviewSelect>>", self.select_source)
        self.render_pool()
        return first

    def render_pool(self, selected=None):
        self.pool_table.delete(*self.pool_table.get_children())
        values = self.switch_values() if self.kind == "switch" else ()
        for sound, weight in self.pool.items():
            columns = (
                (sound, self.states.get(sound, sound), next(values, "")) if self.kind == "switch" else (sound, weight)
            )
            self.pool_table.insert("", "end", iid=sound, values=columns)
        if selected in self.pool:
            self.pool_table.selection_set(selected)
            self.pool_table.see(selected)

    def select_source(self, _):
        selection = self.pool_table.selection()
        if selection and selection[0] in self.pool:
            self.weight.set(str(self.pool[selection[0]]))
            if self.kind == "switch":
                self.state_text.set(self.states.get(selection[0], selection[0]))

    def switch_values(self):
        try:
            values = {key: entry.get() for key, entry in self.entries.items()}
            name = values["controller"]
            profile = (name, *self.controller_ranges[name])
            limits = {key: float(values[key]) for key in ("input_min", "input_max") if values[key]}
            low, high = switch_input_range(limits, profile, number, name)
            if name == "CodeValue" and values["state_hooks"] == "Export":
                centers = list(codevalue_state_centers(low, high, list(self.pool), name))
            else:
                edges = switch_band_edges(low, high, len(self.pool))
                centers = [(start + end) / 2 for start, end in zip(edges, edges[1:])]
            return (f"{value:.8g}" for value in centers)
        except (KeyError, ValueError):
            return iter(())

    def refresh_switch_values(self, *_):
        values = self.switch_values()
        for sound in self.pool:
            self.pool_table.set(sound, "value", next(values, ""))

    def apply_state_name(self, _):
        self.set_state()
        return "break"

    def set_state(self):
        selection = self.pool_table.selection()
        if not selection:
            return
        sound = selection[0]
        try:
            state = state_name(self.state_text.get().strip())
            if any(
                state.casefold() == self.states.get(other, other).casefold() for other in self.pool if other != sound
            ):
                raise ValueError("This state name is already assigned to a sound.")
            self.states[sound] = state
            self.pool_table.set(sound, "state", state)
            self.error.configure(text="")
        except ValueError as error:
            self.error.configure(text=str(error))

    def add_source(self):
        sound = self.source.get()
        if sound in self.sources:
            if self.kind == "switch" and sound not in self.pool:
                self.states[sound] = new_state_name(sound, self.states.values())
            self.pool.setdefault(sound, 100)
            self.render_pool(sound)

    def set_weight(self):
        selection = self.pool_table.selection()
        if selection:
            try:
                self.pool[selection[0]] = whole_input(self.weight.get(), 1, 255, "Weight")
                self.render_pool(selection[0])
                self.error.configure(text="")
            except ValueError as error:
                self.error.configure(text=str(error))

    def remove_source(self):
        selection = self.pool_table.selection()
        if selection:
            self.pool.pop(selection[0], None)
            self.states.pop(selection[0], None)
            self.render_pool()

    def move_source(self, direction):
        selection = self.pool_table.selection()
        if selection:
            names = list(self.pool)
            index = names.index(selection[0])
            shifted = index + direction
            if 0 <= shifted < len(names):
                names.insert(shifted, names.pop(index))
                self.pool = {name: self.pool[name] for name in names}
                self.render_pool(selection[0])

    def parse_pool(self, values):
        mode = VARIANT_MODES[values["mode"]] if self.kind == "random" else self.kind
        count = len(self.pool)
        limit = 8 if self.kind in ("property", "blend") else (64 if mode == "random" else 32)
        minimum = 0 if "loop_mode" in values else 1
        if not minimum <= count <= limit:
            raise ValueError(f"This selection mode needs {minimum} to {limit} sounds in the pool.")
        if any(sound not in self.sources for sound in self.pool):
            raise ValueError("Remove or replace missing sounds in the pool.")
        pool = dict(variants=list(self.pool))
        if self.kind == "random":
            pool.update(weights=list(self.pool.values()), selection=mode)
        if "loop_mode" in values:
            pool["kind"] = self.kind
            if self.kind in ("switch", "blend"):
                pool["controller"] = values["controller"]
                for key in ("input_min", "input_max"):
                    if values[key]:
                        pool[key] = numeric_input(values[key], -100_000, 100_000, "Input range")
                if "input_min" in pool and "input_max" in pool and pool["input_min"] >= pool["input_max"]:
                    raise ValueError("Input end must exceed input start.")
            if self.kind == "switch":
                states = dict(self.states)
                selection = self.pool_table.selection()
                if selection:
                    states[selection[0]] = state_name(self.state_text.get().strip())
                pool["states"] = [states.get(sound, sound) for sound in self.pool]
                pool["state_hooks"] = values["state_hooks"] == "Export"
                validate_states("Switch Container", pool)
                controller = pool["controller"]
                if controller not in self.controller_ranges:
                    raise ValueError("Choose a registered game parameter.")
                profile = (controller, *self.controller_ranges[controller])
                low, high = switch_input_range(pool, profile, number, "Switch Container")
                if pool["state_hooks"]:
                    list(codevalue_state_centers(low, high, pool["states"], "Switch Container"))
            if self.kind == "property":
                pool["gain_db"] = numeric_input(values["gain"], -96, 12, "Shared gain")
            pool["plays"] = plays_from_loop(values["loop_mode"], values["repeats"])
            return pool, {}
        if self.kind == "sequence":
            pool["selection"] = "sequence"
        return pool, dict(
            pitch_random_st=numeric_input(values["pitch"], 0, 24, "Pitch variation"),
            start_delay_ms=numeric_input(values["delay"], 0, 600_000, "Start delay"),
        )


class AuthoringTool:
    def __init__(self, window, *, embedded=False):
        self.window = window
        self.embedded = embedded
        self.embedded_dormant = False
        self.sources = {}
        self.containers = {}
        self.audio_folders = {}
        self.audio_parents = {}
        self.audio_properties = {}
        self.color_tags = {}
        self.source_kinds = {}
        self.source_processing = {}
        self.preview_executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="audio-preview")
        self.stock_preview_executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="stock-preview")
        self.stock_source_executor = ThreadPoolExecutor(max_workers=2, thread_name_prefix="stock-source")
        self.waveform_executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="waveform")
        self.inspector_waveform_executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="inspector-waveform")
        self.stock_preloader = StockPreloader(self.stock_source_executor)
        self.preview_output = None
        self.preview_job = None
        self.preview_tick = None
        self.preview_id = 0
        self.preview_elapsed = 0.0
        self.stock_preview_anchor = None
        self.preview_name = None
        self.preview_offset = 0.0
        self.preview_loop_region = None
        self.preview_limited = False
        self.native_preview = None
        self.native_preview_state = None
        self.preview_event_request = None
        self.preview_stock_key = None
        self.stock_session_job = None
        self.stock_session_key = None
        self.stock_session_cancel = None
        self.stock_source_cache = OrderedDict()
        self.stock_source_prefetch = None
        self.preview_quiet_job = None
        self.pending_source_cache_key = None
        self.preview_stock_source = False
        self.preview_stock_fallback = None
        self.preview_stock_fallback_queued = False
        self.stock_browser = None
        self.preview_meter = {}
        self.preview_master_gain = 0.0
        self.pending_preview_gains = {}
        self.preview_room = tk.StringVar(value=ROOM_LABELS["dry"])
        self.stock_project_path = None
        self.events = {}
        self.dsp = {"irs": {}, "buses": {}}
        self.project_controls = {"controllers": {}, "voices": {}, "game_bindings": {}}
        self.selected_dsp = tk.StringVar()
        self.dsp_clipboard = None
        self.active_event = None
        self.explorer_menu = None
        self.last_export = None
        self.source_drag = None
        self.explorer_name_entry = None
        self.manifest_path = None
        self.recent_projects = RecentProjects()
        self.workspace_layout_file = self.recent_projects.path.with_name("workspace-layout.json")
        self.workspace_layout = self.read_workspace_layout()
        # One setting for every view that lists events, kept in the workspace layout.
        self.hide_silent_events = tk.BooleanVar(value=self.workspace_layout.get("hide_silent_events") is True)
        self.hide_silent_events.trace_add("write", self.hide_silent_changed)
        self.audio_preview_settings = PreviewAudioSettings(self)
        self.workspace_dividers = self.workspace_layout.get("dividers")
        if not isinstance(self.workspace_dividers, dict):
            self.workspace_dividers = {}
        self.window_size = (1420, 850)
        self.window_maximized = self.workspace_layout.get("maximized") is True
        self.project_overview = None
        self.project_caption = tk.StringVar(value="Unsaved project")
        self.bank = tk.StringVar(value="custom_foley")
        self.ship = tk.StringVar(value=str(DEFAULT_SHIP))
        self.season = tk.StringVar(value=audio_profiles.default_profile()["label"])
        self.profile_audio_paths = {self.season.get(): str(DEFAULT_SHIP)}
        self.event_name = tk.StringVar()
        self.status = tk.StringVar(value="Add an audio source, then create an event.")
        self.title = tk.StringVar(value="Event actions")
        window.title(APP_NAME)
        if not embedded:
            window.minsize(1120, 670)
        size = self.workspace_layout.get("window_size")
        if isinstance(size, list) and len(size) == 2 and all(type(value) is int and value > 0 for value in size):
            self.window_size = tuple(
                max(minimum, min(value, screen))
                for value, minimum, screen in zip(
                    size, window.minsize(), (window.winfo_screenwidth(), window.winfo_screenheight())
                )
            )
        if not embedded:
            window.geometry(f"{self.window_size[0]}x{self.window_size[1]}")
        if self.window_maximized and not embedded:
            window.state("zoomed")
        window.configure(background=COLORS["background"])
        self.configure_styles()
        self.hover_help = HoverHelp(window, COLORS)
        self.make_widgets()
        self.panel_layout = PanelLayout(self)
        self.refresh()
        self.project_snapshot = self.project_signature()
        # Space press is the rv.transport.play_stop action (reaudition_actions); release stays here.
        window.bind_class("PreviewTransport", "<KeyRelease-space>", self.preview_space_release)
        window.bind_all("<FocusIn>", self.bind_preview_focus, add="+")
        install_actions(self)  # customisable shortcuts, custom actions and mouse modifiers
        window.protocol("WM_DELETE_WINDOW", self.close)
        window.bind("<Configure>", self.track_workspace_window, add="+")
        self.restore_workspace_tabs()
        self.authoring_split.bind("<Map>", self.queue_workspace_restore)
        self.show_authoring()

    def configure_styles(self):
        style = ttk.Style(self.window)
        style.theme_use("clam")
        c = COLORS
        style.configure(
            ".",
            font=("Segoe UI", 10),
            background=c["background"],
            foreground=c["text"],
            bordercolor=c["line"],
            lightcolor=c["line"],
            darkcolor=c["line"],
            focuscolor=c["accent"],
            troughcolor=c["input"],
            selectbackground=c["selection"],
            selectforeground=c["selection_text"],
            arrowcolor=c["subtle"],
        )
        for field in ("TEntry", "TCombobox", "TSpinbox"):
            style.configure(
                field,
                fieldbackground=c["input"],
                background=c["panel"],
                padding=(9, 6),
                insertcolor=c["text"],
                borderwidth=1,
            )
            style.map(
                field,
                fieldbackground=[("disabled", c["panel"]), ("readonly", c["input"])],
                foreground=[("disabled", c["muted"]), ("readonly", c["text"])],
                bordercolor=[("focus", c["accent"])],
                background=[("active", c["hover"])],
            )
        style.configure(
            "TCheckbutton",
            indicatorbackground=c["input"],
            indicatorforeground=c["accent"],
            indicatormargin=(0, 0, 6, 0),
            padding=3,
        )
        style.map(
            "TCheckbutton",
            indicatorbackground=[("selected", c["selection"])],
            indicatorforeground=[("selected", c["selection_text"])],
        )
        style.configure("TButton", background=c["panel"], padding=(11, 6), borderwidth=1, relief="flat")
        style.map(
            "TButton",
            background=[("pressed", c["selection"]), ("active", c["hover"])],
            foreground=[("disabled", c["muted"]), ("pressed", c["selection_text"])],
        )
        style.configure("Spatial.TButton", font=("Segoe UI Semibold", 10), padding=(8, 9))
        style.configure("Window.TButton", font=("Segoe UI Semibold", 10), padding=(13, 8))
        for name, background, foreground in (
            ("Navigation.TButton", c["panel"], c["text"]),
            ("NavigationActive.TButton", c["selection"], c["selection_text"]),
        ):
            style.configure(
                name,
                font=("Segoe UI Semibold", 10),
                padding=(13, 8),
                relief="flat",
                borderwidth=0,
                background=background,
                foreground=foreground,
                bordercolor=background,
                lightcolor=background,
                darkcolor=background,
            )
            style.layout(
                name,
                [
                    (
                        "Button.border",
                        {
                            "sticky": "nswe",
                            "children": [
                                (
                                    "Button.padding",
                                    {"sticky": "nswe", "children": [("Button.label", {"sticky": "nswe"})]},
                                )
                            ],
                        },
                    )
                ],
            )
            hover = c["accent_hover"] if name == "NavigationActive.TButton" else c["hover"]
            pressed = c["accent_pressed"] if name == "NavigationActive.TButton" else c["selection"]
            style.map(
                name,
                background=[("pressed", pressed), ("active", hover)],
                foreground=[("disabled", c["muted"]), ("pressed", c["selection_text"])],
                bordercolor=[("pressed", pressed), ("active", hover)],
                lightcolor=[("pressed", pressed), ("active", hover)],
                darkcolor=[("pressed", pressed), ("active", hover)],
            )
        style.configure("InlineName.TEntry", padding=(4, 1))
        style.configure(
            "Preview.Horizontal.TProgressbar",
            background=c["selection"],
            troughcolor=c["input"],
            bordercolor=c["line"],
            lightcolor=c["selection"],
            darkcolor=c["selection"],
        )
        style.configure(
            "Inspector.Toolbutton",
            padding=(6, 4),
            anchor="center",
            relief="flat",
            background=c["input"],
            foreground=c["text"],
        )
        style.map(
            "Inspector.Toolbutton",
            background=[("selected", c["selection"]), ("active", c["hover"])],
            foreground=[("selected", c["selection_text"])],
        )
        style.configure(
            "Export.TButton",
            background=c["selection"],
            foreground=c["selection_text"],
            padding=(15, 7),
            bordercolor=c["accent"],
            lightcolor=c["accent"],
            darkcolor=c["accent"],
        )
        style.map("Export.TButton", background=[("pressed", c["accent_pressed"]), ("active", c["accent_hover"])])
        style.configure("Workspace.TNotebook", borderwidth=0, tabmargins=(0, 0, 0, 0))
        style.layout("Workspace.TNotebook.Tab", [])
        style.configure("Treeview", fieldbackground=c["input"], background=c["input"], rowheight=26, borderwidth=0)
        style.configure("Explorer.Treeview", rowheight=34)
        style.configure(
            "Treeview.Heading",
            background=c["panel"],
            foreground=c["subtle"],
            font=("Segoe UI Semibold", 9),
            padding=(8, 6),
            relief="flat",
        )
        style.map("Treeview", background=[("selected", c["selection"])], foreground=[("selected", c["selection_text"])])
        style.layout(
            "Vertical.TScrollbar",
            [
                (
                    "Vertical.Scrollbar.trough",
                    {"sticky": "ns", "children": [("Vertical.Scrollbar.thumb", {"expand": "1", "sticky": "nswe"})]},
                )
            ],
        )
        style.configure(
            "Vertical.TScrollbar",
            background="#555555",
            troughcolor=c["input"],
            bordercolor=c["input"],
            lightcolor="#555555",
            darkcolor="#555555",
            borderwidth=0,
            arrowsize=8,
            relief="flat",
        )
        style.map(
            "Vertical.TScrollbar",
            background=[("pressed", "#818181"), ("active", "#686868")],
            lightcolor=[("pressed", "#818181"), ("active", "#686868")],
            darkcolor=[("pressed", "#818181"), ("active", "#686868")],
        )
        style.configure("Card.TFrame", background=c["panel"])
        style.configure("Card.TLabel", background=c["panel"])
        style.configure("Heading.TLabel", font=("Segoe UI Semibold", 20))
        style.configure("Page.TLabel", font=("Segoe UI Semibold", 17))
        style.configure("Section.TLabel", font=("Segoe UI Semibold", 11))
        style.configure("Quiet.TLabel", foreground=COLORS["subtle"])
        style.configure("Meta.TLabel", foreground=c["subtle"], font=("Segoe UI", 9))
        for option, value in (
            ("background", c["panel"]),
            ("foreground", c["text"]),
            ("selectBackground", c["selection"]),
            ("selectForeground", c["selection_text"]),
            ("font", ("Segoe UI", 10)),
        ):
            self.window.option_add(f"*TCombobox*Listbox.{option}", value)

    def make_widgets(self):
        root = ttk.Frame(self.window, padding=(24, 18))
        root.pack(fill=tk.BOTH, expand=True)
        header = ttk.Frame(root)
        header.pack(fill=tk.X, pady=(0, 15))
        ttk.Label(header, text=APP_NAME, style="Heading.TLabel").pack(side=tk.LEFT, padx=(0, 13))
        self.toolbar_menu(header, "Project", self.project_menu)
        self.toolbar_menu(header, "Banks", self.bank_menu)
        season = ttk.Combobox(
            header,
            textvariable=self.season,
            values=audio_profiles.labels(),
            state='readonly',
            width=max(map(len, audio_profiles.labels())),
        )
        tip(
            season,
            'Game / season',
            'Select the Miles runtime and file-format profile. Each game retains its own audio directory.',
        ).pack(side=tk.LEFT, padx=(8, 4))
        season.bind('<<ComboboxSelected>>', self.change_audio_profile)
        self.active_audio_profile = self.season.get()
        ttk.Separator(header, orient=tk.VERTICAL).pack(side=tk.LEFT, fill=tk.Y, padx=(3, 5), pady=5)
        launchers = ttk.Frame(header)
        launchers.pack(side=tk.LEFT)
        windows = (
            (
                "Authoring",
                AuthoringTool.show_authoring,
                "Edit audio sources, events, mixer definitions and bank settings.",
            ),
            ("Hierarchy", show_hierarchy, "Browse native buses, DSP, controllers, voice classes and event folders."),
            ("Mixer", show_mixer, "Open bus faders and live meters."),
            ("Routing Matrix", show_routing_matrix, "View event, bus, send, and sidechain routing."),
            ("Bank Browser", AuthoringTool.open_stock_browser, "Find and audition events in an existing Miles bank."),
            ("Live Apex Testing", show_apex_live, "Audition loaded events through the local Apex SDK."),
        )
        self.navigation_buttons = {}
        for label, factory, description in windows:
            button = ttk.Button(
                launchers,
                text=label,
                style="Navigation.TButton",
                command=lambda factory=factory, label=label: self.open_audio_view(factory, navigation=label),
            )
            self.navigation_buttons[label] = button
            tip(button, label, description).pack(side=tk.LEFT, padx=(6, 0))
        self.highlight_navigation("Authoring")
        tip(
            ttk.Label(header, textvariable=self.project_caption, style="Meta.TLabel", width=24, anchor=tk.E),
            "Current project",
            self.project_caption.get,
        ).pack(side=tk.RIGHT, padx=(10, 0))

        config = self.authoring_config = ttk.Frame(root)
        config.pack(fill=tk.X, pady=(0, 18))
        ttk.Label(config, text="Bank name", style="Meta.TLabel").grid(row=0, column=0, sticky="w")
        tip(
            ttk.Entry(config, textvariable=self.bank, width=20),
            "Bank name",
            "Name for the exported Miles bank and its streams.",
        ).grid(row=0, column=1, padx=(8, 24), sticky="w")
        ttk.Label(config, text="Miles audio folder", style="Meta.TLabel").grid(row=0, column=2, sticky="w")
        tip(
            ttk.Entry(config, textvariable=self.ship),
            "Miles audio folder",
            "Path to the selected installation’s audio/ship directory.",
        ).grid(row=0, column=3, padx=8, sticky="ew")
        ttk.Button(config, text="Browse", command=self.choose_ship).grid(row=0, column=4)
        config.columnconfigure(3, weight=1)

        main_view = self.main_view = ttk.Frame(root)
        main_view.pack(fill=tk.BOTH, expand=True)
        # Authoring and the tool pages are stacked in main_view and switched by
        # stacking order only, so neither is unmapped or re-laid out on a view change.
        self.tool_view = ttk.Frame(main_view)
        self.tool_view.place(x=0, y=0, relwidth=1, relheight=1)
        self.tool_content = ttk.Frame(self.tool_view)
        self.tool_content.pack(fill=tk.BOTH, expand=True)
        self.active_tool = None
        self.authoring_split = ttk.Panedwindow(main_view, orient=tk.HORIZONTAL)
        self.authoring_split.place(x=0, y=0, relwidth=1, relheight=1)
        self.mixer_dock = ttk.Frame(self.authoring_split, width=MIXER_DOCK_DEFAULT)
        self.mixer_dock.pack_propagate(False)
        self.mixer_layout_file = self.recent_projects.path.with_name("mixer-layout.json")
        self.mixer_dock_width, self.mixer_was_open = self.read_mixer_layout()
        self.mixer_drag_origin = None
        self.authoring_split.bind("<ButtonPress-1>", self.begin_mixer_dock_resize, add="+")
        self.authoring_split.bind("<B1-Motion>", self.drag_mixer_dock, add="+")
        self.authoring_split.bind("<ButtonRelease-1>", self.finish_mixer_dock_resize, add="+")
        body = ttk.Panedwindow(self.authoring_split, orient=tk.HORIZONTAL)
        self.authoring_split.add(body, weight=1)
        library = ttk.Frame(body, padding=(9, 7, 9, 8), width=EXPLORER_DEFAULT)
        body.add(library, weight=0)
        ttk.Label(library, text="Project Explorer", style="Section.TLabel").pack(anchor="w", pady=(0, 7))
        self.explorer_filter = tk.StringVar()
        search = self.explorer_search = ttk.Entry(library, textvariable=self.explorer_filter, width=19)
        tip(search, "Filter", "Filter the Project Explorer by audio object or event name.")
        search.pack(fill=tk.X, pady=(0, 7))
        ttk.Label(library, text="Filter sources and events", style="Meta.TLabel").pack(anchor="w", pady=(0, 5))
        tree_area = ttk.Frame(library)
        tree_area.pack(fill=tk.BOTH, expand=True)
        self.explorer = ttk.Treeview(tree_area, show="tree", selectmode="browse", style="Explorer.Treeview")
        self.explorer.tag_configure("section", font=("Segoe UI Semibold", 10))
        self.explorer_divider = tk.Frame(self.explorer, background=COLORS["panel"], borderwidth=0)
        tip(self.explorer, "Project Explorer", "Select an object to inspect it. Right-click for actions.")
        self.explorer.column("#0", width=EXPLORER_DEFAULT - 46, minwidth=100)
        scrollbar = ttk.Scrollbar(tree_area, command=self.explorer.yview)
        scrollbar.pack(side=tk.RIGHT, fill=tk.Y)

        def scroll_changed(first, last):
            scrollbar.set(first, last)
            self.position_explorer_name()
            self.position_explorer_divider()

        self.explorer.configure(yscrollcommand=scroll_changed)
        self.explorer.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.explorer.bind("<Configure>", lambda _: self.position_explorer_name())
        self.explorer.bind("<Configure>", lambda _: self.position_explorer_divider(), add="+")
        for event in ("<<TreeviewOpen>>", "<<TreeviewClose>>"):
            self.explorer.bind(event, lambda _: self.explorer.after_idle(self.position_explorer_divider))
        self.explorer.bind("<<TreeviewSelect>>", self.select_event)
        self.explorer.bind("<ButtonPress-1>", self.start_source_drag)
        self.explorer.bind("<B1-Motion>", self.move_source_drag)
        self.explorer.bind("<ButtonRelease-1>", self.finish_source_drag)
        self.explorer.bind("<Double-1>", self.open_explorer_asset)
        self.explorer.bind("<Button-3>", self.open_explorer_menu)
        self.explorer.bind("<Shift-F10>", self.open_explorer_menu)
        self.explorer_filter.trace_add("write", lambda *_: self.schedule_explorer_filter())
        source_row = ttk.Frame(library)
        source_row.pack(fill=tk.X, pady=(8, 5))
        ttk.Button(source_row, text="Add Audio", command=self.add_source).pack(side=tk.LEFT)
        self.toolbar_menu(
            source_row,
            "New Child",
            lambda button: self.new_audio_child_menu(button, self.current_audio_folder()),
            side=tk.RIGHT,
        )
        event_row = ttk.Frame(library)
        event_row.pack(fill=tk.X)
        name = ttk.Entry(event_row, textvariable=self.event_name, width=11)
        name.pack(side=tk.LEFT, expand=True, fill=tk.X, padx=(0, 4))
        tip(name, "Event name", "Enter a name for a new event.")
        name.bind("<Return>", lambda _: self.add_event())
        ttk.Button(event_row, text="Add Event", command=self.add_event).pack(side=tk.RIGHT)

        studio = ttk.Panedwindow(body, orient=tk.VERTICAL)
        body.add(studio, weight=4)
        self.workspace_splits = {"authoring": body, "bank_contents": studio}
        workspace = ttk.Frame(studio)
        studio.add(workspace, weight=4)
        navigation = tk.Frame(workspace, background=COLORS["background"])
        navigation.pack(fill=tk.X)
        tabs = ttk.Notebook(workspace, style="Workspace.TNotebook")
        tabs.pack(fill=tk.BOTH, expand=True)
        editor = ttk.Frame(tabs, padding=(10, 9))
        self.editor_tab, self.workspace_tabs = editor, tabs
        dsp_page = ttk.Frame(tabs, padding=(10, 9))
        self.dsp_tab = dsp_page
        controls_page = ttk.Frame(tabs, padding=(10, 9))
        self.controls_tab = controls_page
        transition_page = ttk.Frame(tabs, padding=(10, 9))
        self.music_transitions = MusicTransitions(self, transition_page)
        contents = ttk.Frame(tabs, padding=(10, 7))
        self.workspace_pages = {
            "events": editor,
            "dsp": dsp_page,
            "controls": controls_page,
            "transitions": transition_page,
            "bank": contents,
        }
        self.add_navigation(
            navigation,
            tabs,
            (
                ("Event Editor", editor),
                ("DSP Chains", dsp_page),
                ("Project Controls", controls_page),
                ("Transitions", transition_page),
                ("Bank Contents", contents),
            ),
        )
        tabs.bind("<<NotebookTabChanged>>", self.refresh_transition_tab, add="+")

        waveform_dock = ttk.Frame(studio, height=230)
        waveform_dock.pack_propagate(False)
        studio.add(waveform_dock, weight=1)
        self.source_waveform = SourceWaveform(self, waveform_dock, COLORS)
        self.source_waveform.window.pack(fill=tk.BOTH, expand=True)
        ttk.Label(contents, text="Bank Contents", style="Section.TLabel").pack(anchor="w", pady=(0, 5))
        self.bank_contents = ttk.Treeview(
            contents, show="headings", selectmode="browse", height=4, columns=("event", "actions", "binding")
        )
        for column, heading, width in (
            ("event", "Event", 220),
            ("actions", "Actions", 70),
            ("binding", "Game input", 122),
        ):
            self.bank_contents.heading(column, text=heading, anchor="w")
            self.bank_contents.column(column, width=width, minwidth=50, stretch=column == "event")
        tip(self.bank_contents, "Bank Contents", "Select an event to open it in the Event Editor.")
        self.bank_contents.pack(fill=tk.BOTH, expand=True)
        self.bank_contents.bind("<<TreeviewSelect>>", self.select_bank_event)
        for tree in (self.explorer, self.bank_contents):
            for name, foreground in ORGANIZATION_COLORS.items():
                tree.tag_configure(name, foreground=foreground)

        inspector = ttk.Frame(body, width=395)
        body.add(inspector, weight=2)
        self.property_inspector = PropertyInspector(self, inspector, COLORS, FieldsDialog)
        event_header = ttk.Frame(editor)
        event_header.pack(fill=tk.X)
        ttk.Label(event_header, textvariable=self.title, style="Page.TLabel").pack(side=tk.LEFT)
        self.show_action_json = tk.BooleanVar()
        ttk.Checkbutton(
            event_header, text="Advanced JSON", variable=self.show_action_json, command=self.toggle_action_editor
        ).pack(side=tk.RIGHT)
        tools = ttk.Frame(editor)
        tools.pack(fill=tk.X, pady=(7, 8))
        self.toolbar_menu(tools, "New Event", lambda button: self.event_templates_menu(button))
        self.toolbar_menu(tools, "Add Action", self.action_toolbar_menu)
        self.toolbar_menu(tools, "Actions", self.action_edit_menu)
        self.action_apply = ttk.Button(tools, text="Apply JSON", command=self.apply)
        spatial_tools = ttk.Frame(editor)
        spatial_tools.pack(fill=tk.X, pady=(0, 8))
        for label, factory in (
            ("Spatialization", self.spatial_menu),
            ("Attenuation", self.attenuation_menu),
            ("Occlusion", self.occlusion_menu),
            ("Sends", self.sends_menu),
        ):
            self.toolbar_menu(spatial_tools, label, factory, style="Spatial.TButton", fill=True)
        action_body = ttk.Frame(editor)
        action_body.pack(fill=tk.BOTH, expand=True, pady=(4, 0))
        self.action_table_panel = ttk.Frame(action_body)
        self.action_json_panel = ttk.Frame(action_body)
        self.action_table_panel.place(relwidth=1, relheight=1)
        self.editor = self.text_editor(self.action_json_panel)
        self.action_table = ttk.Treeview(
            self.action_table_panel,
            show="headings",
            selectmode="browse",
            columns=("number", "kind", "source", "routing"),
        )
        for column, heading, width, stretch in (
            ("number", "#", 34, False),
            ("kind", "Action", 84, False),
            ("source", "Source or target", 140, True),
            ("routing", "Routing", 110, True),
        ):
            self.action_table.heading(column, text=heading, anchor="w")
            self.action_table.column(column, width=width, stretch=stretch, minwidth=30, anchor="w")
        tip(self.action_table, "Event actions", "Select an action to inspect it or double-click to edit it.")
        self.action_table.pack(fill=tk.BOTH, expand=True)
        self.action_table.bind("<<TreeviewSelect>>", self.open_action_spatial)
        self.action_table.bind("<ButtonRelease-1>", self.open_action_spatial)
        self.action_table.bind("<Double-1>", self.edit_event_action)
        self.action_empty = ttk.Label(self.action_table_panel, style="Quiet.TLabel", anchor="center")
        self.toggle_action_editor()

        dsp_header = ttk.Frame(dsp_page)
        dsp_header.pack(fill=tk.X, pady=(0, 9))
        ttk.Label(dsp_header, text="DSP chains", style="Page.TLabel").pack(side=tk.LEFT)
        self.show_dsp_json = tk.BooleanVar()
        ttk.Checkbutton(
            dsp_header, text="Advanced JSON", variable=self.show_dsp_json, command=self.toggle_dsp_editor
        ).pack(side=tk.RIGHT)
        selectors = ttk.Frame(dsp_page)
        selectors.pack(fill=tk.X, pady=(0, 8))
        ttk.Label(selectors, text="Bus").pack(side=tk.LEFT)
        self.bus_box = ttk.Combobox(selectors, textvariable=self.selected_dsp, width=15, state="readonly")
        tip(self.bus_box, "DSP bus", "Choose which bus’s effects to edit.")
        self.bus_box.pack(side=tk.LEFT, padx=(6, 8))
        self.bus_box.bind("<<ComboboxSelected>>", lambda _: self.render_dsp_table())
        ttk.Button(selectors, text="Add Bus", command=self.add_dsp_bus).pack(side=tk.LEFT)
        ttk.Button(selectors, text="Bus Settings…", command=self.edit_dsp_bus).pack(side=tk.LEFT, padx=(6, 0))
        ttk.Button(selectors, text="Remove Bus", command=self.remove_dsp_bus).pack(side=tk.LEFT, padx=(6, 0))
        self.make_dsp_effect_toolbar(dsp_page)
        dsp_body = ttk.Frame(dsp_page)
        dsp_body.pack(fill=tk.BOTH, expand=True)
        self.dsp_table_panel = ttk.Frame(dsp_body)
        self.dsp_json_panel = ttk.Frame(dsp_body)
        self.dsp_table_panel.place(relwidth=1, relheight=1)
        self.dsp_editor = self.text_editor(self.dsp_json_panel)
        effect_list = self.dsp_effect_list = ttk.Frame(self.dsp_table_panel)
        effect_list.pack(side=tk.TOP, fill=tk.BOTH, expand=True)
        self.dsp_table = ttk.Treeview(
            effect_list, show="headings", selectmode="browse", columns=("path", "effect", "settings", "mix")
        )
        for key, label, width, stretch in (
            ("path", "Path", 50, False),
            ("effect", "Effect", 155, False),
            ("settings", "Parameters", 180, True),
            ("mix", "Wet / dry", 110, False),
        ):
            self.dsp_table.heading(key, text=label, anchor="w")
            self.dsp_table.column(key, width=width, minwidth=60, stretch=stretch)
        tip(self.dsp_table, "DSP chain", "Select an effect to see its settings. Right-click to add or edit effects.")
        self.dsp_table.pack(fill=tk.BOTH, expand=True)
        self.dsp_table.bind("<Double-1>", lambda _: self.edit_dsp_effect())
        self.dsp_table.bind("<Button-3>", self.open_dsp_chain_menu)
        self.dsp_table.bind("<Shift-F10>", self.open_dsp_chain_menu)
        self.dsp_table.bind("<<TreeviewSelect>>", lambda _: self.show_dsp_effect_settings())
        self.dsp_empty = ttk.Label(effect_list, style="Quiet.TLabel")
        self.dsp_empty.bind("<Button-3>", self.open_dsp_chain_menu)
        self.dsp_settings = ttk.Frame(self.dsp_table_panel, padding=(7, 5))
        self.dsp_settings.pack_propagate(False)
        self.dsp_table_panel.bind(
            "<Configure>", lambda event: self.dsp_settings.configure(height=max(1, min(185, event.height // 2)))
        )
        self.dsp_settings_canvas = tk.Canvas(
            self.dsp_settings, height=137, background=COLORS["background"], highlightthickness=0
        )
        settings_scroll = ttk.Scrollbar(self.dsp_settings, command=self.dsp_settings_canvas.yview)
        settings_scroll.pack(side=tk.RIGHT, fill=tk.Y)
        self.dsp_settings_canvas.configure(yscrollcommand=settings_scroll.set)
        self.dsp_settings_canvas.pack(fill=tk.BOTH, expand=True)
        self.dsp_settings_form = ttk.Frame(self.dsp_settings_canvas)
        settings_id = self.dsp_settings_canvas.create_window(0, 0, window=self.dsp_settings_form, anchor="nw")
        self.dsp_settings_form.bind(
            "<Configure>",
            lambda _: self.dsp_settings_canvas.configure(scrollregion=self.dsp_settings_canvas.bbox("all")),
        )
        self.dsp_settings_canvas.bind(
            "<Configure>", lambda event: self.dsp_settings_canvas.itemconfigure(settings_id, width=event.width)
        )
        self.dsp_settings_effect = None
        self.render_dsp()
        self.make_spatial_editor(self.property_inspector.rtpc_page)
        control_header = ttk.Frame(controls_page)
        control_header.pack(fill=tk.X, pady=(0, 9))
        ttk.Label(control_header, text="Project controls", style="Page.TLabel").pack(side=tk.LEFT)
        self.show_project_json = tk.BooleanVar()
        ttk.Checkbutton(
            control_header, text="Advanced JSON", variable=self.show_project_json, command=self.toggle_project_editor
        ).pack(side=tk.RIGHT)
        controls = ttk.Frame(controls_page)
        controls.pack(fill=tk.X, pady=(0, 8))
        ttk.Button(controls, text="Add Controller", command=self.add_controller_definition).pack(side=tk.LEFT)
        ttk.Button(controls, text="Add Voice Class", command=self.add_voice_class).pack(side=tk.LEFT, padx=6)
        ttk.Button(controls, text="Edit…", command=self.edit_project_control).pack(side=tk.LEFT)
        ttk.Button(controls, text="Remove", command=self.remove_project_control).pack(side=tk.LEFT, padx=6)
        ttk.Button(controls, text="Apply", command=self.apply).pack(side=tk.RIGHT)
        ttk.Label(
            controls_page,
            text="Project voice limits, named voice classes, and custom controller ranges.",
            style="Quiet.TLabel",
        ).pack(anchor="w", pady=(0, 8))
        hooks = ttk.Frame(controls_page)
        hooks.pack(fill=tk.X, pady=(0, 8))
        self.game_signal = tk.StringVar(value=GAME_INPUT_LABELS["health_percent"])
        tip(
            ttk.Combobox(
                hooks,
                textvariable=self.game_signal,
                values=tuple(GAME_INPUT_LABELS.values()),
                state="readonly",
                width=24,
            ),
            "Game signal",
            "Choose a stock or custom gameplay value to feed into an event.",
        ).pack(side=tk.LEFT)
        ttk.Button(hooks, text="Bind to Selected Event…", command=self.add_game_binding).pack(side=tk.LEFT, padx=6)
        control_body = ttk.Frame(controls_page)
        control_body.pack(fill=tk.BOTH, expand=True)
        self.project_table_panel = ttk.Frame(control_body)
        self.project_table_panel.place(relwidth=1, relheight=1)
        self.project_json_panel = ttk.Frame(control_body)
        self.project_editor = self.text_editor(self.project_json_panel)
        self.control_table = ttk.Treeview(
            self.project_table_panel, show="headings", selectmode="browse", columns=("type", "name", "settings")
        )
        for field, label, width in (("type", "Type", 116), ("name", "Name", 155), ("settings", "Settings", 237)):
            self.control_table.heading(field, text=label, anchor="w")
            self.control_table.column(field, width=width, minwidth=70, stretch=field == "settings")
        scrollbar = ttk.Scrollbar(self.project_table_panel, command=self.control_table.yview)
        scrollbar.pack(side=tk.RIGHT, fill=tk.Y)
        self.control_table.configure(yscrollcommand=scrollbar.set)
        tip(self.control_table, "Project controls", "Double-click a controller, binding, or voice class to edit it.")
        self.control_table.pack(fill=tk.BOTH, expand=True)
        self.control_table.bind("<Double-1>", lambda _: self.edit_project_control())
        self.render_project_controls()
        status_bar = ttk.Frame(root)
        status_bar.pack(side=tk.BOTTOM, fill=tk.X, before=main_view)
        rule = tk.Frame(status_bar, background=COLORS["line"], height=1)
        rule.pack(fill=tk.X, pady=(11, 8))
        self.make_preview_controls(status_bar)
        ttk.Label(status_bar, textvariable=self.status, style="Meta.TLabel", wraplength=880).pack(fill=tk.X, anchor="w")

    def make_dsp_effect_toolbar(self, parent):
        bar = ttk.Frame(parent)
        bar.pack(fill=tk.X, pady=(0, 8))
        edit_actions = (
            ("Edit Effect…", self.edit_dsp_effect),
            ("Move Up", lambda: self.move_dsp_effect(-1)),
            ("Move Down", lambda: self.move_dsp_effect(1)),
            ("Apply", self.apply),
        )
        buttons = (
            self.toolbar_menu_button(bar, "+ Add Effect", self.dsp_add_menu),
            ttk.Button(bar, text="Remove Effect", command=self.remove_dsp_effect),
            self.toolbar_menu_button(bar, "Presets", self.dsp_preset_menu),
            *(ttk.Button(bar, text=label, command=command) for label, command in edit_actions),
        )

        def compact_menu(button):
            menu = self.menu(button)
            menu.add_cascade(label="Add Effect", menu=self.dsp_add_menu(menu))
            menu.add_command(label="Remove Effect", command=self.remove_dsp_effect)
            menu.add_cascade(label="Presets", menu=self.dsp_preset_menu(menu))
            for label, command in edit_actions:
                menu.add_command(label=label, command=command)
            return menu

        compact = self.toolbar_menu_button(bar, "Effects", compact_menu)
        for button in (*buttons, compact):
            button.configure(width=0)

        def reflow(event):
            gap = 6
            minimum = buttons[0].winfo_reqwidth() + gap + buttons[1].winfo_reqwidth()
            if event.width < minimum:
                for button in buttons:
                    button.place_forget()
                compact.place(x=0, y=0)
                bar.configure(height=compact.winfo_reqheight())
                return
            compact.place_forget()
            row_height = max(button.winfo_reqheight() for button in buttons)
            x = y = 0
            for button in buttons:
                width = button.winfo_reqwidth()
                if x and x + width > event.width:
                    x = 0
                    y += row_height + gap
                button.place(x=x, y=y, height=row_height)
                x += width + gap
            bar.configure(height=y + row_height)

        bar.bind("<Configure>", reflow)

    def make_preview_controls(self, parent):
        bar = ttk.Frame(parent, style="Card.TFrame", padding=(9, 6))
        bar.pack(fill=tk.X, pady=(0, 6))
        ttk.Label(bar, text="Preview", style="Card.TLabel").pack(side=tk.LEFT, padx=(0, 9))
        self.preview_icons = transport_icons(self.window, COLORS)
        self.preview_play_button = ttk.Button(
            bar, text="Play", image=self.preview_icon("play"), command=self.toggle_preview
        )
        self.preview_play_button.pack(side=tk.LEFT, padx=(0, 4))
        self.preview_stop_button = ttk.Button(
            bar, text="Stop", image=self.preview_icon("stop"), command=self.stop_active_preview, state=tk.DISABLED
        )
        self.preview_stop_button.pack(side=tk.LEFT)
        audio = ttk.Button(bar, text="Audio settings", command=self.audio_preview_settings.show)
        tip(audio, "Preview buffering", "Adjust and save event-preview buffer size and normalization lookahead.").pack(
            side=tk.RIGHT, padx=(8, 0)
        )
        room = ttk.Combobox(
            bar, textvariable=self.preview_room, state="readonly", values=tuple(ROOM_LABELS.values()), width=12
        )
        room.pack(side=tk.LEFT, padx=(8, 0))
        tip(room, "Preview room", "Audition the stock Apex Small Room or Large Room convolver, or choose Dry.")
        room.bind("<<ComboboxSelected>>", self.change_preview_room)
        volume = ttk.Frame(bar, style="Card.TFrame")
        volume.pack(side=tk.LEFT, padx=(10, 0))
        ttk.Label(volume, text="Volume", style="Card.TLabel").pack(side=tk.LEFT, padx=(0, 4))
        self.preview_volume = tk.DoubleVar(value=0)
        self.preview_volume_text = tk.StringVar(value="0 dB")
        scale = ttk.Scale(
            volume,
            from_=MIN_PREVIEW_TRIM_DB,
            to=MAX_PREVIEW_TRIM_DB,
            length=100,
            variable=self.preview_volume,
            command=self.change_preview_volume,
        )
        tip(scale, "Preview volume", "Raise or lower playback relative to its normal preview level.").pack(side=tk.LEFT)
        reset = ttk.Button(
            volume, textvariable=self.preview_volume_text, command=lambda: self.change_preview_volume(0), width=7
        )
        tip(reset, "Reset preview volume", "Restore the normal preview level.").pack(side=tk.LEFT, padx=(4, 0))
        pan = ttk.Frame(bar, style='Card.TFrame')
        pan.pack(side=tk.LEFT, padx=(8, 0))
        self.preview_pan = tk.DoubleVar(value=0.0)
        self.preview_pan_label = tk.StringVar(value='Center')
        self.preview_pan_mode = tk.StringVar(value='Stereo')
        ttk.Label(pan, text='Pan', style='Card.TLabel').pack(side=tk.LEFT)
        mode = ttk.Combobox(pan, textvariable=self.preview_pan_mode, values=('Stereo', '3D'), state='readonly', width=6)
        mode.pack(side=tk.LEFT, padx=(4, 0))
        mode.bind('<<ComboboxSelected>>', lambda _: self.change_preview_pan(self.preview_pan.get()))
        slider = ttk.Scale(
            pan, from_=-100, to=100, variable=self.preview_pan, length=85, command=self.change_preview_pan
        )
        tip(
            slider, 'Preview pan', 'Stereo pans every preview. 3D moves native spatial events around the listener.'
        ).pack(side=tk.LEFT, padx=4)
        tip(
            ttk.Button(pan, textvariable=self.preview_pan_label, width=7, command=lambda: self.change_preview_pan(0)),
            'Center preview pan',
            'Restore centered stereo balance and emitter position.',
        ).pack(side=tk.LEFT)
        self.preview_display = tk.StringVar(value="Select an audio source")
        tip(
            ttk.Label(bar, textvariable=self.preview_display, style="Card.TLabel", width=29),
            "Current preview",
            self.preview_display.get,
        ).pack(side=tk.LEFT, padx=10)
        self.preview_clock = tk.StringVar(value="0:00.00 / 0:00.00")
        tip(
            ttk.Label(bar, textvariable=self.preview_clock, style="Card.TLabel", width=22, anchor=tk.E),
            "Preview time",
            "Elapsed preview time and total preview duration.",
        ).pack(side=tk.RIGHT, padx=(9, 0))
        peaks = ttk.Frame(bar, style="Card.TFrame")
        peaks.pack(side=tk.RIGHT, padx=(7, 0))
        self.transport_peak_meter = LevelMeter(peaks, horizontal=True)
        tip(self.transport_peak_meter, "Preview peak meter", "Live output peak after preview volume.").pack(
            side=tk.LEFT
        )
        self.transport_peak_text = tk.StringVar(value="— dBFS")
        ttk.Label(peaks, textvariable=self.transport_peak_text, style="Card.TLabel", width=11, anchor=tk.E).pack(
            side=tk.LEFT
        )
        self.preview_progress = ttk.Progressbar(bar, style="Preview.Horizontal.TProgressbar")
        self.preview_seek_duration = 0.0
        self.preview_seek_bounds = None
        self.preview_seek_job = None
        self.preview_seek_target = None
        self.preview_progress.configure(cursor='hand2', takefocus=True)
        tip(self.preview_progress, "Preview position", self.preview_seek_help)
        self.preview_progress.bind('<Button-1>', self.press_preview_seek)
        self.preview_progress.bind('<B1-Motion>', self.drag_preview_seek)
        self.preview_progress.bind('<ButtonRelease-1>', self.release_preview_seek)
        self.preview_progress.bind('<Left>', lambda e: self.step_preview_seek(-5))
        self.preview_progress.bind('<Right>', lambda e: self.step_preview_seek(5))
        self.preview_progress.pack(side=tk.RIGHT, fill=tk.X, expand=True)

    def preview_seek_help(self):
        if self.preview_stock_key:
            return 'Click or drag to seek native playing layers across the full clip duration. Routing and effects remain active. Left/Right moves five seconds. Pause state is preserved.'
        return (
            'Click or drag to seek within the decoded source. Left/Right moves five seconds. Pause state is preserved.'
        )

    def press_preview_seek(self, event):
        self.preview_progress.focus_set()
        return self.drag_preview_seek(event)

    def drag_preview_seek(self, event):
        if self.preview_seek_duration <= 0:
            return 'break'
        fraction = max(0.0, min(1.0, event.x / max(1, self.preview_progress.winfo_width())))
        target = fraction * self.preview_seek_duration
        self.preview_seek_target = target
        if self.preview_seek_job is None:
            self.preview_seek_job = self.window.after(75, self.commit_preview_seek)
        return 'break'

    def release_preview_seek(self, event):
        self.drag_preview_seek(event)
        if self.preview_seek_job is not None:
            self.window.after_cancel(self.preview_seek_job)
            self.preview_seek_job = None
        self.commit_preview_seek()
        return 'break'

    def step_preview_seek(self, delta):
        if self.preview_stock_key and self.stock_preview_anchor:
            seconds = self.stock_preview_anchor[0]
        elif self.preview_output and self.preview_output.device:
            seconds = self.preview_output.timing()[0] + self.preview_offset
        else:
            return 'break'
        self.preview_seek_target = max(0, min(self.preview_seek_duration, seconds + delta))
        self.commit_preview_seek()
        return 'break'

    def commit_preview_seek(self):
        self.preview_seek_job = None
        seconds = self.preview_seek_target
        self.preview_seek_target = None
        if seconds is None:
            return
        if self.native_preview and self.native_preview_state in ('playing', 'paused'):
            self.send_native_preview('seek', seconds=seconds, preview_id=self.preview_id)
        elif (
            self.preview_output
            and self.preview_output.device
            and self.preview_output.buffer is not None
            and not self.preview_loop_region
        ):
            try:
                self.preview_offset = self.preview_output.seek(seconds)
                self.preview_elapsed = 0
                self.update_source_timeline(0, self.preview_output.timing()[1])
                if self.preview_stock_source and self.stock_browser:
                    self.stock_browser.waveform.follow(
                        self.preview_offset, playing=not self.preview_output.paused, reset=True
                    )
                elif self.source_waveform.name == self.preview_name:
                    self.source_waveform.update_cursor(self.preview_offset)
                self.update_preview_state()
                if self.preview_tick is None:
                    self.preview_tick = self.window.after(0, self.poll_preview)
            except OSError as error:
                self.stop_preview(label=str(error))

    def change_preview_pan(self, value):
        value = round(float(value))
        self.preview_pan.set(value)
        self.preview_pan_label.set('Center' if value == 0 else f'{"L" if value<0 else "R"} {abs(value)}')
        spatial = self.preview_pan_mode.get() == '3D'
        if self.preview_event_request is not None:
            self.preview_event_request['pan'] = value if spatial else 0
            self.preview_event_request['output_pan'] = 0 if spatial else value
        if getattr(self, 'preview_pan_job', None) is not None:
            self.window.after_cancel(self.preview_pan_job)
        self.preview_pan_job = self.window.after(35, self.flush_preview_pan)

    def flush_preview_pan(self):
        self.preview_pan_job = None
        spatial = self.preview_pan_mode.get() == '3D'
        value = self.preview_pan.get()
        if self.native_preview and self.native_preview_state is not None:
            self.send_native_preview('pan', value=value if spatial else 0)
            self.send_native_preview('balance', value=0 if spatial else value)
        elif self.preview_output is not None:
            try:
                self.preview_output.set_pan(0 if spatial else value)
            except OSError as error:
                self.status.set(str(error))

    def change_preview_volume(self, value):
        trim = round(float(value))
        self.preview_volume.set(trim)
        self.preview_volume_text.set(f"{trim:+d} dB" if trim else "0 dB")
        if self.native_preview and self.native_preview_state is not None:
            self.send_native_preview("trim", db=trim)
        elif self.preview_output is not None:
            self.preview_output.set_trim(trim)

    def preview_icon(self, symbol):
        return (self.preview_icons[symbol], "disabled", self.preview_icons[symbol + "_disabled"])

    def bind_preview_focus(self, event):
        widget = event.widget
        if not isinstance(widget, tk.Misc) or widget.winfo_toplevel() != self.window:
            return
        if widget.winfo_class() in ("Entry", "TEntry", "Text", "Spinbox", "TSpinbox", "TCombobox"):
            return
        tags = widget.bindtags()
        if "PreviewTransport" not in tags:
            widget.bindtags(("PreviewTransport", *tags))

    def preview_space(self, event):
        hierarchy = getattr(self, "hierarchy_view", None)
        if hierarchy is not None and self.active_tool is hierarchy.window:
            return hierarchy.audition_key(event)
        self.toggle_preview()
        return "break"

    def preview_space_release(self, event):
        hierarchy = getattr(self, "hierarchy_view", None)
        if hierarchy is not None and self.active_tool is hierarchy.window:
            return hierarchy.release_audition_key(event)

    def preview_selection(self):
        kind, name, _ = self.property_inspector.context
        if kind == "source":
            return name
        if kind == "container":
            choices = self.containers.get(name, {}).get("variants", [])
            return choices[0] if len(choices) == 1 else None
        if kind == "play":
            layers = (self.property_inspector.record() or {}).get("layers", [])
            if len(layers) == 1:
                layer = layers[0]
                if isinstance(layer, str):
                    return layer
                if "container" in layer:
                    choices = self.containers.get(layer["container"], {}).get("variants", [])
                    return choices[0] if len(choices) == 1 else None
                return layer.get("source")
        return None

    def waveform_options_changed(self):
        output = self.preview_output
        if self.preview_name == self.preview_waveform.name and (
            self.native_preview_state == 'playing' or output is not None and output.active
        ):
            paused = bool(output and output.paused)
            self.start_waveform_audition()
            if paused and self.preview_output and self.preview_output.active:
                self.preview_output.toggle()

    def start_waveform_audition(self):
        from reaudition_preview import WaveformRangeOutput

        model = self.preview_waveform
        if model.pcm is None:
            self.status.set(
                'Loop/reverse audition requires decoded source audio. Select the sound source; a native mixed-event envelope cannot be reversed.'
            )
            return
        pcm, name = model.pcm, model.name
        bounds = model.selection or (0.0, model.duration)
        reverse, loop = model.reverse_enabled.get(), model.loop_enabled.get()
        self.stop_preview()
        try:
            self.preview_output = WaveformRangeOutput()
            self.preview_output.set_pan(self.preview_pan.get() if self.preview_pan_mode.get() == 'Stereo' else 0)
            self.preview_output.set_trim(self.preview_volume.get())
            self.preview_output.play_range(pcm, bounds, reverse=reverse, loop=loop)
            self.preview_name = name
            self.preview_offset = 0
            self.preview_limited = False
            self.update_preview_state()
            self.preview_display.set(
                f"{'Looping' if loop else 'Playing'} {'reverse ' if reverse else ''}{name} (source waveform)"
            )
            self.poll_preview()
        except (OSError, ValueError) as error:
            self.stop_preview()
            self.status.set(str(error))

    def toggle_preview(self, *, from_hierarchy=False):
        model = self.preview_waveform
        if getattr(self.preview_output, 'waveform_range', False) and self.preview_output.active:
            self.preview_output.toggle()
            self.update_preview_state()
            return
        if model.loop_enabled.get() or model.reverse_enabled.get() or model.selection:
            self.start_waveform_audition()
            return
        hierarchy = getattr(self, 'hierarchy_view', None)
        if not from_hierarchy and hierarchy is not None and self.active_tool is hierarchy.window:
            hierarchy.toggle_source()
            return
        if self.native_preview and self.native_preview_state in ("playing", "paused"):
            self.send_native_preview("resume" if self.native_preview_state == "paused" else "pause")
            return
        if self.preview_output and self.preview_output.active:
            try:
                self.preview_output.toggle()
                if self.preview_stock_source:
                    seconds, _ = self.preview_output.timing()
                    self.stock_browser.waveform.follow(
                        seconds + self.preview_offset, playing=not self.preview_output.paused, reset=True
                    )
                self.update_preview_state()
            except OSError as error:
                self.stop_preview()
                self.status.set(str(error))
            return
        if self.preview_job and self.preview_stock_source:
            self.preview_pause_requested = not getattr(self, "preview_pause_requested", False)
            self.preview_display.set(
                f"Loading {'(pause requested)' if self.preview_pause_requested else '(play requested)'} {self.preview_name}"
            )
            return
        if self.preview_job or (self.preview_event_request and self.native_preview_state != "stopped"):
            self.stop_preview()
            return
        if self.stock_browser and self.active_tool is self.stock_browser.window:
            self.stock_browser.play()
            return
        hierarchy = getattr(self, "hierarchy_view", None)
        if hierarchy is not None and self.active_tool is hierarchy.window:
            if not from_hierarchy:
                hierarchy.toggle_source()
            return
        name = self.preview_selection()
        if name in self.sources:
            waveform = self.source_waveform
            if waveform.name == name and (waveform.loop_enabled.get() or waveform.use_position):
                waveform.play()
            else:
                self.audition_source(name)
        elif self.property_inspector.context[0] in ("event", "play") and self.active_event:
            self.start_event_preview()
        else:
            self.status.set("Select a sound in Audio or a source inside a container to preview.")

    def start_preview(self, name, *, offset=0, loop_region=None):
        source = Path(self.sources[name]), Path(self.ship.get()), deepcopy(self.source_processing.get(name))
        if loop_region:
            self.start_source_preview(name, loop_preview_source, *source, offset=offset, loop_region=loop_region)
        else:
            self.start_source_preview(name, preview_source, *source, offset, offset=offset)

    def start_source_preview(
        self,
        name,
        builder,
        *args,
        offset=0,
        loop_region=None,
        cached=None,
        prepared=None,
        cache_key=None,
        stock=False,
        paused=False,
    ):
        if not offset and self.preview_waveform.name == name:
            offset = self.preview_waveform.queued_offset
        self.stop_preview()
        self.source_progress_queue = None
        self.preview_pause_requested = paused
        self.preview_stock_source = stock
        pcm = cached.pcm if isinstance(cached, BankClip) else cached
        if pcm is None or self.preview_waveform.pcm is not pcm:
            self.preview_waveform.clear(f"Waveform: {name}")
        self.preview_waveform.name = name
        self.pending_source_cache_key = cache_key
        self.preview_name = name
        self.preview_offset = offset
        self.preview_loop_region = loop_region
        self.preview_display.set(f"Decoding {name}" if stock and cached is None else f"Loading {name}")
        self.preview_play_button.configure(text="Cancel Preview", image=self.preview_icon("stop"))
        self.preview_stop_button.state(["!disabled"])
        if cached is None:
            self.preview_job = (
                prepared
                if prepared is not None
                else (self.stock_source_executor if stock else self.preview_executor).submit(builder, *args)
            )
            if self.preview_job.done():
                self.poll_preview()
            else:
                self.preview_tick = self.window.after(20, self.poll_preview)
        else:
            self.preview_job = Future()
            self.preview_job.set_result(cached)
            self.poll_preview()

    def audition_source(self, name):
        if self.room_key() != "dry" or getattr(self, "mixer", None):
            self.start_event_preview(source=name)
        else:
            self.start_preview(name)

    def poll_preview(self):
        if getattr(self.preview_output, 'waveform_range', False) and self.preview_output.device:
            self.preview_tick = None
            try:
                if not self.preview_output.active:
                    self.stop_preview(label='Finished waveform preview')
                    return
                position, duration = self.preview_output.timing()
                self.update_source_timeline(position, duration)
                self.preview_waveform.follow(position, playing=False, reset=True)
                self.preview_tick = self.window.after(20, self.poll_preview)
            except OSError as error:
                self.stop_preview()
                self.status.set(str(error))
            return
        self.preview_tick = None
        progress_queue = getattr(self, "source_progress_queue", None)
        if progress_queue is not None and self.preview_stock_source and self.preview_job:
            from queue import Empty

            message = None
            try:
                while True:
                    message = progress_queue.get_nowait()
            except Empty:
                pass
            if message:
                self.preview_display.set(message)
                self.status.set(f"{self.preview_name}: {message}")
                if self.stock_browser is not None:
                    self.stock_browser.playback.set(message)
        if self.preview_event_request is not None:
            self.poll_event_preview()
            return
        try:
            if self.preview_job and self.preview_job.done():
                job, self.preview_job = self.preview_job, None
                if self.preview_loop_region:
                    self.preview_limited = False
                    if not isinstance(self.preview_output, LoopPreviewOutput):
                        self.preview_output = LoopPreviewOutput()
                    self.preview_output.set_pan(
                        self.preview_pan.get() if self.preview_pan_mode.get() == "Stereo" else 0
                    )
                    self.preview_output.set_trim(self.preview_volume.get())
                    self.preview_output.play(job.result(), self.preview_loop_region(), self.preview_offset)
                else:
                    result = job.result()
                    clip = result if isinstance(result, BankClip) else None
                    pcm = clip.pcm if clip else result
                    channels, rate, samples, self.preview_limited = pcm
                    if self.pending_source_cache_key:
                        self.remember_stock_source(self.pending_source_cache_key, result)
                        self.pending_source_cache_key = None
                    if type(self.preview_output) is not PreviewOutput:
                        self.preview_output = PreviewOutput()
                    self.preview_output.gain_limit = 1.0
                    if clip and clip.mix:
                        peak = max((max(abs(lo), abs(hi)) for lo, hi in clip.peaks), default=0)
                        if peak:
                            self.preview_output.gain_limit = min(1.0, OUTPUT_CEILING * 32767 / peak)
                    self.preview_output.set_pan(
                        self.preview_pan.get() if self.preview_pan_mode.get() == "Stereo" else 0
                    )
                    self.preview_output.set_trim(self.preview_volume.get())
                    waveform = self.preview_waveform
                    if waveform.pcm is not pcm:
                        waveform.show_pcm(
                            self.preview_name, pcm, clip.peaks if clip else None, mix=bool(clip and clip.mix)
                        )
                    if self.preview_stock_source:
                        waveform = self.stock_browser.waveform
                        if waveform.pcm is not pcm:
                            waveform.show_pcm(
                                self.preview_name, pcm, clip.peaks if clip else None, mix=bool(clip and clip.mix)
                            )
                        self.preview_output.play(channels, rate, samples, offset=self.preview_offset)
                        self.preview_offset = self.preview_output.buffer_start / (
                            self.preview_output.block_align * rate
                        )
                        if getattr(self, "preview_pause_requested", False):
                            self.preview_output.toggle()
                    else:
                        self.preview_output.play(channels, rate, samples)
                self.update_preview_state()
            if self.preview_job:
                self.preview_tick = self.window.after(20, self.poll_preview)
            elif self.preview_loop_region and self.preview_output.active:
                region = self.preview_loop_region()
                position = self.preview_output.service(region)
                start, end = region
                self.preview_progress.configure(value=min(100, max(0, 100 * (position - start) / (end - start))))
                trim = self.source_waveform.preview_trim
                self.preview_clock.set(f"Loop {start+trim:.2f} to {end+trim:.2f} s")
                self.source_waveform.update_cursor(position + trim)
                self.update_transport_peak(self.preview_output.meter_peaks(position))
                self.preview_tick = self.window.after(15, self.poll_preview)
            elif self.preview_output.active:
                elapsed, duration = self.preview_output.timing()
                elapsed = self.steady_preview_position(elapsed)
                self.update_transport_peak(self.preview_output.meter_peaks(elapsed))
                self.update_source_timeline(elapsed, duration)
                if self.preview_stock_source:
                    self.stock_browser.waveform.follow(
                        elapsed + self.preview_offset, playing=not self.preview_output.paused
                    )
                elif self.source_waveform.name == self.preview_name:
                    trim = self.source_processing.get(self.preview_name, {}).get("loop_crossfade_ms", 0) / 1000
                    self.source_waveform.update_cursor(elapsed + self.preview_offset + trim)
                self.preview_tick = self.window.after(PREVIEW_REFRESH_MS, self.poll_preview)
            else:
                _, duration = self.preview_output.timing()
                offset = self.preview_offset
                if self.preview_stock_source:
                    self.stock_browser.waveform.update_cursor(duration + offset)
                self.stop_preview(label=f"Finished playing {self.preview_name}")
                self.update_source_timeline(duration, duration, offset=offset)
        except (OSError, ValueError, TimeoutExpired, wave.Error) as error:
            self.stop_preview(label="Preview unavailable")
            self.status.set(str(error))
            hierarchy = getattr(self, "hierarchy_view", None)
            if hierarchy is not None and self.active_tool is hierarchy.window:
                hierarchy.status.set(f"Source preview failed: {error}")
            if self.stock_browser and self.active_tool is self.stock_browser.window:
                self.stock_browser.playback.set(str(error))

    @staticmethod
    def preview_time(seconds):
        minutes, remainder = divmod(round(seconds * 100), 6000)
        whole, fraction = divmod(remainder, 100)
        return f"{minutes}:{whole:02d}.{fraction:02d}"

    def update_source_timeline(self, elapsed, duration, *, offset=None):
        offset = self.preview_offset if offset is None else offset
        current, end = elapsed + offset, duration + offset
        self.preview_seek_duration = end
        self.preview_seek_bounds = (0.0, end)
        self.preview_clock.set(f"{self.preview_time(current)} / {self.preview_time(end)}")
        self.preview_progress.configure(value=100 * current / end if end else 0)
        if self.preview_waveform.name == self.preview_name:
            paused = bool(self.preview_output and getattr(self.preview_output, 'paused', False))
            self.preview_waveform.follow(
                current, playing=not paused and bool(self.preview_output and self.preview_output.active)
            )

    def steady_preview_position(self, elapsed):
        self.preview_elapsed = max(elapsed, self.preview_elapsed)
        return self.preview_elapsed

    def update_preview_state(self):
        from reaudition_audition_mix import get_mix

        get_mix(self).apply_source()
        paused = self.preview_output.paused
        self.preview_play_button.configure(
            text="Resume" if paused else "Pause", image=self.preview_icon("play" if paused else "pause")
        )
        state = "Paused" if paused else "Looping" if self.preview_loop_region else "Playing"
        suffix = f" ({PREVIEW_SECONDS}s preview)" if self.preview_limited else ""
        self.preview_display.set(f"{state} {self.preview_name}{suffix}")

    def stop_preview(self, label=None):
        waveform = getattr(self, 'preview_waveform', None)
        if waveform is not None:
            waveform.follow(waveform.position if label else 0, playing=False, reset=True)
            if label is None:
                waveform.queued_offset = 0
        if getattr(self, 'preview_seek_job', None) is not None:
            self.window.after_cancel(self.preview_seek_job)
        self.preview_seek_job = None
        self.preview_seek_target = None
        self.preview_seek_duration = 0.0
        self.preview_seek_bounds = None
        if (self.preview_stock_key or self.preview_stock_source) and self.stock_browser:
            self.stock_browser.playback.set(label or "Preview idle")
            if self.preview_stock_key:
                self.stock_browser.waveform.stop_animation()
            else:
                self.stock_browser.waveform.stop_animation()
                if label is None:
                    self.stock_browser.waveform.update_cursor(0)
        if self.preview_tick is not None:
            self.window.after_cancel(self.preview_tick)
            self.preview_tick = None
        if self.preview_job:
            if self.preview_job is self.stock_session_job:
                # The stock bank can finish opening even when the audition is cancelled.
                pass
            elif self.preview_event_request and not self.preview_job.cancel():

                def release(job):
                    if job.exception() is None:
                        job.result().close()

                self.preview_job.add_done_callback(release)
            else:
                self.preview_job.cancel()
            self.preview_job = None
        if self.native_preview:
            if self.preview_stock_key is not None:
                try:
                    self.native_preview.send("stop")
                except (OSError, ValueError):
                    self.clear_stock_session()
            else:
                self.native_preview.close()
            self.native_preview = None
        self.native_preview_state = self.preview_event_request = None
        self.preview_stock_key = None
        self.preview_stock_source = False
        self.preview_pause_requested = False
        self.pending_source_cache_key = None
        self.preview_quiet_job = None
        self.preview_stock_fallback = None
        self.preview_stock_fallback_queued = False
        self.preview_elapsed = 0
        self.stock_preview_anchor = None
        self.preview_loop_region = None
        self.pending_preview_gains.clear()
        self.update_preview_meter({"loudness": self.preview_meter.get("loudness", {})})
        if self.preview_output:
            try:
                self.preview_output.stop()
            except OSError as error:
                self.status.set(str(error))
        self.preview_display.set(
            label or (f"Stopped {self.preview_name}" if self.preview_name else "Select an audio source")
        )
        self.preview_name = None
        self.preview_play_button.configure(text="Play", image=self.preview_icon("play"))
        self.preview_stop_button.state(["disabled"])
        self.preview_progress.stop()
        self.preview_progress.configure(mode="determinate", value=0)
        self.preview_clock.set("0:00.00 / 0:00.00")

    def stop_active_preview(self):
        self.preview_stock_fallback = None
        if self.preview_stock_key and self.native_preview and self.native_preview_state is not None:
            self.send_native_preview("stop")
        else:
            self.stop_preview()

    def room_key(self):
        return next(key for key, label in ROOM_LABELS.items() if label == self.preview_room.get())

    def change_preview_room(self, _=None):
        room = self.room_key()
        if self.native_preview and not self.preview_stock_key:
            if self.native_preview_state in ("playing", "paused"):
                self.send_native_preview("room", room=room)
        elif (
            room != "dry"
            and not self.preview_loop_region
            and self.preview_output
            and self.preview_output.active
            and self.preview_name in self.sources
            and not self.source_waveform.use_position
        ):
            self.start_event_preview(source=self.preview_name)

    def event_preview_settings(self):
        value = self.scrub_value.get()
        if self.curve_target.get().startswith("Distance "):
            return {"distance": max(0, min(1000000, value))}
        return {"controller": self.curve_controller.get(), "value": value}

    def start_event_preview(self, source=None):
        try:
            event = "source_preview" if source else self.active_event
            if not event:
                raise ValueError("Select an event to preview.")
            ship = Path(self.ship.get())
            stock = self.stock_project_for(ship)
            if stock is None:
                return
            spec = deepcopy(self.spec())
            scope, _, index = self.property_inspector.context
            if source:
                scope = "source"
                spec["events"] = {event: {"actions": [{"layers": [source], "bus": 0, "gain_db": 0}]}}
            settings = self.event_preview_settings() if scope == "play" else {}
            if scope == "play" and self.pending_points:
                action = spec["events"][event]["actions"][index]
                row, field, spatial = self.curve_location(action, create=True)
                if spatial:
                    action.pop("force_2d", None)
                row[field] = (
                    deepcopy(self.pending_points)
                    if spatial
                    else {"controller": self.curve_controller.get(), "points": deepcopy(self.pending_points)}
                )
            if self.preview_loop.get() and not source:
                actions = spec["events"][event]["actions"]
                if scope == "play":
                    actions = [actions[index]]
                found = False
                for action in actions:
                    if "layers" in action:
                        action["plays"] = "forever"
                        found = True
                if not found:
                    raise ValueError("Loop Preview needs a Play action in the selected event.")
                spec["events"][event]["actions"] = actions
            native_event = spec["events"][event].get("native13_event", event)
            self.start_miles_preview(
                source or event,
                dict(
                    event=native_event,
                    room=self.room_key() if audio_profiles.profile(self.season.get())["rooms"] else None,
                    **settings,
                ),
                build_preview,
                ship,
                stock,
                spec,
                event,
            )
        except (OSError, ValueError, KeyError) as error:
            self.status.set(str(error))

    def open_stock_browser(self):
        if self.stock_browser is None:
            self.stock_browser = StockBankBrowser(self)
            self.stock_browser.use_ship()
        self.show_tool(self.stock_browser.window)
        if self.stock_browser.catalog and self.stock_session_job is None:
            self.prime_stock_preview(self.stock_browser.catalog)
        # Pages stay mapped when switched, so no <Map> event resumes preloading.
        self.stock_browser.schedule_visible_preload()

    def set_embedded_dormant(self, dormant):
        if self.embedded_dormant == dormant:
            return
        if dormant and getattr(self, "panel_layout", None) is not None:
            self.panel_layout.save()
        self.embedded_dormant = dormant
        browser = self.stock_browser
        if dormant:
            # Hidden by the host: pause playback and background rendering only.
            # Sessions, decoded sources (byte-bounded LRU) and waveforms stay so
            # returning to ReAudition shows the same state without re-decoding.
            if self.preview_name or self.preview_job or self.preview_tick is not None:
                self.stop_preview()
            self.stock_preloader.cancel_render()
            if browser:
                browser.cancel_prefetch()
                if browser.preload_tick is not None:
                    browser.window.after_cancel(browser.preload_tick)
                    browser.preload_tick = None
        elif browser and browser.catalog and self.active_tool is browser.window:
            # prime_stock_preview returns early while the warm session is still alive.
            self.prime_stock_preview(browser.catalog)
            browser.schedule_visible_preload()

    def stock_preview_sdk(self, bank):
        for folder in bank.parents:
            candidate = folder / "bin" / "x64_retail"
            if (candidate / "mileswin64.dll").is_file():
                return candidate
        return next(
            (folder for folder in bank.parents if (folder / "mileswin64.dll").is_file()),
            Path(self.ship.get()).parent.parent,
        )

    def prime_stock_preview(self, catalog):
        sdk = self.stock_preview_sdk(catalog.bank)
        key = catalog.project, catalog.bank, catalog.language, catalog.patches, sdk
        if self.stock_session_key == key:
            job = self.stock_session_job
            if not job.done() or (
                not job.cancelled() and job.exception() is None and job.result().process.poll() is None
            ):
                return key
        if self.preview_stock_key is not None:
            self.stop_preview()
        self.clear_stock_session()
        self.stock_session_key = key
        self.stock_session_cancel = Event()
        self.stock_session_job = self.stock_preview_executor.submit(
            warm_stock_preview, build_stock_preview, sdk, catalog, self.stock_session_cancel
        )
        return key

    def clear_stock_session(self, *, wait=False):
        job, self.stock_session_job = self.stock_session_job, None
        self.stock_session_key = None
        if self.stock_source_prefetch is not None:
            self.stock_source_prefetch[1].cancel()
            self.stock_source_prefetch = None
        if self.stock_session_cancel is not None:
            self.stock_session_cancel.set()
            self.stock_session_cancel = None
        if job is None or job.cancel():
            return

        def release(future):
            if not future.cancelled() and future.exception() is None:
                future.result().close()

        if job.done():
            if wait:
                release(job)
            else:
                self.stock_preview_executor.submit(release, job)
        else:
            job.add_done_callback(release)

    def prefetch_stock_source(self, catalog, name):
        if self.stock_session_key is None or not self.stock_normalization_enabled():
            return None
        key = self.stock_session_key, name
        if key in self.stock_source_cache:
            return None
        if self.stock_preloader.key == self.stock_session_key:
            if self.stock_preloader.profiles.get(name) is False or name in self.stock_preloader.unavailable:
                return None
            if self.stock_preloader.source and self.stock_preloader.source[0] == key:
                return self.stock_preloader.source[1]
        if self.stock_source_prefetch:
            prior_key, prior_job = self.stock_source_prefetch
            if key == prior_key:
                return prior_job
            if prior_job is not self.preview_quiet_job:
                prior_job.cancel()
        sdk = self.stock_session_key[-1]
        job = self.stock_source_executor.submit(prepare_clip, preview_quiet_event_source, catalog, name, sdk)
        self.stock_source_prefetch = key, job
        return job

    def remember_stock_source(self, key, result):
        self.stock_source_cache[key] = result
        self.stock_source_cache.move_to_end(key)
        while sum(len(clip.pcm[2]) for clip in self.stock_source_cache.values()) > BANK_PREVIEW_CACHE_BYTES:
            self.stock_source_cache.popitem(last=False)

    def preload_visible_stock_events(self, catalog, names):
        selected = getattr(self, 'inspector_event_waveform_key', None)
        if (
            selected
            and self.preview_waveform.name == selected[1]
            and self.preview_waveform.preparing
            and selected[1] not in self.stock_preloader.unrenderable
        ):
            return True
        job = self.stock_session_job
        if not job:
            return False
        if not job.done():
            return True
        if job.cancelled() or job.exception() is not None:
            return False
        self.stock_preloader.configure(self.stock_session_key, catalog, self.stock_normalization_enabled())
        return self.stock_preloader.poll(names, self.stock_source_cache, self.remember_stock_source)

    def start_cached_source_preview(self, name, key, builder, *args, prepared=None, paused=False):
        pending = getattr(self, 'inspector_waveform_job', None)
        if prepared is None and pending and pending[0] == key and not pending[1].cancelled():
            prepared = pending[1]
        cached = self.stock_source_cache.get(key)
        if cached is not None:
            self.stock_source_cache.move_to_end(key)
            self.start_source_preview(name, builder, *args, cached=cached, stock=True, paused=paused)
        else:
            self.start_source_preview(
                name, prepare_clip, builder, *args, prepared=prepared, cache_key=key, stock=True, paused=paused
            )
        return self.preview_stock_source

    def prepare_event_waveform(self, catalog, name):
        """Decode deterministic source overviews; otherwise prepare the native event envelope."""
        waveform = self.preview_waveform
        sdk = self.stock_preview_sdk(catalog.bank)
        session_key = catalog.project, catalog.bank, catalog.language, catalog.patches, sdk
        key = session_key, name, self.stock_normalization_enabled()
        if (
            key == getattr(self, 'inspector_event_waveform_key', None)
            and waveform.name == name
            and (waveform.preparing or waveform.full_waveform)
        ):
            return
        self.inspector_event_waveform_key = key
        pending_source = getattr(self, 'inspector_waveform_job', None)
        if pending_source and pending_source[1] is not self.preview_job:
            pending_source[1].cancel()
        self.stock_preloader.cancel_render()
        prior = getattr(self, 'inspector_event_source_job', None)
        if prior:
            prior.cancel()
        waveform.clear(f'Preparing full waveform: {name}')
        waveform.name, waveform.preparing = name, True
        waveform.draw()
        generation = waveform.generation
        from reaudition_stock_preload import prepare_event_source_waveform

        job = self.inspector_waveform_executor.submit(
            prepare_event_source_waveform, catalog, name, sdk, dict(self.stock_source_cache)
        )
        self.inspector_event_source_job = job
        preloader = self.stock_preloader
        native_started = False

        def finish():
            nonlocal native_started
            if waveform.generation != generation:
                job.cancel()
                return
            if not job.done():
                self.window.after(40, finish)
                return
            try:
                source = job.result()
                if source is not None:
                    source_key, clip = source
                    self.remember_stock_source(source_key, clip)
                    position = waveform.position
                    waveform.show_pcm(name, clip.pcm, clip.peaks)
                    waveform.title.set(f'Source waveform: {name}')
                    waveform.follow(
                        position,
                        playing=self.preview_name == name and self.native_preview_state == 'playing',
                        reset=True,
                    )
                    return
                if not native_started:
                    preloader.configure(session_key, catalog, False)
                    native_started = True
                if preloader.key != session_key:
                    preloader.configure(session_key, catalog, False)
                result, error, progress = preloader.prepare_waveform(name)
                if error:
                    raise ValueError(error)
                if result is not None:
                    position = waveform.position
                    waveform.show_envelope(name, result)
                    waveform.follow(
                        position,
                        playing=self.preview_name == name and self.native_preview_state == 'playing',
                        reset=True,
                    )
                    return
                if progress and progress.get('seconds'):
                    waveform.title.set(f'Preparing waveform: {progress["seconds"]:.1f} s rendered')
            except Exception as error:
                self.inspector_event_waveform_key = None
                waveform.preparing = False
                waveform.title.set(f'Waveform unavailable: {name}')
                self.status.set(str(error))
                waveform.draw()
                return
            self.window.after(50, finish)

        finish()

    def prepare_inspector_waveform(self, catalog, descriptor):
        """Prepare selected source peaks through the shared cache, without auditioning."""
        waveform = self.preview_waveform
        self.stock_preloader.cancel_render()
        key = catalog.bank, catalog.language, descriptor, self.stock_normalization_enabled()
        if (
            key == getattr(self, 'inspector_waveform_key', None)
            and waveform.name == descriptor.name
            and (waveform.preparing or waveform.full_waveform)
        ):
            return
        self.inspector_waveform_key = key
        pending_event = getattr(self, 'inspector_event_source_job', None)
        if pending_event:
            pending_event.cancel()
        waveform.clear(f'Preparing waveform: {descriptor.name}')
        waveform.name = descriptor.name
        cached = self.stock_source_cache.get(key)
        if cached is not None:
            waveform.show_pcm(descriptor.name, cached.pcm, cached.peaks, mix=cached.mix)
            return
        prior = getattr(self, 'inspector_waveform_job', None)
        if prior and prior[1] is not self.preview_job:
            prior[1].cancel()
        sdk = self.stock_preview_sdk(catalog.bank)
        job = self.inspector_waveform_executor.submit(
            prepare_clip, preview_stock_source, catalog, descriptor, sdk, key[-1]
        )
        self.inspector_waveform_job = key, job
        generation = waveform.generation

        def finish():
            if waveform.generation != generation:
                if job is not self.preview_job:
                    job.cancel()
                return
            if not job.done():
                self.window.after(25, finish)
                return
            if job.cancelled():
                return
            try:
                clip = job.result()
                self.remember_stock_source(key, clip)
                waveform.show_pcm(descriptor.name, clip.pcm, clip.peaks, mix=clip.mix)
            except Exception as error:
                self.inspector_waveform_key = None
                waveform.preparing = False
                waveform.title.set(f'Waveform unavailable: {descriptor.name}')
                waveform.draw()
                self.status.set(str(error))

        self.window.after(25, finish)

    def seek_preview_waveform(self, seconds):
        waveform = self.preview_waveform
        seconds = max(0, min(waveform.duration, seconds))
        self.preview_clock.set(f'{self.preview_time(seconds)} / {self.preview_time(waveform.duration)}')
        self.preview_progress.configure(value=100 * seconds / waveform.duration if waveform.duration else 0)
        if self.native_preview and self.native_preview_state in ('playing', 'paused'):
            self.send_native_preview("seek", seconds=seconds, preview_id=self.preview_id)
        elif self.preview_output and self.preview_output.active and not self.preview_loop_region:
            try:
                self.preview_offset = self.preview_output.seek(seconds)
                self.preview_elapsed = 0
                self.update_source_timeline(0, self.preview_output.timing()[1])
                waveform.follow(self.preview_offset, playing=not self.preview_output.paused, reset=True)
            except OSError as error:
                self.stop_preview(label="Preview unavailable")
                self.stock_browser.playback.set(str(error))
        elif self.source_waveform.name == waveform.name and waveform.name in self.sources:
            waveform.queued_offset = seconds
            self.source_waveform.use_position = True
            self.source_waveform.update_cursor(seconds)
            if self.preview_loop_region:
                self.source_waveform.play()
        else:
            waveform.queued_offset = seconds

    def seek_stock_waveform(self, seconds):
        self.seek_preview_waveform(seconds)

    def start_stock_source_preview(self, catalog, descriptor, *, paused=False):
        self.preview_source_bank = str(catalog.bank)
        # Shared stock playback owns waveform/transport state, even when invoked
        # from another view. Initialize it without switching away from that view.
        if self.stock_browser is None:
            self.stock_browser = StockBankBrowser(self)
        sdk = self.stock_preview_sdk(catalog.bank)
        normalize = self.stock_normalization_enabled()
        key = catalog.bank, catalog.language, descriptor, normalize
        from queue import SimpleQueue
        from functools import partial

        progress = SimpleQueue()
        builder = partial(preview_stock_source, progress=progress.put)
        if self.start_cached_source_preview(
            descriptor.name, key, builder, catalog, descriptor, sdk, normalize, paused=paused
        ):
            self.source_progress_queue = progress
            self.stock_browser.playback.set(
                f"Preparing source: {descriptor.name}" if self.preview_job else f"Dry source preview: {descriptor.name}"
            )

    def start_stock_preview(self, catalog, name, *, audition=False, native_only=False):
        bank = catalog.bank
        sdk = self.stock_preview_sdk(bank)
        key = self.prime_stock_preview(catalog)
        normalize = self.stock_normalization_enabled()
        dry_key = key, name
        if audition and normalize and dry_key in self.stock_source_cache:
            if self.start_cached_source_preview(name, dry_key, preview_quiet_event_source, catalog, name, sdk):
                self.stock_browser.playback.set(f"Auditioning a dry source from {name}.")
            return
        mix_key = key, name, normalize
        if not native_only and mix_key in self.stock_source_cache:
            if self.start_cached_source_preview(name, mix_key, None):
                self.stock_browser.playback.set(f"{name} | Preloaded Miles mix")
            return
        preloader = self.stock_preloader
        can_audition_dry = audition and not (preloader.key == key and name in preloader.unavailable)
        if (
            audition
            and normalize
            and preloader.key == key
            and preloader.profiles.get(name)
            and name not in preloader.unavailable
        ):
            prepared = self.prefetch_stock_source(catalog, name)
            if self.start_cached_source_preview(
                name, dry_key, preview_quiet_event_source, catalog, name, sdk, prepared=prepared
            ):
                self.stock_browser.playback.set(f"Auditioning a dry source from {name}.")
            return
        quiet_job = self.prefetch_stock_source(catalog, name) if can_audition_dry and normalize else None
        from reaudition_audition_mix import get_mix

        request = {
            "event": name,
            "level_db": -12,
            "normalize": normalize,
            "audition_mix": get_mix(self).payload(bank),
            "parameters": self.audition_controller_parameters(key[0], "event"),
            "global_parameters": self.audition_controller_parameters(key[0], "global"),
        }
        if self.preview_stock_key == key:
            self.preview_quiet_job = quiet_job
            self.preview_stock_fallback = catalog if can_audition_dry else None
            self.preview_stock_fallback_queued = False
            self.prepare_miles_transport(name, request)
            if self.stock_browser:
                self.stock_browser.playback.set(f"Starting {name}…")
            if self.native_preview and self.native_preview_state is not None:
                self.native_preview_state = "starting"
                self.send_native_preview("play", **request)
            return
        self.stop_preview()
        self.preview_stock_key = key
        self.preview_quiet_job = quiet_job
        self.prepare_miles_transport(name, request)
        self.preview_job = self.stock_session_job
        self.preview_stock_fallback = catalog if can_audition_dry else None
        if self.stock_browser:
            self.stock_browser.playback.set(
                f"Starting {name}…" if self.preview_job.done() else f"Opening {bank.name} for playback…"
            )
        # A preloaded session can accept the play request immediately.
        self.poll_preview()

    def audition_controller_parameters(self, project, scope):
        from reaudition_stock_context import stock_volume_defaults

        parameters = stock_volume_defaults(project) if scope == 'global' else {}
        parameters.update(
            {
                name: value
                for (path, kind, name), value in getattr(self, 'audition_rtpc_values', {}).items()
                if Path(path) == Path(project) and kind == scope
            }
        )
        return parameters

    def set_audition_controller(self, project, scope, name, value):
        if not hasattr(self, 'audition_rtpc_values'):
            self.audition_rtpc_values = {}
        self.audition_rtpc_values[(str(project), scope, name)] = value
        if self.preview_stock_key and Path(self.preview_stock_key[0]) == Path(project):
            field = 'global_parameters' if scope == 'global' else 'parameters'
            if isinstance(self.preview_event_request, dict):
                self.preview_event_request.setdefault(field, {})[name] = value
            if self.native_preview and not self.preview_stock_source:
                self.send_native_preview('set', scope=scope, controller=name, value=value)

    def stock_normalization_enabled(self):
        return bool(self.stock_browser and self.stock_browser.normalize_preview.get())

    def change_stock_normalization(self, enabled):
        waveform = self.stock_browser.waveform
        if waveform.pcm is not None and (not enabled or waveform.mix):
            if self.preview_stock_source:
                self.stop_preview(label="Preview level changed. Play again to hear the updated level.")
            waveform.clear()
        elif self.preview_stock_key and self.native_preview_state is not None:
            self.send_native_preview("normalize", enabled=enabled)

    def prepare_miles_transport(self, name, request):
        spatial = self.preview_pan_mode.get() == '3D'
        request['pan'] = self.preview_pan.get() if spatial else 0
        request['output_pan'] = 0 if spatial else self.preview_pan.get()
        request['audio_settings'] = dict(self.audio_preview_settings.values)
        self.preview_name = name
        self.preview_initial_seek = self.preview_waveform.queued_offset if self.preview_waveform.name == name else 0
        if self.preview_waveform.name != name:
            self.preview_waveform.clear(f'Waveform: {name}')
        self.preview_waveform.name = name
        request["trim_db"] = self.preview_volume.get()
        self.preview_event_request = request
        self.preview_display.set(f"Preparing {name}")
        self.preview_play_button.configure(text="Cancel Preview", image=self.preview_icon("stop"))
        self.preview_stop_button.state(["!disabled"])
        if self.preview_stock_key:
            self.preview_waveform.position = 0
            self.preview_waveform.stop_animation()
            self.preview_id += 1
            request["preview_id"] = self.preview_id
            self.preview_elapsed = 0
            self.stock_preview_anchor = None
            self.preview_progress.stop()
            self.preview_progress.configure(mode="determinate", value=0)
            self.preview_clock.set("Starting…")

    def start_miles_preview(self, name, request, builder, *args):
        self.stop_preview()
        self.prepare_miles_transport(name, request)
        self.preview_job = self.preview_executor.submit(builder, *args)
        self.preview_tick = self.window.after(PREVIEW_REFRESH_MS, self.poll_preview)

    def send_native_preview(self, action, **fields):
        if self.native_preview is None:
            return
        try:
            self.native_preview.send(action, **fields)
        except (OSError, ValueError) as error:
            self.status.set(str(error))
            self.stop_preview(label="Event preview unavailable")

    def watch_hierarchy_buses(self, indices, project):
        self.hierarchy_meter_ids = tuple(sorted(index for index in indices if type(index) is int and index >= 0))
        self.hierarchy_meter_project = Path(project) if project else None
        self.configure_hierarchy_bus_meters()

    def configure_hierarchy_bus_meters(self):
        project = getattr(self, 'hierarchy_meter_project', None)
        if self.native_preview is None or not self.preview_stock_key or project is None:
            return
        if Path(self.preview_stock_key[0]) != project:
            return
        indices = getattr(self, 'hierarchy_meter_ids', ())
        marker = (self.native_preview.process.pid, project, indices)
        if marker == getattr(self, 'hierarchy_meter_configuration', None):
            return
        buses = dict(self.native_preview.mix_buses)
        buses.update({f'meter_bus_{index}': index for index in indices})
        self.native_preview.send('configure_mix', buses=buses)
        self.hierarchy_meter_configuration = marker

    def update_preview_meter(self, meter):
        self.preview_meter_received = time.monotonic()
        self.preview_meter = meter
        if not self.preview_stock_key:
            self.update_authored_waveform(meter)
        self.update_transport_peak(meter.get("master", ()))
        if getattr(self, "mixer", None):
            self.mixer.update_meters(meter)

    def update_transport_peak(self, peaks):
        highest = max(peaks, default=0)
        level = peak_db(highest)
        self.transport_peak_meter.set_levels((level,))
        self.transport_peak_text.set(f"{level:.1f} dBFS" if level is not None else "— dBFS")

    def set_live_mixer_gain(self, name, gain):
        if not name:
            self.preview_master_gain = gain
        if self.preview_event_request is not None and (not self.preview_stock_key or not name):
            self.pending_preview_gains[name] = gain

    def reset_preview_loudness(self):
        self.update_preview_meter({**self.preview_meter, "loudness": {}})
        self.send_native_preview("reset_loudness")

    def update_authored_waveform(self, message, *, reset=False):
        rate = message.get('sample_rate', 0)
        if not rate or 'rendered_frames' not in message:
            return
        waveform = self.preview_waveform
        waveform.name = self.preview_name
        waveform.title.set(f'Waveform: {self.preview_name}')
        waveform.update_mix(message)
        seconds = message.get('played_frames', message['rendered_frames']) / rate
        waveform.follow(seconds, playing=self.native_preview_state == 'playing', reset=reset)
        self.preview_seek_duration = waveform.duration
        self.preview_seek_bounds = (0, waveform.duration)
        self.preview_clock.set(f'{self.preview_time(seconds)} / {self.preview_time(waveform.duration)}')
        self.preview_progress.configure(value=min(100, 100 * seconds / waveform.duration) if waveform.duration else 0)

    def update_stock_preview_status(self, message, *, reset_cursor=False):
        frames = message.get("rendered_frames", 0)
        rate = message.get("sample_rate", 0)
        if not rate or not self.matches_stock_preview(message):
            return
        rendered = message.get('rendered_frames', 0)
        self.preview_seek_bounds = (message.get('buffered_from', 0) / rate, max(0, rendered - 1) / rate)
        duration = message.get('duration_seconds')
        self.preview_seek_duration = (
            duration if isinstance(duration, (int, float)) and duration > 0 else rendered / rate
        )
        if self.stock_browser:
            self.stock_browser.waveform.update_mix(message)
        awaiting_source = (
            self.stock_normalization_enabled()
            and self.preview_stock_fallback is not None
            and message.get("signalled_frames") == 0
        )
        if awaiting_source:
            prepared = self.preview_quiet_job
            source_ready = (
                prepared is not None and prepared.done() and not prepared.cancelled() and prepared.exception() is None
            )
            wait = EARLY_QUIET_AUDITION_SECONDS if source_ready else 0.5
            if (
                not self.preview_stock_fallback_queued
                and frames > 0
                and (frames >= rate * wait or message.get("complete"))
            ):
                self.preview_stock_fallback_queued = True
                request = self.preview_event_request
                self.window.after_idle(lambda: self.audition_quiet_event(request))
            self.preview_clock.set("Preparing audition…")
            return
        self.stock_preview_anchor = (
            message.get("played_frames", frames) / rate,
            message.get("duration_seconds"),
            time.monotonic(),
        )
        if self.stock_browser:
            self.stock_browser.waveform.follow(
                self.stock_preview_anchor[0], playing=self.native_preview_state == "playing", reset=reset_cursor
            )
        self.draw_stock_timeline(complete=bool(message.get("complete")))
        if self.native_preview_state == "playing" and self.stock_browser:
            peak = message.get("peak", 0)
            if peak:
                dbfs = 20 * math.log10(peak)
                signal = "Very low mix" if dbfs < -80 else "Peak"
                status = f"Running {self.preview_name}   {signal} {dbfs:.1f} dBFS"
            elif frames >= rate // 2:
                status = f"{self.preview_name}   No mix signal yet"
            else:
                status = f"{self.preview_name}   Waiting for audio…"
            self.stock_browser.playback.set(status)

    def draw_stock_timeline(self, *, complete=False, interpolate=False):
        if self.stock_preview_anchor is None:
            return
        seconds, duration, observed = self.stock_preview_anchor
        if interpolate and seconds:
            seconds += min(PREVIEW_REFRESH_MS / 1000, time.monotonic() - observed)
        seconds = self.steady_preview_position(seconds)
        elapsed = self.preview_time(seconds)
        if isinstance(duration, (float, int)) and math.isfinite(duration) and duration > 0:
            self.preview_clock.set(f"{elapsed} / ~{self.preview_time(duration)}")
            self.preview_progress.configure(value=100 if complete else min(100, 100 * seconds / duration))
        else:
            self.preview_clock.set(f"{elapsed} elapsed")

    def matches_stock_preview(self, message):
        request = self.preview_event_request
        return (
            request is not None
            and message.get("event") == request["event"]
            and message.get("preview_id") == request["preview_id"]
        )

    def audition_quiet_event(self, request):
        catalog = self.preview_stock_fallback
        if catalog is None or request is not self.preview_event_request:
            return
        if not self.stock_normalization_enabled() or self.native_preview_state == "paused":
            self.preview_stock_fallback_queued = False
            return
        name = request["event"]
        sdk = self.stock_preview_sdk(catalog.bank)
        key = self.preview_stock_key, name
        started = self.start_cached_source_preview(
            name, key, preview_quiet_event_source, catalog, name, sdk, prepared=self.preview_quiet_job
        )
        if started and self.stock_browser:
            self.stock_browser.playback.set(f"Event mix was too quiet. Auditioning a dry source from {name}.")

    def poll_event_preview(self):
        try:
            if self.preview_job and self.preview_job.done():
                job, self.preview_job = self.preview_job, None
                self.native_preview = job.result()
                if self.preview_stock_key:
                    self.configure_hierarchy_bus_meters()
                    self.preview_event_request["trim_db"] = self.preview_volume.get()
                    self.preview_event_request["normalize"] = self.stock_normalization_enabled()
                    self.native_preview_state = "starting"
                    self.native_preview.send("play", **self.preview_event_request)
            if self.native_preview:
                latest_meter = None
                waveform_points = []
                while True:
                    try:
                        message = self.native_preview.messages.get_nowait()
                    except Empty:
                        break
                    kind = message.get("type")
                    if kind == "ready":
                        self.native_preview.send("configure_mix", buses=self.native_preview.mix_buses)
                        self.preview_event_request["trim_db"] = self.preview_volume.get()
                        gains = {"": self.preview_master_gain}
                        for name in self.native_preview.mix_buses:
                            if name and name in self.dsp["buses"]:
                                gains[name] = self.dsp["buses"][name].get("gain_db", 0)
                        gains.update(self.pending_preview_gains)
                        self.pending_preview_gains.clear()
                        self.native_preview.send("mix_gains", gains=gains)
                        self.preview_event_request.update(room=self.room_key())
                        if (
                            self.preview_event_request["event"] == self.active_event
                            and self.property_inspector.context[0] == "play"
                        ):
                            self.preview_event_request.update(self.event_preview_settings())
                        self.native_preview.send("play", **self.preview_event_request)
                    elif kind == "state":
                        if self.preview_stock_key and not self.matches_stock_preview(message):
                            continue
                        waveform_points.extend(message.get("waveform", ()))
                        previous_state = self.native_preview_state
                        state = self.native_preview_state = message.get("state")
                        if state == 'playing' and getattr(self, 'preview_initial_seek', 0):
                            seconds, self.preview_initial_seek = self.preview_initial_seek, 0
                            self.send_native_preview(
                                'seek',
                                seconds=seconds,
                                preview_id=self.preview_event_request.get('preview_id', self.preview_id),
                            )
                        if not self.preview_stock_key:
                            self.update_authored_waveform(
                                message,
                                reset=bool(message.get('seeked') or state == 'paused' or previous_state == 'paused'),
                            )
                        if self.preview_stock_key and (
                            message.get("seeked")
                            or state == "paused"
                            or previous_state == "paused"
                            and state == "playing"
                        ):
                            latest_meter = None
                            self.preview_elapsed = 0
                            message["waveform"] = waveform_points
                            self.update_stock_preview_status(message, reset_cursor=True)
                            waveform_points = []
                        if state == "stopped":
                            if self.preview_stock_key:
                                label = "Finished playing" if message.get("complete") else "Stopped"
                                self.preview_display.set(f"{label} {self.preview_name}")
                                if self.stock_browser:
                                    peak = message.get("peak", 0)
                                    frames = message.get("rendered_frames", 0)
                                    level = (
                                        f"Peak {20*math.log10(peak):.1f} dBFS"
                                        if peak > 0
                                        else ("No mix signal measured" if frames else "No audio frames measured")
                                    )
                                    self.stock_browser.playback.set(f"{label}   {level}")
                                if message.get("complete"):
                                    message["waveform"] = waveform_points
                                    self.update_stock_preview_status(message)
                                    waveform_points = []
                                elif self.stock_browser:
                                    self.stock_browser.waveform.clear()
                                self.update_transport_peak(())
                                self.preview_progress.stop()
                                self.preview_play_button.configure(text="Play", image=self.preview_icon("play"))
                                self.preview_stop_button.state(["disabled"])
                                continue
                            self.stop_preview(label=f"Finished playing {self.preview_name}")
                            return
                        paused = state == "paused"
                        self.preview_play_button.configure(
                            text="Resume" if paused else "Pause", image=self.preview_icon("play" if paused else "pause")
                        )
                        self.preview_display.set(f"{'Paused' if paused else 'Playing'} {self.preview_name} (Miles)")
                        if self.preview_stock_key:
                            if self.stock_browser:
                                self.stock_browser.playback.set(
                                    f"{'Paused' if paused else 'Running'} {self.preview_name}"
                                )
                    elif kind in ("error", "exited"):
                        if (
                            self.preview_stock_key
                            and message.get("preview_id") is not None
                            and message["preview_id"] != self.preview_event_request["preview_id"]
                        ):
                            continue
                        raise ValueError(message.get("message", "The Miles preview process exited."))
                    elif kind == "meter":
                        if not self.preview_stock_key or self.matches_stock_preview(message):
                            latest_meter = message
                            waveform_points.extend(message.get("waveform", ()))
                if latest_meter is not None:
                    latest_meter['waveform'] = waveform_points
                    self.update_preview_meter(latest_meter)
                    underruns = latest_meter.get('output_underruns', 0)
                    marker = (latest_meter.get('preview_id'), underruns)
                    if underruns and marker != getattr(self, 'last_output_underrun', None):
                        self.last_output_underrun = marker
                        self.status.set(
                            f"Audio buffer underruns: {underruns}. Recovery buffer: {latest_meter.get('output_buffer_ms',0)} ms."
                        )
                    if self.preview_stock_key and self.native_preview_state in ("playing", "paused"):
                        latest_meter["waveform"] = waveform_points
                        self.update_stock_preview_status(latest_meter)
                elif self.preview_stock_key and self.native_preview_state == "playing":
                    self.draw_stock_timeline(interpolate=True)
                if self.native_preview_state in ("playing", "paused") and self.pending_preview_gains:
                    gains, self.pending_preview_gains = self.pending_preview_gains, {}
                    self.native_preview.send("mix_gains", gains=gains)
            self.preview_tick = self.window.after(PREVIEW_REFRESH_MS, self.poll_preview)
        except (OSError, ValueError, wave.Error) as error:
            failed_stock = self.preview_stock_key is not None
            self.stop_preview(label="Event preview unavailable")
            if failed_stock:
                self.clear_stock_session()
            self.status.set(str(error))
            if self.stock_browser and self.active_tool is self.stock_browser.window:
                self.stock_browser.playback.set(str(error))

    def close(self):
        if getattr(self, "panel_layout", None) is not None:
            self.panel_layout.save()
        self.save_workspace_layout()
        self.save_mixer_layout()
        self.hover_help.hide()
        if getattr(self, "apex_live", None):
            self.apex_live.close()
        self.stop_preview()
        self.clear_stock_session(wait=True)
        self.stock_preloader.close()
        self.stock_preview_executor.shutdown(wait=False, cancel_futures=False)
        self.stock_source_executor.shutdown(wait=False, cancel_futures=True)
        self.waveform_executor.shutdown(wait=False, cancel_futures=True)
        self.inspector_waveform_executor.shutdown(wait=False, cancel_futures=True)
        self.preview_executor.shutdown(wait=False, cancel_futures=True)
        self.window.destroy()

    @staticmethod
    def add_navigation(parent, tabs, pages):
        controls = []
        items = []
        colors = COLORS

        def show(index):
            tabs.select(pages[index][1])

        def move(event, amount):
            index = next(i for i, (button, _) in enumerate(controls) if button == event.widget)
            index = (index + amount) % len(controls)
            controls[index][0].focus_set()
            show(index)
            return "break"

        def redraw(_event=None):
            selected = tabs.select()
            for (_, page), (button, indicator) in zip(pages, controls):
                active = str(page) == selected
                button.configure(
                    foreground=colors["text"] if active else colors["subtle"],
                    background=colors["panel"] if active else colors["background"],
                )
                indicator.configure(background=colors["accent"] if active else colors["background"])

        for i, (name, page) in enumerate(pages):
            tabs.add(page, text=name)
            item = tk.Frame(parent, background=colors["background"])
            items.append(item)
            button = tk.Button(
                item,
                text=name,
                command=lambda index=i: show(index),
                takefocus=True,
                font=("Segoe UI Semibold", 10),
                background=colors["background"],
                foreground=colors["subtle"],
                activebackground=colors["hover"],
                activeforeground=colors["text"],
                padx=4,
                pady=8,
                relief=tk.FLAT,
                borderwidth=0,
                highlightthickness=1,
                highlightbackground=colors["background"],
                highlightcolor=colors["accent"],
            )
            button.pack(fill=tk.X)
            indicator = tk.Frame(item, height=2, background=colors["background"])
            indicator.pack(fill=tk.X)
            controls.append((button, indicator))
            button.bind("<Left>", lambda event: move(event, -1))
            button.bind("<Right>", lambda event: move(event, 1))
        wide_minimum = len(items) * max(button.winfo_reqwidth() + 4 for button, _ in controls)
        compact_labels = ("Events", "DSP Chains", "Controls", "Transitions", "Bank")

        def reflow(event):
            columns = len(items) if event.width >= wide_minimum else 3 if event.width >= 300 else 2
            width = max(1, event.width // columns)
            for index, item in enumerate(items):
                row, column = divmod(index, columns)
                button, _ = controls[index]
                label = pages[index][0] if columns == len(items) else compact_labels[index]
                button.configure(text=label)
                item.grid(row=row, column=column, sticky="ew", padx=(0, 4))
                item.configure(width=max(1, width - 4), height=button.winfo_reqheight() + 2)
                item.pack_propagate(False)

        for index, item in enumerate(items):
            item.grid(row=0, column=index, sticky="ew", padx=(0, 4))
        parent.bind("<Configure>", reflow)
        tabs.bind("<<NotebookTabChanged>>", redraw)
        redraw()

    def make_spatial_editor(self, page):
        self.play_index = tk.StringVar()
        self.voice_class = tk.StringVar()
        self.curve_target = tk.StringVar(value=next(iter(CURVE_FIELDS)))
        self.curve_controller = tk.StringVar(value="Occlusion")
        self.curve_index = tk.StringVar(value="1")
        self.point_x = tk.StringVar()
        self.point_y = tk.StringVar()
        self.point_shape = tk.StringVar(value="linear")
        self.spatial_title = tk.StringVar(value="No play action selected")
        ttk.Label(page, text="Property Inspector", style="Section.TLabel").pack(anchor="w")
        ttk.Label(page, textvariable=self.spatial_title, style="Meta.TLabel", wraplength=320).pack(
            anchor="w", pady=(2, 8)
        )
        row = ttk.Frame(page)
        row.pack(fill=tk.X, pady=(0, 5))
        ttk.Label(row, text="Action", style="Meta.TLabel").pack(side=tk.LEFT)
        self.play_choice = ttk.Combobox(row, textvariable=self.play_index, state="readonly", width=4)
        tip(self.play_choice, "Play Action", "Choose which Play action to edit.")
        self.play_choice.pack(side=tk.LEFT, padx=(4, 7))
        self.play_choice.bind("<<ComboboxSelected>>", lambda _: self.load_spatial_settings())
        row = ttk.Frame(page)
        row.pack(fill=tk.X, pady=(0, 8))
        ttk.Label(row, text="Voice class", style="Meta.TLabel").pack(side=tk.LEFT)
        self.class_choice = ttk.Combobox(row, textvariable=self.voice_class, width=9)
        tip(self.class_choice, "Voice class", "Choose the voice class for this Play action.")
        self.class_choice.pack(side=tk.LEFT, padx=4, fill=tk.X, expand=True)
        ttk.Button(row, text="Apply Voice Class", command=self.apply_routing).pack(side=tk.RIGHT)

        bindings = ttk.Frame(page, style="Card.TFrame", padding=7)
        bindings.pack(fill=tk.X, pady=(0, 7))
        heading = ttk.Frame(bindings, style="Card.TFrame")
        heading.pack(fill=tk.X, pady=(0, 5))
        ttk.Label(heading, text="RTPC Bindings", style="Card.TLabel").pack(side=tk.LEFT)
        self.toolbar_menu(heading, "+ Add Curve", self.curve_target_menu, side=tk.RIGHT)
        self.curve_bindings = ttk.Treeview(
            bindings, show="headings", selectmode="browse", height=3, columns=("output", "input", "mode")
        )
        for column, label, width in (("output", "Y Axis", 115), ("input", "X Axis", 75), ("mode", "Mode", 65)):
            self.curve_bindings.heading(column, text=label, anchor="w")
            self.curve_bindings.column(column, width=width, minwidth=45, anchor="w")
        self.curve_bindings.pack(fill=tk.X)
        self.curve_bindings.bind("<<TreeviewSelect>>", self.select_curve_binding)

        targets = ttk.Frame(page, style="Card.TFrame", padding=7)
        targets.pack(fill=tk.X, pady=(0, 7))
        ttk.Label(targets, text="Y Axis", style="Card.TLabel").grid(row=0, column=0, sticky="w")
        target = ttk.Combobox(
            targets, textvariable=self.curve_target, values=tuple(CURVE_FIELDS), state="readonly", width=15
        )
        tip(target, "Curve output", "Choose the audio parameter this curve controls.")
        target.grid(row=0, column=1, sticky="ew", padx=5, pady=2)
        target.bind("<<ComboboxSelected>>", lambda _: self.load_curve())
        self.curve_index_entry = ttk.Spinbox(
            targets, textvariable=self.curve_index, from_=1, to=8, width=3, command=self.load_curve
        )
        tip(self.curve_index_entry, "Layer or send number", "Choose which layer or auxiliary send to automate.")
        self.curve_index_entry.grid(row=0, column=2, sticky="e")
        self.curve_index_entry.bind("<Return>", lambda _: self.load_curve())
        self.curve_index_entry.bind("<FocusOut>", lambda _: self.load_curve_if_index_changed())
        ttk.Label(targets, text="X Axis", style="Card.TLabel").grid(row=1, column=0, sticky="w")
        self.controller_choice = ttk.Combobox(targets, textvariable=self.curve_controller, width=15)
        tip(self.controller_choice, "RTPC input", "Choose the input that drives the curve.")
        self.controller_choice.grid(row=1, column=1, columnspan=2, sticky="ew", padx=(5, 0), pady=2)
        self.controller_choice.bind("<<ComboboxSelected>>", lambda _: self.draw_curve())
        targets.columnconfigure(1, weight=1)

        plot = ttk.Frame(page, style="Card.TFrame", padding=(6, 6))
        plot.pack(fill=tk.X, pady=(0, 7))
        plot_tools = ttk.Frame(plot, style="Card.TFrame")
        plot_tools.pack(fill=tk.X)
        ttk.Label(plot_tools, text="RTPC Response", style="Card.TLabel").pack(side=tk.LEFT)
        self.show_layer_curves = tk.BooleanVar()
        ttk.Checkbutton(plot_tools, text="Layer gains", variable=self.show_layer_curves, command=self.draw_curve).pack(
            side=tk.RIGHT
        )
        self.curve_plot = tk.Canvas(plot, background=COLORS["plot"], highlightthickness=0, height=205)
        tip(self.curve_plot, "Curve graph", "Drag a point to change its input and output values.")
        self.curve_plot.pack(fill=tk.X, pady=(5, 0))
        self.curve_plot.bind("<Configure>", lambda _: self.draw_curve())
        self.curve_plot.bind("<Button-1>", self.begin_curve_drag)
        self.curve_plot.bind("<B1-Motion>", self.drag_curve_point)
        self.curve_plot.bind("<ButtonRelease-1>", self.end_curve_drag)
        self.curve_plot.bind("<Shift-Button-1>", self.scrub_curve)
        self.curve_plot.bind("<Shift-B1-Motion>", self.scrub_curve)
        self.curve_points_screen = []
        self.curve_drag = None
        self.curve_bounds = None
        preview = ttk.Frame(plot, style="Card.TFrame")
        preview.pack(fill=tk.X, pady=(6, 0))
        self.scrub_value = tk.DoubleVar(value=0)
        self.scrub_label = tk.StringVar(value="Input 0")
        self.game_input_label = tk.StringVar()
        ttk.Label(preview, textvariable=self.scrub_label, style="Card.TLabel").pack(anchor="w")
        self.scrub_slider = ttk.Scale(
            preview, from_=0, to=100, variable=self.scrub_value, command=self.update_scrub_value
        )
        tip(
            self.scrub_slider, "RTPC scrub", "Drag to change the live preview input. You can also Shift-drag the graph."
        )
        self.scrub_slider.pack(fill=tk.X, pady=(0, 5))
        preview_buttons = ttk.Frame(preview, style="Card.TFrame")
        preview_buttons.pack(fill=tk.X)
        tip(
            ttk.Button(preview_buttons, text="Play Event", command=self.start_event_preview),
            "Play Event",
            "Audition the event through Miles with its DSP and current RTPC value.",
        ).pack(side=tk.LEFT)
        self.preview_loop = tk.BooleanVar()
        tip(
            ttk.Checkbutton(preview_buttons, text="Loop", variable=self.preview_loop),
            "Loop",
            "Keep the selected Play action running while you audition changes.",
        ).pack(side=tk.LEFT)
        room = ttk.Combobox(
            preview_buttons,
            textvariable=self.preview_room,
            state="readonly",
            values=tuple(ROOM_LABELS.values()),
            width=12,
        )
        room.pack(side=tk.RIGHT, fill=tk.X, expand=True)
        tip(room, "Preview room", "Audition Dry or the stock Apex Small Room and Large Room convolution IRs.")
        room.bind("<<ComboboxSelected>>", self.change_preview_room)
        self.game_input_button = ttk.Button(preview, text="Use Game Input…", command=self.bind_curve_game_input)
        self.game_input_button.pack(anchor="w", pady=(5, 0))
        ttk.Label(preview, textvariable=self.game_input_label, style="Card.TLabel", wraplength=280).pack(anchor="w")

        points = ttk.Frame(page, style="Card.TFrame", padding=(6, 6))
        points.pack(fill=tk.X)
        ttk.Label(points, text="Curve Points", style="Card.TLabel").pack(anchor="w", pady=(0, 5))
        point_rows = ttk.Frame(points, style="Card.TFrame")
        point_rows.pack(fill=tk.BOTH, expand=True)
        self.point_table = ttk.Treeview(
            point_rows, show="headings", selectmode="browse", columns=("input", "output", "shape"), height=2
        )
        for column, width in (("input", 60), ("output", 65), ("shape", 74)):
            self.point_table.heading(column, text=column.capitalize(), anchor="w")
            self.point_table.column(column, width=width, minwidth=38, stretch=False, anchor="w")
        scroll = ttk.Scrollbar(point_rows, command=self.point_table.yview)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        self.point_table.configure(yscrollcommand=scroll.set)
        self.point_table.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.point_table.bind("<<TreeviewSelect>>", lambda _: self.select_point())
        point_fields = ttk.Frame(points, style="Card.TFrame")
        point_fields.pack(side=tk.BOTTOM, fill=tk.X, pady=(8, 6), before=point_rows)
        for i, (label, variable) in enumerate((("Input", self.point_x), ("Output", self.point_y))):
            ttk.Label(point_fields, text=label, style="Card.TLabel").grid(row=0, column=i, sticky="w")
            tip(ttk.Entry(point_fields, textvariable=variable, width=8), f"Curve point {label.lower()}").grid(
                row=1, column=i, sticky="ew", padx=(0, 5)
            )
        ttk.Label(point_fields, text="Shape", style="Card.TLabel").grid(row=0, column=2, sticky="w")
        tip(
            ttk.Combobox(
                point_fields,
                textvariable=self.point_shape,
                state="readonly",
                width=8,
                values=("linear", "step", "quadratic", "cubic"),
            ),
            "Curve shape",
            "Choose how the curve reaches the next point.",
        ).grid(row=1, column=2, sticky="ew")
        point_buttons = ttk.Frame(points, style="Card.TFrame")
        point_buttons.pack(side=tk.BOTTOM, fill=tk.X, before=point_fields)
        ttk.Button(point_buttons, text="Set Point", command=self.set_point).pack(side=tk.LEFT)
        ttk.Button(point_buttons, text="Delete Point", command=self.delete_point).pack(side=tk.RIGHT)

        row = ttk.Frame(page)
        row.pack(fill=tk.X, pady=(7, 0))
        ttk.Button(row, text="Load Example", command=self.default_curve).pack(side=tk.LEFT)
        ttk.Button(row, text="Remove Curve", command=lambda: self.apply_curve(remove=True)).pack(side=tk.LEFT, padx=7)
        ttk.Button(row, text="Apply Curve", style="Export.TButton", command=self.apply_curve).pack(side=tk.RIGHT)
        self.pending_points = []

    def load_curve_if_index_changed(self):
        if self.curve_index.get() != getattr(self, "loaded_curve_index", ""):
            self.load_curve()

    def refresh_play_choices(self):
        actions = self.events[self.active_event]["actions"] if self.active_event else []
        choices = [str(i + 1) for i, row in enumerate(actions) if isinstance(row, dict) and "layers" in row]
        self.play_choice.configure(values=choices)
        if self.play_index.get() not in choices:
            self.play_index.set(choices[-1] if choices else "")
        self.load_spatial_settings()

    def selected_play(self):
        actions = self.events[self.active_event]["actions"] if self.active_event else []
        index = self.play_index.get()
        if not index.isdecimal() or not 1 <= int(index) <= len(actions) or "layers" not in actions[int(index) - 1]:
            raise ValueError("Select a play action first")
        return actions[int(index) - 1]

    def load_spatial_settings(self):
        try:
            action = self.selected_play()
        except ValueError:
            action = {}
        self.voice_class.set(action.get("priority_class", ""))
        self.spatial_title.set(self.active_event or "No play action selected")
        self.load_curve()

    def apply_routing(self):
        try:
            self.commit()
            self.commit_project_controls()
            action = self.selected_play()
            name = self.voice_class.get().strip()
            if name and name not in self.project_controls["voices"].get("classes", {}):
                raise ValueError("Choose a voice class defined under Project Controls")
            if name:
                action["priority_class"] = name
            else:
                action.pop("priority_class", None)
            self.render_actions()
            self.status.set("Voice class applied to the selected play action.")
        except ValueError as error:
            self.status.set(str(error))

    @staticmethod
    def set_routing_mode(action, spatial):
        if spatial:
            action.pop("force_2d", None)
            action.setdefault("spatial", {})
        else:
            action["force_2d"] = True
            action.pop("spatial", None)
            for send in action.get("sends", []):
                if isinstance(send, dict) and send.get("spatial"):
                    send["spatial"] = False

    def spatial_menu(self, parent, include_curves=False):
        menu = self.menu(parent)
        menu.add_command(label="Inherit Spatialization", command=lambda: self.apply_spatial_mode(None))
        menu.add_command(label="Set 2D (Non-positional)", command=lambda: self.apply_spatial_mode(False))
        menu.add_command(label="Set 3D (Emitter Position)", command=lambda: self.apply_spatial_mode(True))
        if include_curves:
            menu.add_cascade(label="Attenuation", menu=self.attenuation_menu(parent))
            menu.add_cascade(label="Occlusion", menu=self.occlusion_menu(parent))
        return menu

    def attenuation_menu(self, parent):
        menu = self.menu(parent)
        menu.add_command(label="Set Distance Falloff…", command=self.distance_falloff)
        for label in ("Distance gain (dB)", "Distance low-pass (Hz)", "Distance spread (0 to 1)"):
            menu.add_command(label=label, command=lambda label=label: self.show_play_curve(label))
        return menu

    def occlusion_menu(self, parent):
        menu = self.menu(parent)
        menu.add_command(label="Occlusion Settings…", command=self.occlusion_settings)
        menu.add_command(
            label="Edit Occlusion Curve", command=lambda: self.show_play_curve("Main route gain (dB)", "Occlusion")
        )
        return menu

    def apply_spatial_mode(self, spatial):
        try:
            self.commit()
            action = self.selected_play()
            if spatial is None:
                action.pop("force_2d", None)
                action.pop("spatial", None)
            else:
                self.set_routing_mode(action, spatial)
            self.render_actions()
        except ValueError as error:
            self.status.set(str(error))

    def show_play_curve(self, field, controller=None):
        try:
            self.commit()
            self.selected_play()
            self.property_inspector.set_context("play", self.active_event, int(self.play_index.get()) - 1)
            self.property_inspector.show("RTPC")
            self.curve_target.set(field)
            self.load_curve()
            if controller:
                self.curve_controller.set(controller)
        except ValueError as error:
            self.status.set(str(error))

    def show_pitch_curve(self):
        self.show_play_curve("Action pitch (semitones)")

    def distance_falloff(self):
        try:
            self.commit()
            action = self.selected_play()
            current = action.get("spatial", {}).get("distance_gain_db") or [[0, 0], [512, -96]]
            near, far = current[0], current[-1]
            fields = [
                ("near", "Near distance (game units)", near[0], None),
                ("far", "Far distance (game units)", far[0] if len(current) > 1 else 512, None),
                ("near_gain", "Near gain (dB)", near[1], None),
                ("far_gain", "Far gain (dB)", far[1], None),
                (
                    "shape",
                    "Curve shape",
                    near[2] if len(near) > 2 else "linear",
                    ("linear", "quadratic", "cubic", "step"),
                ),
            ]

            def parse(values):
                start = numeric_input(values["near"], 0, 1_000_000, "Near distance")
                end = numeric_input(values["far"], start, 1_000_000, "Far distance")
                if start == end:
                    raise ValueError("Far distance must be greater than near distance.")
                return [
                    [start, numeric_input(values["near_gain"], -96, 12, "Near gain"), values["shape"]],
                    [end, numeric_input(values["far_gain"], -96, 12, "Far gain")],
                ]

            result = FieldsDialog(self.window, "Distance Falloff", fields, parse).result
            if result:
                self.set_routing_mode(action, True)
                action["spatial"]["distance_gain_db"] = result
                self.curve_target.set("Distance gain (dB)")
                self.render_actions()
        except ValueError as error:
            self.status.set(str(error))

    def curve_target_menu(self, parent):
        menu = self.menu(parent)
        for target in CURVE_FIELDS:
            menu.add_command(label=target, command=lambda target=target: self.show_play_curve(target))
        return menu

    def select_curve_binding(self, _):
        selected = self.curve_bindings.selection()
        if selected:
            target, index = selected[0].rsplit(":", 1)
            uses_index = target.startswith(("Layer ", "Send "))
            if target != self.curve_target.get() or (uses_index and index != self.curve_index.get()):
                self.curve_target.set(target)
                if uses_index:
                    self.curve_index.set(index)
                self.load_curve()

    def render_curve_bindings(self):
        self.curve_bindings.delete(*self.curve_bindings.get_children())
        try:
            action = self.selected_play()
        except ValueError:
            return
        for target in CURVE_FIELDS:
            collection = "layers" if target.startswith("Layer ") else "sends" if target.startswith("Send ") else None
            items = action.get(collection, [])
            indices = (range(1, len(items) + 1) if isinstance(items, list) else ()) if collection else (1,)
            for index in indices:
                try:
                    row, field, spatial = self.curve_location(action, target=target, index=str(index))
                except ValueError:
                    continue
                data = row.get(field)
                if data:
                    label = f"{target} {index}" if collection else target
                    controller = "Distance" if spatial else data.get("controller", "") if isinstance(data, dict) else ""
                    mode = "Attenuation" if spatial else "RTPC"
                    self.curve_bindings.insert("", "end", iid=f"{target}:{index}", values=(label, controller, mode))
        target = self.curve_target.get()
        index = self.curve_index.get() if target.startswith(("Layer ", "Send ")) else "1"
        item = f"{target}:{index}"
        if self.curve_bindings.exists(item):
            self.curve_bindings.selection_set(item)

    def curve_location(self, action, create=False, *, target=None, index=None):
        target = target or self.curve_target.get()
        section, field, _ = CURVE_FIELDS[target]
        row = action
        if target.startswith(("Layer ", "Send ")):
            collection = "layers" if target.startswith("Layer ") else "sends"
            items = action.get(collection, [])
            index = index or self.curve_index.get()
            if not isinstance(items, list) or not index.isdecimal() or not 1 <= int(index) <= len(items):
                raise ValueError(f"Choose an existing entry in {collection}")
            index = int(index) - 1
            row = items[index]
            if collection == "layers" and isinstance(row, str):
                row = {"source": row}
                if create:
                    items[index] = row
            if not isinstance(row, dict):
                raise ValueError(f"Fix the selected {collection} entry in Event Actions")
        if section:
            row = row.setdefault(section, {}) if create else row.get(section, {})
            if not isinstance(row, dict):
                raise ValueError(f"Fix the {section} settings in Event Actions")
        return row, field, section == "spatial"

    def write_curve(self, points):
        self.pending_points = (
            sorted(
                [
                    point
                    for point in points
                    if isinstance(point, list)
                    and len(point) in (2, 3)
                    and all(type(value) in (int, float) and -1e9 <= value <= 1e9 for value in point[:2])
                    and (len(point) == 2 or point[2] in ("linear", "step", "quadratic", "cubic"))
                ],
                key=lambda point: point[0],
            )
            if isinstance(points, list)
            else []
        )
        self.point_table.delete(*self.point_table.get_children())
        for i, point in enumerate(self.pending_points):
            self.point_table.insert(
                "",
                "end",
                iid=str(i),
                values=(f"{point[0]:g}", f"{point[1]:g}", point[2] if len(point) == 3 else "linear"),
            )
        self.point_x.set("")
        self.point_y.set("")
        self.point_shape.set("linear")
        sample = self.pending_points or CURVE_FIELDS[self.curve_target.get()][2]
        low, high = sample[0][0], sample[-1][0]
        high = max(low + 0.000001, high)
        self.scrub_slider.configure(from_=low, to=high)
        self.scrub_value.set(min(high, max(low, self.scrub_value.get())))
        self.scrub_label.set(f"Input {self.scrub_value.get():.4g}")
        self.draw_curve()

    def update_scrub_value(self, value):
        self.scrub_value.set(float(value))
        distance = self.curve_target.get().startswith("Distance ")
        self.scrub_label.set(f"{'Distance' if distance else 'Input'} {self.scrub_value.get():.4g}")
        if (
            self.native_preview_state in ("playing", "paused")
            and self.preview_event_request["event"] == self.active_event
        ):
            self.send_native_preview("position" if distance else "set", **self.event_preview_settings())
        self.draw_curve()

    def scrub_curve(self, event):
        if self.curve_bounds:
            low, high, _, _, left, right, _, _ = self.curve_bounds
            fraction = min(1, max(0, (event.x - left) / (right - left)))
            self.update_scrub_value(low + (high - low) * fraction)
        return "break"

    def load_curve(self):
        target = self.curve_target.get()
        self.loaded_curve_index = self.curve_index.get()
        self.curve_index_entry.configure(state="normal" if target.startswith(("Layer ", "Send ")) else "disabled")
        self.controller_choice.configure(state="disabled" if target.startswith("Distance ") else "normal")
        try:
            row, field, spatial = self.curve_location(self.selected_play())
            data = row.get(field, [] if spatial else {})
            if not spatial and not isinstance(data, dict):
                raise ValueError("Invalid RTPC data")
            if not spatial and data.get("controller"):
                self.curve_controller.set(data["controller"])
            points = data if spatial else data.get("points", [])
        except ValueError:
            points = []
        hook = self.project_controls["game_bindings"].get(self.active_event, {})
        self.game_input_label.set(
            f"Game input: {hook.get('parameter', GAME_INPUT_LABELS.get(hook.get('source'), ''))}"
            if points and hook and self.curve_controller.get() == "CodeValue"
            else ""
        )
        self.write_curve(points)
        self.render_curve_bindings()

    def select_point(self):
        selected = self.point_table.selection()
        if selected:
            point = self.pending_points[int(selected[0])]
            self.point_x.set(f"{point[0]:g}")
            self.point_y.set(f"{point[1]:g}")
            self.point_shape.set(point[2] if len(point) == 3 else "linear")
        self.draw_curve()

    def set_point(self):
        try:
            x, y = float(self.point_x.get()), float(self.point_y.get())
            if not all(math.isfinite(value) and abs(value) <= 1e9 for value in (x, y)):
                raise ValueError
        except ValueError:
            self.status.set("Enter numeric input and output values for the point.")
            return
        point = [x, y]
        if self.point_shape.get() != "linear":
            point.append(self.point_shape.get())
        points = sorted([value for value in self.pending_points if value[0] != x] + [point])
        self.write_curve(points)
        i = str(points.index(point))
        self.point_table.selection_set(i)
        self.point_table.see(i)

    def delete_point(self):
        selected = self.point_table.selection()
        if not selected:
            self.status.set("Select a curve point to delete.")
            return
        self.write_curve([point for i, point in enumerate(self.pending_points) if str(i) != selected[0]])

    def layer_gain_curves(self):
        if not self.show_layer_curves.get() or self.curve_target.get() not in (
            "Main route gain (dB)",
            "Layer gain (dB)",
        ):
            return []
        try:
            action = self.selected_play()
        except ValueError:
            return []
        overlays = []
        for index, layer in enumerate(action.get("layers", []), 1):
            if not isinstance(layer, dict):
                continue
            rtpc = layer.get("rtpc")
            binding = rtpc.get("gain_db") if isinstance(rtpc, dict) else None
            if not isinstance(binding, dict) or binding.get("controller") != self.curve_controller.get():
                continue
            if self.curve_target.get() == "Layer gain (dB)" and str(index) == self.curve_index.get():
                continue
            points = binding.get("points")
            if (
                isinstance(points, list)
                and points
                and all(
                    isinstance(point, list)
                    and len(point) in (2, 3)
                    and all(type(value) in (int, float) and math.isfinite(value) for value in point[:2])
                    for point in points
                )
            ):
                overlays.append((layer.get("source", f"Layer {index}"), sorted(points, key=lambda point: point[0])))
        return overlays

    def begin_curve_drag(self, event):
        for index, x, y in self.curve_points_screen:
            if (event.x - x) ** 2 + (event.y - y) ** 2 <= 81:
                self.curve_drag = (index, self.curve_bounds)
                self.point_table.selection_set(str(index))
                return

    def drag_curve_point(self, event):
        if self.curve_drag is None:
            return
        index, (x0, x1, y0, y1, left, right, top, bottom) = self.curve_drag
        points = self.pending_points
        if index >= len(points):
            return
        mapped_x = x0 + (event.x - left) * (x1 - x0) / (right - left)
        mapped_y = y0 + (bottom - event.y) * (y1 - y0) / (bottom - top)
        min_x = math.nextafter(points[index - 1][0], math.inf) if index else x0
        max_x = math.nextafter(points[index + 1][0], -math.inf) if index + 1 < len(points) else x1
        points[index] = [
            min(max_x, max(min_x, round(mapped_x, 4))),
            min(y1, max(y0, round(mapped_y, 4))),
            *points[index][2:],
        ]
        self.write_curve(points)
        self.point_table.selection_set(str(index))

    def end_curve_drag(self, _):
        self.curve_drag = None
        self.draw_curve()

    def draw_curve(self):
        canvas, colors = self.curve_plot, COLORS
        width, height = canvas.winfo_width(), canvas.winfo_height()
        canvas.delete("all")
        if width < 100 or height < 85:
            return
        left, top, right, bottom = 44, 18, width - 22, height - 40
        points = self.pending_points
        overlays = self.layer_gain_curves()
        sample = list(points or CURVE_FIELDS[self.curve_target.get()][2])
        for _, curve in overlays:
            sample.extend(curve)
        x0, x1 = min(p[0] for p in sample), max(p[0] for p in sample)
        y0, y1 = min(p[1] for p in sample), max(p[1] for p in sample)
        if x1 == x0:
            x0, x1 = x0 - 1, x1 + 1
        if y1 == y0:
            y0, y1 = y0 - 1, y1 + 1
        if self.curve_drag:
            x0, x1, y0, y1, left, right, top, bottom = self.curve_drag[1]
        self.curve_bounds = (x0, x1, y0, y1, left, right, top, bottom)
        self.curve_points_screen = []

        def coords(x, y):
            return (left + (x - x0) / (x1 - x0) * (right - left), bottom - (y - y0) / (y1 - y0) * (bottom - top))

        for i in range(5):
            fraction = i / 4
            x = left + (right - left) * fraction
            y = bottom - (bottom - top) * fraction
            canvas.create_line(x, top, x, bottom, fill=colors["line"] if i in (0, 4) else colors["panel"])
            canvas.create_line(left, y, right, y, fill=colors["line"] if i in (0, 4) else colors["panel"])
            canvas.create_text(
                x, bottom + 12, text=f"{x0+fraction*(x1-x0):.4g}", fill=colors["subtle"], font=("Segoe UI", 8)
            )
            canvas.create_text(
                left - 8, y, text=f"{y0+fraction*(y1-y0):.4g}", anchor="e", fill=colors["subtle"], font=("Segoe UI", 8)
            )
        input_name = (
            "Distance (game units)" if self.curve_target.get().startswith("Distance ") else self.curve_controller.get()
        )
        canvas.create_text(
            (left + right) / 2, height - 10, text=input_name, fill=colors["subtle"], font=("Segoe UI", 8)
        )
        marker, _ = coords(min(x1, max(x0, self.scrub_value.get())), y0)
        canvas.create_line(marker, top, marker, bottom, fill=colors["accent"], dash=(3, 3))
        if not points and not overlays:
            canvas.create_text(
                (left + right) / 2,
                (top + bottom) / 2 - 12,
                text="No curve assigned",
                fill=colors["text"],
                font=("Segoe UI Semibold", 13),
            )
            canvas.create_text(
                (left + right) / 2,
                (top + bottom) / 2 + 13,
                text=(
                    "Set points or load an example."
                    if self.play_index.get()
                    else "Select a play action to edit its response."
                ),
                fill=colors["subtle"],
                font=("Segoe UI", 9),
            )
            return

        def draw_line(curve, color, line_width):
            line = []
            for point, end in zip(curve, curve[1:]):
                shape = point[2] if len(point) == 3 else "linear"
                # One sample per covered canvas pixel along the segment.
                steps = max(1, int(abs(coords(*end[:2])[0] - coords(*point[:2])[0])))
                for i in range(steps):
                    t = i / steps
                    blend = {"step": 0, "quadratic": t * t, "cubic": t * t * t}.get(shape, t)
                    line.extend(coords(point[0] + (end[0] - point[0]) * t, point[1] + (end[1] - point[1]) * blend))
            if curve:
                line.extend(coords(*curve[-1][:2]))
            if len(line) > 2:
                canvas.create_line(*line, fill=color, width=line_width)

        for i, (name, curve) in enumerate(overlays):
            color = ("#70b5b1", "#a493d3", "#c2ad6f", "#75a3d8")[i % 4]
            draw_line(curve, color, 1.5)
            canvas.create_text(right - 3, top + 3 + i * 11, text=name, anchor="ne", fill=color, font=("Segoe UI", 8))
        draw_line(points, colors["curve"], 2.0)
        selected = self.point_table.selection()
        for index, point in enumerate(points):
            x, y = coords(*point[:2])
            self.curve_points_screen.append((index, x, y))
            active = bool(selected and selected[0] == str(index))
            radius = 5 if active else 3.5
            canvas.create_oval(
                x - radius,
                y - radius,
                x + radius,
                y + radius,
                fill=colors["selection"] if active else colors["plot"],
                outline=colors["subtle"],
                width=1.5,
            )

    def default_curve(self):
        self.write_curve(CURVE_FIELDS[self.curve_target.get()][2])

    def bind_curve_game_input(self):
        try:
            self.commit()
            self.commit_project_controls()
            action = self.selected_play()
            _, _, spatial = self.curve_location(action)
            if spatial:
                raise ValueError("Distance is driven by the emitter position. Choose a gain or pitch RTPC output.")
            points = deepcopy(self.pending_points or CURVE_FIELDS[self.curve_target.get()][2])
            if any(not 0 <= point[0] <= 100 for point in points):
                raise ValueError("A game input uses a 0 to 100 curve. Edit the input points or load the example first.")
            current = self.project_controls["game_bindings"].get(self.active_event, {})
            labels = {label: key for key, label in GAME_INPUT_LABELS.items()}
            fields = [
                ("signal", "Game input", GAME_INPUT_LABELS[current.get("source", "custom_value")], tuple(labels)),
                ("parameter", "Custom parameter name", current.get("parameter", "gameValue"), None),
                ("low", "Custom input minimum", current.get("input_min", 0), None),
                ("high", "Custom input maximum", current.get("input_max", 100), None),
                ("speed", "Speed for 100 (game units/s)", current.get("input_max", 500), None),
            ]

            def parse(values):
                signal = labels[values["signal"]]
                if signal == "custom_value":
                    low = numeric_input(values["low"], -100000, 100000, "Input minimum")
                    high = numeric_input(values["high"], low, 100000, "Input maximum")
                    if high - low < 0.000001:
                        raise ValueError("Input maximum must exceed input minimum.")
                    return dict(
                        source=signal, parameter=checked_event_name(values["parameter"]), input_min=low, input_max=high
                    )
                if signal == "speed_units_per_second":
                    return dict(source=signal, input_max=numeric_input(values["speed"], 1, 100000, "Speed"))
                return {"source": signal}

            result = FieldsDialog(self.window, "Use Game Input", fields, parse).result
            if result is None:
                return
            row, field, _ = self.curve_location(action, create=True)
            row[field] = {"controller": "CodeValue", "points": points}
            self.project_controls["game_bindings"][self.active_event] = result
            label = result.get("parameter", GAME_INPUT_LABELS[result["source"]])
            self.render_actions()
            self.render_project_controls()
            self.game_input_label.set(f"Game input: {label}")
            self.status.set(f"{label} now drives this curve.")
        except ValueError as error:
            self.status.set(str(error))

    def apply_curve(self, remove=False):
        try:
            self.commit()
            action = self.selected_play()
            if remove:
                row, field, _ = self.curve_location(action)
                row.pop(field, None)
            else:
                points = self.pending_points
                if not isinstance(points, list) or not points:
                    raise ValueError("Enter at least one [input, output] pair")
                if any(
                    not isinstance(point, list)
                    or len(point) not in (2, 3)
                    or any(type(value) not in (int, float) for value in point[:2])
                    or len(point) == 3
                    and point[2] not in ("linear", "step", "quadratic", "cubic")
                    for point in points
                ):
                    raise ValueError("Use [input, output] or add linear, step, quadratic, or cubic")
                controller = self.curve_controller.get().strip()
                if not self.curve_target.get().startswith("Distance ") and not controller:
                    raise ValueError("Choose an RTPC input")
                row, field, spatial = self.curve_location(action, create=True)
                if spatial:
                    action.pop("force_2d", None)
                row[field] = points if spatial else {"controller": controller, "points": points}
            self.render_actions()
            self.status.set("Curve removed." if remove else "Curve applied to the selected play action.")
        except ValueError as error:
            self.status.set(str(error))

    def occlusion_settings(self):
        fields = [
            ("cutoff", "Low-pass cutoff (Hz)", 1200, None),
            ("start", "Muffling starts at (%)", 0, None),
            ("end", "Fully occluded at (%)", 100, None),
            ("wet", "Fully occluded gain (dB)", 0, None),
        ]

        def parse(values):
            start = numeric_input(values["start"], 0, 100, "Muffling start")
            end = numeric_input(values["end"], start, 100, "Full occlusion")
            if start == end:
                raise ValueError("Full occlusion must be above the muffling start.")
            return (
                whole_input(values["cutoff"], 50, 20_000, "Low-pass cutoff"),
                start,
                end,
                numeric_input(values["wet"], -96, 12, "Occluded gain"),
            )

        try:
            self.commit()
            self.selected_play()
            result = FieldsDialog(self.window, "Occlusion Settings", fields, parse).result
            if result:
                self.add_occlusion_muffle(*result)
        except ValueError as error:
            self.status.set(str(error))

    def add_occlusion_muffle(self, cutoff=1200, start=0, end=100, wet_gain=0):
        try:
            self.commit()
            self.commit_dsp()
            action = self.selected_play()
            sends = action.get("sends", [])
            if not isinstance(sends, list) or any(not isinstance(send, dict) for send in sends):
                raise ValueError("Fix the sends in Event Actions")

            def occlusion_send(send):
                name = str(send.get("bus", ""))
                return (name == "occlusion_lowpass" or name.startswith("occlusion_lowpass_")) and send.get(
                    "gain_rtpc", {}
                ).get("controller") == "Occlusion"

            if len(sends) >= 7 and not any(occlusion_send(send) for send in sends):
                raise ValueError("Remove a send before adding the occlusion preset")
            bus_name = "occlusion_lowpass" if cutoff == 1200 else f"occlusion_lowpass_{cutoff}"
            if action.get("bus") == bus_name:
                raise ValueError("Choose a separate main bus before adding the occlusion preset")
            bus = self.dsp["buses"].get(bus_name)
            if bus and not any(effect.get("type") == "lowpass" for effect in bus["effects"]):
                raise ValueError("The occlusion bus needs a low-pass effect")
            if not bus and len(self.dsp["buses"]) >= 16:
                raise ValueError("Remove an unused DSP bus before adding another occlusion cutoff.")
            self.dsp["buses"].setdefault(
                bus_name, {"parent": 2, "effects": [{"type": "lowpass", "parameters": {"cutoff_hz": cutoff}}]}
            )
            pts = [[0, 0], [25, -0.69], [50, -3.01], [75, -8.34], [100, -96]]
            dry = [[start + (end - start) * x / 100, gain] for x, gain in pts]
            action["route_gain_rtpc"] = {"controller": "Occlusion", "points": dry}
            wet = {
                "bus": bus_name,
                "gain_db": 0,
                "gain_rtpc": {
                    "controller": "Occlusion",
                    "points": [
                        [start + (end - start) * (100 - x) / 100, max(-96, min(12, gain + wet_gain))]
                        for x, gain in reversed(pts)
                    ],
                },
            }
            action["sends"] = [send for send in sends if not occlusion_send(send)] + [wet]
            self.selected_dsp.set(bus_name)
            self.render_dsp()
            self.render_actions()
            self.status.set("Added an Occlusion crossfade between the main route and a low-pass send.")
        except ValueError as error:
            self.status.set(str(error))

    @staticmethod
    def validate_project_controls(data):
        keys(data, (), ("controllers", "voices", "game_bindings"))
        candidate = {key: data.get(key, {}) for key in ("controllers", "voices", "game_bindings")}
        if any(not isinstance(value, dict) for value in candidate.values()):
            raise ValueError("Project controls must contain controller, voice, and gameplay objects")
        if not isinstance(candidate["voices"].get("classes", {}), dict):
            raise ValueError("Voice classes must be an object")
        return candidate

    def commit_project_controls(self, force=False):
        if not (force or self.show_project_json.get()):
            return
        self.project_controls = self.validate_project_controls(json.loads(self.project_editor.get("1.0", "end-1c")))
        self.refresh_control_choices()

    def refresh_control_choices(self):
        self.controller_choice.configure(values=(*GAME_CONTROLLERS, *sorted(self.project_controls["controllers"])))
        self.class_choice.configure(values=("", *sorted(self.project_controls["voices"].get("classes", {}))))

    def render_project_controls(self):
        self.project_editor.delete("1.0", tk.END)
        self.project_editor.insert("1.0", json.dumps(self.project_controls, indent=2))
        self.project_editor.edit_reset()
        self.refresh_control_choices()
        self.control_table.delete(*self.control_table.get_children())
        voices = self.project_controls["voices"]
        self.control_table.insert(
            "",
            "end",
            iid="limits",
            values=(
                "Voice limits",
                "Project",
                f'{voices.get("physical_limit", "Stock")} physical, {voices.get("virtual_limit", "Stock")} virtual',
            ),
        )
        for name, row in sorted(self.project_controls["controllers"].items()):
            if isinstance(row, dict):
                self.control_table.insert(
                    "",
                    "end",
                    iid=f"controller:{name}",
                    values=("Controller", name, f'{row.get("min")} to {row.get("max")} (default {row.get("default")})'),
                )
        for name, row in sorted(voices.get("classes", {}).items()):
            if isinstance(row, dict):
                self.control_table.insert(
                    "",
                    "end",
                    iid=f"voice:{name}",
                    values=(
                        "Voice class",
                        name,
                        f'{row.get("physical_limit")} physical, {row.get("virtual_limit")} virtual, {row.get("overflow", "virtualize")}',
                    ),
                )
        for name, row in sorted(self.project_controls["game_bindings"].items()):
            if isinstance(row, dict):
                source = row.get("source")
                label = GAME_INPUT_LABELS.get(source, str(source))
                if source == "custom_value":
                    label += f', {row.get("parameter", "gameValue")} ({row.get("input_min", 0)} to {row.get("input_max", 100)})'
                self.control_table.insert("", "end", iid=f"binding:{name}", values=("Game binding", name, label))

    def toggle_project_editor(self):
        if self.show_project_json.get():
            self.render_project_controls()
            self.project_table_panel.place_forget()
            self.project_json_panel.place(relwidth=1, relheight=1)
            return
        try:
            self.commit_project_controls(force=True)
        except ValueError as error:
            self.show_project_json.set(True)
            self.status.set(str(error))
            return
        self.render_project_controls()
        self.project_json_panel.place_forget()
        self.project_table_panel.place(relwidth=1, relheight=1)

    def edit_project_control(self):
        selected = self.control_table.selection()
        if not selected:
            return
        kind, _, name = selected[0].partition(":")
        if kind == "controller":
            self.add_controller_definition(name)
        elif kind == "voice":
            self.add_voice_class(name)
        elif kind == "limits":
            self.add_voice_class(edit_limits=True)
        elif kind == "binding":
            self.add_game_binding(name)

    def remove_project_control(self):
        selected = self.control_table.selection()
        if not selected:
            return
        kind, _, name = selected[0].partition(":")

        def contains_controller(value):
            if isinstance(value, dict):
                return value.get("controller") == name or any(contains_controller(item) for item in value.values())
            if isinstance(value, list):
                return any(contains_controller(item) for item in value)
            return False

        try:
            self.commit()
            self.commit_project_controls()
            voices = self.project_controls["voices"]
            if kind == "limits":
                for key in ("physical_limit", "virtual_limit", "overflow"):
                    voices.pop(key, None)
            elif kind == "controller":
                if contains_controller(self.events):
                    raise ValueError(f"{name} is assigned to an event. Remove its automation first.")
                self.project_controls["controllers"].pop(name, None)
            elif kind == "voice":
                if any(row.get("priority_class") == name for event in self.events.values() for row in event["actions"]):
                    raise ValueError(f"{name} is assigned to an event. Change its voice class first.")
                voices.get("classes", {}).pop(name, None)
            else:
                self.project_controls["game_bindings"].pop(name, None)
            self.render_project_controls()
            self.refresh_bank_contents()
        except ValueError as error:
            self.status.set(str(error))

    def add_controller_definition(self, name=None):
        try:
            self.commit_project_controls()
            controls = self.project_controls["controllers"]
            n = next(i for i in range(1, len(controls) + 2) if f"GameplayValue{i}" not in controls)
            current = controls.get(name, {})
            fields = [] if name else [("name", "Controller name", f"GameplayValue{n}", None)]
            fields += [
                ("min", "Minimum", current.get("min", 0), None),
                ("max", "Maximum", current.get("max", 100), None),
                ("default", "Default", current.get("default", 0), None),
            ]

            def parse(values):
                chosen = name or checked_event_name(values["name"])
                if not name and any(chosen.casefold() == used.casefold() for used in (*GAME_CONTROLLERS, *controls)):
                    raise ValueError("That controller already exists.")
                low = numeric_input(values["min"], -100000, 100000, "Minimum")
                high = numeric_input(values["max"], low, 100000, "Maximum")
                if high == low:
                    raise ValueError("Maximum must exceed minimum.")
                return chosen, {
                    "min": low,
                    "max": high,
                    "default": numeric_input(values["default"], low, high, "Default"),
                }

            result = FieldsDialog(self.window, "Controller", fields, parse).result
            if result:
                controls[result[0]] = result[1]
                self.render_project_controls()
        except ValueError as error:
            self.status.set(str(error))

    def add_voice_class(self, name=None, edit_limits=False):
        try:
            self.commit_project_controls()
            voices = self.project_controls["voices"]
            classes = voices.get("classes", {})
            n = next(i for i in range(1, len(classes) + 2) if f"custom_voice_{i}" not in classes)
            current = voices if edit_limits else classes.get(name, {})
            fields = [] if name or edit_limits else [("name", "Voice class name", f"custom_voice_{n}", None)]
            fields += [
                ("physical_limit", "Physical voices", current.get("physical_limit", 57 if edit_limits else 8), None),
                ("virtual_limit", "Virtual voices", current.get("virtual_limit", 13 if edit_limits else 8), None),
                (
                    "overflow",
                    "When the limit is reached",
                    current.get("overflow", "virtualize"),
                    ("virtualize", "stop"),
                ),
            ]
            if not edit_limits:
                fields.append(("inherit_index", "Stock voice class index", current.get("inherit_index", 62), None))

            def parse(values):
                chosen = "" if edit_limits else name or checked_name(values["name"])
                if not edit_limits and not name and chosen in classes:
                    raise ValueError("That voice class already exists.")
                row = {
                    field: whole_input(values[field], 0, cap, label)
                    for field, cap, label in (
                        ("physical_limit", 255, "Physical voices"),
                        ("virtual_limit", 65534, "Virtual voices"),
                    )
                }
                row["overflow"] = values["overflow"]
                if not edit_limits:
                    row["inherit_index"] = whole_input(values["inherit_index"], 0, 254, "Stock voice class index")
                return chosen, row

            result = FieldsDialog(
                self.window, "Project Voice Limits" if edit_limits else "Voice Class", fields, parse
            ).result
            if result:
                if edit_limits:
                    voices.update(result[1])
                else:
                    voices.setdefault("classes", {})[result[0]] = result[1]
                self.render_project_controls()
        except ValueError as error:
            self.status.set(str(error))

    def add_game_binding(self, event=None):
        try:
            editing = event is not None
            event = event or self.active_event
            if not event:
                raise ValueError("Select an event first")
            self.commit()
            self.commit_project_controls()
            bindings = self.project_controls["game_bindings"]
            current = bindings.get(event, {})
            choices = {label: key for key, label in GAME_INPUT_LABELS.items()}
            signal = current.get("source") if editing else choices[self.game_signal.get()]
            draft = {"source": signal}
            if signal == "custom_value":
                fields = [
                    ("parameter", "Game parameter name", current.get("parameter", "gameValue"), None),
                    ("input_min", "Input minimum", current.get("input_min", 0), None),
                    ("input_max", "Input maximum", current.get("input_max", 100), None),
                ]

                def parse(values):
                    low = numeric_input(values["input_min"], -100000, 100000, "Input minimum")
                    high = numeric_input(values["input_max"], low, 100000, "Input maximum")
                    if high - low < 0.000001:
                        raise ValueError("Input maximum must exceed input minimum.")
                    return dict(draft, parameter=checked_event_name(values["parameter"]), input_min=low, input_max=high)

                draft = FieldsDialog(self.window, f"Custom Game Parameter ({event})", fields, parse).result
                if draft is None:
                    return
            elif signal == "speed_units_per_second":
                fields = [("input_max", "Speed at full scale (game units/s)", current.get("input_max", 500), None)]
                draft = FieldsDialog(
                    self.window,
                    f"Speed Binding ({event})",
                    fields,
                    lambda values: dict(draft, input_max=numeric_input(values["input_max"], 1, 100000, "Speed")),
                ).result
                if draft is None:
                    return
            bindings[event] = draft
            self.render_project_controls()
            self.refresh_bank_contents()
            self.status.set("Game binding saved. Choose CodeValue as the input of an automation curve on this event.")
        except ValueError as error:
            self.status.set(str(error))

    @staticmethod
    def text_editor(parent):
        editor = tk.Text(
            parent,
            height=10,
            width=48,
            font=("Cascadia Mono", 10),
            wrap=tk.NONE,
            background=COLORS["input"],
            foreground=COLORS["text"],
            selectbackground=COLORS["selection"],
            selectforeground=COLORS["selection_text"],
            insertbackground=COLORS["text"],
            relief=tk.FLAT,
            padx=12,
            pady=10,
            undo=True,
            tabs=("24p",),
            highlightthickness=1,
            highlightbackground=COLORS["line"],
            highlightcolor=COLORS["accent"],
        )
        scroll = ttk.Scrollbar(parent, command=editor.yview)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        tip(editor, "Advanced JSON", "Edit the raw settings, then use Apply to save them.")
        editor.configure(yscrollcommand=scroll.set)
        editor.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        return editor

    @staticmethod
    def listbox(parent):
        return tk.Listbox(
            parent,
            height=5,
            width=23,
            background=COLORS["input"],
            foreground=COLORS["text"],
            selectbackground=COLORS["selection"],
            selectforeground=COLORS["selection_text"],
            font=("Segoe UI", 10),
            highlightthickness=1,
            highlightbackground=COLORS["line"],
            highlightcolor=COLORS["accent"],
            relief=tk.FLAT,
            exportselection=False,
        )

    def toggle_action_editor(self):
        if self.show_action_json.get():
            self.action_apply.pack(side=tk.RIGHT)
            self.action_table_panel.place_forget()
            self.action_json_panel.place(relwidth=1, relheight=1)
            return
        try:
            self.commit()
        except ValueError as error:
            self.show_action_json.set(True)
            self.status.set(str(error))
            return
        self.action_json_panel.place_forget()
        self.action_table_panel.place(relwidth=1, relheight=1)
        self.action_apply.pack_forget()
        self.render_action_table()

    def render_action_table(self):
        actions = self.events[self.active_event]["actions"] if self.active_event else []
        previous = self.action_table.selection()
        self.action_table.delete(*self.action_table.get_children())
        for i, row in enumerate(actions, 1):
            if not isinstance(row, dict):
                continue
            if "layers" in row:
                layers = row.get("layers", [])
                names = []
                if isinstance(layers, list):
                    for part in layers:
                        if isinstance(part, dict):
                            variants = part.get("variants")
                            if isinstance(variants, list):
                                selection = next(
                                    (
                                        label
                                        for label, mode in VARIANT_MODES.items()
                                        if mode == part.get("selection", "random")
                                    ),
                                    "Random",
                                )
                                names.append(
                                    f"{len(variants)} sounds ({selection})" if variants else "Add sounds to the pool"
                                )
                            else:
                                names.append(str(part.get("container", part.get("source", ""))))
                        else:
                            names.append(str(part))
                sources = ", ".join(names) or "Choose a source"
                plays = row.get("plays", self.container_default_plays(row))
                loop = ", Loop" if plays == "forever" else (f", {plays} plays" if plays != 1 else "")
                kind = "Random" if self.variant_layer(row) is not None else "Play"
                routing = f'Bus {row.get("bus",23)} ({"3D" if "spatial" in row else "2D"}){loop}'
                delay = row.get("start_delay_ms", 0) + self.events[self.active_event].get("pre_delay_ms", 0)
                if delay:
                    routing += f", +{delay:g} ms"
                if row.get("pitch_random_st"):
                    routing += f", ±{row['pitch_random_st']} st"
            elif "event" in row:
                kind, sources, routing = "Post Event", row["event"] or "Choose a target", "Start nested event"
            else:
                opcode = row.get("action", "")
                if opcode == "native13":
                    opcode = f"Native action {row.get('native_opcode','?')}"
                kind = ACTION_LABELS.get(opcode, str(opcode))
                sources = row.get("target", row.get("controller", row.get("bus", "")))
                if "target" in row and not sources:
                    sources = "Choose a target"
                routing = {
                    "seek": f"{row.get('time_ms', 0)} ms",
                    "stop": f"Fade {row.get('fade_ms', 0)} ms",
                    "loop_range": f"{row.get('start_ms', 0)} to {row.get('end_ms', 0)} ms ({row.get('plays', 1)} plays)",
                    "set_controller": f"Value {row.get('value', 0)}",
                }.get(opcode, "")
            self.action_table.insert("", "end", iid=str(i), values=(i, kind, sources, routing))
        if actions:
            self.action_empty.place_forget()
            if self.action_table.get_children():
                focus = (
                    previous[0]
                    if previous and self.action_table.exists(previous[0])
                    else self.action_table.get_children()[0]
                )
                self.action_table.selection_set(focus)
        else:
            self.action_empty.configure(
                text=(
                    "Add an action or drop an audio source here."
                    if self.active_event
                    else "Choose a New Event template to start."
                )
            )
            self.action_empty.place(relx=0.5, rely=0.5, anchor="center")

    def open_action_spatial(self, _):
        selection = self.action_table.selection()
        if selection and selection[0] in self.play_choice.cget("values"):
            self.play_index.set(selection[0])
            self.load_spatial_settings()
        if selection and self.active_event and self.window.focus_get() is self.action_table:
            index = int(selection[0]) - 1
            actions = self.events[self.active_event]["actions"]
            if 0 <= index < len(actions):
                kind = "play" if "layers" in actions[index] else "control"
                if self.property_inspector.context != (kind, self.active_event, index):
                    self.property_inspector.set_context(kind, self.active_event, index)
                    source = self.preview_selection()
                    if source in self.sources:
                        self.source_waveform.show(source)

    def move_event_action(self, direction):
        selected = self.action_table.selection()
        if not selected:
            return
        index = int(selected[0]) - 1
        target = index + direction

        def move(actions):
            if 0 <= index < len(actions) and 0 <= target < len(actions):
                actions.insert(target, actions.pop(index))

        if self.edit_actions(move) and self.action_table.exists(str(target + 1)):
            self.action_table.selection_set(str(target + 1))

    def remove_event_action(self):
        selected = self.action_table.selection()
        if selected:
            index = int(selected[0]) - 1
            self.edit_actions(lambda actions: actions.pop(index) if index < len(actions) else None)

    def render_actions(self):
        selected = self.active_event
        self.title.set(f"Event actions  /  {selected}" if selected else "Event actions")
        self.editor.configure(state=tk.NORMAL)
        self.editor.delete("1.0", tk.END)
        if selected:
            self.editor.insert("1.0", json.dumps(self.events[selected]["actions"], indent=2))
            self.editor.edit_reset()
        else:
            self.editor.configure(state=tk.DISABLED)
        self.render_action_table()
        self.refresh_play_choices()
        self.refresh_bank_contents()
        inspector = self.property_inspector
        kind, name, index = inspector.context
        if kind in ("play", "control") and name == selected and inspector.record() is not None:
            new_kind = "play" if "layers" in inspector.record() else "control"
            inspector.set_context(new_kind, name, index)
        elif kind in ("event", "play", "control") or inspector.record() is None:
            inspector.set_context("event" if selected else None, selected)

    def schedule_explorer_filter(self):
        # Debounce typing in the filter box; the tree is then synced in place.
        if getattr(self, "explorer_filter_job", None) is not None:
            self.window.after_cancel(self.explorer_filter_job)

        def run():
            self.explorer_filter_job = None
            self.refresh_explorer()

        self.explorer_filter_job = self.window.after(120, run)

    def refresh_explorer(self):
        if getattr(self, "explorer_filter_job", None) is not None:
            self.window.after_cancel(self.explorer_filter_job)
            self.explorer_filter_job = None
        self.dismiss_explorer_name()
        tree = self.explorer
        selection = tree.selection()
        selected = selection[0] if selection else f"event:{self.active_event}"
        query = self.explorer_filter.get().casefold()
        children = {"audio": [], "event": []}

        def append(parent, kind, name, label):
            item = f"{kind}:{name}"
            children.setdefault(parent, []).append((item, label))
            return item

        for kind, items in (("folder", self.audio_folders), ("container", self.containers), ("source", self.sources)):
            for name in sorted(items, key=str.casefold):
                parent = self.audio_parents.get(f"{kind}:{name}")
                label = name
                if kind == "container":
                    label = f"{name} ({AUDIO_CHILD_TYPES[items[name].get('kind', 'random')]})"
                elif kind == "source" and self.source_kinds.get(name) == "voice":
                    label = f"{name} (Voice)"
                elif kind == "folder" and items[name] == "work_unit":
                    label = f"{name} (Work Unit)"
                node = append(f"folder:{parent}" if parent in self.audio_folders else "audio", kind, name, label)
                if kind == "container":
                    for member in dict.fromkeys(items[name]["variants"]):
                        if member in self.sources:
                            append(node, "member", f"{name}:{member}", member)
        for name in sorted(self.events, key=str.casefold):
            append("event", "event", name, name)

        def matches(item, label):
            return query in label.casefold() or any(matches(*child) for child in children.get(item, []))

        # Diff against the existing tree: update text/tags, insert new rows, reorder
        # and reparent with set_children, delete only rows that no longer exist.
        # Rows that stay keep their open state, selection and scroll position.
        existing = []
        pending = list(tree.get_children())
        while pending:
            item = pending.pop()
            existing.append(item)
            pending.extend(tree.get_children(item))
        wanted = set()

        def place(parent, item, label, tags, open_default):
            wanted.add(item)
            if tree.exists(item):
                if tree.item(item, "text") != label:
                    tree.item(item, text=label)
                if tuple(tree.item(item, "tags") or ()) != tuple(tags):
                    tree.item(item, tags=tags)
                if query and not tree.item(item, "open"):
                    tree.item(item, open=True)
            else:
                tree.insert(parent, "end", iid=item, text=label, tags=tags, open=open_default)

        def render(parent, force=False):
            order = []
            for item, label in children.get(parent, []):
                if force or matches(item, label):
                    key = f"source:{item.split(':', 2)[2]}" if item.startswith("member:") else item
                    place(parent, item, label, self.explorer_color(key), bool(query))
                    order.append(item)
            if list(tree.get_children(parent)) != order:
                tree.set_children(parent, *order)
            for item, label in children.get(parent, []):
                if item in wanted:
                    render(item, force or query in label.casefold())

        groups = []
        for group, label in (("audio", "Audio"), ("event", f"Events ({len(self.events)})")):
            place("", group, label, ("section",), True)
            groups.append(group)
        if list(tree.get_children("")) != groups:
            tree.set_children("", *groups)
        for group in groups:
            render(group)
        for item in existing:
            if item not in wanted and tree.exists(item):
                tree.delete(item)
        if tree.exists(selected) and tuple(tree.selection()) != (selected,):
            tree.selection_set(selected)
        tree.after_idle(self.position_explorer_divider)

    def position_explorer_divider(self):
        bounds = self.explorer.bbox("event") if self.explorer.exists("event") else None
        if bounds and bounds[1] > 4:
            self.explorer_divider.place(x=12, y=bounds[1], relwidth=1, width=-24, height=1)
        else:
            self.explorer_divider.place_forget()

    def refresh_bank_contents(self):
        self.bank_contents.delete(*self.bank_contents.get_children())
        hooks = self.project_controls["game_bindings"]
        for name, event in sorted(self.events.items()):
            hook = hooks.get(name, {})
            self.bank_contents.insert(
                "",
                "end",
                iid=name,
                tags=self.explorer_color(f"event:{name}"),
                values=(name, len(event["actions"]), hook.get("source", "")),
            )

    def explorer_color(self, key):
        color = self.color_tags.get(key)
        return (color,) if color else ()

    def refresh(self):
        source = self.source_waveform.name
        self.source_waveform.show(source if source in self.sources else None)
        self.refresh_explorer()
        self.render_actions()

    def commit(self):
        if self.active_event is not None:
            actions = json.loads(self.editor.get("1.0", "end-1c"))
            if not isinstance(actions, list) or any(not isinstance(action, dict) for action in actions):
                raise ValueError("Event actions must be a JSON list of objects")
            self.events[self.active_event]["actions"] = actions

    def apply(self):
        try:
            self.commit()
            self.commit_dsp()
            self.commit_project_controls()
            self.refresh_dsp_choices()
            self.render_action_table()
            self.refresh_play_choices()
        except ValueError as error:
            self.status.set(str(error))
        else:
            self.status.set("Changes applied. Export checks the complete project.")

    def refresh_dsp_choices(self):
        buses = sorted(self.dsp["buses"])
        self.bus_box.configure(values=buses)
        if self.selected_dsp.get() not in self.dsp["buses"]:
            self.selected_dsp.set(buses[0] if buses else "")

    def render_dsp(self):
        selected = self.dsp_selection()
        self.dsp_editor.delete("1.0", tk.END)
        self.dsp_editor.insert("1.0", json.dumps(self.dsp, indent=2))
        self.dsp_editor.edit_reset()
        self.refresh_dsp_choices()
        self.render_dsp_table(selected)
        if getattr(self, "mixer", None):
            self.mixer.refresh()

    def commit_dsp(self, force=False):
        if not (force or self.show_dsp_json.get()):
            return
        candidate = json.loads(self.dsp_editor.get("1.0", "end-1c"))
        keys(candidate, (), ("irs", "buses"))
        candidate = {"irs": candidate.get("irs", {}), "buses": candidate.get("buses", {})}
        if not all(isinstance(part, dict) for part in candidate.values()):
            raise ValueError("DSP IRs and buses must be JSON objects")
        self.dsp = candidate

    def toggle_dsp_editor(self):
        if self.show_dsp_json.get():
            self.render_dsp()
            self.dsp_table_panel.place_forget()
            self.dsp_json_panel.place(relwidth=1, relheight=1)
            return
        try:
            self.commit_dsp(force=True)
        except ValueError as error:
            self.show_dsp_json.set(True)
            self.status.set(str(error))
            return
        self.render_dsp()
        self.dsp_json_panel.place_forget()
        self.dsp_table_panel.place(relwidth=1, relheight=1)

    def dsp_paths(self):
        bus = self.dsp["buses"].get(self.selected_dsp.get(), {})
        if not isinstance(bus, dict) or not isinstance(bus.get("effects", []), list):
            return []
        parallel = bus.get("parallel", [])
        if not isinstance(parallel, list) or not all(isinstance(chain, list) for chain in parallel):
            return []
        return [bus.get("effects", []), *parallel]

    def dsp_selection(self):
        selected = self.dsp_table.selection()
        return tuple(map(int, selected[0].split(":"))) if selected else None

    def render_dsp_table(self, selected=None):
        self.dsp_table.delete(*self.dsp_table.get_children())
        for path, chain in enumerate(self.dsp_paths()):
            for index, effect in enumerate(chain):
                if not isinstance(effect, dict):
                    continue
                kind = effect.get("type", "")
                params = effect.get("parameters", {})
                parts = (
                    [f"{EFFECT_FIELDS.get(prop, prop)} {value}" for prop, value in params.items()]
                    if isinstance(params, dict)
                    else []
                )
                if effect.get("ir"):
                    parts.append(effect["ir"])
                self.dsp_table.insert(
                    "",
                    "end",
                    iid=f"{path}:{index}",
                    values=(
                        path + 1,
                        EFFECT_LABELS.get(kind, kind),
                        ", ".join(parts),
                        f"{effect.get('wet_db', 0)} / {effect.get('dry_db', -96)} dB",
                    ),
                )
        if self.dsp_table.get_children():
            self.dsp_empty.place_forget()
            if selected is not None:
                row = f"{selected[0]}:{selected[1]}"
                if self.dsp_table.exists(row):
                    self.dsp_table.selection_set(row)
                    self.dsp_table.see(row)
        else:
            self.dsp_empty.configure(
                text="Add an effect to this bus." if self.selected_dsp.get() else "Add a bus to build an effects chain."
            )
            self.dsp_empty.place(relx=0.5, rely=0.5, anchor="center")
        self.show_dsp_effect_settings()

    def edit_dsp(self, operation):
        try:
            self.commit_dsp()
            operation()
            self.render_dsp()
        except (OSError, ValueError, wave.Error) as error:
            self.status.set(str(error))

    def add_dsp_bus(self):
        self.dsp_bus_dialog()

    def edit_dsp_bus(self):
        name = self.selected_dsp.get()
        if name:
            self.dsp_bus_dialog(name)

    def remove_dsp_bus(self):
        name = self.selected_dsp.get()
        if not name:
            return

        def remove():
            self.commit()
            for other, bus in self.dsp["buses"].items():
                if other != name and any(
                    effect.get("sidechain_bus") == name
                    for path in (bus.get("effects", []), *bus.get("parallel", []))
                    for effect in path
                ):
                    raise ValueError(f"{name} keys an effect on {other}. Change that sidechain first.")
            for event_name, event in self.events.items():
                for row in event["actions"]:
                    sends = row.get("sends", [])
                    if row.get("bus") == name or (
                        isinstance(sends, list)
                        and any(send.get("bus") == name for send in sends if isinstance(send, dict))
                    ):
                        raise ValueError(f"{name} is used by {event_name}. Change that event's routing first.")
            self.dsp["buses"].pop(name, None)

        self.edit_dsp(remove)

    def dsp_bus_dialog(self, name=None):
        def edit():
            bus = self.dsp["buses"].get(name, {})
            fields = [] if name else [("name", "Bus name", "", None)]
            fields += [
                ("parent", "Parent bus (number or name)", bus.get("parent", 2), None),
                ("gain", "Bus gain (dB)", bus.get("gain_db", 0), None),
            ]

            def parse(values):
                chosen = name or checked_name(values["name"])
                if not name and chosen in self.dsp["buses"]:
                    raise ValueError("That DSP bus already exists.")
                parent = values["parent"]
                if not parent:
                    raise ValueError("Enter the parent bus number or name.")
                parent = int(parent) if parent.isdecimal() else parent
                return chosen, dict(
                    bus,
                    parent=parent,
                    gain_db=numeric_input(values["gain"], -96, 12, "Bus gain"),
                    effects=bus.get("effects", []),
                )

            result = FieldsDialog(self.window, "Bus Settings" if name else "Add DSP Bus", fields, parse).result
            if result:
                chosen, new_bus = result
                self.dsp["buses"][chosen] = new_bus
                self.selected_dsp.set(chosen)

        self.edit_dsp(edit)

    def dsp_add_menu(self, parent):
        menu = self.menu(parent)
        paths = self.dsp_paths()
        for kind in sorted(EFFECT_LABELS, key=EFFECT_LABELS.get):
            submenu = self.menu(menu)
            submenu.add_command(label="In Series", command=lambda kind=kind: self.add_effect(kind))
            submenu.add_command(
                label="In Parallel",
                command=lambda kind=kind: self.add_effect(kind, True),
                state=tk.NORMAL if paths and paths[0] else tk.DISABLED,
            )
            menu.add_cascade(label=EFFECT_LABELS[kind], menu=submenu)
        return menu

    def open_dsp_chain_menu(self, event):
        if self.explorer_menu:
            self.explorer_menu.destroy()
        if event.type == tk.EventType.ButtonPress:
            row = self.dsp_table.identify_row(event.y_root - self.dsp_table.winfo_rooty())
            if row:
                self.dsp_table.selection_set(row)
            elif self.dsp_table.selection():
                self.dsp_table.selection_remove(*self.dsp_table.selection())
            x, y = event.x_root, event.y_root
        else:
            x, y = self.dsp_table.winfo_rootx(), self.dsp_table.winfo_rooty()
        menu = self.explorer_menu = self.menu(self.dsp_table)
        selected = tk.NORMAL if self.dsp_selection() else tk.DISABLED
        menu.add_cascade(label="Add Effect", menu=self.dsp_add_menu(menu))
        menu.add_cascade(label="Presets", menu=self.dsp_preset_menu(menu))
        menu.add_separator()
        menu.add_command(
            label="Cut", command=lambda: self.copy_dsp_effect(cut=True), accelerator="Ctrl+X", state=selected
        )
        menu.add_command(
            label="Copy", command=self.copy_dsp_effect, accelerator=self.shortcut_text("rv.edit.copy"), state=selected
        )
        menu.add_command(
            label="Paste",
            command=self.paste_dsp_effect,
            accelerator=self.shortcut_text("rv.edit.paste"),
            state=tk.NORMAL if self.dsp_clipboard and self.selected_dsp.get() else tk.DISABLED,
        )
        menu.add_separator()
        for label, command in (
            ("Edit Settings", self.edit_dsp_effect),
            ("Move Up", lambda: self.move_dsp_effect(-1)),
            ("Move Down", lambda: self.move_dsp_effect(1)),
            ("Remove Effect", self.remove_dsp_effect),
        ):
            menu.add_command(label=label, command=command, state=selected)
        menu.tk_popup(x, y)
        return "break"

    def copy_dsp_effect(self, cut=False):
        selected = self.dsp_selection()
        if selected:
            path, index = selected
            self.dsp_clipboard = deepcopy(self.dsp_paths()[path][index])
            if cut:
                self.remove_dsp_effect()

    def paste_dsp_effect(self):
        if not self.dsp_clipboard:
            return
        ir = self.dsp_clipboard.get("ir")
        if ir and ir not in self.dsp["irs"]:
            self.status.set("Import the effect’s impulse response before pasting it into this project.")
            return
        self.add_effect(self.dsp_clipboard["type"], preset=self.dsp_clipboard)

    def dsp_preset_menu(self, parent):
        menu = self.menu(parent)
        menu.add_command(label="Open in Series…", command=lambda: self.open_dsp_preset(False))
        menu.add_command(label="Open in Parallel…", command=lambda: self.open_dsp_preset(True))
        menu.add_command(
            label="Save Selected Effect…",
            command=self.save_dsp_preset,
            state=tk.NORMAL if self.dsp_selection() else tk.DISABLED,
        )
        return menu

    def save_dsp_preset(self):
        selected = self.dsp_selection()
        if not selected:
            return
        try:
            self.commit_dsp()
            path, index = selected
            effect = deepcopy(self.dsp_paths()[path][index])
            name = filedialog.asksaveasfilename(
                parent=self.window,
                title="Save DSP effect preset",
                defaultextension=".json",
                filetypes=[("ReAudition DSP preset", "*.json")],
                initialfile=effect["type"],
            )
            if not name:
                return
            target = Path(name)
            preset = {"schema": "reverberate-dsp-preset-v1", "effect": effect}
            if ir := effect.get("ir"):
                source = self.dsp["irs"][ir]
                try:
                    source = os.path.relpath(source, target.parent)
                except ValueError:
                    pass
                preset["ir_source"] = source
            target.write_text(json.dumps(preset, indent=2) + "\n", encoding="utf-8")
            self.status.set(f"Saved {target.name}.")
        except (OSError, ValueError, KeyError) as error:
            self.status.set(str(error))

    def open_dsp_preset(self, parallel):
        name = filedialog.askopenfilename(
            parent=self.window, title="Open DSP effect preset", filetypes=[("ReAudition DSP preset", "*.json")]
        )
        if not name:
            return
        try:
            path = Path(name)
            preset = json.loads(path.read_text(encoding="utf-8-sig"))
            keys(preset, ("schema", "effect"), ("ir_source",))
            if preset["schema"] != "reverberate-dsp-preset-v1":
                raise ValueError("Choose a ReAudition DSP preset.")
            effect = preset["effect"]
            keys(effect, ("type",), ("parameters", "wet_db", "dry_db", "ir", "sidechain_bus"))
            kind = effect["type"]
            if kind not in PARAMETERS:
                raise ValueError("The preset uses an unknown Miles processor.")
            available = PARAMETERS[kind][1]
            params = effect.get("parameters", {})
            keys(params, (), available)
            for key, value in params.items():
                _, low, high = available[key]
                number(value, low, high, EFFECT_FIELDS[key])
            for key in ("wet_db", "dry_db"):
                if key in effect:
                    number(effect[key], -96, 12, key)
            ir_source = None
            if kind == "convolver":
                ir_source = (path.parent / preset["ir_source"]).resolve()
                if not ir_source.is_file():
                    raise ValueError(f"The preset impulse response is missing: {ir_source}")
            self.add_effect(kind, parallel, preset=effect, ir_source=ir_source)
        except (OSError, ValueError, TypeError, KeyError) as error:
            self.status.set(str(error))

    def add_effect(self, kind, parallel=False, *, preset=None, ir_source=None):
        selected = self.dsp_selection()
        inserted = None

        def add():
            nonlocal inserted
            name = self.selected_dsp.get()
            if name not in self.dsp["buses"]:
                raise ValueError("Add or select a DSP bus first")
            bus = self.dsp["buses"][name]
            keys(bus, ("effects",), ("gain_db", "parent", "parallel"))
            paths = self.dsp_paths()
            if not paths:
                raise ValueError("The bus effects must be lists")
            effect = (
                deepcopy(preset)
                if preset
                else dict(type=kind, parameters=dict(EFFECT_DEFAULTS[kind]), wet_db=0, dry_db=-96)
            )
            if parallel and (not paths[0] or len(paths) >= 8):
                raise ValueError("Parallel DSP needs an existing path and supports up to 8 paths.")
            path = selected[0] if selected and selected[0] < len(paths) else 0
            if not parallel and len(paths[path]) >= 8:
                raise ValueError("A DSP path supports up to 8 effects.")
            if kind == "convolver" and ir_source is not None:
                effect["ir"] = register_dsp_ir(self.dsp["irs"], ir_source, checked_name(effect.get("ir")))
            if preset is None and kind == "convolver":
                effect = self.configure_dsp_effect(effect)
                if effect is None:
                    return
            if parallel:
                bus.setdefault("parallel", []).append([effect])
                inserted = (len(paths), 0)
            else:
                chain = paths[path]
                inserted = (path, len(chain))
                chain.append(effect)
            self.status.set(f"Added {EFFECT_LABELS[kind]} to path {inserted[0]+1} of {name}.")

        self.edit_dsp(add)
        if inserted is not None:
            self.render_dsp_table(inserted)

    def edit_dsp_effect(self):
        self.show_dsp_effect_settings()
        if self.dsp_settings_effect is not None:
            self.dsp_settings_first.focus_set()

    def show_dsp_effect_settings(self):
        selected = self.dsp_selection()
        paths = self.dsp_paths()
        effect = None
        if selected:
            path, index = selected
            if path < len(paths) and index < len(paths[path]):
                effect = paths[path][index]
        if effect is self.dsp_settings_effect:
            return
        self.dsp_settings_effect = effect
        form = self.dsp_settings_form
        kind = effect.get("type") if effect else None
        # Same effect type: update the existing form's values in place.
        state = getattr(self, "dsp_form_state", None)
        if kind in PARAMETERS and state is not None and state[0] == kind and form.winfo_children():
            fields, parse = self.dsp_effect_fields(effect)
            if tuple(key for key, *_ in fields) == state[1]:
                self.dsp_settings_target, self.dsp_settings_parse = selected, parse
                for key, _label, initial, _ in fields:
                    state[2][key].set(initial)
                self.dsp_settings_canvas.yview_moveto(0)
                return
        self.dsp_form_state = None
        for widget in form.winfo_children():
            widget.destroy()
        if kind not in PARAMETERS:
            self.dsp_settings.pack_forget()
            return
        self.dsp_settings.pack(side=tk.BOTTOM, fill=tk.X, before=self.dsp_effect_list)
        form.columnconfigure(1, weight=1)
        ttk.Label(form, text=EFFECT_LABELS[kind], style="Section.TLabel").grid(
            row=0, column=0, columnspan=2, sticky="w"
        )
        fields, parse = self.dsp_effect_fields(effect)
        self.dsp_settings_target, self.dsp_settings_parse = selected, parse
        values = {}

        def apply_settings():
            def replace():
                result = self.dsp_settings_parse({key: value.get().strip() for key, value in values.items()})
                path, index = self.dsp_settings_target
                self.dsp_paths()[path][index] = result

            self.edit_dsp(replace)

        ttk.Button(form, text="Apply Settings", command=apply_settings).grid(row=1, column=0, sticky="w")
        for row, (key, label, initial, _) in enumerate(fields, 2):
            ttk.Label(form, text=label).grid(row=row, column=0, sticky="w", padx=(0, 7), pady=2)
            value = values[key] = tk.StringVar(value=initial)
            entry = ttk.Entry(form, textvariable=value, width=9)
            entry.grid(row=row, column=1, sticky="ew", pady=2)
            entry.bind("<Return>", lambda _: apply_settings())
            tip(entry, label)
            if row == 2:
                self.dsp_settings_first = entry
        if kind in ("convolver", "gain_block"):
            label = "Impulse Response…" if kind == "convolver" else "Transfer Curve…"
            ttk.Button(form, text=label, command=self.edit_dsp_specialized).grid(
                row=1, column=1, sticky="w", padx=(6, 0)
            )
        self.dsp_form_state = kind, tuple(key for key, *_ in fields), values
        self.dsp_settings_canvas.yview_moveto(0)

    def edit_dsp_specialized(self):
        selected = self.dsp_selection()
        if not selected:
            return
        path, index = selected

        def edit():
            chain = self.dsp_paths()[path]
            if index >= len(chain):
                return
            result = self.configure_dsp_effect(chain[index])
            if result:
                chain[index] = result

        self.edit_dsp(edit)
        self.render_dsp_table(selected)

    def dsp_effect_fields(self, effect):
        kind = effect.get("type")
        if kind not in PARAMETERS:
            raise ValueError("Select a supported effect.")
        params = effect.get("parameters", {})
        fields = [
            (prop, EFFECT_FIELDS[prop], params.get(prop, EFFECT_DEFAULTS[kind][prop]), None)
            for prop in PARAMETERS[kind][1]
        ]
        fields += [
            ("wet_db", "Wet (dB)", effect.get("wet_db", 0), None),
            ("dry_db", "Dry (dB)", effect.get("dry_db", -96), None),
        ]
        if kind in ("compressor", "gate"):
            fields.append(
                ("sidechain_bus", "Sidechain bus (blank for manual level)", effect.get("sidechain_bus", ""), None)
            )

        def parse(values):
            result = dict(effect)
            result["parameters"] = {
                prop: (whole_input if prop in INTEGER_FIELDS else numeric_input)(
                    values[prop], lo, hi, EFFECT_FIELDS[prop]
                )
                for prop, (_, lo, hi) in PARAMETERS[kind][1].items()
            }
            for prop, label in (("wet_db", "Wet"), ("dry_db", "Dry")):
                result[prop] = numeric_input(values[prop], -96, 12, label)
            if kind in ("compressor", "gate"):
                destination = values["sidechain_bus"]
                if destination:
                    result["sidechain_bus"] = int(destination) if destination.isdecimal() else destination
                else:
                    result.pop("sidechain_bus", None)
            return result

        return fields, parse

    def configure_dsp_effect(self, effect):
        kind = effect.get("type")
        fields, parse = self.dsp_effect_fields(effect)
        if kind == "convolver":
            other_references = set()
            for bus in self.dsp["buses"].values():
                for chain in (bus.get("effects", []), *bus.get("parallel", [])):
                    other_references.update(row["ir"] for row in chain if row is not effect and "ir" in row)
            library = self.dsp["irs"]
            current = effect.get("ir", next(iter(sorted(library)), ""))
            dialog = ConvolutionDialog(self.window, fields, parse, library, current, other_references)
            if dialog.result is not None:
                self.dsp["irs"] = dialog.library
            return dialog.result
        dialog_type = GainBlockDialog if kind == "gain_block" else FieldsDialog
        return dialog_type(self.window, EFFECT_LABELS[kind], fields, parse).result

    def change_dsp_chain(self, direction=None):
        selected = self.dsp_selection()
        if not selected:
            return
        path, index = selected
        target = index if direction is None else index + direction

        def change():
            bus = self.dsp["buses"][self.selected_dsp.get()]
            chain = self.dsp_paths()[path]
            if 0 <= index < len(chain) and 0 <= target < len(chain):
                effect = chain.pop(index)
                if direction is not None:
                    chain.insert(target, effect)
                elif not chain and bus.get("parallel"):
                    if path == 0:
                        bus["effects"] = bus["parallel"].pop(0)
                    else:
                        bus["parallel"].pop(path - 1)
                    if not bus["parallel"]:
                        bus.pop("parallel")

        self.edit_dsp(change)
        self.render_dsp_table((path, target))

    def move_dsp_effect(self, direction):
        self.change_dsp_chain(direction)

    def remove_dsp_effect(self):
        self.change_dsp_chain()

    def add_custom_send(self):
        try:
            self.commit_dsp()
            bus = self.selected_dsp.get()
            if bus not in self.dsp["buses"]:
                raise ValueError("Select a bus on the DSP Chains tab first")
        except ValueError as error:
            self.status.set(str(error))
            return

        def add(actions):
            sends = self.last_play(actions).setdefault("sends", [])
            if not isinstance(sends, list):
                raise ValueError("Sends must be a list")
            if not any(isinstance(send, dict) and send.get("bus") == bus for send in sends):
                sends.append(dict(bus=bus, gain_db=-12))

        self.edit_actions(add)

    def control_row(self, kind, target=None):
        if target is None:
            target = next((name for name in sorted(self.events) if name != self.active_event), None)
        if kind in {"stop", "break", "seek", "loop_range"} and target is None:
            raise ValueError("Create the target event first.")
        defaults = {
            "stop": {"target": target, "fade_ms": 0},
            "break": {"target": target},
            "seek": {"target": target, "time_ms": 0},
            "loop_range": {"target": target, "start_ms": 0, "end_ms": 100, "plays": 2},
            "bus_disable": {"bus": 23},
            "bus_enable": {"bus": 23},
            "set_controller": {"controller": "CodeValue", "value": 0},
            "marker": {},
        }
        return dict(action=kind, **defaults[kind])

    def add_control(self, kind, target=None):
        if self.edit_actions(lambda actions: actions.append(self.control_row(kind, target))):
            if kind == "break":
                index = len(self.events[self.active_event]["actions"]) - 1
                self.action_table.selection_set(str(index + 1))
                self.property_inspector.set_context("control", self.active_event, index)
                self.property_inspector.show("General")
            self.status.set(f"Added {kind} to the selected event.")

    def select_event(self, _):
        kind, name = self.explorer_item()
        if kind == "event":
            self.activate_event(name)
        elif kind in ("source", "container", "folder"):
            self.property_inspector.set_context(kind, name)
            source = self.preview_selection()
            if source in self.sources:
                self.source_waveform.show(source)

    def start_source_drag(self, click):
        row = self.explorer.identify_row(click.y)
        if row.startswith("member:"):
            row = "source:" + row.rsplit(":", 1)[1]
        self.source_drag = (
            (*row.split(":", 1), click.x_root, click.y_root)
            if row.startswith(("source:", "container:", "folder:"))
            else None
        )

    def move_source_drag(self, move):
        if self.source_drag is None:
            return
        _, _, start_x, start_y = self.source_drag
        if max(abs(move.x_root - start_x), abs(move.y_root - start_y)) >= 6:
            self.explorer.configure(cursor="hand2")
            return "break"

    def finish_source_drag(self, release):
        drag, self.source_drag = self.source_drag, None
        self.explorer.configure(cursor="")
        if drag is None:
            return
        kind, source, start_x, start_y = drag
        if max(abs(release.x_root - start_x), abs(release.y_root - start_y)) < 6:
            return
        widget = self.window.winfo_containing(release.x_root, release.y_root)
        target = None
        if widget is self.explorer:
            row = self.explorer.identify_row(release.y_root - self.explorer.winfo_rooty())
            if row.startswith("event:"):
                target = row.split(":", 1)[1]
            elif kind == "source" and row.startswith("container:"):
                self.add_container_sources(row.split(":", 1)[1], [source])
                return "break"
            elif row.startswith("folder:") or row == "audio":
                self.move_audio_item(kind, source, row.split(":", 1)[1] if row != "audio" else None)
                return "break"
        elif widget is self.bank_contents:
            target = self.bank_contents.identify_row(release.y_root - self.bank_contents.winfo_rooty())
        elif widget and str(widget).startswith(str(self.action_table_panel) + "."):
            target = self.active_event
        if target:
            if kind == "container":
                self.assign_container_to_event(source, target)
            elif kind == "source":
                self.assign_source_to_event(source, target)
        return "break"

    def assign_source_to_event(self, source, target):
        if source not in self.sources or target not in self.events:
            return
        self.activate_event(target)
        assigned = None

        def assign(actions):
            nonlocal assigned
            for index, row in enumerate(actions, 1):
                variants = self.variant_layer(row)
                if variants is not None:
                    pool = variants["variants"]
                    if source not in pool:
                        weights = variants.setdefault("weights", [100] * len(pool))
                        pool.append(source)
                        weights.append(100)
                    assigned = index
                    return
                if row.get("layers") == []:
                    row["layers"] = [source]
                    assigned = index
                    return
            actions.append(self.play_row(source))
            assigned = len(actions)

        if self.active_event == target and self.edit_actions(assign):
            self.select_explorer_item("event", target)
            self.action_table.selection_set(str(assigned))
            self.status.set(f"Assigned {source} to {target} as a Play action.")

    def open_explorer_asset(self, click):
        item = self.explorer.identify_row(click.y)
        if item.startswith("container:"):
            self.edit_container(item.split(":", 1)[1])
            return "break"
        if item.startswith(("source:", "member:")):
            self.open_source_waveform(item.rsplit(":", 1)[1])
            return "break"

    def open_source_waveform(self, name):
        if name not in self.sources:
            return
        self.show_authoring()
        self.select_explorer_item("source", name)
        self.source_waveform.show(name)

    def current_audio_folder(self):
        selection = self.explorer.selection()
        if not selection:
            return None
        item = selection[0]
        return item.split(":", 1)[1] if item.startswith("folder:") else self.audio_parents.get(item)

    def new_audio_child_menu(self, parent, folder=None):
        menu = self.menu(parent)
        for kind, label in AUDIO_CHILD_TYPES.items():
            menu.add_command(
                label=f"{label}…" if kind in ("sfx", "voice") else label,
                command=lambda kind=kind: self.create_audio_child(kind, folder),
            )
        return menu

    def create_audio_child(self, kind, folder=None):
        if kind in ("sfx", "voice"):
            self.add_source(folder=folder, sound_kind=kind)
            return
        try:
            self.commit()
            object_kind = "folder" if kind in ("work_unit", "folder") else "container"
            items = self.explorer_items(object_kind)
            stem = kind if object_kind == "folder" else f"{kind}_container"
            name = self.available_explorer_name(items, stem, numbered=True)
            items[name] = kind if object_kind == "folder" else dict(kind=kind, variants=[], plays=1)
            self.move_audio_item(object_kind, name, folder)
            self.edit_explorer_name(object_kind, name)
        except ValueError as error:
            self.status.set(str(error))

    def move_audio_item(self, kind, name, folder):
        parent = folder
        while parent is not None:
            if kind == "folder" and parent == name:
                self.status.set("A folder cannot contain itself.")
                return
            parent = self.audio_parents.get(f"folder:{parent}")
        item = f"{kind}:{name}"
        if folder in self.audio_folders:
            self.audio_parents[item] = folder
        else:
            self.audio_parents.pop(item, None)
        self.refresh_explorer()
        self.select_explorer_item(kind, name)

    def edit_container(self, name):
        try:
            self.commit()
            definitions = self.project_controls["controllers"]
            controllers = (*GAME_CONTROLLERS, *sorted(definitions))
            ranges = {controller: (bounds["min"], bounds["max"]) for controller, bounds in definitions.items()}
            result = VariantDialog(
                self.window,
                self.sources,
                {},
                self.containers[name],
                asset_name=name,
                controllers=controllers,
                controller_ranges=ranges,
            ).result
            if result:
                self.containers[name] = result[0]
                self.render_actions()
                self.refresh_explorer()
        except ValueError as error:
            self.status.set(str(error))

    def add_container_sources(self, name, sources):
        pool = self.containers[name]
        variants = pool["variants"]
        incoming = [source for source in dict.fromkeys(sources) if source in self.sources and source not in variants]
        kind = pool.get("kind", "random")
        limit = (
            8
            if kind in ("property", "blend")
            else (64 if kind == "random" and pool.get("selection", "random") == "random" else 32)
        )
        if len(variants) + len(incoming) > limit:
            self.status.set(f"This selection mode supports up to {limit} sounds in {name}.")
            return
        if kind == "random":
            weights = pool.setdefault("weights", [100] * len(variants))
            weights.extend([100] * len(incoming))
        if "states" in pool:
            for source in incoming:
                pool["states"].append(new_state_name(source, pool["states"]))
        variants.extend(incoming)
        self.refresh_explorer()
        self.select_explorer_item("container", name)
        self.explorer.item(f"container:{name}", open=True)
        if incoming:
            self.status.set(f"Added {len(incoming)} sound(s) to {name}.")

    def container_default_plays(self, action):
        layers = action.get("layers", [])
        if isinstance(layers, list) and len(layers) == 1 and isinstance(layers[0], dict):
            return self.containers.get(layers[0].get("container"), {}).get("plays", 1)
        return 1

    def assign_container_to_event(self, name, target):
        if name not in self.containers or target not in self.events:
            return
        self.activate_event(target)
        assigned = None

        def assign(actions):
            nonlocal assigned
            layer = {"container": name}
            for index, row in enumerate(actions, 1):
                if row.get("layers") == []:
                    row["layers"] = [layer]
                    if row.get("plays") == 1:
                        row.pop("plays")
                    assigned = index
                    return
            actions.append({"layers": [layer]})
            assigned = len(actions)

        if self.active_event == target and self.edit_actions(assign):
            self.select_explorer_item("event", target)
            self.action_table.selection_set(str(assigned))
            self.status.set(f"Assigned {name} to {target}.")

    def add_container_play(self):
        if not self.active_event or not self.containers:
            self.status.set("Select an event and create at least one audio container first.")
            return
        choices = sorted(self.containers)
        fields = [("container", "Audio container", choices[0], choices)]
        result = FieldsDialog(self.window, "Play Audio Container", fields, lambda values: values["container"]).result
        if result:
            self.assign_container_to_event(result, self.active_event)

    def event_pre_delay(self):
        try:
            self.commit()
            if not self.active_event:
                raise ValueError("Select an event first.")
            event = self.events[self.active_event]
            fields = [("delay", "Playback pre-delay (ms)", event.get("pre_delay_ms", 0), None)]
            result = FieldsDialog(
                self.window,
                "Event Playback Pre-delay",
                fields,
                lambda values: numeric_input(values["delay"], 0, 600_000, "Playback pre-delay"),
            ).result
            if result is not None:
                event["pre_delay_ms"] = result
                self.render_actions()
                self.status.set("Playback pre-delay applies to this event's Play actions.")
        except ValueError as error:
            self.status.set(str(error))

    def select_bank_event(self, _):
        selection = self.bank_contents.selection()
        if selection:
            self.activate_event(selection[0])

    def activate_event(self, name):
        if name not in self.events:
            return
        self.workspace_tabs.select(self.editor_tab)
        if name == self.active_event:
            self.property_inspector.set_context("event", name)
            return
        try:
            self.commit()
        except ValueError as error:
            self.status.set(str(error))
            return
        self.active_event = name
        self.render_actions()
        self.property_inspector.set_context("event", name)

    def audio_context(self):
        return {"audio_properties": self.audio_properties, "audio_parents": self.audio_parents}

    def open_project_controls(self):
        self.workspace_tabs.select(self.controls_tab)

    def explorer_item(self):
        selection = self.explorer.selection()
        if selection and selection[0].startswith("member:"):
            return ("source", selection[0].rsplit(":", 1)[1])
        return selection[0].split(":", 1) if selection and ":" in selection[0] else (None, None)

    def select_explorer_item(self, kind, name):
        item = f"{kind}:{name}"
        if not self.explorer.exists(item):
            self.explorer_filter.set("")
            self.refresh_explorer()  # the filter trace is debounced; sync now
        self.explorer.selection_set(item)
        self.explorer.focus(item)
        self.explorer.see(item)
        if kind == "event":
            self.activate_event(name)

    def menu(self, parent):
        return DarkMenu(self.window)

    def toolbar_menu_button(self, parent, label, build_menu, style="TButton"):
        button = ttk.Button(parent, text=f"{label} ▾", style=style)

        def show():
            if self.explorer_menu:
                self.explorer_menu.destroy()
            menu = self.explorer_menu = build_menu(button)
            menu.tk_popup(button.winfo_rootx(), button.winfo_rooty() + button.winfo_height())

        button.configure(command=show)
        return button

    def toolbar_menu(self, parent, label, build_menu, side=tk.LEFT, style="TButton", fill=False):
        button = self.toolbar_menu_button(parent, label, build_menu, style)
        if fill:
            column = len(parent.grid_slaves())
            parent.columnconfigure(column, weight=1, uniform="menu_buttons")
            button.grid(row=0, column=column, sticky="ew", padx=(6 if column else 0, 0))
        else:
            button.pack(side=side, padx=(0, 7))

    def action_edit_menu(self, parent):
        menu = self.menu(parent)
        menu.add_command(label="Add Layer", command=self.add_layer)
        menu.add_command(label="Move Up", command=lambda: self.move_event_action(-1))
        menu.add_command(label="Move Down", command=lambda: self.move_event_action(1))
        menu.add_separator()
        menu.add_command(
            label="Remove Action", command=self.remove_event_action, accelerator=self.shortcut_text("rv.edit.delete")
        )
        return menu

    def sends_menu(self, parent):
        menu = self.menu(parent)
        menu.add_command(label="Add Reverb Send", command=self.add_reverb)
        menu.add_command(label="Send to Selected DSP Bus", command=self.add_custom_send)
        return menu

    def action_toolbar_menu(self, parent):
        menu = self.menu(parent)
        for kind in ("play", "stop", "seek", "post", "loop_range"):
            menu.add_command(
                label=f"{EVENT_TEMPLATES[kind]}…", command=lambda kind=kind: self.edit_template_action(kind)
            )
        menu.add_command(label="Break", command=lambda: self.add_control("break"))
        menu.add_command(label="Music Transitions", command=self.open_music_transitions)
        menu.add_command(label="Play Audio Container…", command=self.add_container_play)
        menu.add_command(label="Event Playback Pre-delay…", command=self.event_pre_delay)
        for kind in ("set_controller", "marker", "bus_enable", "bus_disable"):
            menu.add_command(label=ACTION_LABELS[kind], command=lambda kind=kind: self.add_control(kind))
        menu.add_separator()
        menu.add_command(label="Automate Pitch", command=lambda: self.show_pitch_curve())
        return menu

    def event_templates_menu(self, parent, source=None, target=None):
        menu = self.menu(parent)
        for kind, label in EVENT_TEMPLATES.items():
            menu.add_command(
                label=label, command=lambda kind=kind: self.create_event_from_template(kind, source, target)
            )
        return menu

    def create_event_from_template(self, kind, source=None, target=None):
        if kind == "transition":
            self.open_music_transitions(outgoing=target, source=source)
            return
        try:
            self.commit()
            action_name = "seek_to" if kind == "seek" else kind
            existing = {name.casefold() for name in self.events}
            name = next(
                f"event_{action_name}_{i:02}"
                for i in range(1, len(existing) + 2)
                if f"event_{action_name}_{i:02}" not in existing
            )
            if kind in ("play", "loop"):
                selected_source = source or self.selected_source()
                rows = [
                    self.play_row(
                        selected_source if selected_source in self.sources else None, "forever" if kind == "loop" else 1
                    )
                ]
            elif kind == "empty":
                rows = []
            elif kind == "post":
                rows = [{"event": target if target in self.events else ""}]
            elif kind == "break":
                initial = target if target in self.events else self.active_event
                rows = [{"action": "break", "target": initial or next(iter(sorted(self.events)), "")}]
            else:
                rows = [self.control_row(kind, target if target in self.events else "")]
            self.events[name] = {"actions": rows}
            self.active_event = name
            self.refresh()
            self.select_explorer_item("event", name)
            self.status.set(f"Created {name}.")
        except ValueError as error:
            self.status.set(str(error))

    def open_music_transitions(self, outgoing=None, source=None):
        self.show_authoring()
        self.music_transitions.refresh(outgoing, source)
        self.workspace_tabs.select(self.music_transitions.page)

    def refresh_transition_tab(self, _):
        if self.workspace_tabs.select() == str(self.music_transitions.page):
            self.music_transitions.refresh()

    def edit_template_action(self, kind, index=None):
        try:
            self.commit()
            current = self.active_event
            if not current:
                raise ValueError("Select an event first.")
            original = self.events[current]["actions"][index] if index is not None else {}
            source_choices = sorted(self.sources)
            target_choices = sorted(name for name in self.events if name != current)
            fields = []
            if kind in ("play", "loop"):
                layers = original.get("layers", [])
                simple_layer = not layers or (len(layers) == 1 and isinstance(layers[0], str))
                if simple_layer:
                    if not source_choices:
                        raise ValueError("Import an audio source first.")
                    source = (layers[0] if layers else self.selected_source()) or source_choices[0]
                    fields.append(("source", "Source", source, source_choices))
                fields += [
                    ("start_delay_ms", "Start delay (ms)", original.get("start_delay_ms", 0), None),
                    ("pitch_random_st", "Pitch variation (± semitones)", original.get("pitch_random_st", 0), None),
                ]
                fields += loop_fields(original.get("plays", "forever" if kind == "loop" else None), allow_inherit=True)
            if kind in ("stop", "seek", "post", "loop_range"):
                if not target_choices:
                    raise ValueError("Create a target event first.")
                target = original.get("target", original.get("event"))
                target = target if target in target_choices else target_choices[0]
                fields.append(("target", "Target event", target, target_choices))
                if kind == "stop":
                    fields.append(("fade_ms", "Fade out (ms)", original.get("fade_ms", 0), None))
                if kind == "seek":
                    fields.append(("time_ms", "Seek position (ms)", original.get("time_ms", 0), None))
                if kind == "loop_range":
                    fields += [
                        ("start_ms", "Loop start (ms)", original.get("start_ms", 0), None),
                        ("end_ms", "Loop end (ms)", original.get("end_ms", 100), None),
                    ]
                    fields += loop_fields(original.get("plays", 2))

            def parse(values):
                row = dict(original)
                if "loop_mode" in values:
                    row.pop("plays", None)
                    if (plays := plays_from_loop(values["loop_mode"], values["repeats"])) is not None:
                        row["plays"] = plays
                if kind in ("play", "loop"):
                    if "source" in values:
                        if values["source"] not in self.sources:
                            raise ValueError("Select an audio source.")
                        row["layers"] = [values["source"]]
                    row["start_delay_ms"] = numeric_input(values["start_delay_ms"], 0, 600_000, "Start delay")
                    row["pitch_random_st"] = numeric_input(values["pitch_random_st"], 0, 24, "Pitch variation")
                if "target" in values:
                    selected = values["target"]
                    if selected not in target_choices:
                        raise ValueError("Select a target event.")
                    if kind == "post":
                        self.check_nested_event(current, selected)
                        row["event"] = selected
                    else:
                        row.update(action=kind, target=selected)
                for key in ("fade_ms", "time_ms", "start_ms", "end_ms"):
                    if key in values:
                        label = next(field[1] for field in fields if field[0] == key)
                        row[key] = numeric_input(values[key], 0, 600_000, label)
                if kind == "loop_range" and row["start_ms"] >= row["end_ms"]:
                    raise ValueError("Loop end must be after its start.")
                return row

            title = f"{EVENT_TEMPLATES[kind]} Action"
            result = FieldsDialog(self.window, title, fields, parse).result
            if result is None:
                return
            actions = self.events[current]["actions"]
            if index is None:
                index = len(actions)
                actions.append(result)
            else:
                actions[index] = result
            self.render_actions()
            self.action_table.selection_set(str(index + 1))
        except ValueError as error:
            self.status.set(str(error))

    def check_nested_event(self, parent, child):
        pending, seen = [child], set()
        while pending:
            event = pending.pop()
            if event == parent:
                raise ValueError(f"Posting {child} from {parent} would create a cycle.")
            if event not in seen:
                seen.add(event)
                pending.extend(row["event"] for row in self.events.get(event, {}).get("actions", []) if "event" in row)

    def edit_event_action(self, click):
        item = self.action_table.identify_row(click.y)
        if not item or not self.active_event:
            return
        index = int(item) - 1
        row = self.events[self.active_event]["actions"][index]
        if self.variant_layer(row) is not None:
            self.edit_random_action(index)
            return
        kind = "play" if "layers" in row else "post" if "event" in row else row.get("action")
        if kind == "break":
            self.property_inspector.set_context("control", self.active_event, index)
            self.property_inspector.show("General")
        elif kind in EVENT_TEMPLATES:
            self.edit_template_action(kind, index=index)

    @staticmethod
    def variant_layer(action):
        layers = action.get("layers")
        if isinstance(layers, list):
            return next(
                (layer for layer in layers if isinstance(layer, dict) and isinstance(layer.get("variants"), list)), None
            )
        return None

    def edit_random_action(self, index):
        try:
            self.commit()
            row = self.events[self.active_event]["actions"][index]
            layer = self.variant_layer(row)
            if layer is None:
                return
            result = VariantDialog(self.window, self.sources, row, layer).result
            if result:
                pool, playback = result
                layer.update(pool)
                row.update(playback)
                self.render_actions()
        except ValueError as error:
            self.status.set(str(error))

    def open_explorer_menu(self, click):
        keyboard = click.type == tk.EventType.KeyPress
        item = self.explorer.focus() if keyboard else self.explorer.identify_row(click.y)
        if not item:
            return "break"
        previous_event = self.active_event
        self.explorer.focus_set()
        self.explorer.focus(item)
        self.explorer.selection_set(item)
        kind, name = self.explorer_item()
        if self.explorer_menu is not None:
            self.explorer_menu.destroy()
        menu = self.explorer_menu = self.menu(self.explorer)
        if kind is None:
            if item == "audio":
                menu.add_cascade(label="New Child", menu=self.new_audio_child_menu(menu))
                menu.add_command(label="Import Audio Files…", command=self.add_source)
            else:
                menu.add_cascade(label="New Event", menu=self.event_templates_menu(menu))
            menu.add_separator()

            def set_group_open(is_open):
                self.explorer.item(item, open=is_open)
                self.position_explorer_divider()

            menu.add_command(label="Expand", command=lambda: set_group_open(True))
            menu.add_command(label="Collapse", command=lambda: set_group_open(False))
        else:
            if kind in ("event", "source"):
                menu.add_cascade(
                    label="New Event",
                    menu=self.event_templates_menu(
                        menu, source=name if kind == "source" else None, target=name if kind == "event" else None
                    ),
                )
            if kind == "source":
                menu.add_command(
                    label="Preview Sound",
                    accelerator=self.shortcut_text("rv.transport.play_stop"),
                    command=lambda: self.audition_source(name),
                )
                menu.add_command(label="Open Waveform", command=lambda: self.open_source_waveform(name))
                add = self.menu(menu)
                add.add_command(label="Play Action", command=self.add_play)
                add.add_command(label="Layer", command=self.add_layer)
                menu.add_cascade(
                    label="Add to Current Event", menu=add, state=tk.NORMAL if previous_event else tk.DISABLED
                )
            elif kind == "container":
                menu.add_command(label="Edit Sound Pool…", command=lambda: self.edit_container(name))
                parent = self.audio_parents.get(f"container:{name}")
                child_menu = self.menu(menu)
                for sound_kind in ("sfx", "voice"):
                    child_menu.add_command(
                        label=f"{AUDIO_CHILD_TYPES[sound_kind]}…",
                        command=lambda sound_kind=sound_kind: self.add_source(
                            container=name, folder=parent, sound_kind=sound_kind
                        ),
                    )
                menu.add_cascade(label="New Child", menu=child_menu)
                menu.add_command(
                    label="Import Audio Files…", command=lambda: self.add_source(container=name, folder=parent)
                )
                menu.add_command(
                    label="Play in Current Event",
                    command=lambda: self.assign_container_to_event(name, previous_event),
                    state=tk.NORMAL if previous_event else tk.DISABLED,
                )
            elif kind == "folder":
                menu.add_cascade(label="New Child", menu=self.new_audio_child_menu(menu, name))
                menu.add_command(label="Import Audio Files…", command=lambda: self.add_source(folder=name))
            else:
                add = self.menu(menu)
                for label, action in (
                    ("Marker", "marker"),
                    ("Set Game Parameter", "set_controller"),
                    ("Enable Bus", "bus_enable"),
                    ("Disable Bus", "bus_disable"),
                ):
                    add.add_command(label=label, command=lambda action=action: self.add_explorer_control(name, action))
                menu.add_cascade(label="Add Action", menu=add)
                menu.add_cascade(label="Spatialization", menu=self.spatial_menu(menu, include_curves=True))
                menu.add_command(label="Playback Pre-delay…", command=lambda: self.edit_event_pre_delay(name))
                if previous_event and previous_event != name:
                    menu.add_command(
                        label=f"Post in {previous_event}",
                        command=lambda: self.post_explorer_event(previous_event, name),
                    )
            menu.add_separator()
            if kind in ("event", "source"):
                colors = self.menu(menu)
                selected_color = self.color_tags.get(f"{kind}:{name}")
                for color in ORGANIZATION_COLORS:
                    suffix = " (current)" if color == selected_color else ""
                    colors.add_command(
                        label=f"{color.title()}{suffix}",
                        command=lambda color=color: self.set_explorer_color(kind, name, color),
                    )
                colors.add_separator()
                colors.add_command(
                    label="Clear Color",
                    command=lambda: self.set_explorer_color(kind, name, None),
                    state=tk.NORMAL if selected_color else tk.DISABLED,
                )
                menu.add_cascade(label="Color Tag", menu=colors)
            menu.add_command(
                label="Rename", accelerator=self.shortcut_text("rv.edit.rename"), command=self.rename_explorer_item
            )
            menu.add_command(label="Duplicate", command=self.duplicate_explorer_item)
            menu.add_command(
                label="Remove from Container" if item.startswith("member:") else "Remove",
                accelerator="Delete",
                command=self.remove_explorer_selection,
            )
            menu.add_separator()
            menu.add_command(
                label="Copy Name", accelerator=self.shortcut_text("rv.edit.copy"), command=self.copy_explorer_name
            )
            if kind == "source":
                menu.add_command(label="Copy File Path", command=lambda: self.copy_text(self.sources[name]))
                menu.add_command(label="Open Containing Folder", command=lambda: self.open_source_folder(name))
            elif kind == "event":
                menu.add_command(label="Copy Actions", command=lambda: self.copy_event_actions(name))
                menu.add_command(
                    label="Paste Actions",
                    accelerator=self.shortcut_text("rv.edit.paste"),
                    command=self.paste_event_actions,
                )
            references = self.menu(menu)
            try:
                self.commit()
            except ValueError as error:
                self.status.set(str(error))
            referrers = sorted({owner for owner, _, _ in self.explorer_references(kind, name)})
            for owner in referrers:
                references.add_command(
                    label=owner, command=lambda owner=owner: self.select_explorer_item("event", owner)
                )
            containers = self.source_containers(name) if kind == "source" else []
            for owner in containers:
                references.add_command(
                    label=owner, command=lambda owner=owner: self.select_explorer_item("container", owner)
                )
            if not referrers and not containers:
                references.add_command(label="No references", state=tk.DISABLED)
            menu.add_cascade(label="Find References", menu=references)
        if keyboard:
            self.explorer.see(item)
            _, y, _, height = self.explorer.bbox(item) or (0, 0, 0, 0)
            x_root, y_root = self.explorer.winfo_rootx() + 18, self.explorer.winfo_rooty() + y + height
        else:
            x_root, y_root = click.x_root, click.y_root
        menu.tk_popup(x_root, y_root)
        return "break"

    def shortcut_text(self, action):
        registry = getattr(self, "action_registry", None)
        keys = registry.bindings(action) if registry is not None else []
        return keys[0] if keys else ""

    @staticmethod
    def explorer_shortcut(command):
        command()
        return "break"

    @staticmethod
    def play_row(source, plays=1):
        return dict(layers=[source] if source else [], bus=23, gain_db=-8, plays=plays)

    @staticmethod
    def available_explorer_name(items, stem, *, numbered=False):
        existing = {name.casefold() for name in items}
        if not numbered and stem.casefold() not in existing:
            return stem
        for index in range(1, len(existing) + 2):
            suffix = f"_{index:02}"
            name = audio_profiles.fit_name(stem, suffix)
            if name.casefold() not in existing:
                return name

    def dismiss_explorer_name(self, *, focus=False):
        entry = self.explorer_name_entry
        self.explorer_name_entry = None
        if entry:
            entry.destroy()
            if focus:
                self.explorer.focus_set()

    def position_explorer_name(self):
        entry = self.explorer_name_entry
        if entry is None:
            return
        cell = self.explorer.bbox(entry.explorer_item, "#0")
        if not cell:
            if self.explorer.winfo_ismapped():
                self.dismiss_explorer_name()
            return
        x, y, width, height = cell
        # Leave the disclosure control and indentation exposed.
        center = y + height // 2
        left = next(
            (point for point in range(x, x + width) if self.explorer.identify_element(point, center).endswith("text")),
            x + 3,
        )
        entry.place(x=left, y=y, width=max(25, width - (left - x) - 3), height=height)

    def edit_explorer_name(self, kind, name):
        self.dismiss_explorer_name()
        self.select_explorer_item(kind, name)
        self.explorer.update_idletasks()
        entry = ttk.Entry(self.explorer, style="InlineName.TEntry", exportselection=False)
        entry.explorer_item = f"{kind}:{name}"
        self.explorer_name_entry = entry
        entry.insert(0, name)

        def apply_name(_):
            try:
                validate = checked_event_name if kind == "event" else checked_name
                replacement = validate(entry.get().strip())
                if any(
                    other != name and other.casefold() == replacement.casefold() for other in self.explorer_items(kind)
                ):
                    raise ValueError(f"A {kind} named {replacement} already exists.")
                if replacement != name:
                    self.rename_project_item(kind, name, replacement)
                    self.status.set(f"Renamed {name} to {replacement}.")
                else:
                    self.status.set(f"Kept {name}.")
                self.dismiss_explorer_name()
                self.explorer.focus_set()
            except ValueError as error:
                self.status.set(str(error))
                entry.selection_range(0, tk.END)
            return "break"

        def cancel(_):
            self.dismiss_explorer_name(focus=True)
            self.status.set(f"Kept {name}.")
            return "break"

        entry.bind("<Return>", apply_name)
        entry.bind("<Escape>", cancel)

        def leave(_):
            if self.explorer_name_entry is entry:
                self.dismiss_explorer_name()
                self.status.set(f"Kept {name}.")

        entry.bind("<FocusOut>", leave)
        self.position_explorer_name()
        entry.focus_set()
        entry.selection_range(0, tk.END)
        self.status.set("Type a name and press Enter, or press Esc to keep the current name.")

    def explorer_items(self, kind):
        return {
            "source": self.sources,
            "folder": self.audio_folders,
            "container": self.containers,
            "event": self.events,
        }[kind]

    def source_containers(self, name):
        return sorted(container for container, pool in self.containers.items() if name in pool["variants"])

    def edit_event_pre_delay(self, name):
        self.activate_event(name)
        if self.active_event == name:
            self.event_pre_delay()

    def post_explorer_event(self, parent, child):
        self.activate_event(parent)
        if self.active_event == parent:
            self.edit_actions(lambda actions: self.append_nested_event(actions, parent, child))
            self.select_explorer_item("event", parent)

    def append_nested_event(self, actions, parent, child):
        self.check_nested_event(parent, child)
        actions.append({"event": child})

    def add_explorer_control(self, event, action):
        self.activate_event(event)
        if self.active_event == event:
            self.add_control(action)

    def explorer_references(self, kind, name):
        if kind == "folder":
            return
        for owner, event in self.events.items():
            for action in event["actions"]:
                if kind == "event":
                    for field in ("event", "target"):
                        if action.get(field) == name:
                            yield owner, action, field
                    continue
                layers = action.get("layers")
                if not isinstance(layers, list):
                    continue
                for index, layer in enumerate(layers):
                    if kind == "container":
                        if isinstance(layer, dict) and layer.get("container") == name:
                            yield owner, layer, "container"
                    elif layer == name:
                        yield owner, layers, index
                    elif isinstance(layer, dict):
                        if layer.get("source") == name:
                            yield owner, layer, "source"
                        variants = layer.get("variants")
                        if isinstance(variants, list):
                            for slot, variant in enumerate(variants):
                                if variant == name:
                                    yield owner, variants, slot

    def set_explorer_color(self, kind, name, color):
        key = f"{kind}:{name}"
        if color is None:
            self.color_tags.pop(key, None)
            self.status.set(f"Cleared the color tag for {name}.")
        else:
            self.color_tags[key] = color
            self.status.set(f"Tagged {name} {color}.")
        self.refresh_explorer()
        if kind == "event" and self.bank_contents.exists(name):
            self.bank_contents.item(name, tags=self.explorer_color(key))

    def rename_explorer_item(self):
        kind, name = self.explorer_item()
        if kind:
            self.edit_explorer_name(kind, name)

    def rename_project_item(self, kind, name, replacement):
        self.commit()
        if kind == "event":
            self.commit_project_controls()
            hooks = self.project_controls["game_bindings"]
            if name in hooks:
                hooks[replacement] = hooks.pop(name)
                self.render_project_controls()
            if self.active_event == name:
                self.active_event = replacement
        for _, container, key in self.explorer_references(kind, name):
            container[key] = replacement
        if kind == "source":
            for owner in self.source_containers(name):
                variants = self.containers[owner]["variants"]
                variants[variants.index(name)] = replacement
            if name in self.source_processing:
                self.source_processing[replacement] = self.source_processing.pop(name)
            if name in self.source_kinds:
                self.source_kinds[replacement] = self.source_kinds.pop(name)
        old_key = f"{kind}:{name}"
        new_key = f"{kind}:{replacement}"
        if old_key in self.audio_parents:
            self.audio_parents[new_key] = self.audio_parents.pop(old_key)
        if old_key in self.audio_properties:
            self.audio_properties[new_key] = self.audio_properties.pop(old_key)
        if kind == "folder":
            self.audio_parents = {
                item: replacement if folder == name else folder for item, folder in self.audio_parents.items()
            }
        items = self.explorer_items(kind)
        items[replacement] = items.pop(name)
        if old_key in self.color_tags:
            self.color_tags[new_key] = self.color_tags.pop(old_key)
        self.refresh()
        self.select_explorer_item(kind, replacement)

    def duplicate_explorer_item(self):
        kind, name = self.explorer_item()
        if not kind:
            return
        try:
            self.commit()
            items = self.explorer_items(kind)
            duplicate = self.available_explorer_name(items, audio_profiles.fit_name(name, "_copy"))
            if kind == "event":
                self.commit_project_controls()
            items[duplicate] = deepcopy(items[name])
            if f"{kind}:{name}" in self.color_tags:
                self.color_tags[f"{kind}:{duplicate}"] = self.color_tags[f"{kind}:{name}"]
            parent = self.audio_parents.get(f"{kind}:{name}")
            if parent:
                self.audio_parents[f"{kind}:{duplicate}"] = parent
            if f"{kind}:{name}" in self.audio_properties:
                self.audio_properties[f"{kind}:{duplicate}"] = deepcopy(self.audio_properties[f"{kind}:{name}"])
            if kind == "source" and name in self.source_processing:
                self.source_processing[duplicate] = deepcopy(self.source_processing[name])
            if kind == "source" and name in self.source_kinds:
                self.source_kinds[duplicate] = self.source_kinds[name]
            if kind == "event":
                hooks = self.project_controls["game_bindings"]
                if name in hooks:
                    hooks[duplicate] = deepcopy(hooks[name])
                    self.render_project_controls()
                self.active_event = duplicate
            self.refresh()
            self.edit_explorer_name(kind, duplicate)
        except ValueError as error:
            self.status.set(str(error))

    def copy_text(self, text):
        self.window.clipboard_clear()
        self.window.clipboard_append(text)

    def copy_explorer_name(self):
        _, name = self.explorer_item()
        if name:
            self.copy_text(name)

    def copy_event_actions(self, name):
        try:
            self.commit()
            self.copy_text(json.dumps(self.events[name]["actions"], indent=2))
            self.status.set(f"Copied actions from {name}.")
        except ValueError as error:
            self.status.set(str(error))

    def paste_event_actions(self):
        kind, name = self.explorer_item()
        if kind != "event":
            return
        try:
            actions = json.loads(self.window.clipboard_get())
            if not isinstance(actions, list) or not actions or any(not isinstance(row, dict) for row in actions):
                raise ValueError("Copy event actions before pasting.")
            self.activate_event(name)
            if self.active_event == name:
                self.edit_actions(lambda current: current.extend(actions))
        except (tk.TclError, ValueError):
            self.status.set("Copy event actions before pasting.")

    def open_source_folder(self, name):
        try:
            os.startfile(str(Path(self.sources[name]).parent))
        except OSError as error:
            self.status.set(str(error))

    def remove_explorer_selection(self):
        selected = self.explorer.selection()
        if selected and selected[0].startswith("member:"):
            _, container, source = selected[0].split(":", 2)
            pool = self.containers[container]
            index = pool["variants"].index(source)
            pool["variants"].pop(index)
            if "weights" in pool:
                pool["weights"].pop(index)
            if "states" in pool:
                pool["states"].pop(index)
            self.refresh_explorer()
            self.render_actions()
            self.select_explorer_item("container", container)
            return
        kind, name = self.explorer_item()
        if not kind:
            return
        try:
            self.commit()
            referrers = sorted(
                {owner for owner, _, _ in self.explorer_references(kind, name) if kind != "event" or owner != name}
            )
            if kind == "source":
                referrers.extend(self.source_containers(name))
            if referrers:
                self.status.set(f"{name} is used by {', '.join(referrers)}. Remove those references first.")
                return
            if kind == "source":
                del self.sources[name]
                self.source_processing.pop(name, None)
                self.source_kinds.pop(name, None)
            elif kind == "container":
                del self.containers[name]
            elif kind == "folder":
                parent = self.audio_parents.get(f"folder:{name}")
                for item, folder in tuple(self.audio_parents.items()):
                    if folder == name:
                        if parent:
                            self.audio_parents[item] = parent
                        else:
                            self.audio_parents.pop(item)
                del self.audio_folders[name]
            else:
                self.commit_project_controls()
                if name in self.project_controls["game_bindings"]:
                    del self.project_controls["game_bindings"][name]
                    self.render_project_controls()
                del self.events[name]
                if self.active_event == name:
                    self.active_event = next(iter(sorted(self.events)), None)
            self.audio_parents.pop(f"{kind}:{name}", None)
            self.audio_properties.pop(f"{kind}:{name}", None)
            self.color_tags.pop(f"{kind}:{name}", None)
            self.refresh()
        except ValueError as error:
            self.status.set(str(error))

    def change_audio_profile(self, event=None):
        self.profile_audio_paths[self.active_audio_profile] = self.ship.get()
        chosen = self.season.get()
        self.stop_preview()
        self.ship.set(self.profile_audio_paths.get(chosen) or str(audio_profiles.default_banks(chosen)))
        self.active_audio_profile = chosen
        hierarchy = getattr(self, 'hierarchy_view', None)
        if hierarchy is not None:
            hierarchy.path.set(str(Path(self.ship.get()) / audio_profiles.profile(chosen)["project_file"]))
            hierarchy.load()
        browser = getattr(self, 'stock_browser', None)
        if browser is not None:
            browser.use_ship()
        self.status.set(f'Selected {chosen}.')

    def choose_ship(self):
        folder = filedialog.askdirectory(parent=self.window, title="Select Miles audio/ship folder")
        if folder:
            self.ship.set(folder)

    def add_source(self, container=None, folder=None, sound_kind=None):
        files = filedialog.askopenfilenames(
            parent=self.window, title="Add audio sources", filetypes=[("Audio sources", ("*.wav", "*.bcf"))]
        )
        if not files:
            return
        try:
            self.commit()
            additions = {}
            for file in files:
                path = Path(file)
                if path.suffix.lower() == ".bcf":
                    bink_info(path)
                else:
                    pcm_info(path)
                name = "".join(c if c.isascii() and c.isalnum() else "_" for c in path.stem.lower())
                if not name or not name[0].isalpha():
                    name = "audio_" + name
                base = name = audio_profiles.fit_name(name)
                index = 2
                while name in self.sources or name in additions:
                    name = audio_profiles.fit_name(base, f"_{index}")
                    index += 1
                additions[name] = str(path.resolve())
            self.sources.update(additions)
            if folder in self.audio_folders:
                self.audio_parents.update({f"source:{name}": folder for name in additions})
            if sound_kind == "voice":
                self.source_kinds.update(dict.fromkeys(additions, "voice"))
            self.refresh()
            if container:
                self.add_container_sources(container, additions)
            else:
                self.select_explorer_item("source", next(iter(additions)))
                self.status.set(f"Added {len(additions)} audio source(s).")
        except (OSError, ValueError, wave.Error) as error:
            self.status.set(str(error))

    def add_event(self):
        try:
            self.commit()
            name = checked_event_name(self.event_name.get().strip())
            if any(name.casefold() == existing.casefold() for existing in self.events):
                raise ValueError("That event name already exists")
            self.events[name] = {"actions": []}
            self.active_event = name
            self.event_name.set("")
            self.refresh()
            self.status.set("Add a play action or a child event to this event.")
        except ValueError as error:
            self.status.set(str(error))

    def edit_actions(self, operation):
        if not self.active_event:
            self.status.set("Create or select an event first.")
            return False
        try:
            self.commit()
            operation(self.events[self.active_event]["actions"])
            self.render_actions()
            return True
        except ValueError as error:
            self.status.set(str(error))
            return False

    def add_play(self):
        source = self.selected_source() or next(iter(self.sources), None)
        if source is None:
            self.status.set("Add an audio source first.")
            return
        self.edit_actions(lambda actions: actions.append(self.play_row(source)))

    def selected_source(self):
        selected = self.explorer.selection()
        if selected and selected[0].startswith("source:"):
            return selected[0].split(":", 1)[1]
        return None

    @staticmethod
    def last_play(actions):
        action = next((row for row in reversed(actions) if "layers" in row), None)
        if action is None:
            raise ValueError("Add a play action first")
        return action

    def add_layer(self):
        kind, name = self.explorer_item()
        if kind not in ("source", "container"):
            self.status.set("Select a sound or playable container to add as a layer.")
            return
        layer = {"container": name} if kind == "container" else name

        def append_layer(actions):
            layers = self.last_play(actions)["layers"]
            if not isinstance(layers, list):
                raise ValueError("Layers must be a list")
            layers.append(layer)

        self.edit_actions(append_layer)

    def add_reverb(self):
        def append_send(actions):
            action = self.last_play(actions)
            sends = action.setdefault("sends", [])
            if not isinstance(sends, list):
                raise ValueError("Sends must be a list")
            if not any(
                isinstance(send, dict)
                and (send.get("effect") == "reverb_small" or send.get("bus") == EFFECT_BUSES["reverb_small"])
                for send in sends
            ):
                sends.append(dict(effect="reverb_small", gain_db=-12))

        self.edit_actions(append_send)

    def spec(self):
        self.commit()
        self.commit_dsp()
        self.commit_project_controls()
        spec = dict(bank=checked_name(self.bank.get().strip()), sources=dict(self.sources), events=self.events)
        if self.containers:
            spec["containers"] = self.containers
        for key in ("audio_folders", "audio_parents", "source_kinds", "audio_properties", "color_tags"):
            data = getattr(self, key)
            if data:
                spec[key] = data
        if self.source_processing:
            spec["source_processing"] = self.source_processing
        if any(self.dsp.values()):
            spec["dsp"] = dict(irs=dict(self.dsp["irs"]), buses=self.dsp["buses"])
        spec.update({key: value for key, value in self.project_controls.items() if value})
        return spec

    def load_project(self, path):
        data = json.loads(path.read_text(encoding="utf-8-sig"))
        keys(
            data,
            ("bank", "sources", "events"),
            (
                "audio_folders",
                "audio_parents",
                "source_kinds",
                "audio_properties",
                "containers",
                "source_processing",
                "dsp",
                "controllers",
                "voices",
                "game_bindings",
                "color_tags",
            ),
        )
        checked_name(data["bank"])
        if not isinstance(data["sources"], dict) or not isinstance(data["events"], dict):
            raise ValueError("Project sources and events must be JSON objects")
        sources = {}
        for name, file in data["sources"].items():
            checked_name(name)
            if not isinstance(file, str):
                raise ValueError(f"{name} must name a WAV or Bink Audio file")
            sources[name] = str((path.parent / file).resolve())
        for name, event in data["events"].items():
            checked_event_name(name)
            keys(
                event,
                ("actions",),
                ("pre_delay_ms", "notes", "included", "native13_project", "native13_bank", "native13_event"),
            )
            if type(event.get("included", True)) is not bool or not isinstance(event.get("notes", ""), str):
                raise ValueError(f"{name} has invalid inclusion or notes")
            number(event.get("pre_delay_ms", 0), 0, 600_000, "Event playback pre-delay")
            if not isinstance(event["actions"], list):
                raise ValueError(f"{name} must contain an action list")
        containers = data.get("containers", {})
        source_processing = data.get("source_processing", {})
        if not isinstance(containers, dict) or not isinstance(source_processing, dict):
            raise ValueError("Audio containers and source processing must be JSON objects")
        for name, pool in containers.items():
            checked_name(name)
            keys(pool, ("variants",), CONTAINER_FIELDS)
            variants = pool["variants"]
            if not isinstance(variants, list) or any(not isinstance(variant, str) for variant in variants):
                raise ValueError(f"{name} needs a list of source names")
            validate_states(name, pool)
            if pool.get("selection", "random") not in VARIANT_MODES.values():
                raise ValueError(f"Unknown selection mode in {name}")
            if pool.get("kind", "random") not in CONTAINER_TYPES:
                raise ValueError(f"Unknown container type in {name}")
            if "weights" in pool and (not isinstance(pool["weights"], list) or len(pool["weights"]) != len(variants)):
                raise ValueError(f"{name} needs one weight per source")
        from miles_v40_pack import PCM_PROCESSING_FIELDS

        for name, settings in source_processing.items():
            if name not in sources:
                raise ValueError(f"Processed source {name} is missing from Sources")
            keys(settings, (), PCM_PROCESSING_FIELDS)
        folders = data.get("audio_folders", {})
        parents = data.get("audio_parents", {})
        source_kinds = data.get("source_kinds", {})
        if not all(isinstance(part, dict) for part in (folders, parents, source_kinds)):
            raise ValueError("Audio hierarchy must contain folder, parent, and sound-type objects.")
        for name, kind in folders.items():
            checked_name(name)
            if kind not in ("folder", "work_unit"):
                raise ValueError(f"Unknown folder type in {name}")
        objects = (
            {f"source:{name}" for name in sources}
            | {f"container:{name}" for name in containers}
            | {f"folder:{name}" for name in folders}
        )
        color_tags = data.get("color_tags", {})
        colorable = {f"source:{name}" for name in sources} | {f"event:{name}" for name in data["events"]}
        if not isinstance(color_tags, dict) or any(
            item not in colorable or not isinstance(color, str) or color not in ORGANIZATION_COLORS
            for item, color in color_tags.items()
        ):
            raise ValueError("Color tags need a known palette color and an existing audio source or event.")
        properties = data.get("audio_properties", {})
        if (
            not isinstance(properties, dict)
            or set(properties) - objects
            or any(not isinstance(row, dict) for row in properties.values())
        ):
            raise ValueError("Audio properties must reference existing audio objects.")
        if any(
            item not in objects or not isinstance(folder, str) or folder not in folders
            for item, folder in parents.items()
        ):
            raise ValueError("Audio hierarchy references a missing object or folder.")
        for name in folders:
            path = {name}
            parent = parents.get(f"folder:{name}")
            while parent is not None:
                if parent in path:
                    raise ValueError("Audio folders cannot contain a cycle.")
                path.add(parent)
                parent = parents.get(f"folder:{parent}")
        if any(name not in sources or kind not in ("sfx", "voice") for name, kind in source_kinds.items()):
            raise ValueError("Unknown sound type or missing sound source.")
        dsp = data.get("dsp", {})
        keys(dsp, (), ("irs", "buses"))
        irs, buses = dsp.get("irs", {}), dsp.get("buses", {})
        if not isinstance(irs, dict) or not isinstance(buses, dict):
            raise ValueError("DSP IRs and buses must be JSON objects")
        for name, file in irs.items():
            checked_name(name)
            if not isinstance(file, str):
                raise ValueError(f"{name} must name a WAVE file")
        project_controls = self.validate_project_controls(
            {key: data.get(key, {}) for key in ("controllers", "voices", "game_bindings")}
        )
        self.stop_preview()
        self.dsp = dict(irs={name: str((path.parent / file).resolve()) for name, file in irs.items()}, buses=buses)
        self.project_controls = project_controls
        self.render_project_controls()
        self.selected_dsp.set(next(iter(sorted(buses)), ""))
        self.render_dsp()
        self.bank.set(data["bank"])
        self.sources, self.events = sources, data["events"]
        self.containers, self.source_processing = containers, source_processing
        self.audio_folders, self.audio_parents, self.source_kinds = folders, parents, source_kinds
        self.audio_properties = properties
        self.color_tags = color_tags
        self.manifest_path = path.resolve()
        self.active_event = next(iter(sorted(self.events)), None)
        self.refresh()
        self.property_inspector.set_context("event" if self.active_event else None, self.active_event)
        self.remember_project(self.manifest_path)

    def project_signature(self):
        try:
            return json.dumps(self.spec(), sort_keys=True)
        except ValueError:
            return None

    def remember_project(self, path, signature=None):
        self.project_snapshot = self.project_signature() if signature is None else signature
        self.project_caption.set(path.stem)
        self.recent_projects.record(path)
        if self.project_overview:
            self.project_overview.refresh()

    def open(self, parent=None):
        window = parent or self.window
        name = filedialog.askopenfilename(
            parent=window, title="Open ReAudition Project", filetypes=[("ReAudition projects", "*.json")]
        )
        return bool(name) and self.open_project_path(Path(name), parent=window)

    def open_project_path(self, path, parent=None):
        window = parent or self.window
        try:
            if not path.is_file():
                raise OSError(f"Project file moved or missing: {path}")
            signature = self.project_signature()
            if signature is None or signature != self.project_snapshot:
                save = messagebox.askyesnocancel(
                    "Unsaved project changes", "Save the current project before opening another?", parent=window
                )
                if save is None or (save and not self.save(parent=window)):
                    return False
            self.load_project(path)
            self.status.set(f"Opened {path.name}.")
            return True
        except (OSError, ValueError) as error:
            self.status.set(str(error))
            if self.project_overview and window is self.project_overview.window:
                self.project_overview.status.set(str(error))
            return False

    def save_project(self, path):
        data = self.spec()
        signature = json.dumps(data, sort_keys=True)
        path = path.resolve()
        for files in (data["sources"], data.get("dsp", {}).get("irs", {})):
            for name, file in files.items():
                if isinstance(file, str):
                    try:
                        files[name] = os.path.relpath(file, path.parent)
                    except ValueError:
                        pass
        path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
        self.manifest_path = path
        self.remember_project(path, signature)

    def save(self, *, save_as=False, parent=None):
        path = None if save_as else self.manifest_path
        if path is None:
            name = filedialog.asksaveasfilename(
                parent=parent or self.window,
                title="Save ReAudition Project",
                defaultextension=".json",
                filetypes=[("ReAudition projects", "*.json")],
            )
            if not name:
                return False
            path = Path(name)
        try:
            self.save_project(path)
            self.status.set(f"Saved {path.name}.")
            return True
        except (OSError, ValueError) as error:
            self.status.set(str(error))
            return False

    def project_menu(self, parent):
        menu = self.menu(parent)
        menu.add_command(label="Project Overview…", command=lambda: show_project_overview(self))
        menu.add_command(label="Open Project…", command=self.open, accelerator=self.shortcut_text("rv.project.open"))
        menu.add_command(label="Save Project", command=self.save, accelerator=self.shortcut_text("rv.project.save"))
        menu.add_command(
            label="Save Project As…",
            command=lambda: self.save(save_as=True),
            accelerator=self.shortcut_text("rv.project.save_as"),
        )
        menu.add_separator()
        menu.add_command(
            label="Actions and Shortcuts…",
            command=lambda: self.action_dispatcher.run("rv.view.actions"),
            accelerator=self.shortcut_text("rv.view.actions"),
        )
        menu.add_command(
            label="Command Palette…",
            command=lambda: self.action_dispatcher.run("rv.view.palette"),
            accelerator=self.shortcut_text("rv.view.palette"),
        )
        menu.add_separator()
        recent = self.menu(menu)
        for row in self.recent_projects.entries:
            path = Path(row["path"])
            recent.add_command(
                label=f"{path.stem} ({path.parent.name})",
                command=lambda path=path: self.open_project_path(path),
                state=tk.NORMAL if path.is_file() else tk.DISABLED,
            )
        menu.add_cascade(
            label="Recent Projects", menu=recent, state=tk.NORMAL if self.recent_projects.entries else tk.DISABLED
        )
        return menu

    def bank_menu(self, parent):
        menu = self.menu(parent)
        menu.add_command(label="Bank Settings…", command=self.bank_settings)
        menu.add_separator()
        menu.add_command(label="Validate Bank", command=self.validate_bank)
        menu.add_command(label="Generate Bank…", command=self.export)
        menu.add_command(label="Generate Installable Mod…", command=lambda: self.export(installable=True))
        menu.add_command(
            label="Open Last Export",
            command=self.open_last_export,
            state=tk.NORMAL if self.last_export else tk.DISABLED,
        )
        return menu

    def highlight_navigation(self, label):
        for name, button in getattr(self, "navigation_buttons", {}).items():
            button.configure(style="NavigationActive.TButton" if name == label else "Navigation.TButton")

    def highlight_tool_navigation(self, page):
        for label, attribute in (
            ("Hierarchy", "hierarchy_view"),
            ("Mixer", "mixer"),
            ("Routing Matrix", "routing_matrix_window"),
            ("Bank Browser", "stock_browser"),
            ("Live Apex Testing", "apex_live"),
        ):
            view = getattr(self, attribute, None)
            target = view if attribute == "routing_matrix_window" else getattr(view, "window", None)
            if target is not None and target is page:
                self.highlight_navigation(label)
                return
        self.highlight_navigation(None)

    def open_audio_view(self, factory, *, navigation=None):
        try:
            self.commit()
            self.commit_dsp()
            factory(self)
            if navigation is not None:
                self.highlight_navigation(navigation)
        except ValueError as error:
            self.status.set(str(error))

    def show_tool(self, page):
        self.highlight_tool_navigation(page)
        if self.active_tool is page:
            return
        layout = getattr(self, "panel_layout", None)
        if layout is not None:
            layout.changed()
            owner = next((value for value in self.__dict__.values() if getattr(value, "window", None) is page), None)
            scope = getattr(page, "layout_scope", None) or (type(owner).__name__ if owner is not None else str(page))
            layout.register(scope, page)
        if self.active_tool is None:
            self.capture_workspace_dividers()
        elif self.active_tool.master is not page.master:
            # The dockable mixer belongs to main_view, unlike ordinary pages
            # under tool_content. A child lift cannot cover this ancestor's sibling.
            if self.active_tool.winfo_manager() == "place":
                self.active_tool.place_forget()
            elif self.active_tool.winfo_manager() == "pack":
                self.active_tool.pack_forget()
        self.tool_view.lift()
        # Keep cached tool pages mapped; switch only their stacking order.
        if page.winfo_manager() != "place":
            if page.winfo_manager() == "pack":
                page.pack_forget()
            page.place(in_=self.tool_content, x=0, y=0, relwidth=1, relheight=1)
        page.lift()
        self.active_tool = page
        self.set_config_compact(getattr(page, "compact_tool_header", False))

    def set_config_compact(self, compact):
        # Compact pages hide the bank/ship fields but keep the strip's space, so
        # switching between views never shifts the content vertically.
        config = self.authoring_config
        if compact == getattr(self, "config_compact", False):
            return
        self.config_compact = compact
        if compact:
            config.configure(height=max(config.winfo_height(), config.winfo_reqheight()))
            config.grid_propagate(False)
            for child in config.winfo_children():
                child.grid_remove()
        else:
            for child in config.winfo_children():
                child.grid()
            config.grid_propagate(True)

    def show_authoring(self):
        self.highlight_navigation("Authoring")
        if self.active_tool is None:
            return
        if getattr(self, "panel_layout", None) is not None:
            self.panel_layout.changed()
        self.set_config_compact(False)
        if self.active_tool is not None:
            if self.active_tool.master is not self.tool_content:
                self.active_tool.place_forget()
            self.active_tool = None
            # Authoring stays mapped underneath; lowering the tool stack reveals it.
            # The docked mixer (a main_view child packed into the split) stays above.
            self.tool_view.lower()

    def read_workspace_layout(self):
        try:
            data = json.loads(self.workspace_layout_file.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}
        return data if isinstance(data, dict) else {}

    def track_workspace_window(self, event):
        if not self.embedded and event.widget is self.window:
            state = self.window.state()
            if state == "normal":
                self.window_size = event.width, event.height
            if state in ("normal", "zoomed"):
                self.window_maximized = state == "zoomed"

    def restore_workspace_tabs(self):
        tab = self.workspace_layout.get("tab")
        if isinstance(tab, str) and tab in self.workspace_pages:
            self.workspace_tabs.select(self.workspace_pages[tab])
        category = self.workspace_layout.get("properties")
        if category in CATEGORIES:
            self.property_inspector.category.set(category)
            self.property_inspector.show_sections()

    def queue_workspace_restore(self, _):
        self.authoring_split.unbind("<Map>")
        self.window.after_idle(self.restore_workspace_dividers)

    def restore_workspace_dividers(self):
        self.window.update_idletasks()
        self.restore_mixer_dock_width()
        self.window.update_idletasks()
        for key, split in self.workspace_splits.items():
            extent = split.winfo_width() if key == "authoring" else split.winfo_height()
            positions = self.workspace_dividers.get(key)
            if (
                extent > 1
                and isinstance(positions, list)
                and len(positions) == len(split.panes()) - 1
                and all(type(value) in (float, int) and 0 <= value <= 1 for value in positions)
                and positions == sorted(positions)
            ):
                targets = [round(value * extent) for value in positions]
                # Move right-hand dividers first when expanding a pane, then
                # move left-hand dividers first when shrinking one.
                for index in reversed(range(len(targets))):
                    if targets[index] > split.sashpos(index):
                        split.sashpos(index, targets[index])
                for index, target in enumerate(targets):
                    if target < split.sashpos(index):
                        split.sashpos(index, target)
        if self.workspace_layout.get('layout_defaults_version', 0) < LAYOUT_DEFAULTS_VERSION:
            split = self.workspace_splits.get('authoring')
            if split is not None and split.winfo_width() > 1:
                split.sashpos(0, min(EXPLORER_DEFAULT, round(split.winfo_width() * 0.33)))
                layout = getattr(self, 'panel_layout', None)
                if layout is not None:
                    for scope, inventory in layout.inventory.items():
                        for path, widget in inventory:
                            if widget is split:
                                layout.saved.setdefault(scope, {})[path] = {
                                    'sashes': [
                                        split.sashpos(i) / split.winfo_width() for i in range(len(split.panes()) - 1)
                                    ]
                                }
                                layout.restored.add((scope, path))
                self.workspace_layout['layout_defaults_version'] = LAYOUT_DEFAULTS_VERSION
                self.save_workspace_layout()

    def capture_workspace_dividers(self):
        for key, split in self.workspace_splits.items():
            extent = split.winfo_width() if key == "authoring" else split.winfo_height()
            available = (
                self.panel_layout.available(split) if getattr(self, "panel_layout", None) else split.winfo_ismapped()
            )
            if available and extent > 1:
                self.workspace_dividers[key] = [
                    split.sashpos(index) / extent for index in range(len(split.panes()) - 1)
                ]

    def save_workspace_layout(self):
        self.capture_workspace_dividers()
        selection = self.workspace_tabs.select()
        tab = next((name for name, page in self.workspace_pages.items() if str(page) == selection), "events")
        write_local_json(
            self.workspace_layout_file,
            {
                "layout_defaults_version": self.workspace_layout.get('layout_defaults_version', 0),
                "window_size": self.window_size,
                "maximized": self.window_maximized,
                "dividers": self.workspace_dividers,
                "panels": (
                    self.panel_layout.snapshot()
                    if getattr(self, "panel_layout", None)
                    else self.workspace_layout.get("panels", {})
                ),
                "tab": tab,
                "properties": self.property_inspector.category.get(),
                "stock_preview_on_click": (
                    self.stock_browser.preview_on_click.get()
                    if self.stock_browser
                    else self.workspace_layout.get("stock_preview_on_click", True)
                ),
                "stock_normalize_preview": (
                    self.stock_browser.normalize_preview.get()
                    if self.stock_browser
                    else self.workspace_layout.get("stock_normalize_preview", True)
                ),
                "hide_silent_events": self.hide_silent_events.get(),
            },
        )

    def hide_silent_changed(self, *_):
        for view, refresh in ((self.stock_browser, "filter"), (getattr(self, "hierarchy_view", None), "render")):
            if view is not None and view.window.winfo_exists():
                getattr(view, refresh)()
        self.save_workspace_layout()

    def show_docked_mixer(self, page):
        self.show_authoring()
        self.highlight_navigation("Mixer")
        if str(self.mixer_dock) in self.authoring_split.panes():
            return
        self.mixer_dock.configure(width=self.mixer_dock_width or MIXER_DOCK_DEFAULT)
        self.authoring_split.add(self.mixer_dock, weight=0)
        page.place_forget()
        page.pack(in_=self.mixer_dock, fill=tk.BOTH, expand=True)
        # Finish Tk's initial pane layout before setting the divider. Otherwise
        # the pending layout can replace the requested position on first open.
        self.authoring_split.update_idletasks()
        self.restore_mixer_dock_width()

    def restore_mixer_dock_width(self):
        if str(self.mixer_dock) not in self.authoring_split.panes():
            return
        total = self.authoring_split.winfo_width()
        if total > 1:
            target = self.mixer_dock_width or MIXER_DOCK_DEFAULT
            self.move_mixer_sash(total - self.mixer_sash_extent() - target)

    def mixer_sash_extent(self):
        gap = self.mixer_dock.winfo_x() - self.authoring_split.sashpos(0)
        return gap if 0 <= gap <= 24 else 0

    def move_mixer_sash(self, position):
        total = self.authoring_split.winfo_width()
        largest = total - self.mixer_sash_extent() - MIXER_DOCK_MINIMUM
        self.authoring_split.sashpos(0, max(min(AUTHORING_MINIMUM, largest), min(position, largest)))

    def read_mixer_layout(self):
        try:
            data = json.loads(self.mixer_layout_file.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return None, False
        if not isinstance(data, dict):
            return None, False
        width = data.get("dock_width")
        if type(width) is not int or width < MIXER_DOCK_MINIMUM:
            width = None
        if self.workspace_layout.get('layout_defaults_version', 0) < LAYOUT_DEFAULTS_VERSION:
            width = MIXER_DOCK_DEFAULT
        return width, data.get("open") is True

    def save_mixer_layout(self):
        mixer = getattr(self, "mixer", None)
        is_open = str(self.mixer_dock) in self.authoring_split.panes() or (
            mixer is not None and self.active_tool is mixer.window
        )
        write_local_json(self.mixer_layout_file, {"dock_width": self.mixer_dock_width, "open": is_open})

    def begin_mixer_dock_resize(self, event):
        if (
            str(self.mixer_dock) in self.authoring_split.panes()
            and str(self.authoring_split.identify(event.x, event.y)) == "0"
        ):
            origin = self.authoring_split.sashpos(0)
            self.mixer_drag_origin = origin, event.x - origin

    def drag_mixer_dock(self, event):
        if self.mixer_drag_origin is not None:
            _, offset = self.mixer_drag_origin
            self.move_mixer_sash(event.x - offset)
            return "break"

    def finish_mixer_dock_resize(self, _event):
        previous, self.mixer_drag_origin = self.mixer_drag_origin, None
        if previous is not None and self.authoring_split.sashpos(0) != previous[0]:
            self.window.after_idle(self.save_mixer_dock_width)

    def save_mixer_dock_width(self):
        if str(self.mixer_dock) not in self.authoring_split.panes():
            return
        width = self.mixer_dock.winfo_width()
        if width >= MIXER_DOCK_MINIMUM and width != self.mixer_dock_width:
            self.mixer_dock_width = width
            self.save_mixer_layout()

    def hide_docked_mixer(self, page):
        if str(self.mixer_dock) in self.authoring_split.panes():
            page.pack_forget()
            self.authoring_split.forget(self.mixer_dock)

    def bank_settings(self):
        fields = [("bank", "Bank name", self.bank.get(), None), ("ship", "Miles audio folder", self.ship.get(), None)]

        def parse(values):
            name = checked_name(values["bank"])
            if name == "general":
                raise ValueError("Choose a custom name distinct from the installed general bank.")
            folder = Path(values["ship"])
            if not (folder / "audio.mprj").is_file():
                raise ValueError("Choose the Miles audio folder containing audio.mprj.")
            return name, str(folder)

        result = FieldsDialog(self.window, "Bank Settings", fields, parse).result
        if result:
            self.bank.set(result[0])
            self.ship.set(result[1])

    def stock_project_for(self, ship):
        row = audio_profiles.profile(self.season.get())
        project = Path(ship) / row["project_file"]
        if row["exporter"] != "miles_v40_pack":
            # Native exporters read their own stock project; only the v40 packer pins one build.
            if not project.is_file():
                raise FileNotFoundError(project)
            return project
        if file_hash(project) == PROJECT_SHA:
            return project
        if self.stock_project_path and self.stock_project_path.is_file():
            return self.stock_project_path
        name = filedialog.askopenfilename(
            parent=self.window,
            title="Select the original Miles project (audio.mprj) backup",
            filetypes=[("Miles project", "*.mprj")],
        )
        if name:
            candidate = Path(name)
            if file_hash(candidate) != PROJECT_SHA:
                raise ValueError("Choose the original Miles project (audio.mprj) backup.")
            self.stock_project_path = candidate
        return self.stock_project_path if name else None

    def validate_bank(self):
        try:
            ship = Path(self.ship.get())
            stock = self.stock_project_for(ship)
            if stock is None:
                return
            with TemporaryDirectory(prefix="s3-audio-validate-") as temp:
                receipt = build_project(ship, self.spec(), Path.cwd(), Path(temp), stock_project=stock)
            self.status.set(f"Validated {len(receipt['events'])} event(s) in {receipt['bank']}.")
        except (OSError, ValueError, wave.Error) as error:
            self.status.set(str(error))

    def open_last_export(self):
        if self.last_export:
            try:
                os.startfile(str(self.last_export))
            except OSError as error:
                self.status.set(str(error))

    def export(self, installable=False):
        title = (
            "Select an empty folder for the installable mod"
            if installable
            else "Select a folder for the generated bank"
        )
        folder = filedialog.askdirectory(parent=self.window, title=title)
        if folder:
            try:
                ship = Path(self.ship.get())
                stock_project = self.stock_project_for(ship)
                if stock_project is None:
                    return
                row = audio_profiles.profile(self.season.get())
                if installable and not row["installable_mod"]:
                    raise ValueError(
                        f'{row["short_label"]} installable-mod packaging is not ready. Use Export Bank for native project, bank and stream files.'
                    )
                exporter = export_mod if installable else importlib.import_module(row["exporter"]).build_project
                receipt = exporter(ship, self.spec(), Path.cwd(), Path(folder), stock_project=stock_project)
                self.last_export = Path(folder)
                self.status.set(f"Exported {len(receipt['events'])} event(s) to {folder}")
            except (OSError, ValueError, wave.Error) as error:
                self.status.set(str(error))


def prepare_bundled_tk():
    runtime = Path(__file__).resolve().parent / "runtime"
    if Path(sys.executable).parent.resolve() != runtime:
        return
    import ctypes

    # Mount the packaged Tcl and Tk resources before tkinter creates an interpreter.
    tcl = ctypes.CDLL(str(runtime / "DLLs/tcl90.dll"))
    tcl.Tcl_FindExecutable.argtypes = [ctypes.c_char_p]
    tcl.Tcl_FindExecutable.restype = None
    tcl.Tcl_FindExecutable(sys.executable.encode("utf-8"))
    mount = tcl.TclZipfs_MountBuffer
    mount.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_int]
    mount.restype = ctypes.c_int
    for file, location in (("libtcl9.0.4.zip", b"/lib/tcl"), ("libtk9.0.4.zip", b"/lib/tk")):
        data = (runtime / "tcl" / file).read_bytes()
        mount(None, data, len(data), location, 1)


if __name__ == "__main__":
    prepare_bundled_tk()
    parent = os.environ.pop("RSR_EDITOR_PARENT", "")
    root = tk.Tk(use=hex(int(parent))) if parent else tk.Tk()
    if sys.argv[1:] == ["--check"]:
        root.withdraw()
        AuthoringTool(root)
        root.update_idletasks()
        root.destroy()
    else:
        app = AuthoringTool(root, embedded=bool(parent))
        if parent:
            from reaudition_embedded import watch_host

            watch_host(root, int(parent), app.close, app.set_embedded_dormant)
        root.mainloop()
