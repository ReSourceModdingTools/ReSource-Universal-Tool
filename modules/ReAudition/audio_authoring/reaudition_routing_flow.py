"""Viewport-rendered native signal flow; scrolling never changes layout geometry."""

import math
import time
from bisect import bisect_right
from pathlib import Path
import tkinter as tk
from tkinter import ttk, font as tkfont
from reaudition_bus_strip import show_effect


def number(value):
    return f'{value:g}' if isinstance(value, (int, float)) else str(value)


def gain_label(record, field='gain_db', expression='gain_expression'):
    expr = record.get(expression)
    if isinstance(expr, dict):
        values = []
        for segment in expr.get('segments', []):
            values.extend((segment.get('start'), segment.get('end')))
        values.extend((expr.get('minimum'), expr.get('maximum')))
        values = [v for v in values if isinstance(v, (int, float)) and math.isfinite(v)]
        bounds = (
            f'{min(values):g} to {max(values):g} dB'
            if values and min(values) != max(values)
            else f'{values[0]:g} dB' if values else 'runtime value'
        )
        return (
            f"{expr['controller']} controls gain ({bounds})"
            if expr.get('controller')
            else f'Expression-controlled gain ({bounds})'
        )
    value = record.get(field, record.get('route_gain_db') if field == 'gain_db' else None)
    if record.get('linear_gain') == 0:
        return 'Silent (−∞ dB)'
    if isinstance(value, (float, int)) and math.isfinite(value):
        return '0 dB (unity)' if value == 0 else f'{value:+g} dB'
    return 'Gain supplied at runtime' if expr else 'Gain unspecified'


