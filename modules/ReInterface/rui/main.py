"""Original Season 3 RUI inspection and widget preview tool."""

import argparse
from dataclasses import replace
import json
from pathlib import Path
from queue import Empty, SimpleQueue
from threading import Thread
import tkinter as tk
from tkinter import filedialog, messagebox, simpledialog, ttk

from rui_inspect import inspect_rsx_export, validate_job_stream
from rui_pack import recompile_project
from rui_unpack import decompile_project
from rui_batch import native_batch, recompile_batch
from rui_project import (
    Argument,
    Layer,
    argument_value_from_text,
    argument_values,
    format_text,
    layer_bounds,
    load_project,
    new_project,
    save_project,
    validate_project,
)

BG = '#101319'
PANEL = '#191e28'
FG = '#e9eef6'
MUTED = '#99a8bb'
LINE = '#2b3443'
ACCENT = '#3675d3'
ANCHORS = ('top_left', 'top', 'top_right', 'left', 'center', 'right', 'bottom_left', 'bottom', 'bottom_right')


class EditorDialog(simpledialog.Dialog):
    """Collect and validate values before closing the dialog."""

    def __init__(self, parent, title, fields, convert):
        self.fields = fields
        self.convert = convert
        super().__init__(parent, title)

    def body(self, master):
        self.entries = {}
        master.columnconfigure(1, weight=1)
        for row, (key, value, choices) in enumerate(self.fields):
            ttk.Label(master, text=key).grid(row=row, column=0, sticky='w', padx=8, pady=3)
            variable = tk.StringVar(master, str(value))
            widget = (
                ttk.Combobox(master, values=choices, textvariable=variable, state='readonly')
                if choices
                else ttk.Entry(master, textvariable=variable, width=40)
            )
            widget.grid(row=row, column=1, sticky='ew', padx=8, pady=3)
            self.entries[key] = variable
        return master.grid_slaves(row=0, column=1)[0]

    def validate(self):
        try:
            self.result = self.convert({name: value.get() for name, value in self.entries.items()})
            return True
        except (ValueError, TypeError) as error:
            messagebox.showerror(self.title(), str(error), parent=self)
            return False


