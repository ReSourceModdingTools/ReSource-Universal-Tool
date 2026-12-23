"""Hover help and transport icons for the authoring workspace."""

import tkinter as tk
from tkinter import ttk

HELP = {
    "play": "Play the selected source. Shortcut: Space.",
    "pause": "Pause the current preview. Shortcut: Space.",
    "resume": "Resume the paused preview. Shortcut: Space.",
    "cancel preview": "Cancel loading the source preview. Shortcut: Space.",
    "stop": "Stop preview playback and return to the start.",
    "open project": "Open a ReAudition authoring project.",
    "save project": "Save the editable project and its source references.",
    "banks": "Configure, validate, and generate the Miles bank or installable mod.",
    "browse": "Choose the installation’s Miles audio/ship folder.",
    "add audio": "Import WAV or Bink sources into the project.",
    "new child": "Create an audio object under the selected folder.",
    "new event": "Create a numbered event from a template.",
    "add event": "Create an empty event with the entered name.",
    "add action": "Add a playback or control action to the selected event.",
    "actions": "Reorder, remove, or add layers to the selected action.",
    "event editor": "Build and inspect event actions.",
    "dsp chains": "Edit effects and impulse responses on output buses.",
    "project controls": "Define game parameters, game bindings, and voice classes.",
    "advanced json": "Show the optional raw project editor.",
    "apply json": "Validate and apply edits from the raw editor.",
    "general": "Edit the selected object’s notes and core properties.",
    "rtpc": "Edit curves that map real-time inputs to Play action parameters.",
    "routing": "Choose the output bus and edit auxiliary sends.",
    "positioning": "Edit spatialization, distance attenuation, and occlusion.",
    "conversion": "Set filters, peak normalization, and clip fades for WAV export.",
    "advanced": "Edit voice class, repeat, and timing settings.",
    "all": "Show all property groups for the current selection.",
    "spatialization": "Choose 2D or 3D routing for the selected Play action.",
    "attenuation": "Edit distance gain, spread, and low-pass curves.",
    "occlusion": "Set how an obstruction changes the sound.",
    "sends": "Route part of this sound to another bus or effect.",
    "3d": "Position the sound in 3D relative to the listener.",
    "add bus": "Create a named DSP bus.",
    "bus settings": "Edit the selected DSP bus and its output routing.",
    "remove bus": "Remove the selected DSP bus from the project.",
    "import wav ir": "Import a WAV impulse response for the convolver.",
    "remove ir": "Remove the selected impulse response from the project.",
    "add delay": "Add a delay to the selected DSP chain.",
    "add reverb": "Add the native Schroeder reverb: four parallel feedback comb filters followed by two series allpass stages, with damping and pre-delay.",
    "add convolver": "Add a convolver that uses a WAV impulse response.",
    "add low-pass": "Add a low-pass filter to the selected DSP chain.",
    "add controller": "Define a named real-time input and its range.",
    "add voice class": "Define a voice class with physical and virtual playback limits.",
    "bind to selected event": "Connect the chosen game signal to the selected event.",
    "apply routing": "Apply the 2D or 3D mode and voice class to this Play action.",
    "occlusion muffle": "Create the occlusion curves and low-pass send for this sound.",
    "layer gains": "Overlay the gain curves of layers using the same controller.",
    "bind codevalue gain": "Use the game’s CodeValue input to drive the main route gain.",
    "set point": "Add a curve point or replace the point at the same input.",
    "delete point": "Delete the selected point from the curve.",
    "load example": "Load example points into the curve editor.",
    "remove curve": "Remove this mapping from the selected action.",
    "apply curve": "Save the curve points to this Play action.",
    "automate pitch": "Open the RTPC editor for the Play action’s pitch.",
    "inherit": "Use the auxiliary sends authored on the parent audio object.",
    "preview sound": "Audition this source at a reduced level.",
    "volume (db)": "Adjust the sound’s gain in decibels.",
    "pitch (semitones)": "Transpose the sound by a fixed number of semitones.",
    "pitch variance (± st)": "Randomize pitch in either direction on each start.",
    "bus override": "Route to a named bus or bus number. Leave blank to inherit.",
    "output gain (db)": "Adjust the level sent to the output bus. Leave blank to inherit.",
    "bank inclusion": "Choose whether this event is exported with the bank.",
    "normalize peak (dbfs)": "Set the peak level of the exported PCM WAV.",
    "loop overlap (ms)": "Crossfade the end of the clip into the beginning at the loop seam.",
    "notes": "Save notes in the authoring project.",
    "cancel": "Close this dialog and discard its edits.",
    "apply": "Save the settings on this form.",
}

