"""Readable hierarchy properties: summaries and flat tables, without nested trees."""

import json
from collections import Counter
from itertools import islice
from pathlib import Path
import tkinter as tk
from tkinter import ttk
from reaudition_routing_flow import RoutingFlow, gain_label
from reaudition_rtpc_controls import ControllerControls
from reaudition_waveform import WaveformMirror

ACTION_NAMES = {
    "play": "Play sound",
    "stop": "Stop",
    "seek": "Seek",
    "loop_control": "Loop control",
    "bus_disable": "Disable bus",
    "bus_enable": "Enable bus",
    "set_mix_state": "Set mix state",
    "nested_event": "Trigger event",
    "set_controller": "Set controller",
    "controller_declarations": "Controller declarations",
    "randomize_emitter_position": "Randomize position",
    "event_settings": "Event settings",
    "marker": "Marker",
    "native_noop": "Ignored native action",
}
CODECS = {0: "Raw PCM", 1: "WAVE", 2: "Bink Audio", 3: "MP3", 4: "Ogg Vorbis", 5: "Opus"}


def display(value):
    if value is None:
        return "—"
    if isinstance(value, bool):
        return "Yes" if value else "No"
    if isinstance(value, float):
        return f"{value:g}"
    if isinstance(value, dict):
        return (
            "; ".join(
                f"{str(k).replace('_',' ')}: {display(v)}"
                for k, v in value.items()
                if not isinstance(v, (dict, list, tuple))
            )
            or f"{len(value)} fields"
        )
    if isinstance(value, (list, tuple)):
        return ", ".join(display(v) for v in value)
    return str(value)


