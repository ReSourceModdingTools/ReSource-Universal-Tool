"""Tk side of the ReAudition action registry: key dispatch, commands, Actions window, command palette."""

import tkinter as tk
from tkinter import filedialog, ttk

import reaudition_actions as ra
from reaudition_actions import CONTEXTS, MOUSE_CONTEXTS, MOUSE_MODS, Registry, chord_from_event

TAG = "RVActions"
TEXT_CLASSES = {"Entry", "TEntry", "Text", "Spinbox", "TSpinbox", "TCombobox"}
# Chords that keep their normal meaning inside text fields.
TEXT_CHORDS = {
    "Ctrl+A",
    "Ctrl+C",
    "Ctrl+X",
    "Ctrl+V",
    "Ctrl+Z",
    "Ctrl+Y",
    "Ctrl+Shift+Z",
    "Ctrl+LeftArrow",
    "Ctrl+RightArrow",
    "Ctrl+Shift+LeftArrow",
    "Ctrl+Shift+RightArrow",
    "Ctrl+Backspace",
    "Ctrl+Delete",
    "Ctrl+Home",
    "Ctrl+End",
    "Ctrl+Shift+Home",
    "Ctrl+Shift+End",
    "Ctrl+Insert",
    "Shift+Insert",
    "Shift+Delete",
    "Ctrl+Enter",
    "Ctrl+Tab",
    "Ctrl+Shift+Tab",
}


def is_typing(widget):
    try:
        cls = widget.winfo_class()
        if cls not in TEXT_CLASSES:
            return False
        if cls == "TCombobox":
            return "readonly" not in widget.state()
        return str(widget.cget("state")) not in ("disabled", "readonly")
    except (tk.TclError, AttributeError):
        return False


def text_allows(chord):
    """True when a chord may run an action while a text field has focus."""
    parts = chord.split("+")
    key, mods = parts[-1], set(parts[:-1])
    if key.startswith("F") and key[1:].isdigit():
        return True
    return bool(mods & {"Ctrl", "Alt"}) and chord not in TEXT_CHORDS


class Dispatcher:
    """Routes key presses to actions. Its bind tag is placed first on focused widgets of the main window
    so actions take precedence over widget bindings; it never fires for other applications because Tk only
    receives keys while ReAudition has keyboard focus."""

    def __init__(self, app, registry, commands):
        self.app, self.registry, self.commands = app, registry, commands
        self.panels = {}  # widget path -> context
        self.capturing = False
        root = app.window
        root.bind_class(TAG, "<KeyPress>", self.key)
        root.bind_all("<FocusIn>", self.focus_in, add="+")
        self.tag(root)

    def register(self, widget, context):
        if widget is not None:
            self.panels[str(widget)] = context

    def tag(self, widget):
        tags = widget.bindtags()
        if TAG not in tags:
            widget.bindtags((TAG, *tags))

    def focus_in(self, event):
        widget = event.widget
        if not isinstance(widget, tk.Misc):
            return
        try:
            if widget.winfo_toplevel() is not self.app.window:
                return
        except (tk.TclError, KeyError):
            return
        self.tag(widget)
        if widget is self.app.window:
            self.registry.reload_if_changed()

    def context_of(self, widget):
        path, best, context = str(widget), -1, "global"
        for panel, name in self.panels.items():
            if (path == panel or path.startswith(panel + ".")) and len(panel) > best:
                best, context = len(panel), name
        return context

    def contexts(self, widget):
        context = self.context_of(widget)
        if context == "global" and widget is self.app.window:
            try:
                hovered = widget.winfo_containing(*widget.winfo_pointerxy())
                if hovered is not None:
                    context = self.context_of(hovered)
            except (tk.TclError, KeyError):
                pass
        return [context, "global"] if context != "global" else ["global"]

    def key(self, event):
        if self.capturing:
            return None
        chord = chord_from_event(event)
        if not chord:
            return None
        widget = event.widget
        if isinstance(widget, tk.Misc) and is_typing(widget) and not text_allows(chord):
            return None
        id = self.registry.lookup(chord, self.contexts(widget))
        if id is None:
            return None
        self.run(id, event, self.context_of(widget))
        return "break"

    def run(self, id, event=None, context=None):
        for step in self.registry.expand(id):
            action = self.registry.actions[step]
            if not action.available:
                self.status(f"{action.label}: {action.note or 'not available yet in ReAudition.'}")
                continue
            try:
                getattr(self.commands, action.handler)(event, context)
            except (ValueError, OSError, tk.TclError) as error:
                self.status(str(error))

    def status(self, text):
        status = getattr(self.app, "status", None)
        if status is not None:
            status.set(text)