HELP.update(
    {
        'filter': 'Apply the current name filter to the hierarchy.',
        'clear': 'Clear the hierarchy name filter and show all folders again.',
        'refresh': 'Reload project and bank metadata from disk, discarding the hierarchy cache.',
        'play / pause (space)': 'Audition the selected complete native event or dry sound source. Press again to pause/resume; stopped events restart.',
        'open event in bank browser': 'Open this event and its bank in the Bank Browser.',
        'load more': 'Append the next batch of native properties without loading the complete record into the UI at once.',
        'collapse all': 'Collapse the sections in this properties view.',
        'expand all': 'Expand the sections in this properties view.',
        'overview': 'Read a compact summary of the selected item.',
        'sources': 'Inspect the sound sources referenced by this event. Random variants are alternatives, not simultaneous layers.',
        'native': 'Inspect native fields and undecoded data as flat property paths.',
        'controllers (rtpc)': 'Adjust native real-time controllers while auditioning an event.',
        'audio settings': 'Adjust playback buffering and normalization lookahead; settings can be applied live and saved.',
    }
)


def describe(label):
    label = label.strip().rstrip(" ▾…").removesuffix("...").rstrip()
    return HELP.get(label.casefold(), label)


def tip(widget, label, description=None):
    widget.reaudition_tip = description or describe(label)
    return widget


