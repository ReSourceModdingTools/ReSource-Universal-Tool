"""Live native Miles controller audition controls."""

import math
from pathlib import Path
import tkinter as tk
from tkinter import ttk
from reaudition_stock_context import stock_volume_defaults
from reaudition_tooltips import tip


class ControllerControls:
    def __init__(self, parent, app):
        self.app = app
        self.project = None
        self.pending = {}
        self.flush_job = None
        self.refresh_job = None
        from reaudition_custom_rtpc import CustomRTPC

        self.tabs = ttk.Notebook(parent, style='Properties.TNotebook')
        self.tabs.pack(fill='both', expand=True)
        live = ttk.Frame(self.tabs)
        custom = ttk.Frame(self.tabs)
        self.tabs.add(live, text='Live Controls')
        self.tabs.add(custom, text='Custom RTPC')
        self.custom = CustomRTPC(custom, app)
        self.tabs.reaudition_tab_tips = {
            'Live Controls': 'Adjust the native event or project controller values during audition.',
            'Custom RTPC': 'Inspect custom controller registration and exact Server, Client and UI VScript exposure paths.',
        }
        self.tabs.bind(
            '<<NotebookTabChanged>>', lambda _: self.custom.refresh() if self.tabs.select() == str(custom) else None
        )
        parent = live
        bar = ttk.Frame(parent)
        bar.pack(fill='x', pady=6)
        self.scope = tk.StringVar(value='Event')
        ttk.Label(bar, text='Scope').pack(side='left')
        scope = ttk.Combobox(bar, textvariable=self.scope, values=('Event', 'Project'), state='readonly', width=9)
        tip(
            scope,
            'Controller scope',
            'Event changes apply to the currently auditioned event. Project changes update the loaded native project. Both also apply to subsequent event auditions in this session.',
        )
        scope.pack(side='left', padx=6)
        scope.bind('<<ComboboxSelected>>', lambda _: self.render())
        self.all = tk.BooleanVar(value=False)
        tip(
            ttk.Checkbutton(bar, text='All project controllers', variable=self.all, command=self.render),
            'All project controllers',
            'Show all named native controllers instead of only those referenced by the selection. A controller affects audio only where the native event or routing uses it.',
        ).pack(side='left', padx=8)
        self.search = tk.StringVar()
        tip(
            ttk.Entry(bar, textvariable=self.search, width=18),
            'Find controller',
            'Filter the displayed controllers by name.',
        ).pack(side='right')
        self.search.trace_add('write', self.schedule_render)
        self.status = tk.StringVar(value='Select an event to adjust its native controllers.')
        ttk.Label(parent, textvariable=self.status, wraplength=550).pack(fill='x', pady=(0, 8))
        area = ttk.Frame(parent)
        area.pack(fill='both', expand=True)
        area.columnconfigure(0, weight=1)
        area.rowconfigure(0, weight=1)
        self.canvas = tk.Canvas(area, highlightthickness=0, background='#202020', yscrollincrement=28)
        self.canvas.grid(row=0, column=0, sticky='nsew')
        scroll = ttk.Scrollbar(area, command=self.canvas.yview)
        scroll.grid(row=0, column=1, sticky='ns')
        self.canvas.configure(yscrollcommand=scroll.set)
        self.body = ttk.Frame(self.canvas, padding=8)
        self.body.columnconfigure(1, weight=1)
        self.surface = self.canvas.create_window(0, 0, anchor='nw', window=self.body)
        self.canvas.bind('<Configure>', lambda e: self.canvas.itemconfigure(self.surface, width=e.width))
        self.body.bind('<Configure>', lambda e: self.canvas.configure(scrollregion=self.canvas.bbox('all')))
        self.canvas.bind('<MouseWheel>', self.wheel)
        self.related = set()
        self.definitions = []

    def wheel(self, event):
        self.canvas.yview_scroll((-3 if event.delta > 0 else 3) * max(1, abs(event.delta) // 120), 'units')
        return 'break'

    def schedule_render(self, *_):
        if self.refresh_job:
            self.canvas.after_cancel(self.refresh_job)
        self.refresh_job = self.canvas.after(150, self.render)

    def set_selection(self, value):
        hierarchy = getattr(self.app, 'hierarchy_view', None)
        data = getattr(hierarchy, 'data', {}) or {}
        self.project = data.get('path')
        self.definitions = data.get('controllers', [])
        self.related = set()
        known = {d.get('name') for d in self.definitions if d.get('name')}

        def visit(item):
            if isinstance(item, dict):
                for key, child in item.items():
                    if key == 'controller' and isinstance(child, str):
                        self.related.add(child)
                    visit(child)
            elif isinstance(item, (list, tuple)):
                for child in item:
                    visit(child)
            elif isinstance(item, str) and item in known:
                self.related.add(item)

        visit(value)
        self.custom.set_selection(value, self.project)
        self.render()

    def render(self):
        self.refresh_job = None
        for child in self.body.winfo_children():
            child.destroy()
        values = getattr(self.app, 'audition_rtpc_values', {})
        scope = 'global' if self.scope.get() == 'Project' else 'event'
        host_defaults = stock_volume_defaults(self.project) if self.project else {}
        rows = []
        query = self.search.get().casefold()
        for d in self.definitions:
            name = d.get('name')
            bounds = [d.get(k) for k in ('minimum', 'maximum', 'default')]
            if not name or not all(type(v) in (float, int) and math.isfinite(v) for v in bounds):
                continue
            if (
                bounds[1] < bounds[0]
                or (not self.all.get() and name not in self.related)
                or query not in name.casefold()
            ):
                continue
            rows.append(d)
        for i, d in enumerate(rows):
            name = d['name']
            lo, hi, default = (d[k] for k in ('minimum', 'maximum', 'default'))
            default = host_defaults.get(name, default)
            inherited = values.get((str(self.project), 'global', name), default) if scope == 'event' else default
            value = values.get((str(self.project), scope, name), inherited)
            text = tk.StringVar(value=f'{value:g}')
            slider = tk.DoubleVar(value=value)
            label = ttk.Label(self.body, text=f'{name}\n{lo:g} to {hi:g}', width=25)
            tip(label, name, f'{name}: native range {lo:g} to {hi:g}. Audition reset value: {default:g}.')
            label.grid(row=i, column=0, sticky='w', padx=(0, 10), pady=7)
            scale = ttk.Scale(self.body, from_=lo, to=hi, variable=slider)
            tip(
                scale,
                name,
                lambda name=name, text=text, lo=lo, hi=hi: f'{name}: {text.get()} (range {lo:g} to {hi:g}). Drag to update the native controller live; source-only dry playback bypasses it.',
            )
            scale.grid(row=i, column=1, sticky='ew', padx=4)
            entry = ttk.Entry(self.body, textvariable=text, width=11)
            entry.grid(row=i, column=2, padx=6)

            def change(v, name=name, text=text):
                text.set(f'{float(v):.5g}')
                self.queue(name, float(v))

            scale.configure(command=change)

            def entered(event=None, name=name, text=text, slider=slider, lo=lo, hi=hi):
                try:
                    v = float(text.get())
                except ValueError:
                    return
                if not math.isfinite(v):
                    return
                v = max(lo, min(hi, v))
                slider.set(v)
                text.set(f'{v:g}')
                self.queue(name, v)

            tip(
                entry,
                name,
                f'Enter an exact value for {name}. Enter or leaving the field applies it live, clamped to {lo:g} to {hi:g}.',
            )
            entry.bind('<Return>', entered)
            entry.bind('<FocusOut>', entered)

            def reset(name=name, default=default, slider=slider, text=text):
                slider.set(default)
                text.set(f'{default:g}')
                self.queue(name, default)

            button = ttk.Button(self.body, text='Reset', command=reset, takefocus=False)
            tip(
                button,
                'Reset controller',
                f'Restore {name} to the audition default, {default:g}, and apply it to the selected scope.',
            )
            button.grid(row=i, column=3, padx=4)
            for widget in (label, scale, entry, button):
                widget.bind('<MouseWheel>', self.wheel)
        if not rows:
            ttk.Label(
                self.body,
                text='No named controllers referenced here. Enable All project controllers to browse native ranges.',
            ).grid(sticky='w')
        self.status.set(
            'Event updates affect the current voice; Project updates affect the native project. Values also apply on the next event audition. User-volume controllers start at 100%; other controllers retain project defaults. Dry source playback bypasses RTPCs.'
        )

    def queue(self, name, value):
        scope = 'global' if self.scope.get() == 'Project' else 'event'
        self.pending[(str(self.project), scope, name)] = value
        if self.flush_job is None:
            self.flush_job = self.canvas.after(40, self.flush)

    def flush(self):
        self.flush_job = None
        pending, self.pending = self.pending, {}
        for (project, scope, name), value in pending.items():
            self.app.set_audition_controller(project, scope, name, value)