class Commands:
    """Action handlers. Each takes (event, context); context is the panel the key was pressed in."""

    def __init__(self, app):
        self.app = app

    # ----- helpers -----
    def status(self, text):
        self.app.status.set(text)

    def source(self):
        wave = getattr(self.app, "source_waveform", None)
        return wave if wave is not None and wave.levels else None

    def bank(self):
        model = getattr(self.app, "preview_waveform", None)
        return model if model is not None and getattr(model, "full_waveform", None) else None

    def waveform_target(self, context):
        """The bank waveform when it has focus or the source editor is empty, else the source editor."""
        bank = self.bank()
        if bank is not None:
            focus = self.app.window.focus_get()
            page = getattr(getattr(self.app, "property_inspector", None), "waveform_page", None)
            if self.source() is None or (focus is not None and page is not None and str(focus).startswith(str(page))):
                return bank
        return self.source()

    def explorer_focused(self, context):
        return context == "explorer"

    # ----- transport -----
    def play_stop(self, event, context):
        self.app.preview_space(event)

    def pause(self, event, context):
        output = getattr(self.app, "preview_output", None)
        if output is not None and getattr(output, "active", False):
            output.toggle()
            self.app.update_preview_state()
        else:
            self.app.toggle_preview()

    def stop(self, event, context):
        self.app.stop_preview()

    def play_from_cursor(self, event, context):
        wave = self.source()
        if wave is not None:
            wave.play()
        else:
            self.app.toggle_preview()

    def scrub_toggle(self, event, context):
        registry = ra.current()
        registry.scrub_mode = not registry.scrub_mode
        self.status("Scrub mode on: dragging the bank waveform scrubs." if registry.scrub_mode else "Scrub mode off.")

    def set_cursor(self, seconds):
        wave = self.source()
        if wave is None:
            raise ValueError("Open an audio source in the waveform editor first.")
        wave.use_position = True
        wave.update_cursor(max(0.0, min(wave.duration, seconds)))
        span = wave.duration / wave.zoom
        if not wave.view_start <= wave.cursor <= wave.view_start + span:
            wave.move_view(wave.cursor - span / 2)

    def go_start(self, event, context):
        self.set_cursor(0)

    def go_end(self, event, context):
        wave = self.source()
        self.set_cursor(wave.duration if wave else 0)

    def reset_loudness(self, event, context):
        self.app.reset_preview_loudness()

    # ----- editing -----
    def nudge(self, seconds):
        wave = self.source()
        self.set_cursor((wave.cursor if wave else 0) + seconds)

    def nudge_left(self, event, context):
        self.nudge(-0.01)

    def nudge_right(self, event, context):
        self.nudge(0.01)

    def nudge_left_coarse(self, event, context):
        self.nudge(-1)

    def nudge_right_coarse(self, event, context):
        self.nudge(1)

    def editable_source(self):
        wave = self.source()
        if wave is None or wave.apply_button.instate(("disabled",)):
            raise ValueError("Fades need an editable PCM source in the waveform editor.")
        return wave

    def fade_in_to_cursor(self, event, context):
        wave = self.editable_source()
        length = max(0.0, wave.cursor - wave.fade_seconds("loop_crossfade_ms"))
        wave.fades["fade_in_ms"].set(f"{length * 1000:.2f}")
        wave.apply()

    def fade_out_to_cursor(self, event, context):
        wave = self.editable_source()
        wave.fades["fade_out_ms"].set(f"{max(0.0, wave.duration - wave.cursor) * 1000:.2f}")
        wave.apply()

    def clear_fades(self, event, context):
        wave = self.editable_source()
        for key in ("fade_in_ms", "fade_out_ms"):
            wave.fades[key].set("0")
        wave.apply()

    def reverse(self, event, context):
        model = getattr(self.app, "preview_waveform", None)
        if model is None:
            raise ValueError("No waveform to reverse.")
        model.reverse_enabled.set(not model.reverse_enabled.get())
        model.options_changed()
        self.status("Reverse audition " + ("on." if model.reverse_enabled.get() else "off."))

    def toggle_loop(self, event, context):
        target = self.waveform_target(context)
        if target is None:
            raise ValueError("Open a waveform to loop.")
        target.loop_enabled.set(not target.loop_enabled.get())
        if target is self.source():
            if target.loop_button.instate(("disabled",)):
                target.loop_enabled.set(False)
                raise ValueError("Looping needs a PCM source.")
            target.toggle_loop()
        else:
            target.options_changed()

    def loop_selection(self, event, context):
        bank = self.bank()
        if bank is not None and bank.selection:
            bank.loop_enabled.set(True)
            bank.options_changed()
            return
        wave = self.source()
        if wave is None or wave.loop_button.instate(("disabled",)):
            raise ValueError("Select a range in the bank waveform first.")
        wave.loop_enabled.set(True)
        wave.toggle_loop()

    def loop_edge_to_cursor(self, index):
        wave = self.source()
        if wave is None or not wave.rate:
            raise ValueError("Open a PCM source in the waveform editor first.")
        wave.loop_markers[index] = wave.cursor
        if wave.loop_markers[0] >= wave.loop_markers[1]:
            wave.loop_markers[1 - index] = wave.duration if index == 0 else 0.0
        wave.clamp_loop_region()
        wave.loop_regions[wave.path] = tuple(wave.loop_markers)
        wave.draw()

    def loop_in_to_cursor(self, event, context):
        self.loop_edge_to_cursor(0)

    def loop_out_to_cursor(self, event, context):
        self.loop_edge_to_cursor(1)

    def tree_for(self, context):
        if context == "dsp":
            return self.app.dsp_table
        if context == "lanes":
            return self.app.action_table
        return self.app.explorer

    @staticmethod
    def need(context, allowed, what):
        if context not in allowed:
            names = {"explorer": "the explorer", "lanes": "event actions", "dsp": "the DSP rack"}
            raise ValueError(f"{what}: focus {' or '.join(names[c] for c in allowed)} first.")

    def copy(self, event, context):
        self.need(context, ("explorer", "lanes", "dsp"), "Copy")
        if context == "dsp":
            self.app.copy_dsp_effect()
        elif context == "lanes":
            if not self.app.active_event:
                raise ValueError("Open an event first.")
            self.app.copy_event_actions(self.app.active_event)
        else:
            self.app.copy_explorer_name()

    def cut(self, event, context):
        self.need(context, ("dsp",), "Cut")
        self.app.copy_dsp_effect(cut=True)

    def paste(self, event, context):
        self.need(context, ("explorer", "lanes", "dsp"), "Paste")
        if context == "dsp":
            self.app.paste_dsp_effect()
        else:
            self.app.paste_event_actions()

    def delete(self, event, context):
        self.need(context, ("explorer", "lanes", "dsp"), "Delete")
        if context == "dsp":
            self.app.remove_dsp_effect()
        elif context == "lanes":
            self.app.remove_event_action()
        else:
            self.app.remove_explorer_selection()

    def duplicate(self, event, context):
        self.need(context, ("explorer",), "Duplicate")
        self.app.duplicate_explorer_item()

    def rename(self, event, context):
        self.need(context, ("explorer",), "Rename")
        self.app.rename_explorer_item()

    def properties(self, event, context):
        inspector = self.app.property_inspector
        inspector.notebook.select(inspector.properties_page)
        for widget in self.walk(inspector.properties_page):
            if widget.winfo_class() in TEXT_CLASSES and widget.winfo_viewable():
                widget.focus_set()
                return

    def properties_apply(self, event, context):
        self.app.property_inspector.apply()

    def properties_find(self, event, context):
        inspector = self.app.property_inspector
        inspector.notebook.select(inspector.properties_page)
        for widget in self.walk(inspector.properties_page):
            if widget.winfo_class() == "TEntry" and str(widget.cget("textvariable")) == str(inspector.query):
                widget.focus_set()
                widget.select_range(0, tk.END)
                return

    @staticmethod
    def walk(widget):
        for child in widget.winfo_children():
            yield child
            yield from Commands.walk(child)

    def move_up(self, event, context):
        self.need(context, ("lanes", "dsp"), "Move")
        (self.app.move_dsp_effect if context == "dsp" else self.app.move_event_action)(-1)

    def move_down(self, event, context):
        self.need(context, ("lanes", "dsp"), "Move")
        (self.app.move_dsp_effect if context == "dsp" else self.app.move_event_action)(1)

    # ----- selection -----
    def select_all(self, event, context):
        bank = self.bank()
        if bank is None:
            raise ValueError("Select all works on the bank waveform.")
        bank.selection = (0.0, bank.duration)
        bank.draw()

    def select_none(self, event, context):
        bank = self.bank()
        if bank is not None and bank.selection:
            bank.clear_selection()
            return
        if context in ("explorer", "lanes", "dsp"):
            tree = self.tree_for(context)
            tree.selection_remove(tree.selection())

    def step_selection(self, context, forward):
        self.need(context, ("explorer", "lanes", "dsp"), "Select next/previous")
        tree = self.tree_for(context)
        current = tree.focus() or (tree.selection() or ("",))[0]

        def flat(parent=""):
            for item in tree.get_children(parent):
                yield item
                if tree.item(item, "open"):
                    yield from flat(item)

        items = list(flat())
        if not items:
            return
        index = items.index(current) if current in items else (-1 if forward else len(items))
        target = items[max(0, min(len(items) - 1, index + (1 if forward else -1)))]
        tree.selection_set(target)
        tree.focus(target)
        tree.see(target)

    def select_next(self, event, context):
        self.step_selection(context, True)

    def select_prev(self, event, context):
        self.step_selection(context, False)

    # ----- view -----
    def zoom(self, factor, context):
        target = self.waveform_target(context)
        if target is None:
            raise ValueError("Open a waveform to zoom.")
        if factor is None:
            if target is self.source():
                target.scale_zoom(1 / target.zoom)
            else:
                target.fit_waveform()
        else:
            target.scale_zoom(factor)

    def zoom_in(self, event, context):
        self.zoom(2, context)

    def zoom_out(self, event, context):
        self.zoom(0.5, context)

    def zoom_fit(self, event, context):
        self.zoom(None, context)

    def navigate(self, label):
        button = self.app.navigation_buttons.get(label)
        if button is None:
            raise ValueError(f"No {label} view.")
        button.invoke()

    def view_studio(self, event, context):
        self.navigate("Authoring")

    def view_mix(self, event, context):
        self.navigate("Mixer")

    def view_hierarchy(self, event, context):
        self.navigate("Hierarchy")

    def view_routing(self, event, context):
        self.navigate("Routing Matrix")

    def view_bank_browser(self, event, context):
        self.navigate("Bank Browser")

    def view_apex_live(self, event, context):
        self.navigate("Live Apex Testing")

    def tab(self, key):
        self.app.show_authoring()
        page = self.app.workspace_pages[key]
        page.master.select(page)

    def tab_events(self, event, context):
        self.tab("events")

    def tab_dsp(self, event, context):
        self.tab("dsp")

    def tab_controls(self, event, context):
        self.tab("controls")

    def tab_transitions(self, event, context):
        self.tab("transitions")

    def tab_bank(self, event, context):
        self.tab("bank")

    def mixer_dock(self, event, context):
        mixer = getattr(self.app, "mixer", None)
        if mixer is None:
            raise ValueError("Open the mixer first.")
        mixer.toggle_dock()

    def find(self, event, context):
        search = getattr(self.app, "explorer_search", None)
        if search is None:
            raise ValueError("No explorer search field.")
        self.app.show_authoring()
        search.focus_set()
        search.select_range(0, tk.END)

    def palette(self, event, context):
        open_palette(self.app)

    def actions_window(self, event, context):
        open_actions_window(self.app)

    # ----- project and authoring -----
    def open(self, event, context):
        self.app.open()

    def save(self, event, context):
        self.app.save()

    def save_as(self, event, context):
        self.app.save(save_as=True)

    def validate(self, event, context):
        self.app.validate_bank()

    def export(self, event, context):
        self.app.export()

    def open_export(self, event, context):
        self.app.open_last_export()

    def add_event(self, event, context):
        self.app.add_event()

    def add_source(self, event, context):
        self.app.add_source()

    def copy_name(self, event, context):
        self.app.copy_explorer_name()

    def open_folder(self, event, context):
        selected = self.app.explorer.selection()
        if not selected:
            raise ValueError("Select an audio source in the explorer.")
        kind, name = self.app.explorer_item()
        if kind != "source":
            raise ValueError("Select an audio source in the explorer.")
        self.app.open_source_folder(name)

    def add_play(self, event, context):
        self.app.add_play()

    def add_layer(self, event, context):
        self.app.add_layer()

    def add_reverb(self, event, context):
        self.app.add_reverb()

    def action_editor(self, event, context):
        self.app.show_action_json.set(not self.app.show_action_json.get())
        self.app.toggle_action_editor()

    def dsp_editor(self, event, context):
        variable = getattr(self.app, "show_dsp_json", None)
        if variable is not None:
            variable.set(not variable.get())
        self.app.toggle_dsp_editor()

    def dsp_add(self, event, context):
        table = self.app.dsp_table
        menu = self.app.dsp_add_menu(table)
        menu.tk_popup(table.winfo_rootx() + 24, table.winfo_rooty() + 24)