class HoverHelp:
    def __init__(self, window, colors):
        self.window, self.colors = window, colors
        self.pending = self.popup = self.target = None
        window.bind_all("<Motion>", self.motion, add="+")
        for event in ("<Leave>", "<ButtonPress>", "<KeyPress>", "<MouseWheel>", "<Unmap>"):
            window.bind_all(event, self.hide, add="+")

    @staticmethod
    def text_for(widget, x=0, y=0):
        provider = getattr(widget, 'reaudition_tip_at', None)
        if callable(provider):
            message = provider(x, y)
            if message:
                return message
        if isinstance(widget, ttk.Notebook):
            try:
                index = widget.index(f'@{x},{y}')
                title = widget.tab(index, 'text')
                return getattr(widget, 'reaudition_tab_tips', {}).get(title, describe(title))
            except tk.TclError:
                return ''
        message = getattr(widget, "reaudition_tip", "")
        if callable(message):
            message = message()
        if isinstance(widget, ttk.Treeview):
            row = widget.identify_row(y)
            if row:
                item = widget.item(row)
                parts = (item["text"], *item["values"])
                contents = ", ".join(str(part) for part in parts if part != "")
                return "\n".join(part for part in (contents, message) if part)
        if message:
            return message
        if isinstance(widget, (tk.Button, ttk.Button, ttk.Checkbutton, ttk.Radiobutton)):
            return describe(str(widget.cget("text")))
        if isinstance(widget, ttk.Scrollbar):
            return 'Scroll vertically.' if widget.cget('orient') == 'vertical' else 'Scroll horizontally.'
        if isinstance(widget, (ttk.Entry, ttk.Spinbox, ttk.Combobox, ttk.Scale, tk.Entry, tk.Spinbox, tk.Scale)):
            cached = getattr(widget, 'reaudition_field_tip', None)
            if cached:
                return cached
            label = ''
            siblings = widget.master.winfo_children() if widget.master is not None else []
            if widget.winfo_manager() == 'grid':
                position = widget.grid_info()
                column = int(position.get('column', 0))
                row = int(position.get('row', 0))
                candidates = []
                for sibling in siblings:
                    if isinstance(sibling, (ttk.Label, tk.Label)) and sibling.winfo_manager() == 'grid':
                        info = sibling.grid_info()
                        col = int(info.get('column', 0))
                        if int(info.get('row', -1)) == row and col < column:
                            candidates.append((col, str(sibling.cget('text'))))
                if candidates:
                    label = max(candidates)[1]
            else:
                for sibling in siblings:
                    if sibling is widget:
                        break
                    if isinstance(sibling, (ttk.Label, tk.Label)):
                        label = str(sibling.cget('text'))
            description = HELP.get(label.strip().casefold())
            if not description:
                verb = (
                    'Choose'
                    if isinstance(widget, ttk.Combobox)
                    else 'Adjust' if isinstance(widget, (ttk.Scale, tk.Scale)) else 'Edit'
                )
                description = f'{verb} {label.rstrip(":").strip()}.' if label else f'{verb} this value.'
            widget.reaudition_field_tip = description
            return description
        return ""

    def motion(self, event):
        if not isinstance(event.widget, tk.Misc):
            return
        text = self.text_for(event.widget, event.x, event.y)
        target = (event.widget, text)
        if target == self.target:
            return
        self.hide()
        if text:
            self.target = target
            self.pending = self.window.after(650, self.show, target)

    def show(self, target):
        self.pending = None
        widget, text = target
        x, y = self.window.winfo_pointerxy()
        if not widget.winfo_exists() or self.window.winfo_containing(x, y) != widget:
            return
        popup = self.popup = tk.Toplevel(self.window, background=self.colors["line"], padx=1, pady=1)
        popup.withdraw()
        popup.overrideredirect(True)
        popup.attributes("-topmost", True)
        tk.Label(
            popup,
            text=text,
            padx=8,
            pady=5,
            background=self.colors["input"],
            foreground=self.colors["text"],
            justify="left",
            wraplength=320,
        ).pack()
        popup.update_idletasks()
        right = widget.winfo_vrootx() + widget.winfo_vrootwidth()
        bottom = widget.winfo_vrooty() + widget.winfo_vrootheight()
        height = popup.winfo_reqheight()
        x = min(x + 14, right - popup.winfo_reqwidth())
        y = y + 20 if y + 20 + height <= bottom else y - 10 - height
        popup.geometry(f"{x:+d}{y:+d}")
        popup.deiconify()

    def hide(self, _=None):
        if self.pending is not None:
            self.window.after_cancel(self.pending)
            self.pending = None
        if self.popup is not None:
            popup, self.popup = self.popup, None
            popup.destroy()
        self.target = None


def transport_icons(window, colors):
    """Draw the symbols as Tk images so their alignment does not depend on a font."""
    unit = max(1, round(window.winfo_fpixels("1i") / 96))
    triangle = []
    for x in range(3, 14):
        offset = (x - 3) * 6 // 10
        triangle.append((x, 2 + offset, x + 1, 15 - offset))
    shapes = {
        "play": triangle,
        "pause": [(3, 3, 6, 14), (9, 3, 12, 14)],
        "stop": [(3, 3, 14, 14)],
    }
    icons = {}
    for name, rectangles in shapes.items():
        for disabled in (False, True):
            icon = tk.PhotoImage(master=window, width=16 * unit, height=16 * unit)
            for rectangle in rectangles:
                icon.put(colors["muted" if disabled else "accent"], to=tuple(value * unit for value in rectangle))
            icons[name + ("_disabled" if disabled else "")] = icon
    return icons
