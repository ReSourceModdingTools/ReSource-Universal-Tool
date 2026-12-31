"""Selection-aware authoring controls for ReAudition."""

from copy import deepcopy
from pathlib import Path
import tkinter as tk
from tkinter import ttk
import wave

from miles_v40_pack import (
    EFFECT_BUSES,
    PCM_DISTORTION_MODES,
    PCM_DRIVE_DEFAULT_DB,
    PCM_DRIVE_MAX_DB,
    audio_defaults,
    number,
    pcm_info,
    play_with_audio_defaults,
)
from reaudition_tooltips import tip
from reaudition_waveform import BankWaveform

CATEGORIES = ("General", "RTPC", "Routing", "Positioning", "Conversion", "Advanced", "All")
POSITION_MODES = ("2D (Non-positional)", "3D (Emitter position)")
SEND_MODES = ("Follow play action", "2D", "3D")
LOOP_MODES = ("Use container default", "Play once", "Repeat", "Infinite")
PROPERTY_RTPCS = {
    "gain_db": "Action gain (dB)",
    "pitch_st": "Action pitch (semitones)",
    "route_gain_db": "Main route gain (dB)",
    "cutoff": "Distance low-pass (Hz)",
}


def loop_mode_for_plays(plays):
    return LOOP_MODES[0 if plays is None else 3 if plays == "forever" else 1 if plays == 1 else 2]


def plays_from_loop(mode, repeats):
    if mode == LOOP_MODES[0]:
        return None
    if mode == LOOP_MODES[1]:
        return 1
    if mode == LOOP_MODES[3]:
        return "forever"
    if not repeats.isascii() or not repeats.isdecimal() or not 1 <= int(repeats) <= 254:
        raise ValueError("Enter 1 to 254 repeats after the first play.")
    return int(repeats) + 1