class App:
    def __init__(self, root):
        self.root = root
        self.project = new_project()
        self.path = None
        self.dirty = False
        self.overrides = {}
        self.status = tk.StringVar(value='Ready')
        root.geometry('1080x720')
        root.minsize(800, 520)
        root.configure(bg=BG)
        style = ttk.Style(root)
        style.theme_use('clam')
        style.configure(
            '.',
            background=BG,
            foreground=FG,
            fieldbackground=PANEL,
            bordercolor=LINE,
            lightcolor=LINE,
            darkcolor=LINE,
            font=('Segoe UI', 10),
        )
        style.configure('TButton', background=PANEL, padding=(10, 6), borderwidth=0)
        style.map('TButton', background=[('pressed', '#283549'), ('active', '#242d3b')])
        style.configure('Accent.TButton', background=ACCENT, foreground='#ffffff')
        style.map('Accent.TButton', background=[('pressed', '#26579e'), ('active', '#4285e8')])
        style.configure('TNotebook', borderwidth=0, tabmargins=(0, 0, 0, 8))
        style.configure('TNotebook.Tab', padding=(15, 8), background=BG, foreground=MUTED, borderwidth=0)
        style.map(
            'TNotebook.Tab',
            background=[('selected', '#23344e'), ('active', PANEL)],
            foreground=[('selected', '#dceaff'), ('active', FG)],
        )
        style.configure('Treeview', background=PANEL, fieldbackground=PANEL, foreground=FG, borderwidth=0, rowheight=27)
        style.configure(
            'Treeview.Heading', background='#212936', foreground=MUTED, borderwidth=0, padding=(6, 5), relief='flat'
        )
        style.map('Treeview.Heading', background=[('active', '#253040')])
        style.map('Treeview', background=[('selected', '#28466d')], foreground=[('selected', '#fff')])
        for orient in ('Vertical', 'Horizontal'):
            name = f'{orient}.TScrollbar'
            style.configure(
                name,
                background='#435066',
                troughcolor=PANEL,
                borderwidth=0,
                relief='flat',
                arrowsize=10,
                arrowcolor=MUTED,
            )
            style.map(name, background=[('active', '#596a84')])
        style.configure('Section.TLabel', font=('Segoe UI', 11, 'bold'))
        style.configure('Muted.TLabel', foreground=MUTED)
        header = ttk.Frame(root, padding=(20, 13, 20, 9))
        header.pack(fill='x')
        ttk.Label(header, text='Season 3 RUI Tool', font=('Segoe UI', 16, 'bold')).pack(side='left')
        self.project_label = ttk.Label(header, style='Muted.TLabel')
        self.project_label.pack(side='right')
        self.tabs = ttk.Notebook(root)
        self.tabs.pack(fill='both', expand=True, padx=20, pady=(0, 4))
        self.build_editor()
        self.build_inspector()
        ttk.Label(root, textvariable=self.status, style='Muted.TLabel', padding=(20, 8)).pack(fill='x')
        root.protocol('WM_DELETE_WINDOW', self.close)
        self.refresh()

    def build_editor(self):
        page = ttk.Frame(self.tabs, padding=(0, 4))
        self.tabs.add(page, text='Widget Editor')
        bar = ttk.Frame(page)
        bar.pack(fill='x', pady=(0, 8))
        for label, command in (
            ('New', self.new),
            ('Open Project…', self.open),
            ('Save', self.save),
            ('Save As…', lambda: self.save(as_new=True)),
            ('Canvas Settings…', self.canvas_settings),
        ):
            ttk.Button(bar, text=label, command=command, style='Accent.TButton' if label == 'Save' else 'TButton').pack(
                side='left', padx=(0, 6)
            )

        workspace = ttk.Frame(page)
        workspace.pack(fill='both', expand=True, pady=(6, 0))
        workspace.columnconfigure(0, minsize=370)
        workspace.columnconfigure(1, weight=1)
        workspace.rowconfigure(0, weight=1)
        left = ttk.Frame(workspace, padding=(0, 0, 14, 0))
        right = ttk.Frame(workspace)
        left.grid(row=0, column=0, sticky='nsew')
        right.grid(row=0, column=1, sticky='nsew')
        self.layer_tree = self.make_list(
            left,
            'Layers',
            ('Type', 'Anchor'),
            (
                ('Add…', lambda: self.edit_layer(False)),
                ('Edit…', lambda: self.edit_layer(True)),
                ('Remove', self.remove_layer),
                ('↑', lambda: self.move_layer(-1)),
                ('↓', lambda: self.move_layer(1)),
            ),
        )
        self.layer_tree.bind('<Double-1>', lambda _: self.edit_layer(True))
        self.arg_tree = self.make_list(
            left,
            'Arguments',
            ('Type', 'Preview value'),
            (
                ('Add…', lambda: self.edit_arg(False)),
                ('Edit…', lambda: self.edit_arg(True)),
                ('Remove', self.remove_arg),
                ('Preview…', self.preview_arg),
                ('Reset', self.reset_args),
            ),
        )
        self.arg_tree.bind('<Double-1>', lambda _: self.edit_arg(True))
        preview_header = ttk.Frame(right)
        preview_header.pack(fill='x', pady=(0, 7))
        ttk.Label(preview_header, text='Preview', style='Section.TLabel').pack(side='left')
        self.preview_size = ttk.Label(preview_header, style='Muted.TLabel')
        self.preview_size.pack(side='right')
        self.canvas = tk.Canvas(right, bg='#0b0e14', highlightthickness=1, highlightbackground=LINE)
        self.canvas.pack(fill='both', expand=True)
        self.canvas.bind('<Configure>', lambda _: self.draw_preview())

    @staticmethod
    def make_list(parent, title, columns, buttons):
        group = ttk.Frame(parent)
        group.pack(fill='both', expand=True, pady=(0, 12))
        ttk.Label(group, text=title, style='Section.TLabel').pack(anchor='w', pady=(0, 7))
        body = ttk.Frame(group)
        body.pack(fill='both', expand=True)
        tree = ttk.Treeview(body, columns=columns, height=6, selectmode='browse')
        scroll = ttk.Scrollbar(body, orient='vertical', command=tree.yview)
        tree.configure(yscrollcommand=scroll.set)
        tree.heading('#0', text='Name', anchor='w')
        tree.column('#0', width=130, minwidth=80)
        for name in columns:
            tree.heading(name, text=name, anchor='w')
            tree.column(name, width=90, minwidth=55)
        tree.pack(side='left', fill='both', expand=True)
        scroll.pack(side='right', fill='y')
        actions = ttk.Frame(group)
        actions.pack(fill='x', pady=(5, 0))
        for name, command in buttons:
            ttk.Button(actions, text=name, command=command).pack(side='left', padx=(0, 3))
        return tree

    def build_inspector(self):
        page = ttk.Frame(self.tabs, padding=(0, 4))
        self.tabs.add(page, text='Season 3 Inspector')
        bar = ttk.Frame(page)
        bar.pack(fill='x', pady=(0, 8))
        ttk.Button(bar, text='Open RUI Layout Text…', command=lambda: self.inspect_file(False)).pack(
            side='left', padx=(0, 8)
        )
        ttk.Button(bar, text='Check v39 Job Bytes…', command=lambda: self.inspect_file(True)).pack(side='left')
        self.job_buttons = [
            ttk.Button(bar, text='Decompile RPAK…', command=self.decompile_rpak),
            ttk.Button(bar, text='Recompile Project…', command=self.recompile_rpak),
        ]
        self.job_buttons[0].pack(side='left', padx=8)
        self.job_buttons[1].pack(side='left')
        batch = ttk.Frame(page)
        batch.pack(fill='x', pady=(0, 8))
        for title, action in (
            ('Decompile All…', 'decompile'),
            ('Recompile All…', 'recompile'),
            ('Validate RPAK…', 'validate'),
        ):
            button = ttk.Button(batch, text=title, command=lambda action=action: self.batch_rui(action))
            button.pack(side='left', padx=(0, 8))
            self.job_buttons.append(button)
        self.report = tk.Text(page, wrap='none', bg=PANEL, fg=FG, padx=10, pady=8, state='disabled')
        xscroll = ttk.Scrollbar(page, orient='horizontal', command=self.report.xview)
        yscroll = ttk.Scrollbar(page, orient='vertical', command=self.report.yview)
        self.report.configure(xscrollcommand=xscroll.set, yscrollcommand=yscroll.set)
        xscroll.pack(side='bottom', fill='x')
        yscroll.pack(side='right', fill='y')
        self.report.pack(fill='both', expand=True)
        self.show_report('Open a RUI layout text export, inspect render-job bytes, or decompile a native RPAK.')

    def show_report(self, report):
        self.report.configure(state='normal')
        self.report.delete('1.0', 'end')
        self.report.insert('1.0', report)
        self.report.configure(state='disabled')

    def inspect_file(self, jobs):
        path = filedialog.askopenfilename(
            parent=self.root,
            filetypes=(
                [('Job bytes', '*.bin'), ('All files', '*')]
                if jobs
                else [('RUI layout text', '*.txt'), ('All files', '*')]
            ),
        )
        if not path:
            return
        try:
            if jobs:
                count = simpledialog.askstring(
                    'Expected job count',
                    'Enter the count from the v39 layout header, or leave blank.',
                    parent=self.root,
                )
                if count is None:
                    return
                report = inspect_jobs(Path(path), int(count) if count.strip() else None)
            else:
                report = inspect_rsx_export(Path(path))
            self.show_report(json.dumps(report, indent=2, ensure_ascii=False, allow_nan=False))
            self.status.set(f'Inspected {Path(path).name}')
        except (OSError, ValueError) as error:
            messagebox.showerror('Could not inspect file', str(error), parent=self.root)

    def decompile_rpak(self):
        source = filedialog.askopenfilename(parent=self.root, filetypes=[('RPAK', '*.rpak')])
        if not source:
            return
        try:
            with Path(source).open('rb') as stream:
                header = stream.read(8)
            decoder = None
            if len(header) == 8 and header[7] & 1:
                messagebox.showinfo(
                    'Compressed RPAK',
                    'Select an RTech decoder executable that accepts input and output paths.',
                    parent=self.root,
                )
                decoder = filedialog.askopenfilename(parent=self.root, filetypes=[('Decoder', '*.exe')])
                if not decoder:
                    return
            asset = simpledialog.askstring(
                'Native RUI asset', 'Enter the asset name or GUID. Leave blank for the first widget.', parent=self.root
            )
            if asset is None:
                return
        except OSError as error:
            messagebox.showerror('Could not decompile RPAK', str(error), parent=self.root)
            return
        destination = filedialog.asksaveasfilename(parent=self.root, title='Name a new extraction folder')
        if not destination:
            return

        def done(result):
            self.show_report(json.dumps(result, indent=2))
            self.status.set(f'Extracted {result["guid"]}')

        asset = asset.strip() or None
        self.run_job(
            'Extracting RUI…',
            'Could not decompile RPAK',
            lambda: decompile_project(source, destination, decoder=decoder, asset=asset),
            done,
        )

    def batch_rui(self, action):
        if action == 'recompile':
            source = filedialog.askdirectory(parent=self.root, title='Select a folder of RUI projects')
        else:
            source = filedialog.askopenfilename(parent=self.root, filetypes=[('RPAK', '*.rpak')])
        if not source:
            return
        decoder = None
        if action != 'recompile':
            try:
                with Path(source).open('rb') as stream:
                    flags = int.from_bytes(stream.read(8)[6:8], 'little')
            except OSError as error:
                messagebox.showerror('Could not read RPAK', str(error), parent=self.root)
                return
            if flags & 0x100:
                decoder = filedialog.askopenfilename(
                    parent=self.root, title='Select an RTech decoder', filetypes=[('Decoder', '*.exe')]
                )
                if not decoder:
                    return
        output = None
        if action != 'validate':
            output = filedialog.asksaveasfilename(parent=self.root, title='Name a new output folder')
            if not output:
                return
        def done(result):
            self.show_report(json.dumps(result, indent=2))
            self.status.set(f'{result["passed"]} passed, {result["failed"]} failed using {result["workers"]} workers')

        self.run_job(
            'Processing RUI batch…',
            'RUI batch failed',
            lambda: (
                recompile_batch(source, output)
                if action == 'recompile'
                else native_batch(source, output=output, decoder=decoder)
            ),
            done,
        )

    def run_job(self, label, failure, work, done):
        """Run file work off the UI thread and report back on it; one job at a time."""
        for button in self.job_buttons:
            button.state(['disabled'])
        self.status.set(label)
        results = SimpleQueue()

        def run():
            try:
                results.put((work(), None))
            except Exception as error:
                results.put((None, str(error)))

        def finish():
            try:
                result, error = results.get_nowait()
            except Empty:
                self.root.after(75, finish)
                return
            for button in self.job_buttons:
                button.state(['!disabled'])
            if error is not None:
                self.status.set(failure)
                messagebox.showerror(failure, error, parent=self.root)
            else:
                done(result)

        # Not a daemon: closing the window must not truncate output being written.
        Thread(target=run, name='rui-job').start()
        self.root.after(75, finish)

    def recompile_rpak(self):
        project = filedialog.askopenfilename(
            parent=self.root, title='Open native control.json', filetypes=[('Native project', '*.json')]
        )
        if not project:
            return
        destination = filedialog.asksaveasfilename(
            parent=self.root, defaultextension='.rpak', filetypes=[('RPAK', '*.rpak')]
        )
        if not destination:
            return

        def done(result):
            self.show_report(json.dumps(result, indent=2))
            self.status.set(f'Wrote {Path(destination).name} for offline validation')

        self.run_job(
            'Recompiling project…',
            'Could not recompile project',
            lambda: recompile_project(project, destination),
            done,
        )

    def approve_discard(self):
        if not self.dirty:
            return True
        decision = messagebox.askyesnocancel('Unsaved project', 'Save changes before continuing?', parent=self.root)
        return decision is False or (decision is True and self.save())

    def close(self):
        if self.approve_discard():
            self.root.destroy()

    def new(self):
        if self.approve_discard():
            self.set_project(new_project())

    def open(self):
        path = filedialog.askopenfilename(parent=self.root, filetypes=[('RUI preview project', '*.json')])
        if path and self.approve_discard():
            try:
                self.set_project(load_project(Path(path)), Path(path))
            except (OSError, ValueError) as error:
                messagebox.showerror('Could not open project', str(error), parent=self.root)

    def set_project(self, project, path=None):
        self.project, self.path, self.dirty = project, path, False
        self.overrides.clear()
        self.refresh()

    def save(self, as_new=False):
        path = self.path
        if path is None or as_new:
            name = filedialog.asksaveasfilename(
                parent=self.root, defaultextension='.json', filetypes=[('RUI preview project', '*.json')]
            )
            if not name:
                return False
            path = Path(name)
        try:
            save_project(self.project, path)
        except (OSError, ValueError) as error:
            messagebox.showerror('Could not save project', str(error), parent=self.root)
            return False
        self.path, self.dirty = path, False
        self.status.set(f'Saved {path.name}')
        self.refresh()
        return True

    def apply(self, project, layer=None, arg=None):
        validate_project(project)
        self.project, self.dirty = project, True
        self.refresh(layer, arg)

    def canvas_settings(self):
        p = self.project

        def convert(fields):
            updated = replace(
                p,
                name=fields['Name'].strip(),
                width=int(fields['Width']),
                height=int(fields['Height']),
                background=fields['Background'],
            )
            validate_project(updated)
            return updated

        dlg = EditorDialog(
            self.root,
            'Canvas Settings',
            [('Name', p.name, ()), ('Width', p.width, ()), ('Height', p.height, ()), ('Background', p.background, ())],
            convert,
        )
        if dlg.result is not None:
            self.apply(dlg.result)

    @staticmethod
    def selected(tree):
        selected = tree.selection()
        return int(selected[0]) if selected else None

    def edit_layer(self, editing):
        index = self.selected(self.layer_tree) if editing else len(self.project.layers)
        if index is None:
            return
        layer = self.project.layers[index] if editing else Layer(name=f'Layer {index + 1}')
        fields = [
            ('Name', layer.name, ()),
            ('Type', layer.kind, ('rectangle', 'ellipse', 'text')),
            ('Anchor', layer.anchor, ANCHORS),
            ('X', layer.x, ()),
            ('Y', layer.y, ()),
            ('Width', layer.width, ()),
            ('Height', layer.height, ()),
            ('Color', layer.color, ()),
            ('Text', layer.text, ()),
            ('Font size', layer.font_size, ()),
            ('Align', layer.align, ('left', 'center', 'right')),
            ('Visible', 'Yes' if layer.visible else 'No', ('Yes', 'No')),
        ]

        def convert(f):
            result = Layer(
                name=f['Name'].strip(),
                kind=f['Type'],
                anchor=f['Anchor'],
                x=float(f['X']),
                y=float(f['Y']),
                width=float(f['Width']),
                height=float(f['Height']),
                color=f['Color'],
                text=f['Text'],
                font_size=int(f['Font size']),
                align=f['Align'],
                visible=f['Visible'] == 'Yes',
            )
            layers = list(self.project.layers)
            layers[index : index + int(editing)] = [result]
            project = replace(self.project, layers=tuple(layers))
            validate_project(project)
            return project

        dlg = EditorDialog(self.root, 'Layer properties', fields, convert)
        if dlg.result is not None:
            self.apply(dlg.result, layer=index)

    def remove_layer(self):
        index = self.selected(self.layer_tree)
        if index is not None:
            layers = self.project.layers
            self.apply(replace(self.project, layers=layers[:index] + layers[index + 1 :]))

    def move_layer(self, direction):
        index = self.selected(self.layer_tree)
        if index is None or not 0 <= index + direction < len(self.project.layers):
            return
        layers = list(self.project.layers)
        target = index + direction
        layers[index], layers[target] = layers[target], layers[index]
        self.apply(replace(self.project, layers=tuple(layers)), layer=target)

    def edit_arg(self, editing):
        index = self.selected(self.arg_tree) if editing else len(self.project.arguments)
        if index is None:
            return
        old = self.project.arguments[index] if editing else Argument(name=f'arg{index + 1}')
        fields = [
            ('Name', old.name, ()),
            ('Type', old.kind, ('string', 'int', 'float', 'bool', 'color')),
            ('Default', old.default, ()),
        ]

        def convert(f):
            result = Argument(f['Name'].strip(), f['Type'], argument_value_from_text(f['Type'], f['Default']))
            args = list(self.project.arguments)
            args[index : index + int(editing)] = [result]
            project = replace(self.project, arguments=tuple(args))
            validate_project(project)
            return project

        dlg = EditorDialog(self.root, 'Argument properties', fields, convert)
        if dlg.result is not None:
            self.overrides.pop(old.name, None)
            self.apply(dlg.result, arg=index)

    def remove_arg(self):
        index = self.selected(self.arg_tree)
        if index is not None:
            args = self.project.arguments
            project = replace(self.project, arguments=args[:index] + args[index + 1 :])
            try:
                validate_project(project)
            except ValueError as error:
                messagebox.showerror('Could not remove argument', str(error), parent=self.root)
                return
            self.overrides.pop(args[index].name, None)
            self.apply(project)

    def preview_arg(self):
        index = self.selected(self.arg_tree)
        if index is None:
            return
        arg = self.project.arguments[index]
        dlg = EditorDialog(
            self.root,
            f'Preview {arg.name}',
            [('Value', self.overrides.get(arg.name, arg.default), ())],
            lambda f: argument_value_from_text(arg.kind, f['Value']),
        )
        if dlg.result is not None:
            self.overrides[arg.name] = dlg.result
            self.refresh(arg=index)

    def reset_args(self):
        self.overrides.clear()
        self.refresh()

    def refresh(self, layer=None, arg=None):
        self.root.title(f'Season 3 RUI Tool — {self.project.name}{" *" if self.dirty else ""}')
        self.project_label.configure(text=self.project.name + ('   Unsaved' if self.dirty else ''))
        self.preview_size.configure(text=f'{self.project.width} × {self.project.height}')
        for tree, rows, selected in (
            (self.layer_tree, [(l.name, (l.kind, l.anchor)) for l in self.project.layers], layer),
            (
                self.arg_tree,
                [(a.name, (a.kind, self.overrides.get(a.name, a.default))) for a in self.project.arguments],
                arg,
            ),
        ):
            if selected is None:
                selected = self.selected(tree)
            tree.delete(*tree.get_children())
            for i, (name, values) in enumerate(rows):
                tree.insert('', 'end', iid=str(i), text=name, values=values)
            if selected is not None and selected < len(rows):
                tree.selection_set(str(selected))
                tree.see(str(selected))
        self.draw_preview()

    def draw_preview(self):
        canvas = self.canvas
        canvas.delete('all')
        p = self.project
        width, height = canvas.winfo_width(), canvas.winfo_height()
        scale = min((width - 24) / p.width, (height - 24) / p.height)
        if scale <= 0:
            return
        ox, oy = (width - p.width * scale) / 2, (height - p.height * scale) / 2
        canvas.create_rectangle(ox, oy, width - ox, height - oy, fill=p.background, outline=LINE)
        if not p.layers:
            canvas.create_text(
                width / 2, height / 2, text='Add a layer to begin', fill=MUTED, font=('Segoe UI', 10), tags='empty'
            )
        values = argument_values(p)
        values.update(self.overrides)
        for layer in p.layers:
            if not layer.visible:
                continue
            x1, y1, x2, y2 = layer_bounds(layer, p.width, p.height)
            x1, y1, x2, y2 = ox + x1 * scale, oy + y1 * scale, ox + x2 * scale, oy + y2 * scale
            if layer.kind == 'text':
                x, anchor = {'left': (x1, 'nw'), 'center': ((x1 + x2) / 2, 'n'), 'right': (x2, 'ne')}[layer.align]
                canvas.create_text(
                    x,
                    y1,
                    anchor=anchor,
                    text=format_text(layer.text, values),
                    fill=layer.color,
                    font=('TkDefaultFont', -max(1, round(layer.font_size * scale))),
                    width=max(1, round(x2 - x1)),
                    justify=layer.align,
                )
            else:
                draw = canvas.create_rectangle if layer.kind == 'rectangle' else canvas.create_oval
                draw(x1, y1, x2, y2, outline='', fill=layer.color)


