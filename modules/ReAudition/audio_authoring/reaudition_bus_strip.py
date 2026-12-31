"""Compact native-bus peak meter and read-only FX parameter window."""

import math
import time
import tkinter as tk
from tkinter import ttk
from miles_v40_dsp_profiles import PROFILES


class BusStageMeter(tk.Canvas):
    def __init__(self, parent):
        super().__init__(parent, width=64, height=94, background="#1c1c1c", highlightthickness=0, takefocus=False)
        self.level = None
        self.hold = None
        self.hold_until = 0
        self.last = time.monotonic()
        self.mode = "Idle"
        self.items_ready = False
        self.signature = None
        self.bind("<Configure>", self.rebuild)

    def update_peak(self, value, mode):
        now = time.monotonic()
        elapsed = min(0.2, now - self.last)
        self.last = now
        target = (
            20 * math.log10(value) if isinstance(value, (int, float)) and math.isfinite(value) and value > 0 else None
        )
        if mode != "Live":
            if self.mode == mode and self.level is None:
                return
            self.level = self.hold = None
            self.mode = mode
            self.paint()
            return
        self.mode = "Live" if value is not None else "No tap"
        if target is not None:
            self.level = max(target, (self.level if self.level is not None else target) - 28 * elapsed)
            if self.hold is None or target >= self.hold:
                self.hold = target
                self.hold_until = now + 1.0
        else:
            self.level = max(-65, (self.level if self.level is not None else -65) - 28 * elapsed)
        if self.hold is not None and now > self.hold_until:
            self.hold = max(-65, self.hold - 16 * elapsed)
        self.paint()

    def rebuild(self, event=None):
        self.delete('all')
        self.items_ready = True
        self.signature = None
        self.width = max(50, self.winfo_width())
        self.height = max(70, self.winfo_height())
        self.top, self.bottom = 8, self.height - 22
        self.create_rectangle(7, self.top, 21, self.bottom, fill='#111111', outline='#424242')
        self.fill_items = [
            self.create_rectangle(8, self.bottom, 20, self.bottom, fill=color, outline='')
            for color in ('#45916b', '#d8ad55', '#d45c50')
        ]
        self.hold_item = self.create_line(6, self.bottom, 22, self.bottom, fill='#edcf88', state='hidden')
        for db in (0, -12, -24, -48):
            y = self.y(db)
            self.create_line(23, y, 26, y, fill='#777777')
            self.create_text(29, y, text=str(db), anchor='w', fill='#a7a7a7', font=('Segoe UI', 8))
        self.caption = self.create_text(self.width / 2, self.height - 10, text='', fill='#949494', font=('Segoe UI', 9))
        self.paint()

    def y(self, db):
        return self.bottom - min(1, max(0, (db + 60) / 60)) * (self.bottom - self.top)

    def paint(self):
        if not self.items_ready:
            return
        signature = (
            self.mode,
            round(self.level, 1) if self.level is not None else None,
            round(self.hold, 1) if self.hold is not None else None,
        )
        if signature == self.signature:
            return
        self.signature = signature
        live = self.level is not None and self.mode == 'Live'
        for item, (low, high) in zip(self.fill_items, ((-60, -12), (-12, -1), (-1, 0))):
            end = min(high, self.level) if live else low
            self.coords(item, 8, self.y(end), 20, self.y(low))
            self.itemconfigure(item, state='normal' if end > low else 'hidden')
        if live and self.hold is not None and self.hold > -60:
            self.coords(self.hold_item, 6, self.y(self.hold), 22, self.y(self.hold))
            self.itemconfigure(self.hold_item, state='normal')
        else:
            self.itemconfigure(self.hold_item, state='hidden')
        text = (
            (f'{self.level:.1f}' if self.level is not None and self.level > -60 else '−inf')
            if self.mode == 'Live'
            else self.mode
        )
        self.itemconfigure(self.caption, text=text, fill='#e3c37d' if self.mode == 'Live' else '#949494')


def show_effect(parent, bus, index, effect):
    name = effect.get('processor') or 'Unnamed processor'
    window = tk.Toplevel(parent)
    window.title(f"Bus {bus}, effect {index}: {name}")
    window.geometry('600x380')
    window.minsize(420, 220)
    panel = ttk.Frame(window, padding=14)
    panel.pack(fill='both', expand=True)
    ttk.Label(panel, text=f"Bus {bus}: {name}", style='Section.TLabel').pack(anchor='w', pady=(0, 8))
    labels = {field[2]: field[1] for native, title, fields in PROFILES.values() if native == name for field in fields}
    area = ttk.Frame(panel)
    area.pack(fill='both', expand=True)
    tree = ttk.Treeview(area, columns=('parameter', 'value', 'control'), show='headings')
    for key, title, width in (('parameter', 'Parameter', 240), ('value', 'Value', 130), ('control', 'Control', 180)):
        tree.heading(key, text=title, anchor='w')
        tree.column(key, width=width, minwidth=60)
    ys = ttk.Scrollbar(area, command=tree.yview)
    ys.pack(side='right', fill='y')
    xs = ttk.Scrollbar(area, orient='horizontal', command=tree.xview)
    xs.pack(side='bottom', fill='x')
    tree.configure(yscrollcommand=ys.set, xscrollcommand=xs.set)
    tree.pack(fill='both', expand=True)
    for prop in effect.get('properties', []):
        ref = prop.get('reference', 0xFFFFFFFF)
        literal = prop.get('literal')
        value = f"{literal:g}" if isinstance(literal, (float, int)) else str(literal)
        tree.insert(
            '',
            'end',
            values=(
                labels.get(prop['id'], f"Native property {prop['id']}"),
                value if ref == 0xFFFFFFFF else 'Controlled',
                'Static' if ref == 0xFFFFFFFF else f"Native reference 0x{ref:08X}",
            ),
        )
    ttk.Button(panel, text='Close', command=window.destroy).pack(anchor='e', pady=(9, 0))