# ---------------------------------------------------------------------------------------------- UI


class ActionsPanel:
    """REAPER-style action list: search, bindings, capture with conflict resolution, presets,
    custom actions and mouse modifiers. Built inside any parent so it can be tested headlessly."""

    def __init__(self, parent, registry, dispatcher=None, *, ask_file=None):
        self.registry, self.dispatcher = registry, dispatcher
        self.ask_file = ask_file or self.default_ask_file
        self.frame = ttk.Frame(parent, padding=8)
        self.message = tk.StringVar()
        self.pending = None  # (action id, chord, mode) awaiting conflict resolution
        tabs = self.tabs = ttk.Notebook(self.frame)
        tabs.pack(fill=tk.BOTH, expand=True)
        self.build_actions(tabs)
        self.build_custom(tabs)
        self.build_mouse(tabs)
        ttk.Label(self.frame, textvariable=self.message, wraplength=760, justify=tk.LEFT).pack(fill=tk.X, pady=(6, 0))
        registry.listeners.append(self.refresh_all)
        self.refresh_all()

    def destroy(self):
        if self.refresh_all in self.registry.listeners:
            self.registry.listeners.remove(self.refresh_all)

    # ----- actions tab -----
    def build_actions(self, tabs):
        page = ttk.Frame(tabs, padding=6)
        tabs.add(page, text="Actions")
        top = ttk.Frame(page)
        top.pack(fill=tk.X)
        self.search = tk.StringVar()
        self.search.trace_add("write", lambda *_: self.refresh())
        entry = ttk.Entry(top, textvariable=self.search, width=34)
        entry.pack(side=tk.LEFT)
        self.search_entry = entry
        self.context_filter = tk.StringVar(value="All contexts")
        context = ttk.Combobox(
            top,
            textvariable=self.context_filter,
            state="readonly",
            width=20,
            values=["All contexts", *CONTEXTS.values()],
        )
        context.pack(side=tk.LEFT, padx=(6, 0))
        context.bind("<<ComboboxSelected>>", lambda _: self.refresh())
        self.preset = tk.StringVar(value=self.registry.preset)
        preset = ttk.Combobox(
            top, textvariable=self.preset, state="readonly", width=20, values=list(self.registry.presets())
        )
        preset.pack(side=tk.LEFT, padx=(6, 0))
        preset.bind("<<ComboboxSelected>>", lambda _: self.apply_preset(self.preset.get()))
        for text, command in (
            ("Import...", self.import_template),
            ("Export...", self.export_template),
            ("Reset all", self.reset_all),
        ):
            ttk.Button(top, text=text, command=command).pack(side=tk.RIGHT, padx=(6, 0))
        columns = ("action", "category", "context", "shortcuts", "state")
        tree = self.tree = ttk.Treeview(page, columns=columns, show="headings", selectmode="browse", height=16)
        for column, text, width in (
            ("action", "Action", 280),
            ("category", "Category", 100),
            ("context", "Context", 140),
            ("shortcuts", "Shortcuts", 200),
            ("state", "", 110),
        ):
            tree.heading(column, text=text)
            tree.column(column, width=width, stretch=column in ("action", "shortcuts"))
        tree.pack(fill=tk.BOTH, expand=True, pady=6)
        tree.bind("<<TreeviewSelect>>", lambda _: self.selection_changed())
        tree.bind("<Double-1>", lambda _: self.start_capture("add"))
        bottom = ttk.Frame(page)
        bottom.pack(fill=tk.X)
        for text, command in (
            ("Add shortcut", lambda: self.start_capture("add")),
            ("Replace", lambda: self.start_capture("replace")),
            ("Remove", self.remove_selected_binding),
            ("Reset action", self.reset_action),
            ("Run", self.run_selected),
        ):
            ttk.Button(bottom, text=text, command=command).pack(side=tk.LEFT, padx=(0, 6))
        self.binding_choice = tk.StringVar()
        self.binding_box = ttk.Combobox(bottom, textvariable=self.binding_choice, state="readonly", width=18)
        self.binding_box.pack(side=tk.LEFT)
        self.capture_label = ttk.Label(bottom, text="", width=34)
        self.capture_label.pack(side=tk.LEFT, padx=(6, 0))
        self.capture_label.bind("<KeyPress>", self.capture_key)
        self.capture_label.bind("<FocusOut>", lambda _: self.stop_capture())
        conflict = self.conflict_bar = ttk.Frame(page)
        self.conflict_text = tk.StringVar()
        ttk.Label(conflict, textvariable=self.conflict_text).pack(side=tk.LEFT)
        for text, choice in (("Reassign", "steal"), ("Keep both", "both"), ("Cancel", "cancel")):
            ttk.Button(conflict, text=text, command=lambda c=choice: self.resolve(c)).pack(side=tk.RIGHT, padx=(6, 0))

    def matches(self, action, query):
        if not query:
            return True
        text = " ".join(
            (action.id, action.label, action.category, CONTEXTS.get(action.context, ""), self.registry.label(action.id))
        ).casefold()
        return all(part in text for part in query.casefold().split())

    def refresh(self):
        selected = self.selected()
        query = self.search.get().strip()
        context = self.context_filter.get()
        self.tree.delete(*self.tree.get_children())
        conflicted = {id for pair in self.registry.all_conflicts() for id in pair}
        for action in self.registry.ordered():
            if context != "All contexts" and CONTEXTS.get(action.context) != context:
                continue
            if not self.matches(action, query):
                continue
            state = (
                "conflict"
                if action.id in conflicted
                else (
                    "custom"
                    if action.custom
                    else (
                        "not available"
                        if not action.available
                        else "changed" if self.registry.bindings(action.id) != self.registry.base(action.id) else ""
                    )
                )
            )
            self.tree.insert(
                "",
                tk.END,
                iid=action.id,
                values=(
                    action.label,
                    action.category,
                    CONTEXTS.get(action.context, action.context),
                    self.registry.label(action.id),
                    state,
                ),
            )
        if selected and self.tree.exists(selected):
            self.tree.selection_set(selected)
            self.tree.see(selected)
        self.selection_changed()

    def refresh_all(self):
        self.preset.set(self.registry.preset)
        self.refresh()
        self.refresh_custom()
        self.refresh_mouse()

    def selected(self):
        selection = self.tree.selection()
        return selection[0] if selection else None

    def selection_changed(self):
        id = self.selected()
        chords = self.registry.bindings(id) if id else []
        self.binding_box.configure(values=chords)
        self.binding_choice.set(chords[0] if chords else "")
        if id:
            action = self.registry.actions[id]
            if not action.available:
                self.message.set(action.note)

    def start_capture(self, mode):
        id = self.selected()
        if not id:
            self.message.set("Select an action first.")
            return
        self.capture_mode = mode
        self.capture_label.configure(text="Press a shortcut (Esc cancels)", takefocus=True)
        if self.dispatcher is not None:
            self.dispatcher.capturing = True
        self.capture_label.focus_set()

    def stop_capture(self):
        if self.dispatcher is not None:
            self.dispatcher.capturing = False
        self.capture_label.configure(text="")

    def capture_key(self, event):
        if event.keysym == "Escape" and not (event.state & 0x5):
            self.stop_capture()
            return "break"
        chord = chord_from_event(event)
        if not chord:
            return "break"  # modifier still being held
        self.stop_capture()
        self.offer(self.selected(), chord, self.capture_mode)
        return "break"

    def offer(self, id, chord, mode="add"):
        """Binds chord to id, or asks how to resolve a conflict. Returns the conflicting action ids."""
        others = self.registry.conflicts(id, chord)
        if others:
            self.pending = (id, chord, mode)
            names = ", ".join(
                f"{self.registry.actions[o].label} ({CONTEXTS[self.registry.actions[o].context]})" for o in others
            )
            self.conflict_text.set(f"{chord} is already used by {names}.")
            self.conflict_bar.pack(fill=tk.X, pady=(6, 0))
            return others
        self.bind(id, chord, mode, steal=False)
        return []

    def resolve(self, choice):
        pending, self.pending = self.pending, None
        self.conflict_bar.pack_forget()
        if pending and choice != "cancel":
            id, chord, mode = pending
            self.bind(id, chord, mode, steal=choice == "steal")
        elif pending:
            self.message.set("Shortcut not changed.")

    def bind(self, id, chord, mode, steal):
        call = self.registry.replace_binding if mode == "replace" else self.registry.add_binding
        error = call(id, chord, steal=steal)
        self.message.set(error or f"{chord} bound to {self.registry.actions[id].label}.")
        self.save()

    def remove_selected_binding(self):
        id, chord = self.selected(), self.binding_choice.get()
        if id and chord:
            self.registry.remove_binding(id, chord)
            self.message.set(f"Removed {chord}.")
            self.save()

    def reset_action(self):
        id = self.selected()
        if id:
            self.registry.reset(id)
            self.save()

    def reset_all(self):
        self.registry.reset_all()
        self.message.set("All ReAudition shortcuts and mouse modifiers reset to defaults.")
        self.save()

    def apply_preset(self, name):
        self.registry.apply_preset(name)
        self.message.set(f"Preset {name} applied.")
        self.save()

    def run_selected(self):
        id = self.selected()
        if id and self.dispatcher is not None:
            self.dispatcher.run(id)

    def save(self):
        error = self.registry.save() if self.registry.path else ""
        if error:
            self.message.set(error)

    @staticmethod
    def default_ask_file(save):
        options = dict(filetypes=(("Keybinding presets", "*.json"), ("All files", "*.*")), defaultextension=".json")
        return filedialog.asksaveasfilename(**options) if save else filedialog.askopenfilename(**options)

    def export_template(self):
        path = self.ask_file(True)
        if path:
            error = self.registry.export_template(path, self.registry.preset)
            self.message.set(error or f"Exported to {path}.")

    def import_template(self, path=None):
        path = path or self.ask_file(False)
        if not path:
            return None
        report = self.registry.import_template(path)
        if not report.ok:
            self.message.set(report.error)
            return report
        text = f"Imported {report.applied} bindings."
        for title, items in (("Unknown", report.unknown), ("Invalid", report.invalid), ("Conflicts", report.conflicts)):
            if items:
                text += f" {title}: {', '.join(items[:6])}{'...' if len(items) > 6 else ''}."
        self.message.set(text)
        self.save()
        return report

    # ----- custom actions tab -----
    def build_custom(self, tabs):
        page = ttk.Frame(tabs, padding=6)
        tabs.add(page, text="Custom actions")
        left = ttk.Frame(page)
        left.pack(side=tk.LEFT, fill=tk.Y)
        self.custom_list = tk.Listbox(left, width=30, height=14, exportselection=False)
        self.custom_list.pack(fill=tk.Y, expand=True)
        self.custom_list.bind("<<ListboxSelect>>", lambda _: self.load_custom())
        row = ttk.Frame(left)
        row.pack(fill=tk.X, pady=(6, 0))
        ttk.Button(row, text="New", command=self.new_custom).pack(side=tk.LEFT)
        ttk.Button(row, text="Delete", command=self.delete_custom).pack(side=tk.LEFT, padx=(6, 0))
        right = ttk.Frame(page)
        right.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=(10, 0))
        self.custom_name = tk.StringVar()
        self.custom_context = tk.StringVar(value=CONTEXTS["global"])
        form = ttk.Frame(right)
        form.pack(fill=tk.X)
        ttk.Label(form, text="Name").grid(row=0, column=0, sticky=tk.W)
        ttk.Entry(form, textvariable=self.custom_name, width=34).grid(row=0, column=1, sticky=tk.W)
        ttk.Label(form, text="Context").grid(row=1, column=0, sticky=tk.W)
        ttk.Combobox(
            form, textvariable=self.custom_context, state="readonly", values=list(CONTEXTS.values()), width=24
        ).grid(row=1, column=1, sticky=tk.W, pady=(4, 0))
        self.steps = tk.Listbox(right, height=9, exportselection=False)
        self.steps.pack(fill=tk.BOTH, expand=True, pady=6)
        self.step_choice = tk.StringVar()
        picker = ttk.Frame(right)
        picker.pack(fill=tk.X)
        self.step_box = ttk.Combobox(picker, textvariable=self.step_choice, width=44)
        self.step_box.pack(side=tk.LEFT)
        for text, command in (
            ("Add step", self.add_step),
            ("Remove", self.remove_step),
            ("Up", lambda: self.move_step(-1)),
            ("Down", lambda: self.move_step(1)),
        ):
            ttk.Button(picker, text=text, command=command).pack(side=tk.LEFT, padx=(6, 0))
        ttk.Button(right, text="Save custom action", command=self.save_custom).pack(anchor=tk.W, pady=(6, 0))
        self.step_ids = []
        self.editing_custom = None

    def step_label(self, id):
        action = self.registry.actions.get(id)
        return f"{action.label}  [{id}]" if action else id

    def refresh_custom(self):
        self.customs = [a for a in self.registry.ordered() if a.custom]
        self.custom_list.delete(0, tk.END)
        for action in self.customs:
            self.custom_list.insert(tk.END, f"{action.label} ({self.registry.label(action.id)})")
        self.step_box.configure(
            values=[self.step_label(a.id) for a in self.registry.ordered() if a.id != self.editing_custom]
        )

    def new_custom(self):
        self.editing_custom = None
        self.custom_name.set("")
        self.custom_context.set(CONTEXTS["global"])
        self.step_ids = []
        self.render_steps()

    def load_custom(self):
        selection = self.custom_list.curselection()
        if not selection:
            return
        action = self.customs[selection[0]]
        self.editing_custom = action.id
        self.custom_name.set(action.label)
        self.custom_context.set(CONTEXTS[action.context])
        self.step_ids = list(action.steps)
        self.render_steps()

    def render_steps(self):
        self.steps.delete(0, tk.END)
        for id in self.step_ids:
            self.steps.insert(tk.END, self.step_label(id))

    def add_step(self):
        text = self.step_choice.get()
        id = text.rsplit("[", 1)[-1].rstrip("]") if "[" in text else text.strip()
        if id not in self.registry.actions:
            self.message.set("Choose an action from the list.")
            return
        self.step_ids.append(id)
        self.render_steps()

    def remove_step(self):
        for index in reversed(self.steps.curselection()):
            del self.step_ids[index]
        self.render_steps()

    def move_step(self, direction):
        selection = self.steps.curselection()
        if not selection:
            return
        index = selection[0]
        target = index + direction
        if 0 <= target < len(self.step_ids):
            self.step_ids[index], self.step_ids[target] = self.step_ids[target], self.step_ids[index]
            self.render_steps()
            self.steps.selection_set(target)

    def save_custom(self):
        context = next((k for k, v in CONTEXTS.items() if v == self.custom_context.get()), "global")
        id, error = self.registry.add_custom(self.custom_name.get(), self.step_ids, context, id=self.editing_custom)
        if error:
            self.message.set(error)
            return None
        self.editing_custom = id
        self.message.set(f"Saved {self.custom_name.get()}. Bind it on the Actions tab.")
        self.save()
        return id

    def delete_custom(self):
        selection = self.custom_list.curselection()
        if selection:
            self.registry.remove_custom(self.customs[selection[0]].id)
            self.new_custom()
            self.save()

    # ----- mouse modifiers tab -----
    def build_mouse(self, tabs):
        page = ttk.Frame(tabs, padding=6)
        tabs.add(page, text="Mouse modifiers")
        columns = ("context", "gesture", "mods", "behavior", "state")
        tree = self.mouse_tree = ttk.Treeview(page, columns=columns, show="headings", selectmode="browse", height=14)
        for column, text, width in (
            ("context", "Context", 190),
            ("gesture", "Gesture", 90),
            ("mods", "Modifiers", 110),
            ("behavior", "Behavior", 260),
            ("state", "", 110),
        ):
            tree.heading(column, text=text)
            tree.column(column, width=width, stretch=column == "behavior")
        tree.pack(fill=tk.BOTH, expand=True)
        tree.bind("<<TreeviewSelect>>", lambda _: self.mouse_selected())
        row = ttk.Frame(page)
        row.pack(fill=tk.X, pady=(6, 0))
        self.mouse_mods = tk.StringVar()
        self.mouse_behavior = tk.StringVar()
        ttk.Label(row, text="Modifiers").pack(side=tk.LEFT)
        ttk.Combobox(
            row, textvariable=self.mouse_mods, state="readonly", width=16, values=[m or "(none)" for m in MOUSE_MODS]
        ).pack(side=tk.LEFT, padx=(4, 8))
        self.behavior_box = ttk.Combobox(row, textvariable=self.mouse_behavior, state="readonly", width=34)
        self.behavior_box.pack(side=tk.LEFT)
        ttk.Button(row, text="Set", command=self.set_mouse).pack(side=tk.LEFT, padx=(6, 0))
        ttk.Button(row, text="Reset row", command=self.reset_mouse_row).pack(side=tk.LEFT, padx=(6, 0))

    def refresh_mouse(self):
        selected = self.mouse_tree.selection()
        self.mouse_tree.delete(*self.mouse_tree.get_children())
        for context, mods, behavior, overridden in self.registry.mouse_table():
            iid = f"{context[0]}|{mods}"
            state = "not available" if not context[3] else "changed" if overridden else ""
            self.mouse_tree.insert(
                "",
                tk.END,
                iid=iid,
                values=(context[1], context[2], mods or "(none)", context[4].get(behavior, behavior), state),
            )
        if selected and self.mouse_tree.exists(selected[0]):
            self.mouse_tree.selection_set(selected[0])

    def mouse_context(self):
        selection = self.mouse_tree.selection()
        if not selection:
            return None, ""
        context_id, mods = selection[0].split("|", 1)
        return next(c for c in MOUSE_CONTEXTS if c[0] == context_id), mods

    def mouse_selected(self):
        context, mods = self.mouse_context()
        if context is None:
            return
        self.behavior_box.configure(values=list(context[4].values()))
        self.mouse_mods.set(mods or "(none)")
        self.mouse_behavior.set(context[4].get(self.registry.mouse_behavior(context[0], mods), ""))
        if not context[3]:
            self.message.set(ra.LANES_NOTE)

    def set_mouse(self):
        context, _ = self.mouse_context()
        if context is None:
            self.message.set("Select a mouse context row first.")
            return
        mods = "" if self.mouse_mods.get() == "(none)" else self.mouse_mods.get()
        behavior = next((k for k, v in context[4].items() if v == self.mouse_behavior.get()), None)
        error = self.registry.set_mouse(context[0], mods, behavior)
        self.message.set(error or f"{context[1]}, {mods or 'no modifier'}: {self.mouse_behavior.get()}.")
        self.save()

    def reset_mouse_row(self):
        context, mods = self.mouse_context()
        if context is not None:
            self.registry.reset_mouse(context[0], mods)
            self.save()