class RoutingFlow:
    def __init__(self, parent, bus_lookup=None, on_bus=None, on_source=None, app=None):
        self.app = app
        self.bus_lookup = bus_lookup or (lambda index: None)
        self.on_bus = on_bus
        self.on_source = on_source
        self.meter_project = None
        self.incoming = {}
        self.document = []
        self.blocks = []
        self.ends = []
        self.meter_ids = set()
        self.meter_states = {}
        self.visible_meters = []
        self.layout_job = None
        self.paint_job = None
        self.width = None
        self.height = 1
        self.painted = None
        self.last_caption = None
        self.last_tick = time.monotonic()
        self.callbacks = {}
        self.hints = {}
        self.normal = tkfont.Font(parent, family='Segoe UI', size=10)
        self.bold = tkfont.Font(parent, family='Segoe UI', size=10, weight='bold')
        self.heading = tkfont.Font(parent, family='Segoe UI', size=11, weight='bold')
        self.link = tkfont.Font(parent, family='Segoe UI', size=10, underline=True)
        self.bus_font = tkfont.Font(parent, family='Segoe UI', size=10, weight='bold', underline=True)
        self.small = tkfont.Font(parent, family='Segoe UI', size=9)
        self.line_height = self.normal.metrics('linespace') + 3
        self.meter_caption = tk.StringVar(
            value='Meters show whole-bus totals. Shared buses can receive audio from other paths.'
        )
        ttk.Label(parent, textvariable=self.meter_caption, style='Meta.TLabel', wraplength=480).grid(
            row=0, column=0, columnspan=2, sticky='ew', pady=(2, 5)
        )
        parent.rowconfigure(1, weight=1)
        parent.columnconfigure(0, weight=1)
        self.canvas = tk.Canvas(
            parent, background='#202020', highlightthickness=0, yscrollincrement=28, xscrollincrement=28, takefocus=True
        )
        self.canvas.reaudition_tip_at = self.tooltip_at
        self.canvas.grid(row=1, column=0, sticky='nsew')
        self.scroll = ttk.Scrollbar(parent, command=self.canvas.yview)
        self.scroll.grid(row=1, column=1, sticky='ns')
        xs = ttk.Scrollbar(parent, orient='horizontal', command=self.canvas.xview)
        xs.grid(row=2, column=0, sticky='ew')
        self.canvas.configure(yscrollcommand=self.scrolled, xscrollcommand=xs.set)
        self.canvas.bind('<Configure>', self.resize)
        self.canvas.bind('<Map>', self.resize)
        self.canvas.bind('<MouseWheel>', self.wheel)
        self.canvas.bind('<Button-1>', self.click)
        self.canvas.bind('<Motion>', self.hover)
        self.canvas.bind('<Leave>', lambda e: self.canvas.configure(cursor=''))
        self.canvas.bind('<Prior>', lambda e: self.page(-1))
        self.canvas.bind('<Next>', lambda e: self.page(1))
        self.canvas.bind('<Up>', lambda e: self.scroll_units(-1))
        self.canvas.bind('<Down>', lambda e: self.scroll_units(1))
        self.canvas.after(50, self.tick_meters)

    def scrolled(self, first, last):
        self.scroll.set(first, last)
        if self.paint_job is None:
            self.paint_job = self.canvas.after_idle(self.paint)

    def scroll_units(self, count):
        self.canvas.yview_scroll(count, 'units')
        return 'break'

    def page(self, count):
        self.canvas.yview_scroll(count, 'pages')
        return 'break'

    def tooltip_at(self, x, y):
        current = self.canvas.find_withtag('current')
        return self.hints.get(current[-1], '') if current else ''

    def click(self, event):
        self.canvas.focus_set()
        current = self.canvas.find_withtag('current')
        callback = self.callbacks.get(current[-1]) if current else None
        if callback:
            callback()

    def hover(self, event):
        current = self.canvas.find_withtag('current')
        cursor = 'hand2' if current and current[-1] in self.callbacks else ''
        if self.canvas.cget('cursor') != cursor:
            self.canvas.configure(cursor=cursor)

    def wheel(self, event):
        if not event.delta:
            return 'break'
        self.canvas.yview_scroll((-3 if event.delta > 0 else 3) * max(1, abs(event.delta) // 120), 'units')
        return 'break'

    def resize(self, event=None):
        width = max(540, self.canvas.winfo_width())
        if width == self.width and self.blocks:
            return
        if self.layout_job is not None:
            self.canvas.after_cancel(self.layout_job)
        self.layout_job = self.canvas.after(60, self.layout)

    def wrapped(self, text, width, font):
        width = max(40, width)
        lines = []
        for paragraph in str(text).split('\n'):
            if not paragraph:
                lines.append('')
                continue
            current = ''
            for word in paragraph.split():
                candidate = (current + ' ' + word).lstrip()
                if current and font.measure(candidate) > width:
                    lines.append(current)
                    current = ''
                # Split only tokens wider than the full cell, never derive width from text widgets.
                while font.measure(word) > width:
                    low, high = 1, len(word)
                    while low < high:
                        middle = (low + high + 1) // 2
                        if font.measure(word[:middle]) <= width:
                            low = middle
                        else:
                            high = middle - 1
                    if current:
                        lines.append(current)
                        current = ''
                    lines.append(word[:low])
                    word = word[low:]
                current = (current + ' ' + word).strip()
            if current:
                lines.append(current)
        return '\n'.join(lines), max(1, len(lines)) * self.line_height

    def line(self, text, heading=False, muted=False, indent=0, callback=None):
        self.document.append(
            ('text', dict(text=str(text), heading=heading, muted=muted, indent=indent, callback=callback))
        )

    def bus_chain(self, index):
        seen = set()
        chain = []
        while isinstance(index, int) and index not in seen:
            row = self.bus_lookup(index)
            chain.append((index, row))
            seen.add(index)
            if row is None or row.get('parent') in (index, None, 0xFFFF):
                break
            index = row['parent']
        return chain

    @staticmethod
    def bus_name(index, row):
        if row is None:
            return f'Bus {index} (runtime/unavailable)'
        if row.get('parent') in (index, None, 0xFFFF):
            return (row.get('name') or 'Project output') + f' [Bus {index}]'
        return (
            f"{row['name']} [Bus {index}]"
            if row.get('name')
            else f'Bus {index}' + (' (alias)' if row.get('alias') else '')
        )

    def write_chain(self, index):
        self.document.append(('header', None))
        silenced = False
        previous = None
        for step, (bus, data) in enumerate(self.bus_chain(index), 1):
            inputs = self.incoming.get(bus, set())
            others = sorted(inputs - ({previous} if previous is not None else set()))
            root = data is not None and data.get('parent') in (bus, None, 0xFFFF)
            shared = root or len(inputs) > 1
            gain = data.get('route_gain_db') if data else None
            muted = not root and isinstance(gain, (int, float)) and gain <= -96
            notes = []
            if root:
                notes.append('Project output: sums all routed inputs.')
            elif shared:
                notes.append(f'Shared bus: {len(inputs)} possible upstream bus inputs.')
            if others and step > 1:
                names = ', '.join(f'Bus {i}' for i in others[:4])
                notes.append('Other inputs: ' + names + (f' and {len(others)-4} more.' if len(others) > 4 else '.'))
            if silenced:
                notes.append('Shown branch is silenced upstream; other paths can remain audible.')
            if muted:
                notes.append('Route to parent is authored silent (−96 dB).')
            scope = 'This meter shows the whole bus, including every voice and input, not just this displayed branch.'
            self.document.append(
                (
                    'bus',
                    dict(
                        step=step,
                        bus=bus,
                        data=data,
                        notes=notes,
                        scope_note=scope + ' ' + ' '.join(notes),
                        shared=shared,
                    ),
                )
            )
            self.meter_ids.add(bus)
            silenced = silenced or muted
            previous = bus

    def vertical_table(self, columns, rows):
        self.line(' / '.join(title for title, _ in columns), muted=True)
        for cells in rows:
            self.line('    '.join(str(cell[0] if isinstance(cell, tuple) else cell) for cell in cells))

    def layout(self):
        self.layout_job = None
        self.width = max(540, self.canvas.winfo_width())
        self.bounds = (12, 58, self.width - 244, self.width - 92, self.width - 12)
        self.blocks = []
        self.ends = []
        y = 8
        bus_width = self.bounds[2] - self.bounds[1] - 16
        for kind, raw in self.document:
            data = dict(raw) if raw else {}
            if kind == 'text':
                font = self.heading if data['heading'] else self.link if data['callback'] else self.normal
                data['wrapped'], h = self.wrapped(data['text'], self.width - 28 - data['indent'], font)
                data['font'] = font
                data['padding'] = 12 if data['heading'] else 3
                height = h + data['padding'] + 5
            elif kind == 'header':
                height = 2 * self.line_height + 12
            else:
                bus = data['bus']
                row = data['data']
                data['name'], h = self.wrapped(self.bus_name(bus, row), bus_width, self.bus_font)
                data['name_height'] = h
                data['notes_text'], notes_h = (
                    self.wrapped('\n'.join(data.get('notes', [])), bus_width, self.small)
                    if data.get('notes')
                    else ('', 0)
                )
                data['fx_offset'] = h + notes_h + 18
                data['fx'] = []
                x = 0
                fx_y = data['fx_offset']
                chip_h = self.line_height + 9
                effects = row.get('effects', []) if row else []
                for position, effect in enumerate(effects, 1):
                    label = effect.get('processor') or 'Unnamed'
                    label, label_h = self.wrapped(label, max(70, bus_width - 16), self.small)
                    width = min(bus_width, self.small.measure(label.split('\n')[0]) + 18)
                    if x and x + width > bus_width:
                        fx_y += chip_h + 5
                        x = 0
                    item_h = max(chip_h, label_h + 6)
                    data['fx'].append((x, fx_y, width, item_h, label, position, effect))
                    x += width + 6
                    chip_h = max(chip_h, item_h)
                height = (
                    max(112, fx_y + chip_h + 10) if effects else max(112, data['fx_offset'] + self.line_height + 12)
                )
            self.blocks.append((y, height, kind, data))
            y += height + 2
            self.ends.append(y)
        self.height = y + 12
        self.canvas.configure(scrollregion=(0, 0, self.width, self.height))
        self.painted = None
        self.paint(force=True)

    def text(self, x, y, text, font=None, fill='#eeeeee', callback=None):
        item = self.canvas.create_text(x, y, text=text, font=font or self.normal, fill=fill, anchor='nw', tags='flow')
        if callback:
            self.callbacks[item] = callback
            self.hints[item] = f'Open {text} in the hierarchy.'
        return item

    def paint(self, force=False):
        self.paint_job = None
        if not self.canvas.winfo_exists():
            return
        top = self.canvas.canvasy(0)
        bottom = top + self.canvas.winfo_height()
        if not force and self.painted and top >= self.painted[0] + 70 and bottom <= self.painted[1] - 70:
            return
        low = max(0, top - 240)
        high = bottom + 240
        self.painted = (low - 80 if low == 0 else low, high)
        self.canvas.delete('flow')
        self.canvas.configure(cursor='')
        self.visible_meters = []
        self.callbacks.clear()
        self.hints.clear()
        left, bus_x, gain_x, meter_x, right = self.bounds if self.width else (12, 58, 296, 448, 528)
        for index in range(bisect_right(self.ends, low), len(self.blocks)):
            y, height, kind, data = self.blocks[index]
            if y > high:
                break
            if kind == 'text':
                color = '#f2ce80' if data['heading'] or data['callback'] else '#ababab' if data['muted'] else '#eeeeee'
                self.text(
                    left + data['indent'], y + data['padding'], data['wrapped'], data['font'], color, data['callback']
                )
            elif kind == 'header':
                self.canvas.create_rectangle(left, y, right, y + height, fill='#353535', outline='', tags='flow')
                for x, title in (
                    (left + 6, 'Step'),
                    (bus_x + 6, 'Bus / FX'),
                    (gain_x + 6, 'Authored gain'),
                    (meter_x + 2, 'Bus peak\ndBFS'),
                ):
                    self.text(x, y + 6, title, self.small)
            else:
                bus, row = data['bus'], data['data']
                self.canvas.create_rectangle(
                    left,
                    y,
                    right,
                    y + height,
                    fill='#252525' if data['step'] % 2 else '#2b2b2b',
                    outline='',
                    tags='flow',
                )
                for x in (bus_x, gain_x, meter_x):
                    self.canvas.create_line(x, y, x, y + height, fill='#363636', tags='flow')
                self.text(left + 8, y + 10, str(data['step']))
                callback = (lambda bus=bus: self.on_bus(bus)) if row is not None and self.on_bus else None
                self.text(bus_x + 8, y + 9, data['name'], self.bus_font if callback else self.bold, '#f2ce80', callback)
                if data.get('notes_text'):
                    note = self.text(
                        bus_x + 8,
                        y + data['name_height'] + 13,
                        data['notes_text'],
                        self.small,
                        '#d7c39a' if data.get('shared') else '#ababab',
                    )
                    self.hints[note] = data['scope_note']
                if not data['fx']:
                    self.text(bus_x + 8, y + data['fx_offset'] + 4, 'FX  None', self.small, '#929292')
                for x, dy, width, h, label, position, effect in data['fx']:
                    fx = bus_x + 8 + x
                    fy = y + dy
                    rectangle = self.canvas.create_rectangle(
                        fx, fy, fx + width, fy + h, fill='#39352d', outline='#625339', tags='flow'
                    )
                    command = lambda effect=effect, position=position, bus=bus: show_effect(
                        self.canvas, bus, position, effect
                    )
                    hint = f'Bus {bus}: FX {position}, {label}. Click to inspect its native settings. Effects run in the displayed order.'
                    if effect.get('processor') == 'Reverb':
                        hint += ' Native Schroeder reverb: four parallel feedback combs followed by two series allpass stages, with pre-delay and damping.'
                    self.callbacks[rectangle] = command
                    self.hints[rectangle] = hint
                    text_item = self.text(fx + 7, fy + 4, label, self.small, '#f2ce80', command)
                    self.hints[text_item] = hint
                gains = (
                    f"Route: {number(row.get('route_gain_db',0))} dB\nSubmix: {number(row.get('submix_gain_db',0))} dB"
                    if row
                    else 'Runtime values'
                )
                self.text(gain_x + 7, y + 10, gains, self.small)
                gain_item = self.text(
                    gain_x + 7,
                    y + height - 29,
                    'Silent route' if row and row.get('route_gain_db', 0) <= -96 else '',
                    self.small,
                    '#d8ad55',
                )
                self.hints[gain_item] = (
                    'Authored gains come from the project. Live controllers can change the runtime mix. A silent route affects this branch, not the other inputs to shared buses.'
                )
                self.draw_meter(bus, meter_x + 6, y + 9, height - 17, data['scope_note'])
        self.paint_meter_values()

    def draw_meter(self, bus, x, y, height, scope_note=""):
        top, bottom = y, y + height - 21
        self.canvas.create_rectangle(x, top, x + 14, bottom, fill='#111111', outline='#424242', tags='flow')
        fills = [
            self.canvas.create_rectangle(x + 1, bottom, x + 13, bottom, fill=color, outline='', tags='flow')
            for color in ('#45916b', '#d8ad55', '#d45c50')
        ]
        hold = self.canvas.create_line(x - 1, bottom, x + 15, bottom, fill='#edcf88', state='hidden', tags='flow')
        for db in (0, -12, -24, -48):
            pos = bottom - (db + 60) / 60 * (bottom - top)
            self.canvas.create_line(x + 16, pos, x + 19, pos, fill='#777777', tags='flow')
            self.text(x + 22, pos - 7, str(db), self.small, '#a7a7a7')
        caption = self.text(x, y + height - 17, 'Idle', self.small, '#949494')
        self.hints[caption] = (
            f'Bus {bus} total native peak level in dBFS. {scope_note} No tap means no native meter handle is available.'
        )
        for item in fills + [hold]:
            self.hints[item] = self.hints[caption]
        self.visible_meters.append(
            dict(bus=bus, x=x, top=top, bottom=bottom, fills=fills, hold=hold, caption=caption, signature=None)
        )

    def paint_meter_values(self):
        for meter in self.visible_meters:
            mode, level, hold = self.meter_states.get(meter['bus'], ('Idle', None, None))
            signature = (
                mode,
                round(level, 1) if level is not None else None,
                round(hold, 1) if hold is not None else None,
            )
            if signature == meter['signature']:
                continue
            meter['signature'] = signature
            x, top, bottom = meter['x'], meter['top'], meter['bottom']

            def pos(db):
                return bottom - min(1, max(0, (db + 60) / 60)) * (bottom - top)

            live = mode == 'Live' and level is not None
            for item, (low, high) in zip(meter['fills'], ((-60, -12), (-12, -1), (-1, 0))):
                end = min(high, level) if live else low
                self.canvas.coords(item, x + 1, pos(end), x + 13, pos(low))
                self.canvas.itemconfigure(item, state='normal' if end > low else 'hidden')
            if live and hold is not None and hold > -60:
                self.canvas.coords(meter['hold'], x - 1, pos(hold), x + 15, pos(hold))
                self.canvas.itemconfigure(meter['hold'], state='normal')
            else:
                self.canvas.itemconfigure(meter['hold'], state='hidden')
            caption = (f'{level:.1f}' if level > -60 else '−inf') if live else mode
            self.canvas.itemconfigure(meter['caption'], text=caption, fill='#e3c37d' if live else '#949494')

    def tick_meters(self):
        if not self.canvas.winfo_exists():
            return
        hierarchy = getattr(self.app, 'hierarchy_view', None) if self.app else None
        if hierarchy and (
            self.app.active_tool is not hierarchy.window
            or hierarchy.inspector.notebook.select() != str(hierarchy.inspector.pages['routing'])
        ):
            self.canvas.after(150, self.tick_meters)
            return
        now = time.monotonic()
        dt = min(0.2, now - self.last_tick)
        self.last_tick = now
        mode = 'Idle'
        levels = {}
        if self.app:
            if self.app.preview_stock_source:
                mode = 'Dry'
            elif (
                self.app.preview_stock_key
                and self.app.native_preview
                and self.meter_project
                and Path(self.app.preview_stock_key[0]) == Path(self.meter_project)
            ):
                state = self.app.native_preview_state
                mode = 'Live' if state == 'playing' else 'Paused' if state == 'paused' else 'Idle'
                if mode == 'Live' and now - getattr(self.app, 'preview_meter_received', 0) < 0.5:
                    levels = self.app.preview_meter.get('buses', {})
                elif mode == 'Live':
                    mode = 'Waiting'
        caption = {
            'Live': 'Bus-total peaks (dBFS). Shared buses include other inputs, not only the branch shown.',
            'Dry': 'Dry source audition bypasses these buses.',
            'Paused': 'Event playback paused.',
            'Waiting': 'Waiting for native bus telemetry…',
        }.get(mode, 'Meters show whole-bus totals. Shared buses can receive audio from other paths.')
        if caption != self.last_caption:
            self.meter_caption.set(caption)
            self.last_caption = caption
        for bus in self.meter_ids:
            peak = levels.get(f'meter_bus_{bus}')
            valid = isinstance(peak, (int, float)) and math.isfinite(peak)
            previous, level, held = self.meter_states.get(bus, ('Idle', None, None))
            if mode != 'Live' or not valid:
                self.meter_states[bus] = (mode if mode != 'Live' else 'No tap', None, None)
                continue
            target = 20 * math.log10(peak) if peak > 0 else -65
            level = max(target, (level if level is not None else target) - 28 * dt)
            held = max(level, (held if held is not None else level) - 10 * dt)
            self.meter_states[bus] = ('Live', level, held)
        self.paint_meter_values()
        self.canvas.after(50, self.tick_meters)

    def selector_names(self, selector):
        if not isinstance(selector, dict):
            return []
        if selector.get('source_name'):
            return [selector['source_name']]
        return [name for child in selector.get('children', []) for name in self.selector_names(child)]

    def route(self, heading, route):
        self.line(heading, heading=True)
        self.line(gain_label(route), indent=4)
        self.line('3D / spatial' if route.get('spatial') else '2D / non-spatial', muted=True, indent=4)
        if route.get('delay_native'):
            self.line(f"Delay parameter: {number(route['delay_native'])} (native units)", indent=4)
        self.write_chain(route.get('bus'))
        matrix = route.get('channel_matrix', [])
        if matrix:
            self.line('Explicit channel mapping', muted=True)
            self.vertical_table(
                (('Channel code', 2), ('Linear gain', 1)),
                [(f"0x{entry['code']:08X}", number(entry['gain'])) for entry in matrix],
            )

    def render(self, actions, kind, value):
        self.document = []
        self.meter_ids = set()
        self.meter_states = {}
        self.incoming = {}
        hierarchy = getattr(self.app, 'hierarchy_view', None) if self.app else None
        buses = hierarchy.data.get('buses', []) if hierarchy is not None and hierarchy.data else []
        for bus in buses:
            source = bus['index']
            parent = bus.get('parent')
            if isinstance(parent, int) and parent not in (source, 0xFFFF):
                self.incoming.setdefault(parent, set()).add(source)
            for output in bus.get('additional_outputs', []):
                target = output.get('bus')
                if isinstance(target, int) and target not in (source, 0xFFFF):
                    self.incoming.setdefault(target, set()).add(source)
        plays = [(event, index, action) for event, index, action in actions if action.get('routes')]
        if kind in ('Bus', 'Alias'):
            self.line('Bus signal path', heading=True)
            self.write_chain(value.get('index'))
            for i, route in enumerate(value.get('additional_outputs', []), 1):
                self.line(f'Additional output {i}', heading=True)
                self.line(gain_label(route))
                self.write_chain(route.get('bus'))
        elif plays:
            for event, index, action in plays:
                self.line(f'Play action {index}: {event}', heading=True)
                self.line(f'Action gain: {gain_label(action)}')
                for g, group in enumerate(action.get('groups', []), 1):
                    for l, layer in enumerate(group.get('layers', []), 1):
                        selector = layer.get('selector') or {}
                        names = self.selector_names(selector)
                        mode = {
                            'avoid_last': 'Random, avoiding previous choice',
                            'random': 'Random choice',
                            'sequence': 'Sequential choice',
                            'shuffle': 'Shuffled choice',
                            'switch': 'Controller-selected choice',
                            'source': 'Single source',
                        }.get(selector.get('selection'), 'Native selection')
                        self.line(f'Group {g}, layer {l}: {mode}', muted=True)
                        for source in names:
                            self.line(
                                source,
                                indent=12,
                                callback=(lambda source=source: self.on_source(source)) if self.on_source else None,
                            )
                        if not names:
                            self.line('Runtime-selected source', indent=12)
                        self.line(f'Layer gain: {gain_label(layer)}', indent=12)
                    count = group.get('plays', 1)
                    if count != 1:
                        self.line('Loop continuously' if count == 'forever' else f'Play {count} times', indent=12)
                for i, route in enumerate(action.get('routes', [])):
                    self.route('Main route' if i == 0 else f'Send {i}', route)
        else:
            self.line('No sound-producing routes for this selection.', heading=True)
            self.line('Control action targets are listed in Actions.', muted=True)
        hierarchy = getattr(self.app, 'hierarchy_view', None) if self.app else None
        self.meter_project = hierarchy.data.get('path') if hierarchy is not None and hierarchy.data else None
        if self.app:
            self.app.watch_hierarchy_buses(self.meter_ids, self.meter_project)
        if self.layout_job is not None:
            self.canvas.after_cancel(self.layout_job)
        self.layout_job = None
        self.layout()
        self.canvas.yview_moveto(0)
