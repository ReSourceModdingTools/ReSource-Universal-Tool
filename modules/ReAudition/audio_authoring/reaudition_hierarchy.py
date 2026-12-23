"""Read-only compiled Miles hierarchy and reconstructed event folders."""

from pathlib import Path
from dataclasses import asdict
import mmap
import re
import struct
import time
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from queue import SimpleQueue, Empty
from threading import RLock
import tkinter as tk
from tkinter import ttk, filedialog
import audio_profiles
from reaudition_tooltips import tip
from reaudition_audition_mix import get_mix, row_key
from reaudition_hierarchy_properties import HierarchyProperties
from reaudition_silent_events import silent_events
from reaudition_stock_catalog import read_project, read_bank, load_stock_catalog, u32, name_at, check_extent


def project_hierarchy(path):
    path = Path(path)
    from reaudition_tf2 import version

    if version(path) == 13:
        from reaudition_tf2 import project_hierarchy as legacy

        return legacy(path)
    build, languages, banks = read_project(path)
    with path.open("rb") as handle, mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
        strings = u32(data, 0x18)

        def name(offset):
            ref = u32(data, offset)
            return None if ref == 0xFFFFFFFF else name_at(data, strings + ref, "hierarchy name")

        def rows(header, count, stride):
            start = u32(data, header)
            check_extent(data, start, count * stride, "hierarchy directory")
            return [start + i * stride for i in range(count)]

        buses = []
        for index, at in enumerate(rows(0x28, u32(data, 0xE8), 0x80)):
            chain = u32(data, at + 0x30)
            effects = []
            if chain != 0xFFFFFFFF:
                cursor = u32(data, 0x48) + chain
                while True:  # ends on the chain's last flag; check_extent stops a chain that runs off the bank
                    check_extent(data, cursor, 8, "DSP header")
                    ref, count, last, reserved = struct.unpack_from("<IHBB", data, cursor)
                    check_extent(data, cursor + 8, count * 12, "DSP properties")
                    effects.append(
                        {
                            "processor": name_at(data, strings + ref, "DSP name") if ref != 0xFFFFFFFF else None,
                            "properties": [
                                {"id": prop, "reference": reference, "literal": value}
                                for prop, reference, value in struct.iter_unpack(
                                    "<IIf", data[cursor + 8 : cursor + 8 + count * 12]
                                )
                            ],
                        }
                    )
                    cursor += 8 + count * 12
                    if last:
                        break
            sends = [
                {"bus": dest, "gain_db": struct.unpack_from("<f", data, at + 0x4C + 4 * j)[0]}
                for j, dest in enumerate(struct.unpack_from("<7H", data, at + 0x3A))
                if dest != 0xFFFF
            ]
            buses.append(
                {
                    "index": index,
                    "name": name(at),
                    "parent": struct.unpack_from("<H", data, at + 0x38)[0],
                    "alias": bool(data[at + 5]),
                    "channels": data[at + 4],
                    "route_gain_db": struct.unpack_from("<f", data, at + 0x48)[0],
                    "submix_gain_db": struct.unpack_from("<f", data, at + 0x68)[0],
                    "additional_outputs": sends,
                    "effects": effects,
                    "effect_controller_offset": u32(data, at + 0x34),
                }
            )
        controllers = [
            {
                "index": i,
                "name": name(at),
                "minimum": struct.unpack_from("<f", data, at + 4)[0],
                "maximum": struct.unpack_from("<f", data, at + 8)[0],
                "default": struct.unpack_from("<f", data, at + 12)[0],
                "native_type": data[at + 0x27],
                "bus_for_type_3": struct.unpack_from("<H", data, at + 0x24)[0] if data[at + 0x27] == 3 else None,
            }
            for i, at in enumerate(rows(0x10, u32(data, 0xE4), 0x2C))
        ]
        voices = [
            {
                "index": i,
                "name": name(at),
                "virtual_limit": struct.unpack_from("<H", data, at + 0x10)[0],
                "physical_limit": data[at + 0x12],
                "overflow_flags": data[at + 0x13],
                "native_id": data[at + 0x17],
            }
            for i, at in enumerate(rows(0x80, data[0xF3], 0x44))
        ]
    return {
        "path": str(path),
        "build_tag": build,
        "languages": languages,
        "banks": banks,
        "buses": buses,
        "controllers": controllers,
        "voices": voices,
    }


def event_folders(events):
    root = {}
    for event in events:
        # These are navigation folders, never claimed to be recovered authoring folders.
        parts = [part for part in re.split(r"[/\\_]+", event) if part]
        node = root
        for part in parts[:-1]:
            node = node.setdefault(part, {})
        node.setdefault(None, []).append(event)
    return root


def bank_source_names(path):
    from reaudition_tf2 import version

    if version(path) == 13:
        from reaudition_tf2 import source_names

        return source_names(path)
    with Path(path).open("rb") as handle, mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
        start, count, strings = u32(data, 0x48), u32(data, 0xA8), u32(data, 0x80)
        check_extent(data, start, count * 8, "source directory")
        return tuple(
            (name_at(data, strings + ref, "source name"), index)
            for index in range(count)
            for ref in (u32(data, start + 8 * index),)
            if not ref & 0x80000000
        )


