"""Persist panel dividers and tree column widths across ReAudition views."""

import json
import tkinter as tk
from reaudition_projects import write_local_json
from tkinter import ttk


class PanelLayout:
    def __init__(self, app):
        self.app = app
        saved = app.workspace_layout.get("panels", {})
        self.saved = saved if isinstance(saved, dict) else {}
        self.roots = {}
        self.inventory = {}
        self.restored = set()
        self.pending = None
        self.host_sizes = {}
        self.last_saved = json.dumps(self.saved, sort_keys=True)
        self.register("main", app.window)
        app.window.bind_all("<ButtonRelease-1>", self.changed, add="+")
        app.window.after(1000, self.watch)

    def register(self, scope, widget):
        self.inventory[scope] = [
            (path, child) for path, child in self.walk(widget) if isinstance(child, (ttk.Panedwindow, ttk.Treeview))
        ]
        if self.roots.get(scope) is widget:
            return
        self.roots[scope] = widget
        widget.bind("<Map>", lambda event: self.schedule_restore(scope) if event.widget is widget else None, add="+")
        self.schedule_restore(scope)

    def available(self, widget):
        if not widget.winfo_exists():
            return False
        if widget.winfo_width() <= 1 or widget.winfo_height() <= 1:
            return False
        if not self.app.embedded:
            return bool(widget.winfo_ismapped())
        # Tk's root is embedded in a foreign Win32 container. Its map state is
        # not the editor's visibility contract; follow local geometry managers
        # and notebook selection, preserving the last geometry on host hide.
        node = widget
        while node is not self.app.window:
            if not node.winfo_manager():
                return False
            parent = node.master
            if parent is None:
                return False
            if isinstance(parent, ttk.Notebook) and str(node) in parent.tabs() and parent.select() != str(node):
                return False
            node = parent
        return True

    def walk(self, widget, path="root"):
        if widget is getattr(self.app, "tool_content", None):
            return
        stable = getattr(widget, "layout_key", None)
        if stable:
            path = "panel:" + stable
        yield path, widget
        counts = {}
        for child in widget.winfo_children():
            kind = child.winfo_class()
            index = counts.get(kind, 0)
            counts[kind] = index + 1
            yield from self.walk(child, f"{path}/{kind}:{index}")

    def schedule_restore(self, scope):
        # Restore once per divider: host show/hide and view switches re-map the
        # scope, but an already restored layout must not be re-applied.
        if all((scope, path) in self.restored for path, _ in self.inventory.get(scope, ())):
            return
        self.app.window.after(80 if self.app.embedded else 40, lambda: self.restore(scope))

    def restore(self, scope):
        root = self.roots[scope]
        if not self.available(root):
            return
        if self.app.embedded and scope not in self.host_sizes:
            self.host_sizes[scope] = (root.winfo_width(), root.winfo_height())
            self.schedule_restore(scope)
            return
        if self.app.embedded:
            size = (root.winfo_width(), root.winfo_height())
            if self.host_sizes[scope] != size:
                self.host_sizes[scope] = size
                self.schedule_restore(scope)
                return
        settings = self.saved.get(scope, {})
        for path, widget in self.inventory.get(scope, ()):
            key = (scope, path)
            if key in self.restored or not self.available(widget):
                continue
            row = settings.get(path, {})
            if not row and path.startswith("panel:"):
                # Migrate the first layout version, which used widget positions.
                field = "sashes" if isinstance(widget, ttk.Panedwindow) else "columns"
                candidates = [
                    value for key, value in settings.items() if not key.startswith("panel:") and field in value
                ]
                if field == "sashes" and len(candidates) == 1:
                    row = candidates[0]
            if isinstance(widget, ttk.Panedwindow):
                extent = widget.winfo_width() if str(widget.cget("orient")) == "horizontal" else widget.winfo_height()
                values = row.get("sashes")
                if extent <= 1:
                    continue
                if (
                    isinstance(values, list)
                    and len(values) == len(widget.panes()) - 1
                    and all(type(v) in (float, int) and 0 <= v <= 1 for v in values)
                ):
                    for i, value in reversed(list(enumerate(values))):
                        widget.sashpos(i, round(value * extent))
            elif isinstance(widget, ttk.Treeview):
                for column, width in row.get("columns", {}).items():
                    if column in ("#0", *widget.cget("columns")) and type(width) is int and 16 <= width <= 10000:
                        widget.column(column, width=width)
            self.restored.add(key)

    def snapshot(self):
        for scope, root in self.roots.items():
            if not self.available(root):
                continue
            rows = self.saved.setdefault(scope, {})
            for path, widget in self.inventory.get(scope, ()):
                if not self.available(widget):
                    continue
                if (scope, path) not in self.restored:
                    continue
                if isinstance(widget, ttk.Panedwindow):
                    extent = (
                        widget.winfo_width() if str(widget.cget("orient")) == "horizontal" else widget.winfo_height()
                    )
                    if extent > 1:
                        rows[path] = {"sashes": [widget.sashpos(i) / extent for i in range(len(widget.panes()) - 1)]}
                elif isinstance(widget, ttk.Treeview):
                    rows[path] = {
                        "columns": {
                            column: widget.column(column, "width") for column in ("#0", *widget.cget("columns"))
                        }
                    }
        return self.saved

    def changed(self, event=None):
        if self.pending is not None:
            self.app.window.after_cancel(self.pending)
        self.pending = self.app.window.after(350, self.save)

    def watch(self):
        if not self.app.window.winfo_exists():
            return
        if not self.app.embedded_dormant:
            for scope in tuple(self.roots):
                self.restore(scope)
            self.save()
        self.app.window.after(1000, self.watch)

    def save(self):
        if self.pending is not None:
            self.app.window.after_cancel(self.pending)
            self.pending = None
        panels = self.snapshot()
        encoded = json.dumps(panels, sort_keys=True)
        if encoded == self.last_saved:
            return
        # Panel persistence must not depend on unrelated editor/selection state.
        data = self.app.read_workspace_layout()
        data["panels"] = panels
        if write_local_json(self.app.workspace_layout_file, data):
            self.last_saved = encoded
            self.app.workspace_layout["panels"] = panels
        else:
            self.app.status.set("Could not save panel layout to " + str(self.app.workspace_layout_file))
