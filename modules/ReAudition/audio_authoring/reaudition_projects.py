"""Local project history and the ReAudition project overview."""

from datetime import datetime, timezone
import json
import os
from pathlib import Path
from tempfile import NamedTemporaryFile
import tkinter as tk
from tkinter import ttk
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

from reaudition_tooltips import tip

RECENT_LIMIT = 12


def write_local_json(path, data):
    pending = None
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        with NamedTemporaryFile(
            mode="w", encoding="utf-8", dir=path.parent, prefix=".settings-", delete=False
        ) as handle:
            pending = Path(handle.name)
            json.dump(data, handle, indent=2)
        rut_scratch.replace(pending, path, patience=2)
        return True
    except OSError:
        if pending:
            try:
                pending.unlink(missing_ok=True)
            except OSError:
                pass
        return False


class RecentProjects:
    def __init__(self, path=None):
        root = Path(os.environ.get("LOCALAPP" + "DATA") or Path.home())
        self.path = path or root / "ReVerberate" / "recent-projects.json"
        self.entries = self.read() or []

    def read(self):
        try:
            data = json.loads(self.path.read_text(encoding="utf-8"))
            return (
                data[:RECENT_LIMIT]
                if isinstance(data, list)
                and all(
                    isinstance(row, dict) and isinstance(row.get("path"), str) and isinstance(row.get("accessed"), str)
                    for row in data
                )
                else None
            )
        except (OSError, ValueError):
            return None

    def without(self, path):
        key = os.path.normcase(str(path.resolve()))
        entries = self.read()
        if entries is None:
            entries = self.entries
        unique = {os.path.normcase(row["path"]): row for row in entries}
        unique.pop(key, None)
        return sorted(unique.values(), key=lambda row: row["accessed"], reverse=True)

    def record(self, path):
        self.entries = [
            dict(path=str(path.resolve()), accessed=datetime.now(timezone.utc).isoformat()),
            *self.without(path),
        ][:RECENT_LIMIT]
        self.write()

    def remove(self, path):
        self.entries = self.without(path)[:RECENT_LIMIT]
        self.write()

    def write(self):
        write_local_json(self.path, self.entries)


class ProjectOverview:
    def __init__(self, app):
        self.app = app
        self.window = ttk.Frame(app.tool_content)

        page = ttk.Frame(self.window, padding=(17, 15))
        page.pack(fill=tk.BOTH, expand=True)
        heading = ttk.Frame(page)
        heading.pack(fill=tk.X, pady=(0, 10))
        ttk.Label(heading, text="Project Overview", style="Heading.TLabel").pack(side=tk.LEFT)
        ttk.Button(heading, text="Open Project…", style="Export.TButton", command=self.open_project).pack(side=tk.RIGHT)

        current = ttk.Frame(page, style="Card.TFrame", padding=(11, 8))
        current.pack(fill=tk.X, pady=(0, 15))
        self.current_name = tk.StringVar(self.window)
        self.current_path = tk.StringVar(self.window)
        self.current_counts = tk.StringVar(self.window)
        ttk.Label(current, textvariable=self.current_name, style="Card.TLabel", font=("Segoe UI Semibold", 12)).pack(
            anchor=tk.W
        )
        path_label = ttk.Label(current, textvariable=self.current_path, style="Card.TLabel", wraplength=565)
        path_label.pack(anchor=tk.W, pady=(3, 3))
        tip(path_label, "Project path", self.current_path.get)
        ttk.Label(current, textvariable=self.current_counts, style="Card.TLabel").pack(anchor=tk.W)

        recent_heading = ttk.Frame(page)
        recent_heading.pack(fill=tk.X, pady=(0, 6))
        ttk.Label(recent_heading, text="Recent Projects", style="Section.TLabel").pack(side=tk.LEFT)
        self.remove_button = ttk.Button(recent_heading, text="Remove from List", command=self.remove_selected)
        self.remove_button.pack(side=tk.RIGHT)
        tip(self.remove_button, "Remove from List", "Remove this shortcut from recent projects.")
        self.open_button = ttk.Button(recent_heading, text="Open Selected", command=self.open_selected)
        self.open_button.pack(side=tk.RIGHT, padx=(0, 7))
        table = ttk.Frame(page)
        table.pack(fill=tk.BOTH, expand=True)
        self.recent = ttk.Treeview(
            table, show="headings", selectmode="browse", columns=("project", "location", "accessed")
        )
        for column, heading, width in (
            ("project", "Project", 145),
            ("location", "Folder", 348),
            ("accessed", "Last used", 126),
        ):
            self.recent.heading(column, text=heading, anchor=tk.W)
            self.recent.column(column, width=width, minwidth=76, stretch=column == "location")
        scroll = ttk.Scrollbar(table, command=self.recent.yview)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        self.recent.configure(yscrollcommand=scroll.set)
        self.recent.pack(fill=tk.BOTH, expand=True)
        self.recent.bind("<<TreeviewSelect>>", lambda _: self.update_buttons())
        self.recent.bind(
            "<Double-1>", lambda event: self.open_selected() if self.recent.identify_row(event.y) else None
        )
        self.recent.bind("<Return>", lambda _: self.open_selected())
        tip(self.recent, "Recent Projects", "Double-click an entry to open that project.")
        self.status = tk.StringVar(self.window)
        ttk.Label(page, textvariable=self.status, style="Meta.TLabel").pack(anchor=tk.W, pady=(6, 0))
        self.refresh()

    def refresh(self):
        path = self.app.manifest_path
        self.current_name.set(f"Current project: {path.stem if path else 'Unsaved project'}")
        self.current_path.set(str(path) if path else "")
        self.current_counts.set(
            f"{len(self.app.sources)} sources / {len(self.app.events)} events / "
            f"{len(self.app.dsp['buses'])} DSP buses"
        )
        self.paths = {}
        self.recent.delete(*self.recent.get_children())
        for index, row in enumerate(self.app.recent_projects.entries):
            path = Path(row["path"])
            try:
                used = datetime.fromisoformat(row["accessed"]).astimezone().strftime("%d %b %Y, %H:%M")
            except ValueError:
                used = ""
            key = str(index)
            self.paths[key] = path
            self.recent.insert("", tk.END, iid=key, values=(path.stem, str(path.parent), used))
        self.status.set("" if self.paths else "Opened and saved projects will appear here.")
        self.update_buttons()

    def selected_path(self):
        selection = self.recent.selection()
        return self.paths.get(selection[0]) if selection else None

    def update_buttons(self):
        path = self.selected_path()
        self.open_button.configure(state=tk.NORMAL if path and path.is_file() else tk.DISABLED)
        self.remove_button.configure(state=tk.NORMAL if path else tk.DISABLED)
        if path:
            self.status.set(str(path) if path.is_file() else f"File moved or missing: {path}")

    def open_project(self):
        if self.app.open(parent=self.window):
            self.close()

    def open_selected(self):
        path = self.selected_path()
        if path and self.app.open_project_path(path, parent=self.window):
            self.close()

    def remove_selected(self):
        if path := self.selected_path():
            self.app.recent_projects.remove(path)
            self.refresh()

    def close(self):
        self.app.show_authoring()


def show_project_overview(app):
    overview = app.project_overview
    if overview and overview.window.winfo_exists():
        overview.refresh()
    else:
        overview = app.project_overview = ProjectOverview(app)
    app.show_tool(overview.window)