class CommandPalette:
    """Type to find any action; Enter runs it."""

    def __init__(self, parent, registry, dispatcher, on_close=None):
        self.registry, self.dispatcher, self.on_close = registry, dispatcher, on_close
        self.frame = ttk.Frame(parent, padding=6)
        self.query = tk.StringVar()
        self.query.trace_add("write", lambda *_: self.refresh())
        self.entry = ttk.Entry(self.frame, textvariable=self.query, width=60)
        self.entry.pack(fill=tk.X)
        self.list = tk.Listbox(self.frame, height=14, exportselection=False)
        self.list.pack(fill=tk.BOTH, expand=True, pady=(6, 0))
        for widget in (self.entry, self.list):
            widget.bind("<Return>", lambda _: self.run() or "break")
            widget.bind("<Escape>", lambda _: self.close() or "break")
        self.entry.bind("<Down>", lambda _: self.step(1) or "break")
        self.entry.bind("<Up>", lambda _: self.step(-1) or "break")
        self.list.bind("<Double-1>", lambda _: self.run())
        self.refresh()

    def refresh(self):
        query = self.query.get().casefold().split()
        self.ids = []
        self.list.delete(0, tk.END)
        for action in self.registry.ordered():
            text = f"{action.category}: {action.label}"
            haystack = f"{text} {action.id} {self.registry.label(action.id)}".casefold()
            if all(part in haystack for part in query):
                keys = ", ".join(self.registry.bindings(action.id))
                self.ids.append(action.id)
                self.list.insert(tk.END, f"{text}    {keys}" if keys else text)
        if self.ids:
            self.list.selection_set(0)

    def step(self, direction):
        current = (self.list.curselection() or (0,))[0]
        target = max(0, min(len(self.ids) - 1, current + direction))
        self.list.selection_clear(0, tk.END)
        self.list.selection_set(target)
        self.list.see(target)

    def run(self):
        selection = self.list.curselection()
        if not selection or not self.ids:
            return None
        id = self.ids[selection[0]]
        self.close()
        self.dispatcher.run(id)
        return id

    def close(self):
        if self.on_close:
            self.on_close()


