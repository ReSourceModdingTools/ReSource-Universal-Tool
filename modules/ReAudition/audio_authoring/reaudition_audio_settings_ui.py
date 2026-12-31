"""Persistent event-preview timing controls, shared by standalone and hosted RUT."""

import json
from tkinter import ttk
import tkinter as tk
from reaudition_audio_settings import FIELDS, DEFAULTS, CHUNK_MS, checked_settings
from reaudition_projects import write_local_json
from reaudition_tooltips import tip


class PreviewAudioSettings:
    def __init__(self, app):
        self.app = app
        self.path = app.recent_projects.path.with_name('audio-preview-settings.json')
        self.window = None
        try:
            self.values = checked_settings(json.loads(self.path.read_text(encoding='utf-8-sig')))
        except (OSError, ValueError, TypeError):
            self.values = dict(DEFAULTS)

    def show(self):
        if self.window is not None and self.window.winfo_exists():
            self.window.lift()
            return
        window = self.window = tk.Toplevel(self.app.window)
        window.title('Preview Audio Settings')
        window.resizable(False, False)
        window.transient(self.app.window)
        body = ttk.Frame(window, padding=18)
        body.pack(fill='both', expand=True)
        ttk.Label(body, text='Event preview timing', style='Section.TLabel').grid(
            row=0, column=0, columnspan=3, sticky='w', pady=(0, 12)
        )
        help_text = {
            'buffer_ms': 'Audio queued before playback starts, or resumes after an underrun. Larger values tolerate scheduling delays but increase latency. Rounded up to whole 10 ms output chunks.',
            'queue_ms': 'Maximum queued/render-ahead audio. Capacity must be at least the playback buffer. This is a ceiling, not a fixed extra delay; existing queued audio drains when you lower it.',
            'lookahead_ms': 'Audio held so normalization can anticipate upcoming peaks and change gain smoothly. Adds this delay when normalization is enabled. Zero disables lookahead; it does not disable gain smoothing.',
        }
        self.variables = {}
        for row, (key, label, default, low, high) in enumerate(FIELDS, 1):
            tip(ttk.Label(body, text=label), label, help_text[key]).grid(
                row=row, column=0, sticky='w', padx=(0, 18), pady=6
            )
            variable = tk.StringVar(value=str(self.values[key]))
            self.variables[key] = variable
            tip(
                ttk.Spinbox(body, from_=low, to=high, increment=1, textvariable=variable, width=9),
                label,
                help_text[key] + f' Enter {low} to {high} whole milliseconds, then Apply & Save.',
            ).grid(row=row, column=1, sticky='ew', pady=6)
            tip(
                ttk.Label(body, text=f'{low} to {high}', style='Meta.TLabel'),
                label,
                f'Allowed range: {low} to {high} whole milliseconds.',
            ).grid(row=row, column=2, padx=(12, 0))
        self.explanation = tk.StringVar()
        self.message = tk.StringVar()
        for variable in self.variables.values():
            variable.trace_add('write', lambda *_: self.describe())
        tip(
            ttk.Label(body, textvariable=self.explanation, wraplength=460),
            'Buffering estimate',
            lambda: self.explanation.get(),
        ).grid(row=4, column=0, columnspan=3, sticky='w', pady=(12, 5))
        ttk.Label(
            body,
            text='Larger buffers improve resilience but add delay. Lookahead applies when normalization is enabled. Changes update the current native event preview without restarting it.',
            wraplength=460,
        ).grid(row=5, column=0, columnspan=3, sticky='w', pady=5)
        ttk.Label(body, textvariable=self.message, wraplength=460).grid(
            row=6, column=0, columnspan=3, sticky='w', pady=5
        )
        buttons = ttk.Frame(body)
        buttons.grid(row=7, column=0, columnspan=3, sticky='ew', pady=(10, 0))
        tip(
            ttk.Button(buttons, text='Restore Defaults', command=self.defaults),
            'Restore Defaults',
            'Select the default timings: 100 ms playback buffer, 320 ms queue capacity and 34 ms lookahead. Apply & Save commits them.',
        ).pack(side='left')
        tip(
            ttk.Button(buttons, text='Close', command=window.destroy),
            'Close',
            'Close this window. Only settings committed with Apply & Save are retained.',
        ).pack(side='right')
        tip(
            ttk.Button(buttons, text='Apply & Save', command=self.apply),
            'Apply & Save',
            'Apply these timings to the running native event preview and save them for future standalone and RUT sessions.',
        ).pack(side='right', padx=8)
        self.describe()

    def read_fields(self):
        try:
            return checked_settings({key: int(value.get()) for key, value in self.variables.items()})
        except (ValueError, OverflowError) as error:
            if str(error).startswith('invalid literal'):
                raise ValueError('Enter whole milliseconds in each field.') from None
            raise

    def describe(self):
        try:
            values = self.read_fields()
        except ValueError:
            self.explanation.set('Enter valid timings to see the buffering estimate.')
            return
        buffer = (values['buffer_ms'] + CHUNK_MS - 1) // CHUNK_MS * CHUNK_MS
        self.explanation.set(
            f"Output chunks: {CHUNK_MS} ms. Effective startup buffer: {buffer} ms. With normalization lookahead: approximately {buffer+values['lookahead_ms']} ms, plus device latency. Queue capacity is a ceiling, not a fixed extra delay."
        )

    def defaults(self):
        for key, value in DEFAULTS.items():
            self.variables[key].set(str(value))
        self.message.set('Defaults selected. Apply & Save to use them.')

    def apply(self):
        try:
            values = self.read_fields()
        except ValueError as error:
            self.message.set(str(error))
            return
        self.values = values
        request = self.app.preview_event_request
        if isinstance(request, dict):
            request['audio_settings'] = dict(values)
        if self.app.native_preview:
            self.app.send_native_preview('audio_settings', settings=values)
        if write_local_json(self.path, values):
            self.message.set('Applied and saved for future sessions.')
        else:
            self.message.set('Applied for this session; the settings file could not be saved.')
