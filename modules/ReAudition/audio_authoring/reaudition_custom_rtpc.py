"""Custom Miles controllers and the actual available VScript exposure paths."""

from pathlib import Path
import tkinter as tk
from tkinter import ttk
from reaudition_tooltips import tip


class CustomRTPC:
    def __init__(self, parent, app):
        self.app = app
        self.rows = {}
        self.value = {}
        self.project = None
        bar = ttk.Frame(parent)
        bar.pack(fill='x', pady=6)
        tip(
            ttk.Button(bar, text='Register Controller…', command=self.register),
            'Register custom RTPC',
            'Define a named Miles project controller with a range and default. Export and load the project to register it in Miles. This does not create a VScript binding.',
        ).pack(side='left')
        tip(
            ttk.Button(bar, text='Bind CodeValue…', command=self.bind),
            'Bind script input',
            'Use the existing gameplay binding editor for the selected authored event. Generated server helpers feed the emitter’s shared CodeValue channel.',
        ).pack(side='left', padx=6)
        tip(
            ttk.Button(bar, text='Refresh', command=self.refresh),
            'Refresh custom RTPCs',
            'Reload authored custom definitions and script bindings.',
        ).pack(side='right')
        note = ttk.Label(
            parent,
            text='Named Miles controllers and script-fed CodeValue parameters are different. Registration in Miles does not automatically register a Squirrel function.',
            wraplength=620,
        )
        note.pack(fill='x', pady=(0, 8))
        area = ttk.Frame(parent)
        area.pack(fill='both', expand=True)
        area.rowconfigure(0, weight=1)
        area.columnconfigure(0, weight=1)
        columns = ('name', 'range', 'server', 'client', 'ui')
        self.tree = ttk.Treeview(area, columns=columns, show='headings', selectmode='browse')
        self.tree.layout_key = 'custom-rtpc-vm-exposure'
        for name, label, width in [
            ('name', 'Controller / parameter', 200),
            ('range', 'Range', 110),
            ('server', 'Server VM', 220),
            ('client', 'Client VM', 220),
            ('ui', 'UI VM', 180),
        ]:
            self.tree.heading(name, text=label, anchor='w')
            self.tree.column(name, width=width, minwidth=75, stretch=True)
        self.tree.grid(row=0, column=0, sticky='nsew')
        ys = ttk.Scrollbar(area, command=self.tree.yview)
        ys.grid(row=0, column=1, sticky='ns')
        xs = ttk.Scrollbar(area, orient='horizontal', command=self.tree.xview)
        xs.grid(row=1, column=0, sticky='ew')
        self.tree.configure(yscrollcommand=ys.set, xscrollcommand=xs.set)
        tip(
            self.tree,
            'Custom controller VM exposure',
            'Select a row to see its registration, scope, script API or native-host calls. Unknown VM exposure is stated explicitly.',
        )
        self.details = tk.Text(
            parent,
            height=10,
            wrap='word',
            relief='flat',
            background='#202020',
            foreground='#eeeeee',
            font=('Consolas', 10),
            padx=10,
            pady=8,
            state='disabled',
        )
        self.details.pack(fill='x', pady=(8, 0))
        tip(
            ttk.Button(parent, text='Copy Binding Details', command=self.copy),
            'Copy binding details',
            'Copy the selected controller’s actual API and scope information.',
        ).pack(anchor='e', pady=5)
        self.tree.bind('<<TreeviewSelect>>', self.select)
        self.refresh()

    def set_selection(self, value, project):
        self.value = value if isinstance(value, dict) else {}
        self.project = project
        self.refresh()

    def register(self):
        self.app.add_controller_definition()
        self.refresh()

    def bind(self):
        self.app.add_game_binding()
        self.refresh()

    def refresh(self):
        previous = self.tree.selection()
        selected = self.tree.item(previous[0], 'values')[0] if previous else None
        self.tree.delete(*self.tree.get_children())
        self.rows = {}
        controls = getattr(self.app, 'project_controls', {})
        for name, d in sorted(controls.get('controllers', {}).items()):
            if not isinstance(d, dict):
                continue
            self.add(
                name,
                f"{d.get('min')} to {d.get('max')}",
                'No direct named binding verified',
                'No direct named binding verified',
                'No direct binding verified',
                f"Named Miles controller: {name}\nAuthored range: {d.get('min')} to {d.get('max')}; default: {d.get('default')}\nRegistration: emitted into audio.mprj on project export; reload that project before auditioning this new controller.\n\nNative host, before event start:\nMilesQueueEventControllerValue(queue, \"{name}\", value)\nNative host, while the event plays:\nMilesQueueUpdateEventControllerValue(queue, eventHandle, \"{name}\", value)\nProject scope:\nMilesQueueControllerValue(queue, \"{name}\", value)\nSubmit the Miles command queue after changing values.\n\nVScript: no automatic Server, Client or UI function is generated for this named controller. The existing entity method feeds CodeValue, not an arbitrary controller name. A named native-to-VM bridge requires a separate implementation.",
            )
        self.add(
            'CodeValue (entity channel)',
            'Project-defined',
            'Entity method used by installed scripts',
            'Client-local entity method documented',
            'No direct binding verified',
            'CodeValue is an existing Miles input, not a separately registered controller for each script parameter.\n\nServer VScript:\nemitter.SetSoundCodeControllerValue( value )\nEmitSoundOnEntity( emitter, "event_name" )\n\nThe value is shared by sounds attached to that emitter. Use separate emitters for independent CodeValue inputs.\n\nServer usage is present in the installed weapon and Mirage Voyage scripts.\nClient usage is documented for client-local entities; the documented client method must not be used on server entities. Client execution has not been verified here.\nUI VM: no direct setter binding is verified.\n\nAmbientGeneric also has a documented SetSoundCodeControllerEntity(entity) method to derive CodeValue from another entity. Its VM availability is not established by that declaration alone.',
        )
        bank = self.app.bank.get().strip()
        for event, hook in sorted(controls.get('game_bindings', {}).items()):
            if not isinstance(hook, dict):
                continue
            source = hook.get('source', 'custom_value')
            parameter = hook.get('parameter', 'gameValue') if source == 'custom_value' else source
            lo, hi = hook.get('input_min', 0), hook.get(
                'input_max', 100 if source == 'custom_value' else 500 if source == 'speed_units_per_second' else 100
            )
            argument = 'float gameValue' if source == 'custom_value' else 'entity signalSource'
            self.add(
                f'{parameter} → {event}',
                f'{lo} to {hi}',
                'Generated server helper',
                'No generated client helper',
                'No generated UI helper',
                f'Script input: {parameter}\nEvent: {event}\nMiles destination: emitter CodeValue\nSource: {source}\nInput range: {lo} to {hi}\n\nExported server helper signatures:\nS3Audio_{bank}_Start_{event}( entity emitter, {argument} )\nS3Audio_{bank}_Update_{event}( entity emitter, {argument} )\n\nExport generates {bank}_game_audio.nut. Load it from a server-side mod script. Start sets CodeValue and emits the event; Update feeds the existing emitter. The helper maps/clamps the input into CodeValue 0 to 100. The event needs a CodeValue curve.\n\nThis parameter is an alias for one shared emitter channel, not an independent named Miles controller. There are no generated Client or UI helpers. Generated helper execution in the game is not verified by displaying it here.',
            )
        if selected:
            for item in self.tree.get_children():
                if self.tree.item(item, 'values')[0] == selected:
                    self.tree.selection_set(item)
                    break
        if not self.tree.selection() and self.tree.get_children():
            self.tree.selection_set(self.tree.get_children()[0])
        self.select()

    def add(self, name, bounds, server, client, ui, details):
        item = self.tree.insert('', 'end', values=(name, bounds, server, client, ui))
        self.rows[item] = details

    def select(self, event=None):
        selection = self.tree.selection()
        text = self.rows.get(selection[0], '') if selection else ''
        self.details.configure(state='normal')
        self.details.delete('1.0', 'end')
        self.details.insert('1.0', text)
        self.details.configure(state='disabled')

    def copy(self):
        selection = self.tree.selection()
        if selection:
            self.app.copy_text(self.rows.get(selection[0], ''))