def inspect_jobs(path, count):
    return validate_job_stream(path.read_bytes(), expected_count=count)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command')
    convert = commands.add_parser(
        'convert-retail', help='Convert retail v30 layouts and callbacks to S3 v39 without widget-specific rules'
    )
    convert.add_argument('path', metavar='FILE.rpak', type=Path, help='Retail TF|2 RUI RPAK')
    convert.add_argument(
        '--target',
        metavar='FILE.rpak',
        type=Path,
        action='append',
        default=[],
        help='Installed S3 package to search for existing image resources',
    )
    convert.add_argument('--callback', metavar='FILE.dll', type=Path, help='Matching retail callback DLL; detected beside the source RPAK')
    convert.add_argument(
        '--mode',
        choices=('universal', 'counterpart'),
        default='universal',
        help='Universal layout/ABI conversion, or optional target-native counterpart substitution',
    )
    convert.add_argument('--asset', action='append', default=[], help='Widget name; repeat for a batch')
    convert.add_argument(
        '--all', dest='all_widgets', action='store_true', help='Attempt every widget and report unsupported callbacks'
    )
    convert.add_argument(
        '--image',
        action='append',
        default=[],
        help='Additional exact runtime image resource; repeat for caller-supplied icons',
    )
    convert.add_argument(
        '--on-mesh',
        action='append',
        default=[],
        metavar='WIDGET',
        help='A widget that a model shows, such as the screen of a weapon; repeat for more',
    )
    convert.add_argument(
        '--resource', metavar='FILE.rpak', type=Path, action='append', default=[], help='Additional retail image-atlas package'
    )
    convert.add_argument(
        '--target-resource', metavar='FILE.rpak', type=Path, action='append', default=[], help='Additional installed S3 atlas package'
    )
    convert.add_argument('--name', default='resource_retail_rui', help='Output package prefix')
    convert.add_argument('-o', '--output', metavar='FOLDER', type=Path, required=True, help='New unpacked mod output folder')
    rsx = commands.add_parser('inspect', help='Inspect an RSX RUI layout export (.txt or .cpp)')
    rsx.add_argument('path', metavar='FILE.txt|FILE.cpp', type=Path)
    jobs = commands.add_parser('jobs', help='Check raw Season 3 v39 render-job records')
    jobs.add_argument('path', metavar='FILE', type=Path)
    jobs.add_argument('--count', type=int)
    unpack = commands.add_parser('decompile', help='Extract a classic Season 3 v39 RUI layout')
    unpack.add_argument('path', metavar='FILE.rpak', type=Path)
    unpack.add_argument('-o', '--output', metavar='FOLDER', required=True, type=Path)
    # The worker names the decoder of the running RUT; only a direct command line needs these options.
    unpack.add_argument('--decoder', metavar='FILE.exe', type=Path, help=argparse.SUPPRESS)
    unpack.add_argument(
        '--reference-text', metavar='FILE', dest='rsx_text', type=Path, help='Optional independent RUI layout text argument comparison'
    )
    unpack.add_argument('--rsx-text', metavar='FILE', dest='rsx_text', type=Path, help=argparse.SUPPRESS)
    unpack.add_argument('--asset', help='Native RUI name or GUID (omit for the first widget in the package)')
    widgets = commands.add_parser('list', help='List classic v39 widget names and GUIDs in an RPAK')
    widgets.add_argument('path', metavar='FILE.rpak', type=Path)
    widgets.add_argument('--decoder', metavar='FILE.exe', type=Path, help=argparse.SUPPRESS)
    script = commands.add_parser('export-script', help='Export S3 VScript for the native project placement')
    script.add_argument('path', metavar='FILE.json', type=Path, help='Native control.json')
    script.add_argument('-o', '--output', metavar='NEW_FILE.gnut', type=Path, required=True, help='New .gnut file')
    callback_template = commands.add_parser(
        'export-callback-template', help='Export an S3 native C++ callback template'
    )
    callback_template.add_argument('-o', '--output', metavar='NEW_FILE.cpp', type=Path, required=True, help='New .cpp file')
    pack = commands.add_parser('recompile', help='Rebuild the extracted native control as an RPAK')
    pack.add_argument('path', metavar='FILE.json', type=Path, help='Native control.json')
    pack.add_argument('-o', '--output', metavar='NEW_FILE.rpak', required=True, type=Path)
    pack.add_argument('--image-defaults-json', help='JSON map of native image argument offsets to atlas paths')
    bundle = commands.add_parser('bundle', help='Build a Season 3 UI RPAK with its custom dependencies')
    bundle.add_argument('path', metavar='FILE.json|FILE.rpak', type=Path, help='Native control.json or compiled Season 3 UI RPAK')
    bundle.add_argument('-o', '--output', metavar='FOLDER', type=Path, required=True, help='New bundle directory')
    bundle.add_argument(
        '--dependency',
        metavar='FILE.rpak',
        type=Path,
        action='append',
        default=[],
        help='Custom dependency RPAK. Add atlases and other prerequisites in load order.',
    )
    bundle.add_argument(
        '--callback',
        metavar='FILE.dll',
        type=Path,
        help='Optional callback DLL for the compiled package or original widget. Detected beside its RPAK.',
    )
    bundle.add_argument(
        '--private-name', help='Clone the layout under a new asset name and forward its original callbacks.'
    )
    bundle.add_argument(
        '--callback-source', metavar='FILE.cpp', type=Path, help='Compile authored C++ instead of forwarding an existing DLL.'
    )
    bundle.add_argument(
        '--image',
        metavar='FILE.png',
        type=Path,
        action='append',
        default=[],
        help='PNG for a new image layer. Add multiple PNGs to stack layers.',
    )
    bundle.add_argument(
        '--anchor-job',
        type=int,
        default=-1,
        help='Zero-based native job whose geometry the images use. -1 chooses automatically.',
    )
    bundle.add_argument(
        '--image-canvas',
        action='store_true',
        help='Use the whole widget canvas for PNG placement. Transparent padding controls position.',
    )
    bundle.add_argument(
        '--image-style',
        choices=('textured', 'basic-image'),
        default='textured',
        help='Native image style profile used for new layers.',
    )
    bundle.add_argument('--opacity', type=float, default=0.45, help='Overlay opacity from greater than 0 through 1.')
    bundle.add_argument('--image-defaults-json', help=argparse.SUPPRESS)
    bundle.add_argument(
        '--animate-first-image', action='store_true', help='Preview preset motion on the first positioned native image.'
    )
    bundle.add_argument('--image-layer-draft', metavar='FILE.json', type=Path, help=argparse.SUPPRESS)
    for name, help_text in (
        ('decompile-batch', 'Extract every classic v39 asset in a package'),
        ('recompile-batch', 'Rebuild each extracted project as a separate RPAK'),
        ('validate-batch', 'Rebuild and compare every classic v39 asset offline'),
    ):
        batch = commands.add_parser(name, help=help_text)
        batch.add_argument('path', metavar='FOLDER' if name == 'recompile-batch' else 'FILE.rpak', type=Path)
        batch.add_argument('--workers', type=int, help='Worker threads (default: available logical cores)')
        if name != 'validate-batch':
            batch.add_argument('-o', '--output', metavar='FOLDER', required=True, type=Path)
        if name != 'recompile-batch':
            batch.add_argument('--decoder', metavar='FILE.exe', type=Path, help=argparse.SUPPRESS)
    preview_bindings = commands.add_parser(
        'preview-bindings', help='Resolve resources for an existing classic v39 control.json'
    )
    preview_bindings.add_argument('path', metavar='FILE.json', type=Path)
    preview_bindings.add_argument('--arguments-json')
    preview_bindings.add_argument('--no-numeric-samples', action='store_true')
    preview_bindings.add_argument('--sample-numbers-json', help=argparse.SUPPRESS)
    preview_bindings.add_argument('--counter-samples-json', help=argparse.SUPPRESS)
    preview_bindings.add_argument('--draft-defaults-json', help=argparse.SUPPRESS)
    preview_bindings.add_argument('--game-times-json', help=argparse.SUPPRESS)
    preview_live = commands.add_parser(
        'preview-live', help='Capture typed state from the visible native RUI in a running local game'
    )
    preview_live.add_argument('path', metavar='FILE.json', type=Path)
    preview_live.add_argument('--pid', type=int)
    preview_live.add_argument(
        '--scene', metavar='FILE', type=Path, help='Optional game-side scene image captured before composing the RUI'
    )
    args = parser.parse_args()
    if args.command:
        try:
            if args.command == 'convert-retail':
                if args.mode == 'universal':
                    from rui_universal_port import convert_universal

                    report = convert_universal(
                        args.path,
                        args.output,
                        assets=args.asset,
                        all_widgets=args.all_widgets,
                        resources=args.resource,
                        targets=args.target,
                        target_resources=args.target_resource,
                        name=args.name,
                        callback=args.callback,
                        additional_images=args.image,
                        on_mesh=args.on_mesh,
                    )
                else:
                    from rui_retail_converter import convert_retail

                    report = convert_retail(
                        args.path,
                        args.target,
                        args.output,
                        assets=args.asset,
                        all_widgets=args.all_widgets,
                        resources=args.resource,
                        target_resources=args.target_resource,
                        name=args.name,
                    )
            elif args.command == 'inspect':
                report = inspect_rsx_export(args.path)
            elif args.command == 'preview-bindings':
                from rui_preview_bindings import analyze_saved_project

                report = analyze_saved_project(
                    args.path,
                    args.arguments_json,
                    args.draft_defaults_json,
                    not args.no_numeric_samples,
                    args.sample_numbers_json,
                    args.counter_samples_json,
                    args.game_times_json,
                )
            elif args.command == 'preview-live':
                from rui_preview_live import capture

                try:
                    report = capture(args.path, args.pid)
                    if args.scene:
                        report['scene_file'] = str(args.scene.resolve(strict=True))
                except (KeyError, OSError, TypeError, ValueError) as error:
                    report = {'valid': False, 'error': str(error)}
            elif args.command == 'jobs':
                report = inspect_jobs(args.path, args.count)
            elif args.command == 'decompile':
                report = decompile_project(
                    args.path, args.output, decoder=args.decoder, rsx_text=args.rsx_text, asset=args.asset
                )
            elif args.command == 'list':
                from rui_unpack import list_native_widgets

                report = {'widgets': list_native_widgets(args.path, args.decoder)}
            elif args.command == 'export-script':
                from rui_script import export_script

                report = export_script(args.path, args.output)
            elif args.command == 'export-callback-template':
                from rui_callback_source import export_template

                report = export_template(args.output)
            elif args.command == 'bundle':
                from rui_bundle import build_bundle

                report = build_bundle(
                    args.path,
                    args.output,
                    dependency=args.dependency,
                    callback=args.callback,
                    images=args.image,
                    anchor_job=args.anchor_job,
                    opacity=args.opacity,
                    canvas=args.image_canvas,
                    style_profile=args.image_style,
                    animate_first=args.animate_first_image,
                    private_name=args.private_name,
                    callback_source=args.callback_source,
                    placed_layers=(
                        json.loads(args.image_layer_draft.read_text(encoding='utf-8-sig'))
                        if args.image_layer_draft
                        else None
                    ),
                    image_defaults=json.loads(args.image_defaults_json) if args.image_defaults_json else None,
                )
            elif args.command == 'recompile-batch':
                report = recompile_batch(args.path, args.output, workers=args.workers)
            elif args.command in ('decompile-batch', 'validate-batch'):
                report = native_batch(
                    args.path, output=getattr(args, 'output', None), decoder=args.decoder, workers=args.workers
                )
            else:
                image_defaults = json.loads(args.image_defaults_json) if args.image_defaults_json else None
                from rui_bundle import copy_own_pictures

                report = recompile_project(args.path, args.output, image_defaults=image_defaults)
                if pictures := copy_own_pictures(args.path, args.output.parent, image_defaults):
                    report['pictures'] = pictures
            print(json.dumps(report, indent=2, ensure_ascii=True, allow_nan=False))
            return 0 if report.get('valid', True) else 1
        except (OSError, ValueError) as error:
            parser.exit(1, f'{error}\n')
    root = tk.Tk()
    App(root)
    root.mainloop()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
