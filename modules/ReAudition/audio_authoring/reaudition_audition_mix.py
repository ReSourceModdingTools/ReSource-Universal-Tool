"""Session-only layer/container and source mute/solo controls."""

from pathlib import Path
import tkinter as tk


def row_key(row):
    if not isinstance(row, dict) or not row.get('bank'):
        return None
    if row.get('audition_key') is not None:
        return tuple(row['audition_key'])
    if row.get('source'):
        return ('source', row['source'])
    return None


class AuditionMix:
    def __init__(self, app):
        self.app = app
        self.banks = {}

    def values(self, bank):
        return self.banks.setdefault(str(Path(bank).resolve()).casefold(), {})

    def payload(self, bank):
        return [
            dict(key=list(key), mute=value[0], solo=value[1]) for key, value in self.values(bank).items() if any(value)
        ]

    def state(self, row):
        key = row_key(row)
        return self.values(row['bank']).get(key, (False, False)) if key is not None else (False, False)

    def effective(self, row):
        key = row_key(row)
        if key is None:
            return False, False
        values = self.values(row['bank'])
        mute, solo = values.get(key, (False, False))
        if len(key) == 2:
            global_solos = {k[1] for k, v in values.items() if len(k) == 2 and v[1]}
            return mute or bool(global_solos and key[1] not in global_solos), solo
        parent = key[:4] + (None,)
        if values.get(parent, (False, False))[0]:
            mute = True
        layer_solos = {k[:4] for k, v in values.items() if len(k) == 5 and v[1]}
        if layer_solos and key[:4] not in layer_solos:
            mute = True
        if key[4] is not None:
            if values.get(('source', key[4]), (False, False))[0]:
                mute = True
            child_solos = {
                k[4] for k, v in values.items() if len(k) == 5 and k[:4] == key[:4] and k[4] is not None and v[1]
            }
            if child_solos and key[4] not in child_solos:
                mute = True
            global_solos = {k[1] for k, v in values.items() if len(k) == 2 and v[1]}
            if global_solos and key[4] not in global_solos:
                mute = True
        return mute, solo or values.get(parent, (False, False))[1]

    def toggle(self, row, which):
        key = row_key(row)
        if key is None:
            return
        values = self.values(row['bank'])
        state = list(values.get(key, (False, False)))
        state[which] = not state[which]
        values[key] = tuple(state)
        self.changed(row['bank'])

    def all(self, row, which, enabled):
        hierarchy = getattr(self.app, 'hierarchy_view', None)
        values = self.values(row['bank'])
        keys = set(values)
        if hierarchy:
            keys.update(
                key
                for value in hierarchy.nodes.values()
                if isinstance(value, dict) and value.get('bank') == row['bank'] and (key := row_key(value)) is not None
            )
        for key in keys:
            state = list(values.get(key, (False, False)))
            state[which] = enabled
            values[key] = tuple(state)
        self.changed(row['bank'])

    def menu(self, widget, event, row):
        menu = tk.Menu(
            widget,
            tearoff=False,
            background='#292929',
            foreground='#eeeeee',
            activebackground='#ef9b36',
            activeforeground='#151515',
        )
        for label, which, action in (
            ('Solo / unsolo individual', 1, None),
            ('Unsolo all', 1, False),
            ('Solo all', 1, True),
            ('Mute / unmute individual', 0, None),
            ('Unmute all', 0, False),
            ('Mute all', 0, True),
        ):
            if label.startswith('Mute /'):
                menu.add_separator()
            command = (
                (lambda which=which: self.toggle(row, which))
                if action is None
                else (lambda which=which, action=action: self.all(row, which, action))
            )
            menu.add_command(label=label, command=command)
        try:
            menu.tk_popup(event.x_root, event.y_root)
        finally:
            menu.grab_release()
        return 'break'

    def changed(self, bank):
        key = self.app.preview_stock_key
        if key and Path(key[1]).resolve() == Path(bank).resolve():
            rows = self.payload(bank)
            if self.app.preview_event_request is not None:
                self.app.preview_event_request['audition_mix'] = rows
            self.app.send_native_preview('audition_mix', rows=rows)
        self.apply_source()
        hierarchy = getattr(self.app, 'hierarchy_view', None)
        if hierarchy:
            hierarchy.refresh_audition_controls()

    def apply_source(self):
        app = self.app
        output = app.preview_output
        if not (app.preview_stock_source and output and output.device):
            return
        browser = getattr(app, 'stock_browser', None)
        catalog = getattr(browser, 'catalog', None) if browser else None
        bank = getattr(app, 'preview_source_bank', None) or getattr(catalog, 'bank', None)
        if not bank:
            hierarchy = getattr(app, 'hierarchy_view', None)
            identity = getattr(hierarchy, 'audition_identity', None)
            if identity:
                bank = identity[0]
        if not bank:
            return
        muted, _ = self.effective({'bank': str(bank), 'source': app.preview_name})
        if getattr(output, 'audition_muted', None) == muted:
            return
        level = 0 if muted else round(output.preview_gain * 65535) if output.device_volume else 65535
        output.call('SetVolume', output.device, level | (level << 16))
        output.audition_muted = muted


def get_mix(app):
    if not hasattr(app, 'audition_mix'):
        app.audition_mix = AuditionMix(app)
    return app.audition_mix
