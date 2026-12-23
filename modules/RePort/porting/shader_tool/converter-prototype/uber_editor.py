"""Edit reflected Season 3 material constants without changing the rest of the buffer."""

import math
from pathlib import Path
import struct
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from material_creator import inspect, shader_uber_layouts, validate_uber_layout


def read_schema(shader):
    layouts = shader_uber_layouts(shader, inspect(shader), detailed=True)
    if not layouts:
        raise ValueError("The shaderset does not expose a recognized static material buffer.")
    fields = sorted({field for _, _, rows in layouts for field in rows}, key=lambda row: (row[1], row[0]))
    editable = []
    for field in fields:
        _, offset, length, _, fmt = field
        overlaps = any(
            other != field and offset < other[1] + other[2] and other[1] < offset + length for other in fields
        )
        editable.append((*field[:-1], None if overlaps else fmt))
    return max(size for size, _, _ in layouts), editable


def decode_field(buffer, field):
    _, offset, length, kind, fmt = field
    if fmt is None or offset + length > len(buffer):
        return "Read-only"
    values = struct.unpack_from("<" + fmt * (length // 4), buffer, offset)
    if kind == 1:
        return ", ".join("true" if value else "false" for value in values)
    return ", ".join(str(value) for value in values)


def encode_field(buffer, field, text):
    _, offset, length, kind, fmt = field
    if fmt is None or offset + length > len(buffer):
        raise ValueError("This field is read-only in the current buffer.")
    parts = text.replace(",", " ").split()
    if len(parts) != length // 4:
        raise ValueError(f"Enter {length // 4} value(s), separated by commas or spaces.")
    if kind == 1:
        try:
            values = [{"true": 1, "false": 0, "1": 1, "0": 0}[part.lower()] for part in parts]
        except KeyError:
            raise ValueError("Use true, false, 1 or 0 for Boolean values.") from None
    elif fmt == "f":
        values = [float(part) for part in parts]
        if not all(map(math.isfinite, values)):
            raise ValueError("Use finite floating-point values.")
    else:
        values = [int(part, 0) for part in parts]
    buffer[offset : offset + length] = struct.pack("<" + fmt * len(values), *values)


class UberEditor:
    def __init__(self, parent, shader, existing, on_export):
        self.shader = shader
        size, self.fields = read_schema(shader)
        if existing:
            self.buffer = bytearray(existing.read_bytes())
            if not self.buffer or len(self.buffer) % 16:
                raise ValueError("The existing Uber buffer must be nonempty and aligned to 16 bytes.")
        else:
            self.buffer = bytearray((size + 15) // 16 * 16)
        self.on_export = on_export
        self.window = tk.Toplevel(parent)
        self.window.title("Uber buffer editor")
        self.window.geometry("760x570")
        self.window.minsize(480, 340)
        panel = ttk.Frame(self.window, padding=12)
        panel.pack(fill="both", expand=True)
        panel.columnconfigure(0, weight=1)
        panel.rowconfigure(1, weight=1)
        origin = existing.name if existing else "New zero-filled buffer"
        ttk.Label(panel, text=f"{origin}   {len(self.buffer)} bytes").grid(row=0, column=0, sticky="w", pady=(0, 6))
        self.tree = ttk.Treeview(panel, columns=("offset", "type", "value"), selectmode="browse")
        self.tree.heading("#0", text="Shader field")
        self.tree.column("#0", width=240)
        for column, title, width in (("offset", "Offset", 75), ("type", "Type", 85), ("value", "Value", 240)):
            self.tree.heading(column, text=title)
            self.tree.column(column, width=width, stretch=column == "value")
        self.tree.grid(row=1, column=0, sticky="nsew")
        scroll = ttk.Scrollbar(panel, orient="vertical", command=self.tree.yview)
        scroll.grid(row=1, column=1, sticky="ns")
        self.tree.configure(yscrollcommand=scroll.set)
        for index, (name, offset, length, kind, fmt) in enumerate(self.fields):
            label = {1: "bool", 2: "int", 3: "float", 19: "uint"}.get(kind, "Raw") if fmt else "Raw"
            if fmt and length > 4:
                label += str(length // 4)
            self.tree.insert(
                "",
                "end",
                iid=str(index),
                text=name,
                values=(f"0x{offset:04X}", label, decode_field(self.buffer, self.fields[index])),
            )
        self.selected = None
        self.value = tk.StringVar()
        controls = ttk.Frame(panel)
        controls.grid(row=2, column=0, sticky="ew", pady=(8, 4))
        ttk.Label(controls, text="Selected field value").pack(side="left")
        self.entry = ttk.Entry(controls, textvariable=self.value, state="disabled")
        self.entry.pack(side="left", fill="x", expand=True, padx=6)
        self.entry.bind("<Return>", lambda _event: self.apply())
        self.apply_button = ttk.Button(controls, text="Apply field", command=self.apply, state="disabled")
        self.apply_button.pack(side="left")
        self.tree.bind("<<TreeviewSelect>>", self.select)
        ttk.Button(panel, text="Export .uber…", command=self.export).grid(row=3, column=0, sticky="e")
        self.window.grab_set()

    def select(self, _event):
        selection = self.tree.selection()
        if selection and self.selected != selection[0]:
            if not self.apply():
                self.tree.selection_set(self.selected)
                return
            self.selected = selection[0]
            value = decode_field(self.buffer, self.fields[int(self.selected)])
            self.value.set(value)
            state = ["disabled"] if value == "Read-only" else ["!disabled"]
            self.entry.state(state)
            self.apply_button.state(state)

    def apply(self):
        if self.selected is None or self.entry.instate(["disabled"]):
            return True
        field = self.fields[int(self.selected)]
        if self.value.get() == decode_field(self.buffer, field):
            return True
        try:
            encode_field(self.buffer, field, self.value.get())
        except (ValueError, OverflowError, struct.error) as error:
            messagebox.showerror("Uber field", str(error), parent=self.window)
            return False
        self.tree.set(self.selected, "value", decode_field(self.buffer, field))
        return True

    def export(self):
        if not self.apply():
            return
        try:
            validate_uber_layout(self.shader, self.buffer, inspect(self.shader))
        except (OSError, ValueError, AssertionError, struct.error) as error:
            messagebox.showerror("Uber export", str(error) or "The shaderset is malformed.", parent=self.window)
            return
        filename = filedialog.asksaveasfilename(
            parent=self.window, defaultextension=".uber", filetypes=[("Uber buffer", "*.uber")]
        )
        if not filename:
            return
        try:
            Path(filename).write_bytes(self.buffer)
        except OSError as error:
            messagebox.showerror("Uber export", str(error), parent=self.window)
            return
        self.on_export(filename)
        self.window.destroy()