class HierarchyProperties:
    def __init__(self, parent, bus_path, bus_lookup=None, on_bus=None, on_source=None, app=None):
        self.app = app
        self.loaded_pages = set()
        self.bus_path = bus_path
        self.value = {}
        self.kind = ""
        self.label = ""
        self.details = {}
        self.tables = {}
        self.detail_widgets = {}
        style = ttk.Style(parent)
        panel = style.lookup("TFrame", "background") or "#2d2d2d"
        style.configure("Properties.TNotebook", background=panel, borderwidth=0, tabmargins=(0, 4, 0, 6))
        style.configure(
            "Properties.TNotebook.Tab",
            background="#292929",
            foreground="#e4e4e4",
            font=("Segoe UI Semibold", 10),
            padding=(14, 7),
            borderwidth=0,
            bordercolor="#292929",
            lightcolor="#292929",
            darkcolor="#292929",
        )
        backgrounds = [("disabled", panel), ("selected", "#414141"), ("active", "#373737"), ("!selected", "#292929")]
        style.map(
            "Properties.TNotebook.Tab",
            background=backgrounds,
            foreground=[
                ("disabled", "#838383"),
                ("selected", "#f2ce80"),
                ("active", "#ffffff"),
                ("!selected", "#dedede"),
            ],
            bordercolor=backgrounds,
            lightcolor=backgrounds,
            darkcolor=backgrounds,
            padding=[("selected", (14, 7)), ("!selected", (14, 7))],
        )
        # Omit the theme's dotted focus rectangle; selected fill and gold text
        # identify the active tab while preserving native keyboard navigation.
        style.layout(
            "Properties.TNotebook.Tab",
            [
                (
                    "Notebook.tab",
                    {
                        "sticky": "nswe",
                        "children": [
                            (
                                "Notebook.padding",
                                {
                                    "side": "top",
                                    "sticky": "nswe",
                                    "children": [("Notebook.label", {"side": "top", "sticky": ""})],
                                },
                            )
                        ],
                    },
                )
            ],
        )
        self.notebook = ttk.Notebook(parent, style="Properties.TNotebook")
        self.notebook.pack(fill="both", expand=True)
        waveform_page = ttk.Frame(self.notebook)
        self.notebook.add(waveform_page, text='Waveform')
        if app is not None:
            self.waveform_view = WaveformMirror(waveform_page, app.preview_waveform, app)
            self.waveform_view.window.pack(fill='both', expand=True)
        overview = ttk.Frame(self.notebook)
        self.notebook.add(overview, text="Overview")
        self.overview = self.text_area(overview, True)
        self.overview.tag_configure("title", font=("Segoe UI", 12, "bold"), spacing1=5, spacing3=8)
        self.overview.tag_configure("section", font=("Segoe UI", 10, "bold"), spacing1=12, spacing3=5)
        self.overview.tag_configure("routing_link", foreground="#f2ce80", underline=True, spacing1=10)
        self.overview.tag_bind("routing_link", "<Button-1>", lambda event: self.notebook.select(self.pages['routing']))
        self.overview.tag_bind("routing_link", "<Enter>", lambda event: self.overview.configure(cursor="hand2"))
        self.overview.tag_bind("routing_link", "<Leave>", lambda event: self.overview.configure(cursor="arrow"))
        self.pages = {"waveform": waveform_page, "overview": overview}
        routing_page = ttk.Frame(self.notebook)
        self.pages["routing"] = routing_page
        self.notebook.add(routing_page, text="Routing")
        self.routing_flow = RoutingFlow(routing_page, bus_lookup, on_bus, on_source, app)
        self.table_page(
            "actions",
            "Actions",
            (
                ("number", "#", 45),
                ("event", "Event", 180),
                ("action", "Action", 150),
                ("target", "Target", 210),
                ("details", "Details", 300),
            ),
        )
        self.table_page("sources", "Sources", (("source", "Sound source", 420),))
        controllers_page = ttk.Frame(self.notebook)
        self.pages["controllers"] = controllers_page
        self.notebook.add(controllers_page, text="Controllers (RTPC)")
        self.controller_controls = ControllerControls(controllers_page, app)
        self.table_page("native", "Native", (("property", "Property path", 360), ("value", "Value", 420)), native=True)
        self.notebook.reaudition_tab_tips = {
            'Waveform': 'Live audio waveform and playhead. Click or drag to seek using the shared playback transport.',
            'Overview': 'Summary of the selected event, source, bus or controller.',
            'Routing': 'Follow every native route and send vertically. Bold gold bus names open their hierarchy entries; FX chips show processor properties; meters show each native stage.',
            'Actions': 'Inspect the native event actions, their targets and playback behavior.',
            'Sources': 'List all referenced sound-source variants. Audition a source from the hierarchy for dry playback.',
            'Controllers (RTPC)': 'Use live native controller sliders to hear how their curves affect event playback.',
            'Native': 'Browse original fields, offsets and parser notes in batches of flat property paths.',
        }
        self.notebook.bind("<<NotebookTabChanged>>", self.tab_changed)
        self.native_iter = None
        self.native_count = 0
        self.notebook.select(waveform_page)

    @staticmethod
    def text_area(parent, expand=False, height=4):
        frame = ttk.Frame(parent)
        frame.pack(fill="both" if expand else "x", expand=expand)
        style = ttk.Style(parent)
        text = tk.Text(
            frame,
            wrap="word",
            height=height,
            width=1,
            state="disabled",
            relief="flat",
            padx=9,
            pady=7,
            background=style.lookup("Treeview", "background") or "#202020",
            foreground=style.lookup("Treeview", "foreground") or "#eeeeee",
            font=("Segoe UI", 10),
        )
        scroll = ttk.Scrollbar(frame, command=text.yview)
        scroll.pack(side="right", fill="y")
        text.configure(yscrollcommand=scroll.set)
        text.pack(fill="both", expand=True)
        return text

    def table_page(self, key, title, columns, native=False):
        page = ttk.Frame(self.notebook)
        self.pages[key] = page
        self.notebook.add(page, text=title)
        if native:
            bar = ttk.Frame(page)
            bar.pack(fill="x", pady=4)
            self.native_caption = tk.StringVar(value="Native values are shown as flat property paths.")
            ttk.Label(bar, textvariable=self.native_caption).pack(side="left", fill="x", expand=True)
            self.more = ttk.Button(bar, text="Load More", command=self.native_more)
            self.more.pack(side="right")
        area = ttk.Frame(page)
        area.pack(fill="both", expand=True)
        area.rowconfigure(0, weight=1)
        area.columnconfigure(0, weight=1)
        tree = ttk.Treeview(area, columns=tuple(c[0] for c in columns), show="headings", selectmode="browse")
        tree.layout_key = "hierarchy-properties-" + key
        for column, caption, width in columns:
            tree.heading(column, text=caption, anchor="w")
            tree.column(column, width=width, minwidth=40, stretch=column == columns[-1][0])
        ys = ttk.Scrollbar(area, command=tree.yview)
        xs = ttk.Scrollbar(area, orient="horizontal", command=tree.xview)
        tree.configure(yscrollcommand=ys.set, xscrollcommand=xs.set)
        tree.grid(row=0, column=0, sticky="nsew")
        ys.grid(row=0, column=1, sticky="ns")
        xs.grid(row=1, column=0, sticky="ew")
        self.tables[key] = tree
        self.details[key] = {}
        self.detail_widgets[key] = self.text_area(page, height=3)
        tree.bind("<<TreeviewSelect>>", lambda _, key=key: self.selected_row(key))

    def selected_row(self, key):
        selected = self.tables[key].selection()
        text = self.details[key].get(selected[0], "") if selected else ""
        widget = self.detail_widgets[key]
        widget.configure(state="normal")
        widget.delete("1.0", "end")
        widget.insert("1.0", text)
        widget.configure(state="disabled")

    def add_row(self, key, values, description=None):
        item = self.tables[key].insert("", "end", values=values)
        self.details[key][item] = description or "\n".join(
            f"{self.tables[key].heading(column,'text')}: {display(value)}"
            for column, value in zip(self.tables[key].cget('columns'), values)
        )

    def actions(self):
        definitions = self.value.get("actions", {}) if isinstance(self.value, dict) else {}
        names = self.value.get("event_names", {}) if isinstance(self.value, dict) else {}
        if isinstance(definitions, dict):
            for event, definition in definitions.items():
                if isinstance(definition, dict):
                    for i, action in enumerate(definition.get("actions", [])):
                        if isinstance(action, dict):
                            yield names.get(event, event), i + 1, action

    def routes(self):
        yielded = False
        for event, index, action in self.actions():
            for route in action.get("routes", []):
                yielded = True
                yield event, index, route
        if not yielded and isinstance(self.value, dict):
            for wrapper in self.value.get("routing", []):
                for route in wrapper.get("routes", [wrapper]):
                    yield wrapper.get("event", ""), wrapper.get("action", ""), route
            if self.kind in ("Bus", "Alias"):
                for route in self.value.get("additional_outputs", []):
                    yield "Additional output", "", route

    @staticmethod
    def selectors(selector):
        if not isinstance(selector, dict):
            return []
        if selector.get("source_name"):
            return [selector["source_name"]]
        return [name for child in selector.get("children", []) for name in HierarchyProperties.selectors(child)]

    def action_summary(self, action):
        kind = action.get("action", "")
        if kind == "play":
            selections = []
            for group in action.get("groups", []):
                for layer in group.get("layers", []):
                    selector = layer.get("selector") or {}
                    names = self.selectors(selector)
                    mode = selector.get("selection", "source").replace("_", " ").capitalize()
                    selections.append(f"{mode}: {len(names)} source" + ('s' if len(names) != 1 else ''))
            return gain_label(action) + "  " + "; ".join(selections)
        if kind == "stop":
            return (
                "Default fade"
                if action.get("fade_mode") == "native_default"
                else f"Fade: {display(action.get('fade_ms'))} ms"
            )
        if kind == "set_controller":
            return f"Value: {display(action.get('value'))}"
        if kind == "set_mix_state":
            return f"State: {display(action.get('state'))}"
        if kind == "nested_event":
            return f"{len(action.get('events',[]))} event references"
        if kind == "controller_declarations":
            return f"{len(action.get('controllers',[]))} controllers"
        if kind == "event_settings":
            return "Native event initialization"
        if kind == "native_noop":
            return "Ignored by this Miles build"
        return "; ".join(
            f"{field.replace('_',' ')}: {display(action[field])}"
            for field in ('start_value', 'end_value', 'repeats', 'radius', 'position_operand')
            if field in action
        )

    def set_selection(self, label, kind, value):
        if self.value is value and self.kind == kind and self.label == label:
            return
        self.loaded_pages.clear()
        self.value = value
        self.kind = kind
        self.label = label
        if self.app is not None and kind in ('Event', 'Source', 'Layer', 'Container'):
            row = value if isinstance(value, dict) else {}
            identity = (str(row.get('bank', '')), row.get('source') or row.get('event') or label)
            if identity != getattr(self, 'waveform_identity', None):
                self.waveform_identity = identity
                self.app.preview_waveform.clear(f'Waveform — {label}')
                self.notebook.select(self.pages['waveform'])
        for key, tree in self.tables.items():
            tree.delete(*tree.get_children())
            self.details[key].clear()
            self.selected_row(key)
        self.native_iter = None
        self.native_count = 0
        self.more.configure(state="normal")
        self.native_caption.set("Native values are shown as flat property paths.")
        sections = []

        def section(title, rows):
            lines = [
                f"{name}: {display(item)}" if name else display(item)
                for name, item in rows
                if item is not None and item != ""
            ]
            if lines:
                sections.append((title, lines))

        value = value if isinstance(value, dict) else {"value": value}
        if kind == "Event":
            acts = list(self.actions())
            routes = list(self.routes())
            sources = value.get("referenced_sources", [])
            plays = [action for _, _, action in acts if action.get('action') == 'play']
            section("Event", [("Name", value.get("event", label)), ("Bank", Path(value.get("bank", "")).name)])
            if value.get('authored_silence'):
                section(
                    'Authored silence',
                    [
                        (
                            '',
                            'This event contains only confirmed silent recordings. Playback can advance without audible audio.',
                        )
                    ],
                )
            elif value.get('silent_sources'):
                section(
                    'Contains silence',
                    [('', ', '.join(value['silent_sources'])), ('', 'Other referenced recordings may produce audio.')],
                )
            if acts:
                section(
                    "Playback",
                    [
                        (
                            "",
                            f"{len(plays)} Play action"
                            + ('s' if len(plays) != 1 else '')
                            + f" using {len(sources)} source variant"
                            + ('s' if len(sources) != 1 else ''),
                        )
                    ],
                )
            else:
                section("Status", [("", "Reading event properties…")])
            # Summarize repeated route definitions across Play actions once.
            # Full source/gain/bus chains belong in the dedicated Routing view.
            unique = {json.dumps(route, sort_keys=True, default=str): route for _, _, route in routes}
            mains = list(
                dict.fromkeys(route.get('bus') for route in unique.values() if route.get('route_index', 0) == 0)
            )
            sends = [route for route in unique.values() if route.get('route_index', 0) != 0]
            controllers = list(
                dict.fromkeys(
                    route['gain_expression']['controller']
                    for route in unique.values()
                    if isinstance(route.get('gain_expression'), dict) and route['gain_expression'].get('controller')
                )
            )

            def brief(items):
                values = [str(item) for item in items]
                return ', '.join(values[:4]) + (f" and {len(values)-4} more" if len(values) > 4 else '')

            if unique:
                destinations = brief([f"Bus {bus}" for bus in mains])
                routing = [
                    ("Main destination" if len(mains) == 1 else "Main destinations", destinations),
                    ("Additional sends", len(sends) if sends else None),
                    ("Gain controllers", brief(controllers) if controllers else None),
                ]
                spatial = {route.get('spatial') for route in unique.values() if 'spatial' in route}
                routing.append(
                    (
                        "Positioning",
                        (
                            '2D / non-spatial'
                            if spatial == {False}
                            else '3D / spatial' if spatial == {True} else 'Mixed 2D and 3D' if spatial else None
                        ),
                    )
                )
                section("Routing", routing)
            metadata = {'play', 'event_settings', 'controller_declarations', 'native_noop', 'marker'}
            summary = Counter(
                ACTION_NAMES.get(action.get('action'), action.get('action', 'Native action'))
                for _, _, action in acts
                if action.get('action') not in metadata
            )
            section("Other actions", [(name, count) for name, count in summary.items()])
            if value.get("undecoded_actions"):
                section(
                    "Parser notes",
                    [
                        (
                            "",
                            f"{len(value['undecoded_actions'])} native records have unresolved fields; see Native for details.",
                        )
                    ],
                )
        elif kind == "Source":
            if value.get('authored_silence'):
                section(
                    'Authored silence',
                    [('', 'This recording contains no audio signal; silence during audition is expected.')],
                )
            section(
                "Sound source",
                [
                    ("Name", value.get('source', label)),
                    ("Bank", Path(value.get('bank', '')).name),
                    ('Codec', CODECS.get(value.get('codec'), value.get('codec'))),
                ],
            )
            frames, rate = value.get('decoded_frames'), value.get('sample_rate')
            section(
                "Audio",
                [
                    ("Sample rate", f"{rate:,} Hz" if rate else None),
                    ("Duration", f"{frames/rate:.3f} seconds" if frames is not None and rate else None),
                    ('Frames', f"{frames:,}" if frames is not None else None),
                    ('Encoded size', f"{value['total_bytes']/1048576:.2f} MiB" if 'total_bytes' in value else None),
                ],
            )
            section(
                "Storage",
                [
                    ("Mode", {0: 'Resident', 1: 'Streamed'}.get(value.get('storage_mode'), value.get('storage_mode'))),
                    ('Patch', value.get('patch')),
                    ('Language', 'Non-localized' if value.get('language') == -1 else value.get('language')),
                ],
            )
        elif kind in ('Bus', 'Alias'):
            section(
                kind,
                [
                    ("Name", value.get('name') or f"Bus {value.get('index')} [name stripped]"),
                    ("Parent", value.get('parent')),
                    ("Path", self.bus_path(value.get('index'))),
                    ('Channels', value.get('channels') or 'Automatic'),
                    ('Route gain', f"{display(value.get('route_gain_db'))} dB"),
                    ('Submix gain', f"{display(value.get('submix_gain_db'))} dB"),
                ],
            )
            section(
                "Effects",
                [
                    (str(i + 1), effect.get('processor') or 'Unnamed processor')
                    for i, effect in enumerate(value.get('effects', []))
                ],
            )
        else:
            section(
                kind or 'Selection',
                [
                    (str(key).replace('_', ' ').capitalize(), item)
                    for key, item in value.items()
                    if not isinstance(item, (dict, list, tuple)) and key != 'raw_hex'
                ],
            )
            section(
                "Collections",
                [
                    (str(key).replace('_', ' ').capitalize(), f"{len(item)} entries")
                    for key, item in value.items()
                    if isinstance(item, (dict, list, tuple))
                ],
            )
        self.overview.configure(state="normal")
        self.overview.delete('1.0', 'end')
        for title, lines in sections:
            self.overview.insert('end', title + '\n', 'section')
            self.overview.insert('end', '\n'.join(lines) + '\n')
        if kind == "Event" and routes:
            self.overview.insert('end', '\nOpen signal flow →', 'routing_link')
        self.overview.configure(state="disabled")
        self.tab_changed()

    def native_values(self, value, path="", depth=0):
        if depth > 64:
            yield path, "Depth limit"
            return
        if isinstance(value, dict):
            if not value:
                yield path, "None"
            for key, child in value.items():
                yield from self.native_values(child, f"{path} / {key}" if path else str(key), depth + 1)
        elif isinstance(value, (list, tuple)):
            if not value:
                yield path, "None"
            for index, child in enumerate(value):
                yield from self.native_values(child, f"{path} [{index+1}]", depth + 1)
        else:
            yield path, display(value)

    def tab_changed(self, event=None):
        selected = self.notebook.select()
        key = next((key for key, page in self.pages.items() if str(page) == selected), None)
        if key in self.loaded_pages:
            return
        self.loaded_pages.add(key)
        value = self.value if isinstance(self.value, dict) else {}
        if key == 'routing':
            self.routing_flow.render(list(self.actions()), self.kind, value)
        elif key == 'controllers':
            self.controller_controls.set_selection(value)
        elif key == 'actions':
            for event, index, action in self.actions():
                target = action.get('target', action.get('controller', action.get('mix_group', '')))
                self.add_row(
                    'actions',
                    (
                        index,
                        event,
                        ACTION_NAMES.get(action.get('action'), action.get('action', 'Native action')),
                        display(target),
                        self.action_summary(action),
                    ),
                )
        elif key == 'sources':
            for source in value.get('referenced_sources', []):
                self.add_row('sources', (source,))
            if self.kind == 'Source':
                self.add_row('sources', (value.get('source', self.label),))
        elif key == 'native' and self.native_iter is None:
            self.native_iter = self.native_values(self.value)
            self.native_more()

    def native_more(self):
        if self.native_iter is None:
            return
        rows = list(islice(self.native_iter, 1000))
        for path, value in rows:
            self.add_row('native', (path, value), f"{path}\n{value}")
        self.native_count += len(rows)
        self.native_caption.set(f"{self.native_count:,} properties  flat paths, no nested dropdowns")
        self.more.configure(state="normal" if len(rows) == 1000 else "disabled")
