"""Search and audition the authored events in an existing Miles bank."""

from pathlib import Path
import tkinter as tk
from tkinter import filedialog, ttk

from reaudition_silent_events import silent_events
from reaudition_stock_catalog import load_stock_catalog
from reaudition_stock_workspace import prepare_stock_import, rename_import, stock_source_choices
from reaudition_tooltips import tip
from reaudition_waveform import WaveformMirror

PAGE_SIZE = 200
PRELOAD_ROWS = 16
PRELOAD_LOOKAHEAD_ROWS = 6


class StockBankBrowser:
    def __init__(self, app):
        self.app = app
        self.window = ttk.Frame(app.tool_content)
        self.project_path = tk.StringVar()
        self.bank_path = tk.StringVar()
        self.language = tk.StringVar(value="english")
        self.query = tk.StringVar()
        self.preview_on_click = tk.BooleanVar(value=app.workspace_layout.get("stock_preview_on_click") is not False)
        self.normalize_preview = tk.BooleanVar(
            value=app.workspace_layout.get("stock_normalize_preview") is not False
        )
        self.hide_silent = app.hide_silent_events
        self.selection = tk.StringVar()
        self.result = tk.StringVar(value="Open a Miles project and bank to browse their events.")
        self.page_text = tk.StringVar()
        self.playback = tk.StringVar(value="Preview idle")
        self.catalog = None
        self.job = None
        self.import_job = None
        self.import_report = None
        self.source_job = None
        self.source_event = None
        self.sources = {}
        self.source_choice = tk.StringVar()
        self.filter_job = None
        self.page = 0
        self.search_index = ()
        self.silent = frozenset()
        self.matches = ()
        self.pressed_row = ""
        self.last_previewed_row = ""
        self.hover_row = ""
        self.hover_job = None
        self.preload_tick = None
        self.preload_view_start = None
        self.preload_direction = 1

        ttk.Label(self.window, text="Bank Browser", style="Page.TLabel").pack(anchor=tk.W, pady=(0, 9))
        files = ttk.Frame(self.window)
        files.pack(fill=tk.X, pady=(0, 9))
        files.columnconfigure(1, weight=1)
        self.file_field(files, 0, "Miles project", self.project_path, "*.mprj")
        self.file_field(files, 1, "Miles bank", self.bank_path, "*.mbnk")
        ttk.Label(files, text="Language", style="Meta.TLabel").grid(row=2, column=0, sticky=tk.W)
        options = ttk.Frame(files)
        options.grid(row=2, column=1, columnspan=2, sticky=tk.EW, pady=(3, 0))
        self.language_box = ttk.Combobox(options, textvariable=self.language, width=15)
        tip(self.language_box, "Language", "Choose which localized stream to load for voice and localized audio.").pack(
            side=tk.LEFT, padx=(0, 5)
        )
        ttk.Button(options, text="Use Miles Audio Folder", command=self.use_ship).pack(side=tk.LEFT, padx=(0, 5))
        self.load_button = ttk.Button(options, text="Open Project & Bank", command=self.load, style="Export.TButton")
        self.load_button.pack(side=tk.LEFT)
        from reaudition_hierarchy import show_hierarchy

        ttk.Button(options, text="Hierarchy", command=lambda: show_hierarchy(app)).pack(side=tk.LEFT, padx=5)

        row = ttk.Frame(self.window)
        row.pack(fill=tk.X, pady=(0, 6))
        ttk.Label(row, text="Find event", style="Meta.TLabel").pack(side=tk.LEFT, padx=(0, 6))
        click_preview = ttk.Checkbutton(
            row, text="Preview on click", variable=self.preview_on_click, command=self.schedule_visible_preload
        )
        tip(click_preview, "Preview on click", "Audition an event with a single click on its row.").pack(
            side=tk.RIGHT, padx=(8, 0)
        )
        hide_silent = ttk.Checkbutton(row, text="Hide silent events", variable=self.hide_silent)
        tip(hide_silent, "Hide silent events", "Leave out events that cannot reach any sound source.").pack(
            side=tk.RIGHT, padx=(8, 0)
        )
        self.search = ttk.Entry(row, textvariable=self.query)
        self.search.pack(side=tk.LEFT, fill=tk.X, expand=True)
        self.query.trace_add("write", self.schedule_search)
        self.search.bind("<Return>", lambda _: self.focus_results())
        self.search.bind("<Down>", lambda _: self.focus_results())

        table = self.event_list = ttk.Frame(self.window)
        table.pack(fill=tk.BOTH, expand=True)
        self.events = ttk.Treeview(table, columns=("event",), show="headings", selectmode="browse", height=5)
        self.events.heading("event", text="Authored event", anchor=tk.W)
        self.events.column("event", anchor=tk.W, width=500, minwidth=180)
        scroll = ttk.Scrollbar(table, command=self.events.yview)

        def scroll_changed(first, last):
            scroll.set(first, last)
            self.schedule_visible_preload()

        self.events.configure(yscrollcommand=scroll_changed)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        self.events.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.events.bind("<<TreeviewSelect>>", lambda _: self.update_selection())
        self.events.bind("<Return>", lambda _: self.play())
        self.events.bind("<ButtonPress-1>", self.remember_click)
        self.events.bind("<ButtonRelease-1>", self.preview_click)
        self.events.bind("<Double-ButtonPress-1>", self.preview_double_click)
        self.events.bind("<Motion>", self.schedule_prefetch)
        self.events.bind("<Leave>", self.cancel_prefetch)
        self.events.bind("<Configure>", self.schedule_visible_preload)
        self.events.bind("<Map>", self.schedule_visible_preload)

        actions = ttk.Frame(self.window)
        actions.pack(fill=tk.X, pady=(7, 4))
        self.play_button = ttk.Button(actions, text="Play Event", command=self.play)
        self.play_button.pack(side=tk.LEFT, padx=(0, 5))
        ttk.Button(actions, text="Stop", command=app.stop_active_preview, width=0).pack(side=tk.LEFT, padx=(0, 5))
        self.copy_button = ttk.Button(actions, text="Copy Event Name", command=self.copy_name)
        self.copy_button.pack(side=tk.LEFT)
        self.import_button = ttk.Button(actions, text="Import into Event Editor", command=self.import_event)
        self.import_button.pack(side=tk.LEFT, padx=(5, 0))
        self.sources_button = ttk.Button(actions, text="Audition Sources…", command=self.show_sources)
        tip(
            self.sources_button,
            "Audition Sources",
            "Listen to individual source files without the stock event's mix or controllers.",
        ).pack(side=tk.LEFT, padx=(5, 0))
        self.next_button = ttk.Button(actions, text="Next", command=lambda: self.change_page(1), width=0)
        self.next_button.pack(side=tk.RIGHT)
        self.previous_button = ttk.Button(actions, text="Previous", command=lambda: self.change_page(-1), width=0)
        self.previous_button.pack(side=tk.RIGHT, padx=4)
        ttk.Label(actions, textvariable=self.page_text, style="Meta.TLabel").pack(side=tk.RIGHT, padx=(0, 6))
        ttk.Label(self.window, textvariable=self.selection, style="Meta.TLabel").pack(fill=tk.X)
        ttk.Label(self.window, textvariable=self.result, style="Meta.TLabel").pack(fill=tk.X)
        audition = ttk.Frame(self.window)
        audition.pack(fill=tk.X, pady=(4, 0))
        normalize = ttk.Checkbutton(
            audition, text="Normalize preview", variable=self.normalize_preview, command=self.change_normalization
        )
        tip(normalize, "Normalize preview", "Level-match quiet stock events and dry sources.").pack(
            side=tk.LEFT, padx=(0, 8)
        )
        self.report_button = ttk.Button(
            audition, text="Copy Import Report Path", command=self.copy_report_path, state=tk.DISABLED
        )
        self.report_button.pack(side=tk.RIGHT)
        ttk.Label(audition, textvariable=self.playback, style="Meta.TLabel").pack(side=tk.LEFT)
        self.source_panel = ttk.Frame(self.window)
        ttk.Label(self.source_panel, text="Dry source", style="Meta.TLabel").pack(side=tk.LEFT, padx=(0, 5))
        self.source_box = ttk.Combobox(self.source_panel, textvariable=self.source_choice, state="readonly")
        self.source_box.pack(side=tk.LEFT, fill=tk.X, expand=True)
        self.source_play_button = ttk.Button(
            self.source_panel, text="Play Source", command=self.play_source, state=tk.DISABLED
        )
        self.source_play_button.pack(side=tk.LEFT, padx=5)
        ttk.Button(self.source_panel, text="Hide Sources", command=self.source_panel.pack_forget).pack(side=tk.LEFT)
        self.waveform = app.preview_waveform
        self.waveform_view = WaveformMirror(self.window, self.waveform, app)
        self.waveform_view.window.pack(fill=tk.X, pady=(7, 0))
        self.window.bind("<Unmap>", lambda _: app.stock_preloader.cancel_render())
        self.render_page()

    def file_field(self, parent, row, label, variable, pattern):
        ttk.Label(parent, text=label, style="Meta.TLabel").grid(row=row, column=0, sticky=tk.W, padx=(0, 8))
        entry = ttk.Entry(parent, textvariable=variable)
        entry.grid(row=row, column=1, sticky=tk.EW, padx=(0, 6), pady=2)
        entry.bind("<Return>", lambda _: self.load())

        def choose():
            path = filedialog.askopenfilename(
                parent=self.app.window,
                title=f"Open {label.lower()}",
                initialdir=self.app.ship.get(),
                filetypes=[(label, pattern)],
            )
            if path:
                variable.set(path)

        ttk.Button(parent, text="Browse", command=choose, width=0).grid(row=row, column=2, sticky=tk.EW)

    def use_ship(self):
        ship = Path(self.app.ship.get())
        projects = sorted(ship.glob("*.mprj"))
        banks = sorted(ship.glob("*.mbnk"))
        project = next(
            (path for path in projects if path.name.casefold() == "audio.mprj"),
            projects[0] if len(projects) == 1 else None,
        )
        bank = next(
            (path for path in banks if path.stem.casefold() == "general"), banks[0] if len(banks) == 1 else None
        )
        self.project_path.set(str(project) if project else "")
        self.bank_path.set(str(bank) if bank else "")
        if project and bank:
            self.load()
        else:
            self.result.set("Choose the Miles project and bank files.")

    def load(self):
        try:
            if not self.project_path.get().strip() or not self.bank_path.get().strip():
                raise ValueError("Choose both the Miles project and the bank.")
            project = Path(self.project_path.get().strip()).expanduser()
            bank = Path(self.bank_path.get().strip()).expanduser()
            language = self.language.get().strip().casefold()
            if not language:
                raise ValueError("Enter a language for the localized stream.")
        except (OSError, ValueError) as error:
            self.result.set(str(error))
            return
        if self.job is not None:
            self.job.cancel()
        if self.app.preview_stock_key is not None or self.app.preview_stock_source:
            self.app.stop_preview()
        self.waveform.clear()
        self.catalog = None
        self.search_index = self.matches = ()
        self.silent = frozenset()
        self.page = 0
        self.render_page()
        self.result.set(f"Reading {bank.name}…")
        self.load_button.state(["disabled"])
        self.job = self.app.preview_executor.submit(self.index, project, bank, language)
        self.window.after(35, self.poll, self.job)

    @staticmethod
    def index(project, bank, language):
        catalog = load_stock_catalog(project, bank, language)
        names = sorted(catalog.events, key=str.casefold)
        return catalog, tuple((name, name.casefold()) for name in names), silent_events(catalog.bank)

    def poll(self, job):
        if self.job is not job:
            return
        if not job.done():
            self.window.after(35, self.poll, job)
            return
        self.job = None
        self.load_button.state(["!disabled"])
        try:
            self.catalog, self.search_index, self.silent = job.result()
        except (OSError, ValueError) as error:
            self.result.set(str(error))
            return
        self.language_box.configure(values=self.catalog.available_languages)
        self.language.set(self.catalog.language)
        if not self.app.embedded_dormant:
            self.app.prime_stock_preview(self.catalog)
        self.filter()
        self.search.focus_set()

    def schedule_search(self, *_):
        if self.filter_job is not None:
            self.window.after_cancel(self.filter_job)
        self.filter_job = self.window.after(100, self.filter)

    def filter(self):
        if self.filter_job is not None:
            self.window.after_cancel(self.filter_job)
        self.filter_job = None
        words = self.query.get().casefold().split()
        hidden = self.silent if self.hide_silent.get() else frozenset()
        self.matches = tuple(
            name for name, key in self.search_index if name not in hidden and all(word in key for word in words)
        )
        self.page = 0
        self.preload_view_start = None
        self.preload_direction = 1
        self.render_page()
        if self.catalog:
            self.result.set(
                f"{self.catalog.bank.name}   {len(self.matches):,} of {len(self.search_index):,} events"
                + (f"   {len(hidden):,} silent hidden" if hidden else "")
            )
            if len(self.matches) == 1 and self.preview_on_click.get() and self.normalize_preview.get():
                self.app.prefetch_stock_source(self.catalog, self.matches[0])

    def render_page(self):
        self.cancel_prefetch()
        self.pressed_row = self.last_previewed_row = ""
        self.events.delete(*self.events.get_children())
        start = self.page * PAGE_SIZE
        end = min(len(self.matches), start + PAGE_SIZE)
        for index in range(start, end):
            self.events.insert("", tk.END, iid=str(index), values=(self.matches[index],))
        self.events.yview_moveto(0)
        self.page_text.set(f"{start+1:,} to {end:,}" if end > start else "")
        self.previous_button.state(["!disabled" if self.page else "disabled"])
        self.next_button.state(["!disabled" if end < len(self.matches) else "disabled"])
        self.update_selection()
        self.schedule_visible_preload()

    def change_normalization(self):
        self.app.change_stock_normalization(self.normalize_preview.get())
        self.schedule_visible_preload()

    def schedule_visible_preload(self, _event=None):
        if self.preload_tick is None and not self.app.embedded_dormant:
            self.preload_tick = self.window.after(60, self.preload_visible)

    def preload_visible(self):
        self.preload_tick = None
        # Tool pages stay mapped under the active one; only preload while on top.
        if self.app.embedded_dormant or not (
            self.catalog
            and self.window.winfo_ismapped()
            and self.app.active_tool is self.window
            and self.preview_on_click.get()
        ):
            self.app.stock_preloader.cancel_render()
            return
        visible = [int(row) for row in self.events.get_children() if self.events.bbox(row)]
        if not visible:
            self.app.stock_preloader.cancel_render()
            return
        names = self.preload_candidates(visible)
        if names and self.app.preload_visible_stock_events(self.catalog, names):
            self.schedule_visible_preload()

    def preload_candidates(self, visible):
        first, last = visible[0], visible[-1]
        previous = self.preload_view_start
        if previous is not None and first != previous:
            self.preload_direction = 1 if first > previous else -1
        self.preload_view_start = first
        if self.preload_direction > 0:
            ahead = range(last + 1, min(last + 1 + PRELOAD_LOOKAHEAD_ROWS, len(self.matches)))
        else:
            ahead = range(first - 1, max(first - 1 - PRELOAD_LOOKAHEAD_ROWS, -1), -1)
        priority = visible.copy()
        if self.hover_row:
            hovered = int(self.hover_row)
            if hovered in priority:
                priority.remove(hovered)
                priority.insert(0, hovered)
        return [self.matches[index] for index in (*priority[:PRELOAD_ROWS], *ahead)]

    def change_page(self, amount):
        target = self.page + amount
        if 0 <= target * PAGE_SIZE < len(self.matches):
            self.page = target
            self.render_page()

    def focus_results(self):
        rows = self.events.get_children()
        if rows:
            row = self.events.selection()[0] if self.events.selection() else rows[0]
            self.events.focus_set()
            self.events.focus(row)
            self.events.selection_set(row)
        return "break"

    def selected_name(self):
        selected = self.events.selection()
        return self.matches[int(selected[0])] if self.catalog and selected else None

    def update_selection(self):
        name = self.selected_name()
        self.selection.set(self.catalog.qualified_name(name) if name else "")
        for button in (self.play_button, self.copy_button):
            button.state(["!disabled" if name else "disabled"])
        self.import_button.state(["!disabled" if name and self.import_job is None else "disabled"])
        self.sources_button.state(["!disabled" if name else "disabled"])
        if name != self.source_event or self.catalog is None:
            self.source_panel.pack_forget()
            self.source_event = None
            self.sources.clear()
            if self.source_job is not None:
                self.source_job.cancel()
                self.source_job = None

    def show_sources(self):
        name = self.selected_name()
        if not name:
            return
        self.source_panel.pack(fill=tk.X, pady=(0, 6), before=self.event_list)
        if self.source_event == name and (self.sources or self.source_job is not None):
            return
        self.source_event = name
        self.source_choice.set("")
        self.source_box.configure(values=())
        self.source_play_button.state(["disabled"])
        self.playback.set("Reading event source references…")
        self.source_job = self.app.preview_executor.submit(stock_source_choices, self.catalog, name)
        self.window.after(40, self.poll_sources, self.source_job)

    def poll_sources(self, job):
        if self.source_job is not job:
            return
        if not job.done():
            self.window.after(40, self.poll_sources, job)
            return
        self.source_job = None
        try:
            self.sources = job.result()
        except (OSError, ValueError, KeyError) as error:
            self.playback.set(str(error))
            return
        choices = tuple(self.sources)
        self.source_box.configure(values=choices)
        self.source_choice.set(choices[0] if choices else "")
        self.source_play_button.state(["!disabled" if choices else "disabled"])
        self.playback.set("Choose a source to audition." if choices else "No supported source references were found.")

    def play_source(self):
        descriptor = self.sources.get(self.source_choice.get())
        if descriptor:
            self.app.start_stock_source_preview(self.catalog, descriptor)

    def copy_report_path(self):
        if self.import_report:
            self.app.copy_text(str(self.import_report))

    def import_event(self):
        name = self.selected_name()
        if not name or self.import_job is not None:
            return
        app = self.app
        base = app.manifest_path.parent if app.manifest_path else Path.home() / "Documents"
        self.result.set(f"Importing {name} and its referenced sources…")
        self.import_button.state(["disabled"])
        self.import_job = app.preview_executor.submit(
            prepare_stock_import, self.catalog, name, base / "ReVerberate Imports"
        )
        self.window.after(40, self.poll_import, self.import_job, app.sources)

    def poll_import(self, job, target_sources):
        if not job.done():
            self.window.after(40, self.poll_import, job, target_sources)
            return
        self.import_job = None
        self.update_selection()
        app = self.app
        try:
            imported = job.result()
            self.import_report = imported.report
            self.report_button.state(["!disabled"])
            if app.sources is not target_sources:
                raise ValueError(f"The project changed during import. Files are in {imported.report.parent}.")
            app.commit()
            root, events, sources = rename_import(imported, app.events, app.sources)
        except (OSError, ValueError, KeyError) as error:
            self.result.set(str(error))
            app.status.set(str(error))
            return
        app.stop_preview()
        app.events.update(events)
        app.sources.update(sources)
        app.show_authoring()
        app.refresh()
        app.select_explorer_item("event", root)
        message = f"Imported {len(events)} event(s) and {len(sources)} source(s)."
        if imported.warning_count:
            message += f" {imported.warning_count} item(s) to review. See {imported.report.name} in Bank Browser."
        app.status.set(message)
        self.result.set(message)

    def copy_name(self):
        if name := self.selected_name():
            self.app.copy_text(name)

    def row_at_click(self, event):
        return self.events.identify_row(event.y) if self.events.identify_region(event.x, event.y) == "cell" else ""

    def cancel_prefetch(self, _event=None):
        self.hover_row = ""
        if self.hover_job is not None:
            self.window.after_cancel(self.hover_job)
            self.hover_job = None

    def schedule_prefetch(self, event):
        row = self.row_at_click(event)
        if row == self.hover_row:
            return
        self.cancel_prefetch()
        if row and self.catalog and self.preview_on_click.get():
            self.hover_row = row
            self.schedule_visible_preload()
            self.hover_job = self.window.after(80, self.prefetch_hovered_source)

    def prefetch_hovered_source(self):
        self.hover_job = None
        if self.hover_row and self.catalog and self.preview_on_click.get() and self.normalize_preview.get():
            self.app.prefetch_stock_source(self.catalog, self.matches[int(self.hover_row)])

    def remember_click(self, event):
        self.pressed_row = self.row_at_click(event)

    def preview_click(self, event):
        row, self.pressed_row = self.pressed_row, ""
        if self.preview_on_click.get() and row and row == self.row_at_click(event):
            self.last_previewed_row = row
            self.events.selection_set(row)
            self.play(audition=True)

    def preview_double_click(self, event):
        row = self.row_at_click(event)
        if self.preview_on_click.get():
            # The first click already played this row. A fast click on a
            # different row should still audition that row on release.
            self.pressed_row = row if row != self.last_previewed_row else ""
        elif row:
            self.pressed_row = ""
            self.events.selection_set(row)
            self.play()
        return "break"

    def play(self, *, audition=False):
        model = self.app.preview_waveform
        if model.loop_enabled.get() or model.reverse_enabled.get() or model.selection:
            self.app.toggle_preview(from_hierarchy=True)
            return "break"

        if name := self.selected_name():
            self.app.start_stock_preview(self.catalog, name, audition=audition)
        return "break"
