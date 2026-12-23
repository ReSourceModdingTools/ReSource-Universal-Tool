"""Author music transitions as editable Miles event actions."""

import tkinter as tk
from tkinter import ttk

from miles_v40_pack import number
from reaudition_tooltips import tip

EXIT_MODES = ("Fade out", "Finish current pass", "Cut", "Keep playing")
ENTRY_UNITS = ("Milliseconds", "Beats", "Bars")


def transition_delay(amount, units, bpm, meter):
    amount = number(float(amount), 0, 600_000, "Entry offset")
    if amount and units != ENTRY_UNITS[0]:
        beats = amount
        if units == ENTRY_UNITS[2]:
            signature = number(float(meter), 1, 32, "Beats per bar")
            if not signature.is_integer():
                raise ValueError("Beats per bar must be a whole number.")
            beats *= signature
        amount = beats * 60_000 / number(float(bpm), 1, 1000, "Tempo")
    return number(amount, 0, 600_000, "Entry delay in milliseconds")


class MusicTransitions:
    def __init__(self, owner, page):
        self.owner, self.page = owner, page
        self.outgoing = tk.StringVar()
        self.incoming = tk.StringVar()
        self.exit_mode = tk.StringVar(value=EXIT_MODES[0])
        self.fade = tk.StringVar(value="250")
        self.amount = tk.StringVar(value="0")
        self.units = tk.StringVar(value=ENTRY_UNITS[0])
        self.bpm = tk.StringVar(value="120")
        self.meter = tk.StringVar(value="4")
        self.entry_summary = tk.StringVar()
        self.targets = {}

        ttk.Label(page, text="Music Transitions", style="Page.TLabel").pack(anchor=tk.W, pady=(0, 6))
        scroll = ttk.Scrollbar(page)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        canvas = tk.Canvas(
            page,
            highlightthickness=0,
            yscrollcommand=scroll.set,
            background=ttk.Style(page).lookup("TFrame", "background"),
        )
        canvas.pack(fill=tk.BOTH, expand=True)
        scroll.configure(command=canvas.yview)
        body = ttk.Frame(canvas, padding=(0, 0, 5, 0))
        body_id = canvas.create_window(0, 0, window=body, anchor=tk.NW)
        canvas.bind("<Configure>", lambda event: canvas.itemconfigure(body_id, width=event.width))
        body.bind("<Configure>", lambda _: canvas.configure(scrollregion=canvas.bbox("all")))
        form = ttk.Frame(body, padding=(7, 4), style="Card.TFrame")
        form.pack(fill=tk.X)
        form.columnconfigure(1, weight=1)
        self.out_box = self.field(form, 0, "Outgoing event", self.outgoing, ())
        self.exit_box = self.field(form, 1, "Exit behavior", self.exit_mode, EXIT_MODES)
        self.fade_field = self.field(form, 2, "Fade out (ms)", self.fade)
        self.in_box = self.field(form, 3, "Incoming", self.incoming, ())
        self.offset_field = self.field(form, 4, "Entry offset", self.amount)
        self.unit_field = self.field(form, 5, "Offset units", self.units, ENTRY_UNITS)
        self.bpm_field = self.field(form, 6, "Tempo (BPM)", self.bpm)
        self.meter_field = self.field(form, 7, "Beats per bar", self.meter)
        ttk.Label(body, textvariable=self.entry_summary, style="Meta.TLabel", wraplength=260).pack(
            fill=tk.X, pady=(6, 3)
        )
        tools = ttk.Frame(body)
        tools.pack(fill=tk.X)
        ttk.Button(tools, text="Create Transition Event", command=lambda: self.save(new=True)).pack(anchor=tk.W, pady=3)
        self.append = ttk.Button(tools, text="Add to Selected Event", command=self.save)
        self.append.pack(anchor=tk.W)
        for value in (self.exit_mode, self.incoming, self.units, self.amount, self.bpm, self.meter):
            value.trace_add("write", lambda *_: self.update_fields())
        self.update_fields()

    @staticmethod
    def field(parent, row, label, value, options=None):
        ttk.Label(parent, text=label, style="Card.TLabel").grid(row=row, column=0, sticky=tk.W, padx=(0, 6), pady=2)
        widget = (
            ttk.Entry(parent, textvariable=value, width=9)
            if options is None
            else ttk.Combobox(parent, textvariable=value, values=options, state="readonly", width=9)
        )
        tip(widget, label)
        widget.grid(row=row, column=1, sticky=tk.EW, pady=2)
        return widget

    def refresh(self, outgoing=None, source=None):
        owner = self.owner
        events = sorted(owner.events)
        self.targets = {
            f"{label} / {name}": (kind, name)
            for kind, label, items in (
                ("event", "Event", events),
                ("source", "Sound", owner.sources),
                ("container", "Container", owner.containers),
            )
            for name in sorted(items)
        }
        self.out_box.configure(values=events)
        self.in_box.configure(values=tuple(self.targets))
        if outgoing in events:
            self.outgoing.set(outgoing)
        elif self.outgoing.get() not in events:
            self.outgoing.set(owner.active_event if owner.active_event in events else next(iter(events), ""))
        if source in owner.sources:
            self.incoming.set(f"Sound / {source}")
        elif self.incoming.get() not in self.targets:
            destination = next(
                (name for name, target in self.targets.items() if target != ("event", self.outgoing.get())), ""
            )
            self.incoming.set(destination)
        self.append.state(["!disabled" if owner.active_event else "disabled"])
        self.update_fields()

    def update_fields(self):
        target_kind, _ = self.targets.get(self.incoming.get(), (None, None))
        direct = target_kind in ("source", "container")
        units = self.units.get()
        for widget, enabled in (
            (self.fade_field, self.exit_mode.get() == EXIT_MODES[0]),
            (self.offset_field, direct),
            (self.unit_field, direct),
            (self.bpm_field, direct and units != ENTRY_UNITS[0]),
            (self.meter_field, direct and units == ENTRY_UNITS[2]),
        ):
            widget.state(["!disabled" if enabled else "disabled"])
        if direct:
            try:
                delay = transition_delay(self.amount.get(), units, self.bpm.get(), self.meter.get())
            except ValueError:
                self.entry_summary.set("Enter a valid entry offset.")
            else:
                self.entry_summary.set(f"Entry: {delay:g} ms after the transition trigger.")
        elif target_kind == "event":
            self.entry_summary.set("The incoming event starts on the trigger and uses its own playback pre-delay.")
        else:
            self.entry_summary.set("Choose an incoming event, sound, or audio container.")

    def build(self, parent):
        owner = self.owner
        target = self.outgoing.get()
        choice = self.targets.get(self.incoming.get())
        if target not in owner.events or target == parent or choice is None:
            raise ValueError("Choose a separate outgoing event and an incoming destination.")
        kind, name = choice
        if kind == "event" and target == name:
            raise ValueError("Choose different outgoing and incoming events.")
        mode = self.exit_mode.get()
        rows = []
        if mode == EXIT_MODES[1]:
            rows.append({"action": "break", "target": target})
        elif mode in (EXIT_MODES[0], EXIT_MODES[2]):
            length = number(float(self.fade.get()), 0, 600_000, "Fade out") if mode == EXIT_MODES[0] else 0
            rows.append({"action": "stop", "target": target, "fade_ms": length})
        if kind == "event":
            owner.check_nested_event(parent, name)
            rows.append({"event": name})
        else:
            delay = transition_delay(self.amount.get(), self.units.get(), self.bpm.get(), self.meter.get())
            play = {"layers": [{"container": name} if kind == "container" else name]}
            if delay:
                play["start_delay_ms"] = delay
            rows.append(play)
        return rows

    def save(self, new=False):
        owner = self.owner
        try:
            owner.commit()
            name = (
                owner.available_explorer_name(owner.events, "event_transition", numbered=True)
                if new
                else owner.active_event
            )
            if not name:
                raise ValueError("Select the event that should contain this transition.")
            rows = self.build(name)
            if new:
                owner.events[name] = {"actions": rows}
                owner.refresh()
            else:
                owner.events[name]["actions"].extend(rows)
                owner.render_actions()
            owner.select_explorer_item("event", name)
            owner.status.set(f"Authored music transition in {name}.")
        except ValueError as error:
            owner.status.set(str(error))