class PropertyInspector:
    def __init__(self, owner, parent, colors, dialog):
        self.owner, self.colors, self.dialog = owner, colors, dialog
        self.context = (None, None, None)
        self.sections = []
        self.inputs = {}
        self.overrides = {}
        self.built = None
        self.category = tk.StringVar(value="General")
        self.query = tk.StringVar()
        self.heading = tk.StringVar(value="Properties")
        self.subtitle = tk.StringVar()

        self.notebook = ttk.Notebook(parent, style='Workspace.TNotebook')
        self.notebook.pack(fill=tk.BOTH, expand=True)
        self.waveform_page = ttk.Frame(self.notebook, padding=8)
        self.properties_page = ttk.Frame(self.notebook)
        self.notebook.add(self.waveform_page, text='Waveform')
        self.notebook.add(self.properties_page, text='Properties')
        toolbar = ttk.Frame(self.waveform_page)
        toolbar.pack(fill=tk.X, pady=(0, 6))
        ttk.Button(toolbar, text='Play / Pause', command=owner.toggle_preview).pack(side=tk.LEFT)
        ttk.Button(toolbar, text='Stop', command=owner.stop_active_preview).pack(side=tk.LEFT, padx=5)
        owner.preview_waveform = BankWaveform(
            self.waveform_page, colors, owner.seek_preview_waveform, owner.waveform_executor
        )
        owner.preview_waveform.window.pack(fill=tk.BOTH, expand=True)
        self.notebook.select(self.waveform_page)
        parent = self.properties_page

        header = ttk.Frame(parent, padding=(9, 7, 9, 4))
        header.pack(fill=tk.X)
        ttk.Label(header, textvariable=self.heading, style="Section.TLabel", wraplength=300).pack(anchor="w")
        ttk.Label(header, textvariable=self.subtitle, style="Meta.TLabel").pack(anchor="w", pady=(2, 6))
        labels = ttk.Frame(header)
        labels.pack(fill=tk.X)
        for i, category in enumerate(CATEGORIES):
            row, col = divmod(i, 3)
            ttk.Radiobutton(
                labels,
                text=category,
                value=category,
                variable=self.category,
                style="Inspector.Toolbutton",
                command=self.show_sections,
            ).grid(row=row, column=col, sticky="ew", padx=(0, 3), pady=(0, 3))
            labels.columnconfigure(col, weight=1, uniform="properties")
        search = self.property_search = ttk.Frame(header)
        search.pack(fill=tk.X, pady=(4, 0))
        ttk.Label(search, text="Find property", style="Meta.TLabel").pack(side=tk.LEFT)
        tip(
            ttk.Entry(search, textvariable=self.query, width=15),
            "Find property",
            "Search property groups by control or section name.",
        ).pack(side=tk.LEFT, fill=tk.X, expand=True, padx=6)
        self.apply_button = ttk.Button(search, text="Apply", command=self.apply)
        self.apply_button.pack(side=tk.RIGHT)
        self.query.trace_add("write", lambda *_: self.show_sections())

        self.canvas = tk.Canvas(parent, background=colors["background"], highlightthickness=0, width=390)
        scroll = ttk.Scrollbar(parent, command=self.canvas.yview)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        self.canvas.configure(yscrollcommand=scroll.set)
        self.canvas.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.content = ttk.Frame(self.canvas, padding=(9, 5, 9, 7))
        inside = self.canvas.create_window((0, 0), window=self.content, anchor="nw")
        self.content.bind("<Configure>", lambda _: self.canvas.configure(scrollregion=self.canvas.bbox("all")))
        self.canvas.bind("<Configure>", lambda event: self.canvas.itemconfigure(inside, width=event.width))
        self.placeholder = ttk.Label(self.content, style="Quiet.TLabel", wraplength=300)
        self.forms = ttk.Frame(self.content)
        self.rtpc_page = ttk.Frame(self.content)
        owner.window.bind("<MouseWheel>", self.scroll, add="+")

    def scroll(self, event):
        widget = self.owner.window.winfo_containing(event.x_root, event.y_root)
        if widget is self.canvas or (widget and str(widget).startswith(str(self.content) + ".")):
            self.canvas.yview_scroll(-int(event.delta / 120), "units")
            return "break"

    def set_context(self, kind, name=None, index=None):
        changed = self.context != (kind, name, index)
        self.context = kind, name, index
        if changed:
            self.notebook.select(self.waveform_page)
            if kind in ('source', 'event', 'play'):
                self.owner.preview_waveform.clear(f'Waveform: {name}' if name else 'Waveform')
            if self.category.get() != "RTPC":
                self.category.set("General")
            self.query.set("")
        self.refresh()

    def show(self, category):
        self.notebook.select(self.properties_page)
        self.category.set(category)
        self.query.set("")
        self.show_sections()

    def section(self, category, title):
        panel = ttk.Frame(self.forms, style="Card.TFrame", padding=7)
        title_row = ttk.Frame(panel, style="Card.TFrame")
        title_row.pack(fill=tk.X)
        body = ttk.Frame(panel, style="Card.TFrame")
        expanded = tk.BooleanVar(value=True)

        def unfold():
            if expanded.get():
                body.pack(fill=tk.X, pady=(5, 0))
            else:
                body.pack_forget()

        ttk.Checkbutton(title_row, text=title, variable=expanded, command=unfold, style="Inspector.Toolbutton").pack(
            anchor="w"
        )
        body.columnconfigure(1, weight=1)
        unfold()
        self.sections.append((category, panel, [title]))
        return body

    def field(self, body, key, label, value, options=None, *, editable=False):
        row = body.grid_size()[1]
        ttk.Label(body, text=label, style="Card.TLabel").grid(row=row, column=0, sticky="w", padx=(0, 7), pady=2)
        variable = tk.StringVar(value=value)
        self.inputs[key] = variable
        self.sections[-1][2].append(label)
        widget = (
            ttk.Combobox(
                body, textvariable=variable, values=options, state="normal" if editable else "readonly", width=12
            )
            if options
            else ttk.Entry(body, textvariable=variable, width=12)
        )
        tip(widget, label)
        widget.grid(row=row, column=1, sticky="ew", pady=2)
        widget.bind("<Return>", lambda _: self.apply())
        original = variable.get()
        widget.bind("<Button-3>", lambda event: self.property_menu(event, key, widget, variable, original))
        widget.bind("<Shift-F10>", lambda event: self.property_menu(event, key, widget, variable, original))
        return widget

    def property_menu(self, event, key, widget, value, original):
        owner = self.owner
        if owner.explorer_menu is not None:
            owner.explorer_menu.destroy()
        menu = owner.explorer_menu = owner.menu(widget)
        editable = not widget.instate(("disabled",)) and not widget.instate(("readonly",))
        can_write = tk.NORMAL if editable else tk.DISABLED
        select_command = tk.NORMAL if editable and widget.selection_present() else tk.DISABLED
        menu.add_command(
            label="Revert Edit",
            command=lambda: value.set(original),
            state=tk.NORMAL if not widget.instate(("disabled",)) and value.get() != original else tk.DISABLED,
        )
        menu.add_separator()
        menu.add_command(label="Cut", command=lambda: widget.event_generate("<<Cut>>"), state=select_command)
        menu.add_command(label="Copy", command=lambda: owner.copy_text(value.get()))
        menu.add_command(label="Paste", command=lambda: widget.event_generate("<<Paste>>"), state=can_write)
        menu.add_command(label="Clear", command=lambda: value.set(""), state=can_write)
        for keys, (toggle, update) in self.overrides.items():
            if key in keys:
                menu.add_separator()

                def change_override():
                    toggle.set(not toggle.get())
                    update()

                menu.add_command(
                    label="Inherit from Parent" if toggle.get() else "Override Parent", command=change_override
                )
                break
        kind, _, index = self.context
        if kind == "play" and key in PROPERTY_RTPCS:
            menu.add_separator()
            field = PROPERTY_RTPCS[key]
            menu.add_command(label="Edit Curve", command=lambda: self.open_curve(field, index))
            if key != "cutoff":
                sources = owner.menu(menu)
                for controller in owner.controller_choice.cget("values"):
                    sources.add_command(
                        label=controller,
                        command=lambda controller=controller: self.open_curve(field, index, controller),
                    )
                menu.add_cascade(label="Add RTPC", menu=sources)
        if kind == "play" and key in ("pitch_st", "pitch_random_st"):
            menu.add_command(label="Set Pitch Randomization…", command=lambda: self.randomize_pitch(index))
            menu.add_command(
                label="Disable Pitch Randomization", command=lambda: self.inputs["pitch_random_st"].set("0")
            )
        if event.type == tk.EventType.ButtonPress:
            menu.tk_popup(event.x_root, event.y_root)
        else:
            menu.tk_popup(widget.winfo_rootx(), widget.winfo_rooty() + widget.winfo_height())
        return "break"

    def open_curve(self, field, index, controller=None):
        self.owner.play_index.set(str(index + 1))
        self.owner.show_play_curve(field, controller)

    def randomize_pitch(self, index):
        value = self.inputs["pitch_random_st"]
        fields = [("pitch", "Random pitch range (± semitones)", value.get() or "0", None)]
        result = self.dialog(
            self.owner.window,
            "Pitch Randomization",
            fields,
            lambda values: self.numeric(values["pitch"], 0, 24, "Pitch range"),
        ).result
        if result is not None and self.context[2] == index:
            value.set(str(result))

    def add_override(self, section, label, keys, initial, update):
        toggle = tk.BooleanVar(value=initial)
        button = ttk.Checkbutton(section, text=label, variable=toggle, command=lambda: update(toggle.get()))
        button.grid(row=section.grid_size()[1], columnspan=2, sticky="w", pady=(1, 4))
        tip(button, label, "Enable local settings for this group. Turn it off to inherit from the parent.")
        if keys:
            self.overrides[keys] = toggle, lambda: update(toggle.get())
        return toggle

    def button(self, body, label, command):
        ttk.Button(body, text=label, command=command).grid(row=body.grid_size()[1], columnspan=2, sticky="w", pady=3)
        self.sections[-1][2].append(label)

    def show_sections(self):
        query = self.query.get().strip().casefold()
        category = self.category.get()
        self.forms.pack_forget()
        self.rtpc_page.pack_forget()
        self.placeholder.pack_forget()
        if category == "RTPC":
            self.property_search.pack_forget()
            if self.context[0] == "play":
                self.rtpc_page.pack(fill=tk.X)
            else:
                self.placeholder.configure(text="Select a Play action in the Event Editor to edit its RTPC curves.")
                self.placeholder.pack(anchor="w", pady=8)
        else:
            self.property_search.pack(fill=tk.X, pady=(4, 0))
            visible = []
            for name, panel, labels in self.sections:
                panel.pack_forget()
                if (query and any(query in label.casefold() for label in labels)) or (
                    not query and category in (name, "All")
                ):
                    visible.append(panel)
            if visible:
                self.forms.pack(fill=tk.X)
                for panel in visible:
                    panel.pack(fill=tk.X, pady=(0, 6))
            else:
                label = (
                    "No matching properties."
                    if query
                    else (
                        "Select an audio object, event, or action."
                        if not self.context[0]
                        else "This selection has no properties in this section."
                    )
                )
                self.placeholder.configure(text=label)
                self.placeholder.pack(anchor="w", pady=8)
        self.canvas.yview_moveto(0)

    def record(self):
        owner = self.owner
        kind, name, index = self.context
        if kind in ("folder", "container", "source") and name in owner.explorer_items(kind):
            return owner.audio_properties.get(f"{kind}:{name}", {})
        if name in owner.events:
            event = owner.events[name]
            if kind == "event":
                return event
            if kind in ("play", "control") and index is not None and index < len(event["actions"]):
                return event["actions"][index]
        return None

    def fingerprint(self):
        owner = self.owner
        kind, name, index = self.context
        record = self.record()
        return repr(
            (
                self.context,
                record,
                owner.audio_parents,
                owner.audio_properties,
                sorted(owner.dsp.get("buses", ())),
                sorted(owner.project_controls.get("voices", {}).get("classes", {})),
                owner.sources.get(name) if kind == "source" else None,
                owner.source_processing.get(name) if kind == "source" else None,
                sorted(owner.events) if kind == "control" else None,
            )
        )

    def form_state(self):
        return (
            {key: variable.get() for key, variable in self.inputs.items()},
            {key: toggle.get() for key, (toggle, _) in self.overrides.items()},
        )

    def refresh(self):
        # Update in place: a refresh for the same selection and unchanged data keeps
        # the existing form instead of destroying and recreating every widget.
        try:
            fingerprint = self.fingerprint()
        except (AttributeError, TypeError, KeyError):
            fingerprint = None
        if (
            fingerprint is not None
            and self.built is not None
            and self.built[0] == fingerprint
            and self.built[1] == self.form_state()
        ):
            self.show_sections()
            return
        self.built = None
        for child in self.forms.winfo_children():
            child.destroy()
        self.sections.clear()
        self.inputs.clear()
        self.overrides.clear()
        kind, name, index = self.context
        record = self.record()
        editable = record is not None and (kind != "control" or record.get("action") == "break")
        self.apply_button.state(["!disabled" if editable else "disabled"])
        if record is None:
            self.heading.set("Properties")
            self.subtitle.set("")
        else:
            self.heading.set(name)
            self.subtitle.set(
                {
                    "source": "Sound",
                    "container": "Audio container",
                    "folder": "Audio folder",
                    "event": "Event",
                    "play": f"Play action {index+1 if index is not None else ''}",
                    "control": "Event action",
                }[kind]
            )
            if kind == "control":
                body = self.section("General", "Action")
                target = record.get("event", record.get("target", ""))
                label = record.get("action", "Post Event").replace("_", " ").capitalize()
                ttk.Label(body, text=f"{label} ({target})" if target else label, style="Card.TLabel").grid(sticky="w")
                action = "post" if "event" in record else record.get("action")
                if action == "break":
                    choices = tuple(sorted(event for event in self.owner.events if event != name))
                    self.field(body, "target", "Target event", target, choices)
                    ttk.Label(
                        body,
                        text="Finish the current pass through the active loop.",
                        style="Card.TLabel",
                        wraplength=250,
                    ).grid(columnspan=2, sticky="w")
                elif action in ("post", "stop", "seek", "loop_range"):
                    self.button(body, "Edit Action…", lambda: self.owner.edit_template_action(action, index))
            else:
                self.populate(kind, name, record)
        if fingerprint is not None:
            self.built = fingerprint, self.form_state()
        self.show_sections()

    def populate(self, kind, name, record):
        body = self.section("General", "General")
        self.field(body, "notes", "Notes", record.get("notes", ""))
        if kind == "event":
            self.field(
                body,
                "included",
                "Bank inclusion",
                "Include" if record.get("included", True) else "Exclude",
                ("Include", "Exclude"),
            )
            playback = self.section("Advanced", "Playback")
            self.field(playback, "pre_delay_ms", "Pre-delay (ms)", record.get("pre_delay_ms", 0))
            return
        if kind == "container":
            self.button(body, "Edit Sound Pool…", lambda: self.owner.edit_container(name))
        voice = self.section("General", "Voice")
        volume = record.get("gain_db", -8 if kind == "play" else 0)
        volume_entry = self.field(voice, "gain_db", "Volume (dB)", volume)
        gain = self.inputs["gain_db"]
        fader = ttk.Scale(voice, from_=-96, to=12)
        tip(fader, "Volume (dB)")
        fader.set(volume)

        def set_gain(value):
            gain.set(f"{float(value):.1f}")

        fader.configure(command=set_gain)
        fader.grid(column=1, sticky="ew", pady=(1, 5))

        def update_fader(_):
            try:
                n = self.numeric(gain.get(), -96, 12, "Volume")
            except ValueError:
                return
            fader.configure(command="")
            fader.set(n)
            fader.configure(command=set_gain)

        volume_entry.bind("<FocusOut>", update_fader)
        self.field(voice, "pitch_st", "Pitch (semitones)", record.get("pitch_st", 0))
        if kind == "play":
            self.field(voice, "pitch_random_st", "Pitch variance (± st)", record.get("pitch_random_st", 0))
            self.button(voice, "Automate Pitch", self.owner.show_pitch_curve)

        output = self.section("Routing", "Output bus")
        spec = self.owner.audio_context()
        item = f"{kind}:{name}"

        def inherited(*fields):
            without_local = {key: value for key, value in record.items() if key not in fields}
            if kind == "play":
                return play_with_audio_defaults(spec, without_local)
            return audio_defaults(
                {**spec, "audio_properties": {**spec.get("audio_properties", {}), item: without_local}}, item
            )

        parent_output = inherited("bus", "route_gain_db", "route_gain_rtpc")
        destinations = ("", "0", "2", "23", *sorted(self.owner.dsp["buses"]))

        def update_output(enabled):
            bus_field.state(["!disabled" if enabled else "disabled"])
            gain_field.state(["!disabled" if enabled else "disabled"])

        self.output_override = self.add_override(
            output,
            "Override Parent Output",
            ("bus", "route_gain_db"),
            any(key in record for key in ("bus", "route_gain_db", "route_gain_rtpc")),
            update_output,
        )
        bus_field = self.field(output, "bus", "Destination bus", record.get("bus", ""), destinations, editable=True)
        gain_field = self.field(output, "route_gain_db", "Output gain (dB)", record.get("route_gain_db", ""))
        update_output(self.output_override.get())
        ttk.Label(
            output,
            text=f"Inherited bus: {parent_output.get('bus', 23)}. Blank fields inherit.",
            style="Card.TLabel",
            wraplength=290,
        ).grid(row=output.grid_size()[1], columnspan=2, sticky="w", pady=(4, 0))
        sends = self.section("Routing", "Auxiliary sends")
        self.sends = deepcopy(record.get("sends", []))
        self.inherited_sends = deepcopy(inherited("sends").get("sends", []))
        self.send_override = self.add_override(
            sends, "Override Parent Sends", (), "sends" in record, lambda _: self.render_sends()
        )
        self.send_table = ttk.Treeview(sends, columns=("bus", "gain"), show="headings", selectmode="browse", height=4)
        tip(self.send_table, "Auxiliary sends", "Double-click a send to edit its level and destination.")
        self.send_table.heading("bus", text="Destination", anchor="w")
        self.send_table.heading("gain", text="Level (dB)", anchor="w")
        self.send_table.column("bus", width=172)
        self.send_table.column("gain", width=80, anchor="e")
        self.send_table.grid(row=1, columnspan=2, sticky="ew")
        self.send_table.bind("<Double-1>", lambda _: self.edit_send())
        send_tools = ttk.Frame(sends, style="Card.TFrame")
        send_tools.grid(row=2, columnspan=2, sticky="w", pady=(4, 0))
        self.send_buttons = []
        for label, fn in (
            ("Add…", lambda: self.edit_send(add=True)),
            ("Edit…", self.edit_send),
            ("Remove", self.remove_send),
        ):
            button = ttk.Button(send_tools, text=label, command=fn)
            button.pack(side=tk.LEFT, padx=(0, 3))
            self.send_buttons.append(button)
        self.send_status = ttk.Label(sends, style="Card.TLabel")
        self.send_status.grid(row=3, columnspan=2, sticky="w")
        self.render_sends()

        position = self.section("Positioning", "Spatialization")
        parent_position = inherited("spatial", "force_2d")
        parent_mode = int("spatial" in parent_position)
        mode = 0 if record.get("force_2d") else 1 if "spatial" in record else parent_mode

        def update_position(enabled):
            mode_field.state(["!disabled" if enabled else "disabled"])
            cutoff_field.state(
                ["!disabled" if enabled and self.inputs["mode"].get() == POSITION_MODES[1] else "disabled"]
            )

        self.position_override = self.add_override(
            position,
            "Override Parent Positioning",
            ("mode", "cutoff"),
            "spatial" in record or bool(record.get("force_2d")),
            update_position,
        )
        mode_field = self.field(position, "mode", "Playback mode", POSITION_MODES[mode], POSITION_MODES)
        ttk.Label(position, text=f"Inherited mode: {POSITION_MODES[parent_mode]}", style="Card.TLabel").grid(
            sticky="w", columnspan=2, pady=(4, 0)
        )
        attenuation = self.section("Positioning", "Distance attenuation")
        spatial = record.get("spatial", parent_position.get("spatial", {}))
        cutoff = spatial.get("distance_lowpass_hz")
        cutoff_field = self.field(attenuation, "cutoff", "Near low-pass (Hz)", cutoff[0][1] if cutoff else "")
        mode_field.bind("<<ComboboxSelected>>", lambda _: update_position(self.position_override.get()))
        update_position(self.position_override.get())
        if kind == "play":
            for label, curve in (
                ("Distance Gain Curve", "Distance gain (dB)"),
                ("Distance Low-pass Curve", "Distance low-pass (Hz)"),
                ("Distance Spread Curve", "Distance spread (0 to 1)"),
            ):
                self.button(attenuation, label, lambda curve=curve: self.open_curve(curve, self.context[2]))
            occlusion = self.section("Positioning", "Occlusion")
            self.button(occlusion, "Edit Occlusion Muffle…", self.owner.occlusion_settings)

        advanced = self.section("Advanced", "Voice budget and playback")
        classes = tuple(sorted(self.owner.project_controls["voices"].get("classes", {})))
        self.field(advanced, "priority_class", "Voice class", record.get("priority_class", ""), ("", *classes))
        self.button(advanced, "Manage Voice Classes", self.owner.open_project_controls)
        if kind == "play":
            self.field(advanced, "start_delay_ms", "Start delay (ms)", record.get("start_delay_ms", 0))
            loop = self.section("Advanced", "Looping")
            plays = record.get("plays")
            loop_mode = loop_mode_for_plays(plays)
            mode_box = self.field(loop, "loop_mode", "Playback", loop_mode, LOOP_MODES)
            repeat_field = self.field(
                loop, "repeats", "Repeats after first play", plays - 1 if loop_mode == LOOP_MODES[2] else 1
            )

            def update_loop(_=None):
                repeat_field.state(["!disabled" if self.inputs["loop_mode"].get() == LOOP_MODES[2] else "disabled"])

            mode_box.bind("<<ComboboxSelected>>", update_loop)
            update_loop()

        if kind == "source" and Path(self.owner.sources[name]).suffix.lower() == ".wav":
            conversion = self.section("Conversion", "PCM conversion")
            processing = self.owner.source_processing.get(name, {})
            distortion = PCM_DISTORTION_MODES.get(processing.get("distortion"), "Off")
            tip(
                self.field(conversion, "distortion", "Distortion", distortion, ("Off", *PCM_DISTORTION_MODES.values())),
                "Distortion",
                "Bake soft saturation or hard clipping into the exported WAV.",
            )
            tip(
                self.field(conversion, "drive_db", "Distortion drive (dB)", processing.get("drive_db", "")),
                "Distortion drive",
                f"Boost the level before distortion. Blank uses {PCM_DRIVE_DEFAULT_DB} dB when distortion is on.",
            )
            for key, label in (
                ("peak_dbfs", "Normalize peak (dBFS)"),
                ("lowpass_hz", "Low-pass (Hz)"),
                ("highpass_hz", "High-pass (Hz)"),
                ("fade_in_ms", "Fade in (ms)"),
                ("fade_out_ms", "Fade out (ms)"),
                ("loop_crossfade_ms", "Loop overlap (ms)"),
            ):
                self.field(conversion, key, label, processing.get(key, ""))
            ttk.Label(conversion, text="Blank fields leave that setting unused.", style="Card.TLabel").grid(
                sticky="w", pady=(5, 0)
            )

    def render_sends(self):
        self.send_table.delete(*self.send_table.get_children())
        enabled = self.send_override.get()
        for i, send in enumerate(self.sends if enabled else self.inherited_sends):
            self.send_table.insert(
                "", "end", iid=str(i), values=(send.get("bus", send.get("effect", "")), send.get("gain_db", 0))
            )
        for button in self.send_buttons:
            button.state(["!disabled" if enabled else "disabled"])
        self.send_status.configure(text=f"{len(self.sends)} local sends" if enabled else "Inheriting sends")

    def edit_send(self, add=False):
        current = self.send_table.selection()
        if not self.send_override.get() or not (add or current):
            return
        index = len(self.sends) if add else int(current[0])
        if add and index >= 7:
            self.owner.status.set("Miles supports up to 7 auxiliary sends per play action.")
            return
        row = {} if add else self.sends[index]
        destination = f"Effect: {row['effect']}" if "effect" in row else str(row.get("bus", ""))
        mode = SEND_MODES[0] if "spatial" not in row else SEND_MODES[2 if row["spatial"] else 1]
        fields = [
            ('bus', 'Bus name / number, or stock effect', destination, None),
            ('gain', 'Level (dB)', row.get('gain_db', -12), None),
            ('mode', 'Spatial routing', mode, SEND_MODES),
        ]

        def parse(values):
            result = dict(row)
            result.pop("bus", None)
            result.pop("effect", None)
            target = values["bus"]
            effect = target.removeprefix("Effect: ")
            if effect in EFFECT_BUSES:
                result["effect"] = effect
            else:
                result["bus"] = self.bus_value(target)
            result["gain_db"] = self.numeric(values["gain"], -96, 12, "Send gain")
            result.pop("spatial", None)
            if values["mode"] != SEND_MODES[0]:
                result["spatial"] = values["mode"] == "3D"
            return result

        value = self.dialog(self.owner.window, "Auxiliary Send", fields, parse).result
        if value is not None:
            self.sends[index : index + 1] = [value]
            self.render_sends()

    def remove_send(self):
        selection = self.send_table.selection()
        if selection and self.send_override.get():
            self.sends.pop(int(selection[0]))
            self.render_sends()

    def bus_value(self, input_value):
        if input_value.isascii() and input_value.isdecimal():
            return int(input_value)
        if input_value:
            return input_value
        raise ValueError("Enter an output bus name or number.")

    @staticmethod
    def numeric(value, lower, upper, label):
        try:
            parsed = float(value)
        except ValueError:
            raise ValueError(f"Enter a number for {label}.") from None
        return number(parsed, lower, upper, label)

    def apply(self):
        owner = self.owner
        kind, name, index = self.context
        try:
            owner.commit()
            record = self.record()
            if record is None:
                return
            values = {key: value.get().strip() for key, value in self.inputs.items()}
            if kind == "control":
                if record.get("action") == "break":
                    target = values["target"]
                    if target == name or target not in owner.events:
                        raise ValueError("Choose a separate target event.")
                    owner.events[name]["actions"][index] = {**record, "target": target}
                    owner.render_actions()
                    owner.status.set(f"Break will finish the current pass of {target}.")
                return
            row = deepcopy(record)
            row.pop("notes", None)
            if values["notes"]:
                row["notes"] = values["notes"]
            if kind == "event":
                row["included"] = values["included"] == "Include"
                row["pre_delay_ms"] = self.numeric(values["pre_delay_ms"], 0, 600000, "Pre-delay")
                owner.events[name] = row
            else:
                for key, low, high, label in (
                    ("gain_db", -96, 12, "Volume"),
                    ("pitch_st", -30, 30, "Pitch"),
                    ("route_gain_db", -96, 12, "Output gain"),
                    ("pitch_random_st", 0, 24, "Pitch variance"),
                    ("start_delay_ms", 0, 600000, "Start delay"),
                ):
                    if key in values and (key != "route_gain_db" or self.output_override.get()):
                        row.pop(key, None)
                        if values[key]:
                            row[key] = self.numeric(values[key], low, high, label)
                for key in ("bus", "priority_class"):
                    if key in values and (key != "bus" or self.output_override.get()):
                        row.pop(key, None)
                        if values[key]:
                            value = values[key]
                            if key == "bus":
                                value = self.bus_value(value)
                            row[key] = value
                if not self.output_override.get():
                    for key in ("bus", "route_gain_db", "route_gain_rtpc"):
                        row.pop(key, None)
                if "loop_mode" in values:
                    row.pop("plays", None)
                    if (plays := plays_from_loop(values["loop_mode"], values["repeats"])) is not None:
                        row["plays"] = plays
                row.pop("sends", None)
                if self.send_override.get():
                    row["sends"] = self.sends
                buses = [send.get("bus", EFFECT_BUSES.get(send.get("effect"))) for send in row.get("sends", ())]
                if len({*buses, row.get("bus", 23)}) != len(buses) + 1:
                    raise ValueError("Output and auxiliary sends need distinct destinations.")
                row.pop("force_2d", None)
                if not self.position_override.get() or values["mode"] != POSITION_MODES[1]:
                    row.pop("spatial", None)
                    if self.position_override.get():
                        row["force_2d"] = True
                else:
                    spatial = row.setdefault("spatial", {})
                    existing = record.get("spatial", {}).get("distance_lowpass_hz", [])
                    if values["cutoff"]:
                        cutoff = self.numeric(values["cutoff"], 50, 20000, "Near low-pass")
                        points = deepcopy(existing) or [[0, cutoff]]
                        points[0][1] = cutoff
                        spatial["distance_lowpass_hz"] = points
                    else:
                        spatial.pop("distance_lowpass_hz", None)
                if any((key in row) != (key in record) for key in ("spatial", "force_2d")):
                    row.pop("native_curves", None)  # the curves of the game belong to the positioning it had
                if kind == "play":
                    owner.events[name]["actions"][index] = row
                else:
                    if kind == "source" and "peak_dbfs" in values:
                        conversion = {
                            key: self.numeric(values[key], low, high, key)
                            for key, low, high in (
                                ("peak_dbfs", -60, 0),
                                ("lowpass_hz", 20, 20000),
                                ("highpass_hz", 20, 20000),
                                ("fade_in_ms", 0, 30000),
                                ("fade_out_ms", 0, 30000),
                                ("loop_crossfade_ms", 0, 30000),
                            )
                            if values[key]
                        }
                        if values["distortion"] != "Off":
                            conversion["distortion"] = next(
                                mode for mode, label in PCM_DISTORTION_MODES.items() if label == values["distortion"]
                            )
                            if values["drive_db"]:
                                conversion["drive_db"] = self.numeric(
                                    values["drive_db"], 0, PCM_DRIVE_MAX_DB, "Distortion drive"
                                )
                        pcm_info(Path(owner.sources[name]), conversion)
                        if conversion:
                            owner.source_processing[name] = conversion
                        else:
                            owner.source_processing.pop(name, None)
                    owner.audio_properties[f"{kind}:{name}"] = row
            owner.render_actions()
            self.refresh()
            owner.status.set(f"Properties applied to {name}.")
        except (ValueError, OSError, wave.Error) as error:
            owner.status.set(str(error))