class HierarchyView:
    def __init__(self, app):
        self.app = app
        self.window = ttk.Frame(app.tool_content)
        self.window.layout_scope = "HierarchyView"
        self.window.compact_tool_header = True
        self.path = tk.StringVar(
            value=str(Path(app.ship.get()) / audio_profiles.profile(app.season.get())["project_file"])
        )
        browser = getattr(app, "stock_browser", None)
        if browser and browser.project_path.get():
            self.path.set(browser.project_path.get())
        self.query = tk.StringVar()
        self.hide_silent = tk.BooleanVar(value=False)
        self.search_after = None
        self.query.trace_add("write", self.queue_search)
        self.status = tk.StringVar(value="Choose a compiled Miles project. This view does not modify audio files.")
        self.data = None
        self.jobs = {}
        self.executor = ThreadPoolExecutor(max_workers=2, thread_name_prefix='hierarchy-metadata')
        self.completions = SimpleQueue()
        self.job_poll = None
        self.node_serial = 0
        self.folder_cache = {}
        self.preload_queue = deque()
        self.preload_pending = set()
        self.preload_job = None
        self.window.bind('<Destroy>', self.close_workers, add='+')
        self.batch_proc = '::reaudition_hierarchy_insert'
        self.tree_batch_ready = False

        self.nodes = {}
        self.lazy = {}
        self.bank_events = {}
        self.catalogs = {}
        self.catalog_lock = RLock()
        self.source_descriptors = {}
        self.event_records = {}
        self.rendered_events = {}
        self.generation = 0
        bar = ttk.Frame(self.window)
        bar.pack(fill="x", pady=(0, 5))
        ttk.Label(bar, text="Hierarchy", style="Section.TLabel").pack(side="left", padx=(0, 8))
        self.project_name = tk.StringVar(value=Path(self.path.get()).name or "Choose project…")
        self.path.trace_add("write", lambda *_: self.project_name.set(Path(self.path.get()).name or "Choose project…"))
        project = ttk.Menubutton(bar, textvariable=self.project_name)
        project_menu = tk.Menu(project, tearoff=False)
        project_menu.add_command(label="Choose Project…", command=self.choose)
        project_menu.add_command(label="Refresh Project", command=self.load)
        project_menu.add_separator()
        project_menu.add_command(label="Copy Project Path", command=lambda: app.copy_text(self.path.get()))
        project.configure(menu=project_menu)
        tip(project, "Current project", self.path.get).pack(side="left", padx=(0, 10))
        ttk.Label(bar, text="Find", style="Meta.TLabel").pack(side="left", padx=(0, 5))
        entry = ttk.Entry(bar, textvariable=self.query)
        tip(
            entry,
            "Find events or sources",
            "Search names across native items, events and sound sources. Results appear as you type; Enter or Filter applies immediately.",
        ).pack(side="left", fill="x", expand=True)
        entry.bind("<Return>", lambda _: self.render())
        hide_silent = ttk.Checkbutton(bar, text="Hide silent events", variable=self.hide_silent, command=self.render)
        tip(hide_silent, "Hide silent events", "Leave out events that cannot reach any sound source.").pack(
            side="left", padx=(8, 0)
        )
        ttk.Button(bar, text="Filter", command=self.render).pack(side="left", padx=(5, 0))
        ttk.Button(bar, text="Clear", command=self.clear).pack(side="left", padx=(5, 0))
        ttk.Button(bar, text="Refresh", command=self.load).pack(side="left", padx=(5, 0))
        self.split = ttk.Panedwindow(self.window, orient="horizontal")
        self.split.layout_key = "hierarchy-properties-split"
        self.split.pack(fill="both", expand=True)
        table = ttk.Frame(self.split)
        self.properties_panel = ttk.Frame(self.split, padding=(10, 0, 0, 0))
        self.split.add(table, weight=1)
        self.split.add(self.properties_panel, weight=1)
        properties_header = ttk.Frame(self.properties_panel)
        properties_header.pack(fill="x", pady=(0, 8))
        ttk.Label(properties_header, text="Selected Item Properties", style="Section.TLabel").pack(side="left")
        self.split.bind("<Map>", self.initial_split, add="+")
        self.icons = self.make_icons()
        self.tree = ttk.Treeview(
            table,
            columns=("kind", "summary", "mute", "solo"),
            displaycolumns=("mute", "solo", "kind", "summary"),
            show="tree headings",
            selectmode="browse",
        )
        self.tree.layout_key = "hierarchy-items"
        self.tree.heading('mute', text='🔊', anchor='center')
        self.tree.column('mute', width=38, minwidth=38, stretch=False)
        self.tree.heading('solo', text='S', anchor='center')
        self.tree.column('solo', width=34, minwidth=34, stretch=False)
        self.tree.tag_configure('audition-muted', foreground='#858585')
        self.tree.tag_configure('audition-solo', foreground='#ffad44', background='#493321')
        self.tree.bind('<Button-1>', self.audition_control_click, add='+')
        self.tree.bind('<Button-3>', self.audition_control_menu, add='+')
        tip(self.tree, "Hierarchy selection", "Space play or pause   Speaker mute   S solo")
        self.tree.heading("#0", text="Name / hierarchy", anchor="w")
        self.tree.heading("kind", text="Type", anchor="w")
        self.tree.heading("summary", text="Information", anchor="w")
        self.tree.column("#0", width=380, minwidth=280, stretch=True)
        self.tree.column("kind", width=110, minwidth=100, stretch=False)
        self.tree.column("summary", width=200, minwidth=180, stretch=True)
        scroll = ttk.Scrollbar(table, command=self.tree.yview)
        scroll.pack(side="right", fill="y")
        self.tree.configure(yscrollcommand=scroll.set)
        self.tree.pack(fill="both", expand=True)
        self.tree.bind("<<TreeviewOpen>>", self.expand)
        self.tree.bind("<<TreeviewSelect>>", self.select)
        self.tree.bind("<Double-1>", self.activate)
        self.tree.bind("<Return>", self.activate)
        self.tree.bind("<KeyPress-space>", self.audition_key)
        self.tree.bind("<KeyRelease-space>", self.release_audition_key)
        self.space_down = False
        self.tree.bind("<FocusOut>", self.release_audition_key)
        actions = ttk.Frame(self.window)
        actions.pack(fill="x", pady=(6, 0))
        self.selection_caption = tk.StringVar(value="Select an item to see its information.")
        ttk.Label(actions, textvariable=self.selection_caption).pack(side="left", fill="x", expand=True)
        self.event_button = ttk.Button(
            actions, text="Open Event in Bank Browser", command=self.open_event, state="disabled"
        )
        self.event_button.pack(side="right", padx=(6, 0))
        self.source_button = ttk.Button(
            actions, text="Play / Pause (Space)", command=self.toggle_source, state="disabled"
        )
        self.source_button.pack(side="right", padx=(6, 0))
        ttk.Button(actions, text="Stop", command=self.stop_source).pack(side="right", padx=(6, 0))
        self.inspector = HierarchyProperties(
            self.properties_panel, self.bus_path, self.bus_details, self.reveal_bus, self.reveal_source, app
        )
        self.status_label = ttk.Label(self.window, textvariable=self.status, wraplength=1100)
        self.status_label.pack(fill="x", pady=(6, 0))

    def make_icons(self):
        icons = {}
        for kind, color in (
            ("Folder", "#e4b85c"),
            ("Event", "#6bc8ed"),
            ("Bus", "#ad92ed"),
            ("Alias", "#ad92ed"),
            ("Layer", "#6bc8ed"),
            ("Container", "#ad92ed"),
            ("Muted", "#858585"),
            ("Source", "#8cc98b"),
            ("Bank", "#63c5ad"),
            ("Controller", "#eda46a"),
            ("Voice class", "#8ac97d"),
            ("Language", "#a6b8c6"),
            ("Project", "#d7e0e8"),
            ("Property", "#94a2af"),
        ):
            icon = tk.PhotoImage(master=self.window, width=18, height=18)

            def rect(x, y, w, h):
                icon.put(color, to=(x, y, x + w, y + h))

            if kind == "Folder":
                rect(1, 4, 7, 3)
                rect(1, 7, 16, 8)
            elif kind == "Event":
                # Trigger/action bolt: events execute behavior; they are not audio sources.
                for y, start, end in (
                    (1, 9, 13),
                    (2, 8, 12),
                    (3, 7, 11),
                    (4, 6, 10),
                    (5, 5, 9),
                    (6, 4, 8),
                    (7, 3, 13),
                    (8, 3, 14),
                    (9, 8, 14),
                    (10, 8, 13),
                    (11, 7, 12),
                    (12, 7, 11),
                    (13, 6, 10),
                    (14, 6, 9),
                    (15, 5, 8),
                    (16, 5, 7),
                ):
                    rect(start, y, end - start, 1)
            elif kind == "Source":
                rect(1, 7, 3, 5)
                rect(4, 5, 2, 9)
                rect(6, 3, 2, 13)
                rect(10, 6, 1, 7)
                rect(12, 4, 1, 11)
                rect(14, 2, 1, 15)
            elif kind in ("Bus", "Alias"):
                rect(3, 2, 12, 3)
                rect(8, 5, 2, 5)
                rect(3, 9, 12, 2)
                rect(3, 10, 2, 3)
                rect(13, 10, 2, 3)
                rect(1, 13, 6, 3)
                rect(11, 13, 6, 3)
                if kind == "Alias":
                    rect(15, 4, 2, 4)
            elif kind == "Bank":
                for y in (3, 8, 13):
                    rect(2, y, 14, 3)
            elif kind == "Controller":
                for x, y in ((3, 4), (8, 9), (13, 6)):
                    rect(x, 2, 1, 14)
                    rect(x - 1, y, 3, 3)
            elif kind == "Voice class":
                for x, h in ((2, 4), (5, 9), (8, 14), (11, 9), (14, 4)):
                    rect(x, 9 - h // 2, 2, h)
            elif kind == "Language":
                rect(2, 3, 14, 2)
                rect(2, 13, 14, 2)
                rect(2, 5, 2, 8)
                rect(14, 5, 2, 8)
                rect(8, 4, 2, 10)
                rect(3, 8, 12, 2)
            else:
                rect(3, 2, 2, 14)
                rect(13, 2, 2, 14)
                rect(5, 2, 8, 2)
                rect(5, 14, 8, 2)
                rect(7, 6, 4, 1)
                rect(7, 9, 4, 1)
            icons[kind] = icon
        return icons

    def initial_split(self, event=None):
        if getattr(self, "split_initialized", False):
            return

        def position():
            width = self.split.winfo_width()
            if width > 100:
                self.split.sashpos(0, width // 2)
                self.split_initialized = True

        self.window.after_idle(position)

    def activate(self, event=None):
        if (
            event is not None
            and getattr(event, "num", None) == 1
            and self.tree.identify_column(event.x) in ("#1", "#2")
        ):
            return "break"
        value = self.nodes.get(self.tree.focus(), {})
        if isinstance(value, dict) and value.get("event") and value.get("bank"):
            self.open_event()
            return "break"

    def audition_key(self, event=None):
        if not self.space_down:
            self.space_down = True
            self.toggle_source()
        return "break"

    def toggle_source(self):
        model = self.app.preview_waveform
        if model.loop_enabled.get() or model.reverse_enabled.get() or model.selection:
            self.app.toggle_preview(from_hierarchy=True)
            return "break"

        selected = self.tree.selection()
        item = selected[0] if selected else self.tree.focus()
        row = self.nodes.get(item, {})
        if isinstance(row, dict) and row.get('event') and row.get('bank'):
            self.toggle_event(row)
            return
        if not isinstance(row, dict) or not row.get("source"):
            self.status.set("Select a sound source or event, then press Space to audition it.")
            return
        same = getattr(self, "audition_identity", None) == (row.get("bank"), row["source"])
        output = self.app.preview_output
        if same and self.app.preview_stock_source and self.app.preview_name == row["source"]:
            if output is not None and output.active:
                self.app.toggle_preview(from_hierarchy=True)
                self.status.set(f"{'Paused' if output.paused else 'Playing'} source: {row['source']}")
                return
            if self.app.preview_job is not None:
                self.app.toggle_preview(from_hierarchy=True)
                self.status.set(
                    "Source is loading; "
                    + (
                        "playback will start paused."
                        if self.app.preview_pause_requested
                        else "playback will start when ready."
                    )
                )
                return
        if same and getattr(self, "audition_preparing", False):
            self.audition_pause_on_ready = not getattr(self, "audition_pause_on_ready", False)
            self.status.set(
                "Reading source; "
                + ("playback will start paused." if self.audition_pause_on_ready else "playback will start when ready.")
            )
            return
        self.play_source()

    def toggle_event(self, row):
        browser = getattr(self.app, 'stock_browser', None)
        if browser is None:
            from reaudition_stock_browser import StockBankBrowser

            browser = self.app.stock_browser = StockBankBrowser(self.app)
        language = browser.language.get()
        if language not in self.data['languages']:
            language = next(iter(self.data['languages']), language)
        identity = (str(Path(self.data['path']).resolve()), str(Path(row['bank']).resolve()), language, row['event'])
        key = self.app.preview_stock_key
        same = bool(
            key
            and len(key) >= 3
            and Path(key[0]).resolve() == Path(identity[0])
            and Path(key[1]).resolve() == Path(identity[1])
            and key[2] == language
            and self.app.preview_name == row['event']
            and not self.app.preview_stock_source
        )
        if same and self.app.native_preview and self.app.native_preview_state in ('playing', 'paused'):
            self.app.toggle_preview(from_hierarchy=True)
            self.status.set(f"Native event: {row['event']} — Space pauses/resumes; Stop cancels.")
            return
        if same and (self.app.preview_job is not None or self.app.native_preview_state == 'starting'):
            self.status.set(f"Loading complete native event: {row['event']}…")
            return
        if getattr(self, 'event_pending', None) == identity:
            return
        self.audition_serial = getattr(self, 'audition_serial', 0) + 1
        serial = self.audition_serial
        self.event_pending = identity
        self.status.set(f"Opening complete native event: {row['event']}…")

        def read():
            try:
                return self.catalog_for(row['bank'], language), None
            except Exception as error:
                return None, error

        def done(result):
            if serial != self.audition_serial:
                return
            self.event_pending = None
            catalog, error = result
            if error is not None:
                self.status.set(str(error))
                return
            self.app.start_stock_preview(catalog, row['event'], audition=False, native_only=True)
            message = (
                f"Authored silence: {row['event']} — this event contains only silent recordings."
                if row.get('authored_silence')
                else f"Native event: {row['event']} — full layers, routing and effects; Space pauses/resumes."
            )
            self.status.set(message)

        self.submit(('audition-event', serial), read, done)

    def release_audition_key(self, event=None):
        self.space_down = False
        return "break" if event is not None and getattr(event, "keysym", None) == "space" else None

    def stop_source(self):
        self.event_pending = None
        self.audition_serial = getattr(self, "audition_serial", 0) + 1
        self.audition_preparing = False
        self.app.stop_active_preview()
        self.status.set("Source preview stopped.")

    def choose(self):
        path = filedialog.askopenfilename(parent=self.window, filetypes=[("Miles project", "*.mprj")])
        if path:
            self.path.set(path)
            self.load()

    def clear(self):
        self.query.set("")
        self.render()

    def close_workers(self, event):
        if event.widget is self.window:
            self.executor.shutdown(wait=False, cancel_futures=True)

    def submit(self, key, work, done):
        token = self.generation
        previous = self.jobs.get(key)
        if previous is not None and not previous.done():
            return
        future = self.executor.submit(work)
        self.jobs[key] = future
        future.add_done_callback(lambda future: self.completions.put((token, key, done, future)))
        if self.job_poll is None:
            self.job_poll = self.window.after(8, self.drain_jobs)

    def drain_jobs(self):
        self.job_poll = None
        if not self.window.winfo_exists():
            return
        deadline = time.perf_counter() + 0.004
        while time.perf_counter() < deadline:
            try:
                token, key, done, future = self.completions.get_nowait()
            except Empty:
                break
            if self.jobs.get(key) is future:
                self.jobs.pop(key, None)
            if token != self.generation:
                continue
            try:
                done(future.result())
            except Exception as error:
                self.status.set(str(error))
        if self.jobs or not self.completions.empty():
            self.job_poll = self.window.after(8, self.drain_jobs)

    def add_many(self, parent, rows):
        if not self.tree_batch_ready:
            self.tree.tk.eval(r"""
                proc ::reaudition_hierarchy_insert {tree parent rows} {
                    foreach row $rows {
                        lassign $row id text image kind summary lazy mute solo tag
                        $tree insert $parent end -id $id -text $text -image $image -values [list $kind $summary $mute $solo] -tags [list $tag]
                        if {$lazy} {$tree insert $id end -text {Expand to load…} -values [list {} {}]}
                    }
                }
            """)
            self.tree_batch_ready = True
        packed = []
        ids = []
        for label, value, lazy, kind in rows:
            if kind is None:
                kind = (
                    'Source'
                    if 'source' in value
                    else (
                        'Event'
                        if 'event' in value
                        else 'Folder' if lazy or 'folder' in value or 'note' in value else 'Property'
                    )
                )
            if kind == 'Event' and value.get('bank') and lazy is None:
                lazy = ('event', value)
            self.node_serial += 1
            item = f'hv{self.node_serial:x}'
            mute, solo, tag = self.audition_cells(value)
            packed.append(
                (
                    item,
                    label,
                    str(self.icons['Muted'] if tag == 'audition-muted' else self.icons[kind]),
                    kind,
                    self.describe(value, kind),
                    bool(lazy),
                    mute,
                    solo,
                    tag,
                )
            )
            self.nodes[item] = value
            if lazy:
                self.lazy[item] = lazy
            ids.append(item)
        if packed:
            self.tree.tk.call(self.batch_proc, str(self.tree), parent, tuple(packed))
        return ids

    def audition_cells(self, row):
        if row_key(row) is None:
            return '', '', ''
        muted, solo = get_mix(self.app).effective(row)
        return ('🔇' if muted else '🔊'), 'S', 'audition-muted' if muted else 'audition-solo' if solo else ''

    def refresh_audition_controls(self):
        for item, row in self.nodes.items():
            if row_key(row) is None or not self.tree.exists(item):
                continue
            mute, solo, tag = self.audition_cells(row)
            self.tree.set(item, 'mute', mute)
            self.tree.set(item, 'solo', solo)
            kind = self.tree.set(item, 'kind')
            self.tree.item(
                item,
                tags=(tag,),
                image=self.icons['Muted'] if tag == 'audition-muted' else self.icons.get(kind, self.icons['Property']),
            )

    def audition_control_click(self, event):
        if self.tree.identify_region(event.x, event.y) != 'cell':
            return
        column = self.tree.identify_column(event.x)
        item = self.tree.identify_row(event.y)
        row = self.nodes.get(item, {})
        if column not in ('#1', '#2') or row_key(row) is None:
            return
        get_mix(self.app).toggle(row, 0 if column == '#1' else 1)
        return 'break'

    def audition_control_menu(self, event):
        if self.tree.identify_region(event.x, event.y) != 'cell':
            return
        if self.tree.identify_column(event.x) not in ('#1', '#2'):
            return
        item = self.tree.identify_row(event.y)
        row = self.nodes.get(item, {})
        if row_key(row) is not None:
            return get_mix(self.app).menu(self.tree, event, row)

    def warm_children(self, item):
        for child in self.tree.get_children(item):
            payload = self.lazy.get(child)
            if payload and payload[0] == 'folders' and child not in self.preload_pending:
                self.preload_pending.add(child)
                self.preload_queue.append((self.generation, child))
        if self.preload_queue and self.preload_job is None:
            self.preload_job = self.window.after(12, self.preload_folders)

    def preload_folders(self):
        self.preload_job = None
        deadline = time.perf_counter() + 0.003
        while self.preload_queue and time.perf_counter() < deadline:
            generation, item = self.preload_queue.popleft()
            self.preload_pending.discard(item)
            if generation != self.generation or not self.tree.exists(item):
                continue
            payload = self.lazy.get(item)
            if not payload or payload[0] != 'folders':
                continue
            self.lazy.pop(item, None)
            self.tree.delete(*self.tree.get_children(item))
            self.populate_folders(item, payload[1][0], payload[1][1], preload=False)
        if self.preload_queue:
            self.preload_job = self.window.after(12, self.preload_folders)

    def cancel_jobs(self):
        for future in tuple(self.jobs.values()):
            future.cancel()
        self.jobs.clear()

    def queue_search(self, *_):
        if self.search_after is not None:
            self.window.after_cancel(self.search_after)
        if self.data is not None:
            self.search_after = self.window.after(250, self.render)

    def render_search(self, query):
        self.generation += 1
        self.cancel_jobs()
        self.rendered_events.clear()
        self.preload_queue.clear()
        self.preload_pending.clear()
        self.tree.delete(*self.tree.get_children())
        self.nodes.clear()
        self.lazy.clear()
        self.source_descriptors.clear()
        data = self.data
        folded = query.casefold()
        hide = self.hide_silent.get()
        root = self.add(
            '',
            f'Search results: {query}',
            {
                'note': 'Matching native items, events and sound sources. Select a result; Space or Play starts audition.'
            },
            item_type='Folder',
        )
        self.tree.item(root, open=True)
        native = []
        for kind, records in (
            ('Bus', data['buses']),
            ('Controller', data['controllers']),
            ('Voice class', data['voices']),
        ):
            for record in records:
                name = record.get('name') or (f"Bus {record['index']}" if kind == 'Bus' else '')
                if folded in name.casefold():
                    native.append((name, record, None, kind))
        if native:
            folder = self.add(
                root,
                f'Native items ({len(native):,})',
                {'note': 'Matching named buses, controllers and voice definitions.'},
                item_type='Folder',
            )
            # Keep bus IDs stable so routing links can still reveal native bus results.
            for name, record, lazy, kind in native:
                self.add(folder, name, record, item_type=kind, iid=f"bus:{record['index']}" if kind == 'Bus' else None)
            self.tree.item(folder, open=True)
        banks = [str(Path(data['path']).parent / (name + '.mbnk')) for name, _ in data['banks']]
        progress = {'done': 0, 'events': 0, 'sources': 0, 'errors': 0, 'shown': bool(native)}
        placeholder = self.add(
            root, 'Searching banks…', {'note': 'Bank directories are searched in the background.'}, item_type='Property'
        )

        def finish(bank, result):
            if not self.tree.exists(root):
                return
            # An empty bank list finishes once with no bank, so the placeholder still resolves.
            progress['done'] += bool(bank)
            contents, events, sources, error = result
            if error:
                progress['errors'] += 1
            elif contents is not None:
                self.bank_events[bank] = contents
            if events or sources:
                progress['shown'] = True
                if self.tree.exists(placeholder):
                    self.tree.delete(placeholder)
                folder = self.add(root, Path(bank).stem, {'bank': bank}, item_type='Bank')
                self.tree.item(folder, open=True)
                if events:
                    group = self.add(
                        folder, f'Events ({len(events):,})', {'note': 'Matching event names.'}, item_type='Folder'
                    )
                    self.tree.item(group, open=True)
                    if len(events) <= 250:
                        self.add_many(group, [(name, {'event': name, 'bank': bank}, None, 'Event') for name in events])
                    else:
                        for offset in range(0, len(events), 250):
                            page = self.add(
                                group,
                                f'Events {offset+1}–{min(offset+250,len(events))}',
                                lazy=('events', (bank, events[offset : offset + 250])),
                            )
                            if offset == 0:
                                self.lazy.pop(page, None)
                                self.tree.delete(*self.tree.get_children(page))
                                self.add_many(
                                    page,
                                    [(name, {'event': name, 'bank': bank}, None, 'Event') for name in events[:250]],
                                )
                                self.tree.item(page, open=True)
                if sources:
                    group = self.add(
                        folder,
                        f'Sound sources ({len(sources):,})',
                        {'note': 'Matching raw sound sources. Select a source and press Space to audition dry.'},
                        lazy=('sources', (bank, sources)),
                    )
                    if len(sources) <= 250:
                        self.lazy.pop(group, None)
                        self.tree.delete(*self.tree.get_children(group))
                        self.add_many(
                            group,
                            [
                                (name, {'source': name, 'source_index': index, 'bank': bank}, None, 'Source')
                                for name, index in sources
                            ],
                        )
                        self.tree.item(group, open=True)
                progress['events'] += len(events)
                progress['sources'] += len(sources)
            if progress['done'] == len(banks) and self.tree.exists(placeholder):
                self.tree.delete(placeholder)
                if not progress['shown']:
                    self.add(
                        root,
                        'No matches found',
                        {'note': 'Try a different name or clear the search.'},
                        item_type='Property',
                    )
            self.status.set(
                f"Search '{query}': {progress['events']:,} events, {progress['sources']:,} sources, {len(native)} native items. {progress['done']}/{len(banks)} banks searched."
                + (f" {progress['errors']} unavailable banks." if progress['errors'] else '')
            )

        for bank in banks:

            def read(bank=bank):
                try:
                    contents = self.bank_events.get(bank)
                    if contents is None:
                        contents = (
                            read_bank(Path(bank), data['build_tag'], len(data['languages']), data['banks'])[4],
                            bank_source_names(bank),
                        )
                        self.bank_events[bank] = contents
                    events, sources = contents
                    hidden = silent_events(bank) if hide else frozenset()
                    return (
                        contents,
                        [name for name in events if name not in hidden and folded in name.casefold()],
                        [(name, index) for name, index in sources if folded in name.casefold()],
                        None,
                    )
                except (OSError, ValueError) as error:
                    return None, [], [], str(error)

            self.submit(('search', bank), read, lambda result, bank=bank: finish(bank, result))
        if not banks:
            finish('', (None, [], [], None))
        self.status.set(f"Searching {len(banks)} banks for '{query}'…")

    def load(self):
        self.generation += 1
        self.cancel_jobs()
        self.folder_cache.clear()
        self.bank_events.clear()
        self.catalogs.clear()
        self.source_descriptors.clear()
        self.event_records.clear()
        self.status.set("Reading compiled project hierarchy…")
        path = Path(self.path.get())
        self.submit("project", lambda: project_hierarchy(path), self.loaded)

    def loaded(self, data):
        self.data = data
        self.render()

    def add(self, parent, label, details=None, lazy=None, iid=None, item_type=None):
        value = details if details is not None else {"folder": label}
        if item_type is None:
            if isinstance(value, dict) and "source" in value:
                item_type = "Source"
            elif isinstance(value, dict) and "event" in value:
                item_type = "Event"
            elif isinstance(value, dict) and "alias" in value:
                item_type = "Alias" if value["alias"] else "Bus"
            elif isinstance(value, dict) and "bank" in value:
                item_type = "Bank"
            elif isinstance(value, dict) and "native_type" in value:
                item_type = "Controller"
            elif isinstance(value, dict) and "virtual_limit" in value:
                item_type = "Voice class"
            elif lazy is not None or (isinstance(value, dict) and ("folder" in value or "note" in value)):
                item_type = "Folder"
            else:
                item_type = "Property"
        if item_type == "Event" and isinstance(value, dict) and value.get("bank") and lazy is None:
            lazy = ("event", value)
        summary = self.describe(value, item_type)
        item = self.tree.insert(
            parent,
            "end",
            **({"iid": iid} if iid else {}),
            text=label,
            image=self.icons[item_type],
            values=(item_type, summary, *self.audition_cells(value)[:2]),
            tags=(self.audition_cells(value)[2],),
        )
        self.nodes[item] = value
        if lazy is not None:
            self.lazy[item] = lazy
            self.tree.insert(item, "end", text="Expand to load…", values=("", ""))
        return item

    @staticmethod
    def describe(value, kind):
        if not isinstance(value, dict):
            return str(value) if not isinstance(value, (list, tuple)) else f"{len(value)} items"
        if kind in ("Bus", "Alias"):
            effects = ", ".join(effect.get("processor") or "Unnamed DSP" for effect in value.get("effects", []))
            return f"Parent: {value['parent']}  {value['channels']} channels  {value['submix_gain_db']:g} dB" + (
                f"  {effects}" if effects else ""
            )
        if kind == "Source":
            if value.get('authored_silence'):
                return 'Authored silence — recording contains no audio signal'
            if "sample_rate" in value:
                return f"{value['sample_rate']:,} Hz  {value['total_bytes']:,} bytes  Codec {value['codec']}"
            return f"Source #{value.get('source_index',value.get('directory_index','?'))}  {Path(value.get('bank','')).name}"
        if kind == "Event":
            return "Expand to see referenced sound sources"
        if kind == "Bank":
            return "Expand to browse event folders"
        if kind == "Controller":
            return f"Range {value['minimum']:g}–{value['maximum']:g}  Default {value['default']:g}"
        if kind == "Voice class":
            return f"{value['physical_limit']} physical / {value['virtual_limit']} virtual voices"
        return value.get("origin", value.get("note", ""))

    def render(self):
        if self.search_after is not None:
            self.window.after_cancel(self.search_after)
            self.search_after = None
        if not self.data:
            return
        query = self.query.get().strip()
        if query:
            self.render_search(query)
            return
        self.generation += 1
        self.cancel_jobs()
        self.rendered_events.clear()
        self.preload_queue.clear()
        self.preload_pending.clear()
        self.tree.delete(*self.tree.get_children())
        self.nodes.clear()
        self.lazy.clear()
        self.source_descriptors.clear()
        d = self.data
        root = self.add(
            "",
            Path(d["path"]).name,
            {k: v for k, v in d.items() if k not in ("buses", "controllers", "voices")},
            item_type="Project",
        )
        self.tree.item(root, open=True)
        buses = self.add(
            root,
            f"Native bus hierarchy ({len(d['buses'])})",
            {
                "note": "Original parent/alias relationships. Unnamed buses retain their native index. Additional outputs are crosslinks, shown in details."
            },
        )
        for bus in d["buses"]:
            self.add(
                buses,
                f"{bus['index']}: {bus['name'] or '[name stripped]'}" + (" [alias]" if bus['alias'] else ""),
                bus,
                iid=f"bus:{bus['index']}",
            )
        for bus in d["buses"]:
            i, parent = bus['index'], bus['parent']
            if parent == i or not 0 <= parent < len(d['buses']):
                continue
            seen = {i}
            cursor = parent
            while cursor not in seen and 0 <= cursor < len(d['buses']):
                seen.add(cursor)
                nxt = d['buses'][cursor]['parent']
                if nxt == cursor:
                    break
                cursor = nxt
            else:
                if cursor in seen:
                    continue
            self.tree.move(f"bus:{i}", f"bus:{parent}", "end")
        for key, title in (("controllers", "Controllers (RTPC)"), ("voices", "Voice classes / concurrency")):
            folder = self.add(root, f"{title} ({len(d[key])})")
            for row in d[key]:
                self.add(folder, f"{row['index']}: {row['name'] or '[name stripped]'}", row)
        if d.get('mix_states'):
            states = self.add(root, f"Mix states ({len(d['mix_states'])})")
            self.add_many(
                states,
                [(row.get('name') or f"Mix state {row['index']}", row, None, 'Property') for row in d['mix_states']],
            )
        langs = self.add(root, "Languages")
        for language in d['languages']:
            self.add(langs, language, {"language": language}, item_type="Language")
        banks = self.add(
            root,
            "Banks / event folders",
            {
                "note": "Event folders are reconstructed from slash and underscore segments in the original event names. They are navigation groups, not recovered authoring folders."
            },
        )
        for name, identity in d['banks']:
            bank = Path(d['path']).parent / (name + ".mbnk")
            self.add(
                banks,
                name + (" [bank missing]" if not bank.is_file() else ""),
                {"bank": str(bank), "identity": identity},
                lazy=("bank", str(bank)),
            )
        authored = self.add("", "Current authored project (uncompiled)")
        for label, value in (
            ("Events", getattr(self.app, "events", {})),
            ("Buses", getattr(self.app, "dsp", {}).get("buses", {})),
            ("Controllers (RTPC) / voice definitions", getattr(self.app, "project_controls", {})),
        ):
            self.add(authored, label, value, lazy=("authored", value))
        self.status.set(
            "Native project hierarchy loaded. Expand banks to browse folders; event-name folders are reconstructed. Enter a search and expand a bank to filter it."
        )

    def expand(self, _=None):
        item = self.tree.focus()
        payload = self.lazy.pop(item, None)
        if payload is None:
            self.warm_children(item)
            return
        self.tree.delete(*self.tree.get_children(item))
        kind, value = payload
        if kind == "bank":
            if value in self.bank_events:
                self.populate_bank(item, value, self.bank_events[value])
                return
            d = self.data
            self.status.set("Reading event directory…")
            query = self.query.get().strip().casefold()
            hide = self.hide_silent.get()

            def read():
                from reaudition_stock_import import seed_directory

                contents = (
                    read_bank(Path(value), d['build_tag'], len(d['languages']), d['banks'])[4],
                    bank_source_names(value),
                )
                seed_directory(Path(value), *contents)
                return contents, self.prepare_bank(contents, query, silent_events(value) if hide else frozenset())

            def done(result):
                contents, prepared = result
                self.bank_events[value] = contents
                self.folder_cache[(value, query, hide)] = prepared
                if self.tree.exists(item):
                    self.populate_bank(item, value, contents)
                browser = getattr(self.app, 'stock_browser', None)
                language = browser.language.get() if browser else 'english'
                if language not in d['languages']:
                    language = next(iter(d['languages']), language)
                self.executor.submit(self.catalog_for, value, language)

            self.submit(item, read, done)
        elif kind == "event":
            self.load_event_sources(item, value)
        elif kind == "sources":
            bank, sources = value
            if len(sources) > 250:
                self.add_many(
                    item,
                    [
                        (
                            f"Sources {start+1}–{min(start+250,len(sources))}",
                            {},
                            ("sources", (bank, sources[start : start + 250])),
                            "Folder",
                        )
                        for start in range(0, len(sources), 250)
                    ],
                )
            else:
                self.add_many(
                    item,
                    [
                        (name, {"source": name, "source_index": index, "bank": bank}, None, "Source")
                        for name, index in sources
                    ],
                )
        elif kind == "folders":
            self.populate_folders(item, value[0], value[1])
        elif kind == "events":
            bank, events = value
            self.add_many(item, [(event, {"event": event, "bank": bank}, None, "Event") for event in events])
        elif kind == "authored":
            pairs = (
                value.items()
                if isinstance(value, dict)
                else enumerate(value) if isinstance(value, (list, tuple)) else []
            )
            for key, child in pairs:
                self.add(
                    item,
                    str(key),
                    child,
                    lazy=("authored", child) if isinstance(child, (dict, list, tuple)) and child else None,
                )

    @staticmethod
    def prepare_bank(contents, query, hidden=frozenset()):
        events, sources = contents
        matches = (
            [event for event in events if event not in hidden and query in event.casefold()]
            if query or hidden
            else events
        )
        matched = [(name, index) for name, index in sources if query in name.casefold()] if query else sources
        return len(matches), matched, event_folders(matches)

    def populate_bank(self, item, bank, contents):
        query = self.query.get().strip().casefold()
        hide = self.hide_silent.get()
        key = (bank, query, hide)

        def done(result):
            if not self.tree.exists(item):
                return
            self.folder_cache[key] = result
            if len(self.folder_cache) > 12:
                self.folder_cache.pop(next(iter(self.folder_cache)))
            count, matched, folders = result
            self.add(
                item,
                f"Sound sources ({len(matched):,})",
                {"note": "Raw sound-source directory from this bank."},
                lazy=("sources", (bank, matched)),
            )
            folder = self.add(
                item,
                f"Events ({count:,})",
                {"note": "Folders reconstructed from event names; expand an event to inspect its sources."},
            )
            self.populate_folders(folder, bank, folders)
            self.tree.item(folder, open=True)
            self.status.set(f"{Path(bank).name}: {count:,} events / {len(matched):,} sound sources match.")

        if key in self.folder_cache:
            done(self.folder_cache[key])
        else:
            self.submit(
                item, lambda: self.prepare_bank(contents, query, silent_events(bank) if hide else frozenset()), done
            )

    def catalog_for(self, bank, language):
        key = (self.data['path'], bank, language)
        # A warm-up and an event click may request the same bank simultaneously.
        with self.catalog_lock:
            catalog = self.catalogs.get(key)
            if catalog is None:
                catalog = load_stock_catalog(Path(key[0]), Path(bank), language)
                self.catalogs[key] = catalog
            return catalog

    def load_event_sources(self, item, row):
        from reaudition_native_events import inspect_stock_event

        browser = getattr(self.app, "stock_browser", None)
        language = browser.language.get() if browser else "english"
        if language not in self.data['languages']:
            language = next(iter(self.data['languages']), language)
        cache_key = (row['bank'], row['event'], language)
        if cache_key in self.event_records:
            self.show_event_result(item, row, self.event_records[cache_key])
            return
        if item in self.jobs:
            return
        self.lazy.pop(item, None)
        self.tree.delete(*self.tree.get_children(item))
        self.status.set(f"Reading event properties and sources for {row['event']}…")
        buses = self.data['buses']

        def read():
            catalog = self.catalog_for(row['bank'], language)
            imported = inspect_stock_event(catalog, row['event'])
            from reaudition_silence import inspect_event_sources

            signals = inspect_event_sources(catalog, imported.sources.values())
            return catalog, imported, self.prepare_event_result(row, imported, buses, signals)

        def done(result):
            self.event_records[cache_key] = result
            self.show_event_result(item, row, result)

        self.submit(item, read, done)

    def bus_details(self, index):
        buses = self.data.get('buses', []) if self.data else []
        return buses[index] if isinstance(index, int) and 0 <= index < len(buses) else None

    def reveal_item(self, item):
        if not self.tree.exists(item):
            return
        parent = self.tree.parent(item)
        while parent:
            self.tree.item(parent, open=True)
            parent = self.tree.parent(parent)
        self.tree.selection_set(item)
        self.tree.focus(item)
        self.tree.see(item)
        self.tree.focus_set()

    def reveal_bus(self, index):
        self.reveal_item(f"bus:{index}")

    def reveal_source(self, name):
        for item, record in self.nodes.items():
            if isinstance(record, dict) and record.get('source') == name:
                self.reveal_item(item)
                return

    def bus_path(self, index):
        path = []
        seen = set()
        while isinstance(index, int) and 0 <= index < len(self.data['buses']) and index not in seen:
            seen.add(index)
            bus = self.data['buses'][index]
            path.append(bus['name'] or f"Bus {index} [name stripped]")
            index = bus['parent']
        return " → ".join(path)

    @staticmethod
    def prepare_event_result(row, imported, buses, signals=None):
        # Worker-only projection: no Tk objects, callbacks or widget operations.
        def bus_path(index):
            path = []
            seen = set()
            while isinstance(index, int) and 0 <= index < len(buses) and index not in seen:
                seen.add(index)
                bus = buses[index]
                path.append(bus['name'] or f"Bus {index} [name stripped]")
                index = bus['parent']
            return ' → '.join(path)

        routing = []
        for alias, definition in imported.events.items():
            for i, action in enumerate(definition.get('actions', [])):
                if 'bus' not in action:
                    continue
                route = {
                    key: value
                    for key, value in action.items()
                    if key
                    in (
                        'bus',
                        'route_gain_db',
                        'route_gain_rtpc',
                        'route_kind',
                        'route_mode_flags',
                        'channel_matrix',
                        'spatial',
                        'distance',
                        'rtpc',
                        'routes',
                        'gain_expression',
                        'pitch_expression',
                    )
                    or key.startswith('distance_')
                }
                route['bus_path'] = bus_path(action['bus'])
                if 'sends' in action:
                    route['sends'] = [{**send, 'bus_path': bus_path(send.get('bus'))} for send in action['sends']]
                routing.append({'event': imported.event_names.get(alias, alias), 'action': i + 1, **route})
        value = {
            **row,
            'routing': routing,
            'actions': imported.events,
            'event_names': imported.event_names,
            'referenced_sources': [descriptor.name for descriptor in imported.sources.values()],
            'undecoded_actions': imported.unsupported,
        }
        signals = signals or {}
        silent = [name for name, signal in signals.items() if signal.get('silent')]
        value['silent_sources'] = silent
        value['authored_silence'] = (
            bool(imported.sources) and len(silent) == len(imported.sources) and not imported.unsupported
        )
        entries = []
        descriptors = []
        for descriptor in imported.sources.values():
            detail = asdict(descriptor)
            detail.update(source=descriptor.name, bank=row['bank'])
            if signals.get(descriptor.name, {}).get('silent'):
                detail['authored_silence'] = True
            entries.append((descriptor.name, detail, None, 'Source'))
            descriptors.append(descriptor)
        if imported.unsupported:
            entries.append(
                (
                    'Some event actions could not be decoded',
                    {
                        'information': 'Properties and source list may be incomplete.',
                        'unsupported_actions': imported.unsupported,
                    },
                    None,
                    'Property',
                )
            )
        elif not imported.sources:
            entries.append(
                (
                    'No sound sources referenced',
                    {'information': 'This event may control playback without starting a source.'},
                    None,
                    'Property',
                )
            )
        return value, entries, descriptors

    def show_event_result(self, item, row, result):
        if not self.tree.exists(item):
            return
        catalog, imported, prepared = result
        if self.rendered_events.get(item) is imported:
            return
        self.rendered_events[item] = imported
        self.lazy.pop(item, None)
        self.tree.delete(*self.tree.get_children(item))
        value, entries, descriptors = prepared
        self.nodes[item] = value
        if value.get('authored_silence'):
            self.tree.set(item, 'summary', 'Authored silence — event contains only silent recordings')
        elif value.get('silent_sources'):
            self.tree.set(item, 'summary', 'Includes authored silence — expand to inspect its sources')
        source_rows = {entry[1].get('source'): (entry, descriptor) for entry, descriptor in zip(entries, descriptors)}
        represented = set()
        for alias, definition in value.get('actions', {}).items():
            event_name = value.get('event_names', {}).get(alias, alias)
            for action_index, action in enumerate(definition.get('actions', []), 1):
                if action.get('action') != 'play':
                    continue
                for gi, group in enumerate(action.get('groups', [])):
                    for li, layer in enumerate(group.get('layers', [])):
                        selector = layer.get('selector') or {}
                        names = self.inspector.selectors(selector)
                        mode = selector.get('selection', 'source')
                        key = [
                            event_name,
                            action.get('native_offset', 0),
                            group.get('index', gi),
                            layer.get('index', li),
                            None,
                        ]
                        kind = 'Layer' if mode == 'source' else 'Container'
                        mode_label = {
                            'source': 'Single source',
                            'random': 'Random',
                            'avoid_last': 'Random, avoid previous',
                            'sequence': 'Sequence',
                            'shuffle': 'Shuffle',
                            'switch': 'Switch',
                        }.get(mode, 'Native selection')
                        detail = {
                            'bank': row['bank'],
                            'audition_key': key,
                            'note': mode_label
                            + ' — mute/solo controls the entire layer, including all source choices.',
                        }
                        label = f'{event_name} / Play {action_index} / Group {gi+1} / Layer {li+1}'
                        parent = self.add_many(item, [(label, detail, None, kind)])[0]
                        layer_entries = []
                        layer_descriptors = []
                        for name in dict.fromkeys(names):
                            if name not in source_rows:
                                continue
                            entry, descriptor = source_rows[name]
                            source_detail = {**entry[1], 'audition_key': [*key[:4], name]}
                            layer_entries.append((name, source_detail, None, 'Source'))
                            layer_descriptors.append(descriptor)
                            represented.add(name)
                        children = self.add_many(parent, layer_entries)
                        for child, descriptor in zip(children, layer_descriptors):
                            self.source_descriptors[child] = (catalog, descriptor)
                        self.tree.item(parent, open=True)
        remaining = [entry for entry in entries if entry[1].get('source') not in represented]
        children = self.add_many(item, remaining)
        for child, entry in zip(children, remaining):
            source = entry[1].get('source')
            if source in source_rows:
                self.source_descriptors[child] = (catalog, source_rows[source][1])
        if self.tree.focus() == item:
            self.select()
        self.status.set(
            f"{row['event']}: {len(imported.sources)} referenced sources"
            + ('; some native actions remain undecoded.' if imported.unsupported else '.')
        )

    def play_source(self):
        self.event_pending = None
        selected = self.tree.selection()
        item = selected[0] if selected else self.tree.focus()
        self.audition_serial = getattr(self, "audition_serial", 0) + 1
        serial = self.audition_serial
        row = self.nodes.get(item, {})
        if isinstance(row, dict) and row.get("source"):
            self.audition_identity = (row.get("bank"), row['source'])
        self.audition_preparing = False
        self.audition_pause_on_ready = False
        ready = self.source_descriptors.get(item)
        if ready:
            self.app.start_stock_source_preview(*ready)
            self.status.set(f"Loading source: {ready[1].name} — Space pauses/resumes; Stop cancels.")
            return
        row = self.nodes.get(item, {})
        if not isinstance(row, dict) or not row.get("source"):
            self.status.set("Select a sound source, then press Space to audition it.")
            return
        self.app.stop_preview()
        self.audition_preparing = True
        self.status.set(f"Preparing source: {row['source']}…")
        browser = getattr(self.app, "stock_browser", None)
        language = browser.language.get() if browser else "english"
        if language not in self.data['languages']:
            language = next(iter(self.data['languages']), language)

        def read():
            from reaudition_stock_import import EventReader

            catalog = self.catalog_for(row['bank'], language)
            with catalog.bank.open("rb") as handle, mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
                reader = EventReader(catalog, data, catalog.project.read_bytes())
                alias = reader.source(row['source'])
                return catalog, reader.sources[alias]

        def done(result):
            if self.tree.exists(item):
                self.source_descriptors[item] = result
            if serial != self.audition_serial:
                return
            self.audition_preparing = False
            self.app.start_stock_source_preview(*result, paused=getattr(self, "audition_pause_on_ready", False))
            self.status.set(f"Loading source: {result[1].name} — Space pauses/resumes; Stop cancels.")

        self.submit(('audition-source', serial), read, done)

    def populate_folders(self, item, bank, folders, preload=True):
        rows = [
            (
                name,
                {"folder": name, "origin": "Reconstructed from event names"},
                ("folders", (bank, folders[name])),
                "Folder",
            )
            for name in sorted(key for key in folders if key is not None)
        ]
        events = sorted(folders.get(None, []))
        if len(events) <= 250:
            rows.extend((event, {"event": event, "bank": bank}, None, "Event") for event in events)
        else:
            rows.extend(
                (
                    f"Events {start+1}–{min(start+250,len(events))}",
                    {},
                    ("events", (bank, events[start : start + 250])),
                    "Folder",
                )
                for start in range(0, len(events), 250)
            )
        self.add_many(item, rows)
        if preload:
            self.warm_children(item)

    def select(self, _=None):
        item = self.tree.focus()
        value = self.nodes.get(item, {})
        kind = self.tree.set(item, "kind") if item else ""
        label = self.tree.item(item, "text") if item else ""
        self.selection_caption.set(f"{kind}: {label}" + ("  Space to audition" if kind == "Source" else ""))
        available = isinstance(value, dict) and bool(value.get("event")) and bool(value.get("bank"))
        self.event_button.configure(state="normal" if available else "disabled")
        self.source_button.configure(
            state="normal" if isinstance(value, dict) and (value.get("source") or available) else "disabled"
        )
        self.stop_for_selection(value)
        self.inspector.set_selection(label, kind, value)
        if kind == 'Source':
            self.prepare_source_waveform(item, value)
        if available:
            browser = getattr(self.app, 'stock_browser', None)
            language = browser.language.get() if browser else 'english'
            if language not in self.data['languages']:
                language = next(iter(self.data['languages']), language)
            self.app.prepare_event_waveform(self.catalog_for(value['bank'], language), value['event'])
        if available and "actions" not in value and item not in self.jobs:
            self.load_event_sources(item, value)

    def prepare_source_waveform(self, item, row):
        ready = self.source_descriptors.get(item)
        if ready:
            self.app.prepare_inspector_waveform(*ready)
            return
        if not isinstance(row, dict) or not row.get('source') or not row.get('bank'):
            return
        browser = getattr(self.app, 'stock_browser', None)
        language = browser.language.get() if browser else 'english'
        if language not in self.data['languages']:
            language = next(iter(self.data['languages']), language)

        def read():
            from reaudition_stock_import import EventReader

            catalog = self.catalog_for(row['bank'], language)
            with catalog.bank.open('rb') as handle, mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
                reader = EventReader(catalog, data, catalog.project.read_bytes())
                alias = reader.source(row['source'])
                return catalog, reader.sources[alias]

        def done(result):
            if not self.tree.exists(item):
                return
            self.source_descriptors[item] = result
            if self.tree.focus() == item:
                self.app.prepare_inspector_waveform(*result)

        self.submit(('waveform-source', item), read, done)

    def stop_for_selection(self, value):
        identity = None
        if isinstance(value, dict) and value.get('bank'):
            if value.get('source'):
                identity = ('source', value['bank'], value['source'])
            elif value.get('event'):
                identity = ('event', value['bank'], value['event'])
        previous = getattr(self, 'selected_audition_identity', None)
        self.selected_audition_identity = identity
        if identity is None or identity == previous:
            return
        output = self.app.preview_output
        active = bool(
            self.app.preview_job is not None
            or self.app.native_preview is not None
            or (output is not None and output.active)
            or getattr(self, 'audition_preparing', False)
            or getattr(self, 'event_pending', None)
        )
        if active:
            self.stop_source()
            self.app.stop_preview()
            self.status.set(f"Selected {identity[2]}. Playback stopped; press Space or Play to audition.")

    def open_event(self):
        row = self.nodes.get(self.tree.focus(), {})
        if not isinstance(row, dict) or not row.get("event"):
            self.status.set("Select a bank event first.")
            return
        self.app.open_stock_browser()
        browser = self.app.stock_browser
        browser.project_path.set(self.data['path'])
        browser.bank_path.set(row['bank'])
        if not self.hide_silent.get():
            browser.hide_silent.set(False)  # keep the opened event listable
        browser.query.set(row['event'])
        browser.load()


def show_hierarchy(app):
    view = getattr(app, "hierarchy_view", None)
    if view is None or not view.window.winfo_exists():
        view = app.hierarchy_view = HierarchyView(app)
        if Path(view.path.get()).is_file():
            view.load()
    app.show_tool(view.window)
    return view