def _toplevel(app, title, attribute):
    existing = getattr(app, attribute, None)
    if existing is not None and existing.winfo_exists():
        existing.deiconify()
        existing.lift()
        return None
    window = tk.Toplevel(app.window)
    window.title(title)
    window.transient(app.window)
    setattr(app, attribute, window)
    return window


def open_actions_window(app):
    window = _toplevel(app, "ReAudition actions and shortcuts", "actions_window")
    if window is None:
        return
    app.action_registry.reload_if_changed()
    panel = ActionsPanel(window, app.action_registry, app.action_dispatcher)
    panel.frame.pack(fill=tk.BOTH, expand=True)
    window.protocol("WM_DELETE_WINDOW", lambda: (panel.destroy(), window.destroy()))
    window.geometry("900x560")
    panel.search_entry.focus_set()


def open_palette(app):
    window = _toplevel(app, "Command palette", "palette_window")
    if window is None:
        return
    palette = CommandPalette(window, app.action_registry, app.action_dispatcher, on_close=window.destroy)
    palette.frame.pack(fill=tk.BOTH, expand=True)
    palette.entry.focus_set()


def install(app, path=None):
    """Creates the registry, loads the shared keybindings file and starts dispatching keys."""
    registry = Registry(path or ra.default_file())
    if registry.path and not registry.path.exists():
        registry.save()  # publish the catalog so RUT's settings page can list ReAudition actions
    elif registry.path:
        section_catalog = {
            a["id"]
            for a in registry.read_file().get(ra.SECTION, {}).get("catalog", [])
            if isinstance(a, dict) and "id" in a
        }
        if section_catalog != set(registry.actions):
            registry.save()
    ra._current = registry
    commands = Commands(app)
    dispatcher = Dispatcher(app, registry, commands)
    app.action_registry, app.action_dispatcher = registry, dispatcher
    register = dispatcher.register
    register(getattr(app, "explorer", None), "explorer")
    register(getattr(app, "action_table", None), "lanes")
    register(getattr(app, "action_table_panel", None), "lanes")
    register(getattr(app, "dsp_tab", None), "dsp")
    inspector = getattr(app, "property_inspector", None)
    if inspector is not None:
        register(getattr(inspector, "properties_page", None), "properties")
        register(getattr(inspector, "waveform_page", None), "waveform")
    wave = getattr(app, "source_waveform", None)
    if wave is not None:
        register(wave.window, "waveform")
        wave.canvas.configure(takefocus=True)
        wave.canvas.bind("<Button-1>", lambda _: wave.canvas.focus_set(), add="+")
    bank = getattr(app, "preview_waveform", None)
    if bank is not None and getattr(bank, "canvas", None) is not None:
        bank.canvas.configure(takefocus=True)
        bank.canvas.bind("<Button-1>", lambda _: bank.canvas.focus_set(), add="+")
    return registry


def register_mixer(app, mixer):
    dispatcher = getattr(app, "action_dispatcher", None)
    if dispatcher is not None:
        dispatcher.register(mixer.window, "mixer")
