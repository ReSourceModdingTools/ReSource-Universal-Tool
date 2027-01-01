"""ReAudition action registry: REAPER-style shortcuts, custom actions (macros) and mouse modifiers.

Every editing, transport and navigation command is a named action with a stable id, a category, a
context and default keys. Bindings, custom actions and mouse modifiers are stored in RUT's
resource-keybindings.json under the "ReVerberate" section (stored key), in RUT's "rut-keybindings" chord format,
so RUT's Settings > Keyboard shortcuts page and the future native editor share them.
"""

import json
import os
from pathlib import Path
import re
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

SECTION = "ReVerberate"
FORMAT = "rut-keybindings"
VERSION = 1
DEFAULT_PRESET = "ReAudition default"
LEGACY_PRESETS = {"ReVerberate default": DEFAULT_PRESET}  # preset names saved before the module rename
REAPER_PRESET = "REAPER-like"

CONTEXTS = {
    "global": "Global",
    "explorer": "Explorer",
    "lanes": "Lanes / event actions",
    "waveform": "Waveform editor",
    "mixer": "Mixer",
    "dsp": "DSP rack",
    "properties": "Properties",
}

# Key names follow ImGui::GetKeyName, which RUT's registry uses for its chord text.
KEY_NAMES = (
    "Tab LeftArrow RightArrow UpArrow DownArrow PageUp PageDown Home End Insert Delete Backspace Space "
    "Enter Escape Menu 0 1 2 3 4 5 6 7 8 9 A B C D E F G H I J K L M N O P Q R S T U V W X Y Z "
    + " ".join(f"F{n}" for n in range(1, 25))
    + " Apostrophe Comma Minus Period Slash Semicolon Equal LeftBracket Backslash RightBracket GraveAccent "
    "CapsLock ScrollLock NumLock PrintScreen Pause Keypad0 Keypad1 Keypad2 Keypad3 Keypad4 Keypad5 Keypad6 "
    "Keypad7 Keypad8 Keypad9 KeypadDecimal KeypadDivide KeypadMultiply KeypadSubtract KeypadAdd KeypadEnter "
    "KeypadEqual"
).split()
MODIFIERS = ("Ctrl", "Shift", "Alt", "Super")
_KEYS = {name.casefold(): name for name in KEY_NAMES}
_KEYS.update(
    {
        "esc": "Escape",
        "del": "Delete",
        "return": "Enter",
        "[": "LeftBracket",
        "]": "RightBracket",
        "left": "LeftArrow",
        "right": "RightArrow",
        "up": "UpArrow",
        "down": "DownArrow",
        ",": "Comma",
        ".": "Period",
        "-": "Minus",
        "=": "Equal",
        "/": "Slash",
        ";": "Semicolon",
        "'": "Apostrophe",
        "`": "GraveAccent",
        "\\": "Backslash",
        "pgup": "PageUp",
        "pgdn": "PageDown",
    }
)
_MODS = {
    "ctrl": "Ctrl",
    "control": "Ctrl",
    "shift": "Shift",
    "alt": "Alt",
    "super": "Super",
    "win": "Super",
    "cmd": "Super",
}

# Windows virtual-key codes (event.keycode on win32 Tk) to key names.
_VK = {
    0x08: "Backspace",
    0x09: "Tab",
    0x0D: "Enter",
    0x13: "Pause",
    0x14: "CapsLock",
    0x1B: "Escape",
    0x20: "Space",
    0x21: "PageUp",
    0x22: "PageDown",
    0x23: "End",
    0x24: "Home",
    0x25: "LeftArrow",
    0x26: "UpArrow",
    0x27: "RightArrow",
    0x28: "DownArrow",
    0x2C: "PrintScreen",
    0x2D: "Insert",
    0x2E: "Delete",
    0x5D: "Menu",
    0x6A: "KeypadMultiply",
    0x6B: "KeypadAdd",
    0x6D: "KeypadSubtract",
    0x6E: "KeypadDecimal",
    0x6F: "KeypadDivide",
    0x90: "NumLock",
    0x91: "ScrollLock",
    0xBA: "Semicolon",
    0xBB: "Equal",
    0xBC: "Comma",
    0xBD: "Minus",
    0xBE: "Period",
    0xBF: "Slash",
    0xC0: "GraveAccent",
    0xDB: "LeftBracket",
    0xDC: "Backslash",
    0xDD: "RightBracket",
    0xDE: "Apostrophe",
}
_VK.update({0x30 + n: str(n) for n in range(10)})
_VK.update({0x41 + n: chr(0x41 + n) for n in range(26)})
_VK.update({0x60 + n: f"Keypad{n}" for n in range(10)})
_VK.update({0x70 + n: f"F{n + 1}" for n in range(24)})
_KEYSYM = {
    "space": "Space",
    "Return": "Enter",
    "KP_Enter": "KeypadEnter",
    "Escape": "Escape",
    "Tab": "Tab",
    "ISO_Left_Tab": "Tab",
    "BackSpace": "Backspace",
    "Delete": "Delete",
    "Insert": "Insert",
    "Home": "Home",
    "End": "End",
    "Prior": "PageUp",
    "Next": "PageDown",
    "Left": "LeftArrow",
    "Right": "RightArrow",
    "Up": "UpArrow",
    "Down": "DownArrow",
    "comma": "Comma",
    "less": "Comma",
    "period": "Period",
    "greater": "Period",
    "minus": "Minus",
    "underscore": "Minus",
    "equal": "Equal",
    "plus": "Equal",
    "bracketleft": "LeftBracket",
    "braceleft": "LeftBracket",
    "bracketright": "RightBracket",
    "braceright": "RightBracket",
    "semicolon": "Semicolon",
    "colon": "Semicolon",
    "apostrophe": "Apostrophe",
    "quotedbl": "Apostrophe",
    "slash": "Slash",
    "question": "Slash",
    "backslash": "Backslash",
    "bar": "Backslash",
    "grave": "GraveAccent",
    "asciitilde": "GraveAccent",
    "exclam": "1",
    "at": "2",
    "numbersign": "3",
    "dollar": "4",
    "percent": "5",
    "asciicircum": "6",
    "ampersand": "7",
    "asterisk": "8",
    "parenleft": "9",
    "parenright": "0",
    "KP_Add": "KeypadAdd",
    "KP_Subtract": "KeypadSubtract",
    "KP_Multiply": "KeypadMultiply",
    "KP_Divide": "KeypadDivide",
    "KP_Decimal": "KeypadDecimal",
}
_KEYSYM.update({f"KP_{n}": f"Keypad{n}" for n in range(10)})
_MODIFIER_KEYSYMS = {
    "Shift_L",
    "Shift_R",
    "Control_L",
    "Control_R",
    "Alt_L",
    "Alt_R",
    "Meta_L",
    "Meta_R",
    "Super_L",
    "Super_R",
    "Win_L",
    "Win_R",
    "Caps_Lock",
    "Num_Lock",
    "Scroll_Lock",
    "ISO_Level3_Shift",
}
_MODIFIER_VK = {0x10, 0x11, 0x12, 0x5B, 0x5C, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5}
ALT_MASK = 0x20000 if sys.platform == "win32" else 0x8


def parse_chord(text):
    """Normalises chord text such as "ctrl+shift+s" to "Ctrl+Shift+S". Returns "" when unbound and None
    when invalid. Matches RUT's parser: case and spaces are ignored, one key at most, no repeated mods."""
    folded = re.sub(r"\s+", "", str(text)).casefold()
    if folded in ("", "none", "unbound"):
        return ""
    mods, key = set(), None
    for token in folded.split("+") if folded != "+" else ["+"]:
        if not token:
            return None
        if token in _MODS:
            if _MODS[token] in mods:
                return None
            mods.add(_MODS[token])
        elif token in _KEYS and key is None:
            key = _KEYS[token]
        else:
            return None
    if key is None:
        return None  # ReAudition actions need a key; modifier-only chords belong to mouse modifiers.
    return "+".join([m for m in MODIFIERS if m in mods] + [key])


def mods_text(mods):
    return "+".join(m for m in MODIFIERS if m in mods)


def event_mods(state):
    mods = set()
    if state & 0x1:
        mods.add("Shift")
    if state & 0x4:
        mods.add("Ctrl")
    if state & ALT_MASK:
        mods.add("Alt")
    return mods


def chord_from_event(event):
    """Chord text for a Tk KeyPress event, or "" for modifier-only presses."""
    keysym = getattr(event, "keysym", "") or ""
    if keysym in _MODIFIER_KEYSYMS:
        return ""
    key = None
    if keysym == "KP_Enter":
        key = "KeypadEnter"
    elif sys.platform == "win32" and getattr(event, "keycode", None) in _VK:
        if event.keycode in _MODIFIER_VK:
            return ""
        key = _VK[event.keycode]
    if key is None:
        key = _KEYSYM.get(keysym) or _KEYS.get(keysym.casefold())
    if key is None:
        return ""
    return "+".join([m for m in MODIFIERS if m in event_mods(getattr(event, "state", 0))] + [key])


class Action:
    __slots__ = ("id", "label", "category", "context", "defaults", "reaper", "handler", "note", "steps")

    def __init__(self, id, label, category, context, defaults=(), reaper=None, handler=None, note="", steps=None):
        self.id, self.label, self.category, self.context = id, label, category, context
        self.defaults = tuple(defaults)
        self.reaper = tuple(reaper) if reaper is not None else self.defaults
        self.handler, self.note, self.steps = handler, note, steps

    @property
    def custom(self):
        return self.steps is not None

    @property
    def available(self):
        return self.custom or self.handler is not None


LANES_NOTE = "Clip lanes arrive with the native editor; the binding is stored for it."
NO_UNDO = "ReAudition has no undo history yet; the binding is stored for it."

# id, label, category, context, ReAudition default keys, REAPER-like keys (None = same), handler name
CATALOG = (
    # Transport
    ("rv.transport.play_stop", "Play/stop", "Transport", "global", ["Space"], None, "play_stop"),
    ("rv.transport.pause", "Pause/resume", "Transport", "global", ["Ctrl+Space"], ["Enter"], "pause"),
    ("rv.transport.stop", "Stop", "Transport", "global", ["Shift+Space"], ["Ctrl+Space"], "stop"),
    (
        "rv.transport.play_cursor",
        "Play from edit cursor",
        "Transport",
        "waveform",
        ["Ctrl+Enter"],
        ["Shift+Space"],
        "play_from_cursor",
    ),
    (
        "rv.transport.scrub",
        "Toggle scrub mode (drag scrubs)",
        "Transport",
        "global",
        ["Ctrl+Alt+S"],
        ["Ctrl+Alt+J"],
        "scrub_toggle",
    ),
    ("rv.transport.go_start", "Go to start", "Transport", "waveform", ["Home"], None, "go_start"),
    ("rv.transport.go_end", "Go to end", "Transport", "waveform", ["End"], None, "go_end"),
    ("rv.transport.reset_loudness", "Reset preview loudness", "Transport", "global", [], None, "reset_loudness"),
    # Editing
    ("rv.edit.split", "Split at edit cursor", "Editing", "lanes", ["S"], None, None, LANES_NOTE),
    ("rv.edit.trim_left", "Trim left of edit cursor", "Editing", "lanes", ["Alt+LeftBracket"], None, None, LANES_NOTE),
    (
        "rv.edit.trim_right",
        "Trim right of edit cursor",
        "Editing",
        "lanes",
        ["Alt+RightBracket"],
        None,
        None,
        LANES_NOTE,
    ),
    (
        "rv.edit.fade_in_cursor",
        "Fade in to edit cursor",
        "Editing",
        "waveform",
        ["Shift+I"],
        ["Ctrl+Shift+I"],
        "fade_in_to_cursor",
    ),
    (
        "rv.edit.fade_out_cursor",
        "Fade out from edit cursor",
        "Editing",
        "waveform",
        ["Shift+O"],
        ["Ctrl+Shift+O"],
        "fade_out_to_cursor",
    ),
    ("rv.edit.clear_fades", "Remove fades", "Editing", "waveform", ["Shift+F"], None, "clear_fades"),
    (
        "rv.edit.nudge_left",
        "Nudge left (fine, 10 ms)",
        "Editing",
        "waveform",
        ["Alt+LeftArrow"],
        ["Keypad4"],
        "nudge_left",
    ),
    (
        "rv.edit.nudge_right",
        "Nudge right (fine, 10 ms)",
        "Editing",
        "waveform",
        ["Alt+RightArrow"],
        ["Keypad6"],
        "nudge_right",
    ),
    (
        "rv.edit.nudge_left_coarse",
        "Nudge left (coarse, 1 s)",
        "Editing",
        "waveform",
        ["Ctrl+Alt+LeftArrow"],
        ["Ctrl+Keypad4"],
        "nudge_left_coarse",
    ),
    (
        "rv.edit.nudge_right_coarse",
        "Nudge right (coarse, 1 s)",
        "Editing",
        "waveform",
        ["Ctrl+Alt+RightArrow"],
        ["Ctrl+Keypad6"],
        "nudge_right_coarse",
    ),
    ("rv.edit.duplicate", "Duplicate", "Editing", "global", ["Ctrl+D"], None, "duplicate"),
    ("rv.edit.reverse", "Toggle reverse audition", "Editing", "waveform", ["Ctrl+R"], ["Ctrl+Alt+R"], "reverse"),
    ("rv.edit.toggle_loop", "Toggle loop", "Editing", "global", ["L"], ["R"], "toggle_loop"),
    ("rv.edit.loop_selection", "Loop selection", "Editing", "waveform", ["Shift+L"], ["Ctrl+L"], "loop_selection"),
    (
        "rv.edit.loop_in_cursor",
        "Set loop start to edit cursor",
        "Editing",
        "waveform",
        ["I"],
        None,
        "loop_in_to_cursor",
    ),
    (
        "rv.edit.loop_out_cursor",
        "Set loop end to edit cursor",
        "Editing",
        "waveform",
        ["O"],
        None,
        "loop_out_to_cursor",
    ),
    ("rv.edit.glue", "Glue clips", "Editing", "lanes", ["Ctrl+G"], None, None, LANES_NOTE),
    ("rv.edit.ripple", "Toggle ripple editing", "Editing", "global", ["Alt+P"], None, None, LANES_NOTE),
    ("rv.edit.snap", "Toggle snapping", "Editing", "global", ["Alt+S"], None, None, LANES_NOTE),
    ("rv.edit.copy", "Copy", "Editing", "global", ["Ctrl+C"], None, "copy"),
    ("rv.edit.cut", "Cut", "Editing", "global", ["Ctrl+X"], None, "cut"),
    ("rv.edit.paste", "Paste", "Editing", "global", ["Ctrl+V"], None, "paste"),
    ("rv.edit.delete", "Delete", "Editing", "global", ["Delete"], None, "delete"),
    ("rv.edit.undo", "Undo", "Editing", "global", ["Ctrl+Z"], None, None, NO_UNDO),
    ("rv.edit.redo", "Redo", "Editing", "global", ["Ctrl+Shift+Z", "Ctrl+Y"], ["Ctrl+Shift+Z"], None, NO_UNDO),
    ("rv.edit.rename", "Rename", "Editing", "global", ["F2"], None, "rename"),
    ("rv.edit.properties", "Open properties", "Editing", "global", ["Alt+Enter"], None, "properties"),
    (
        "rv.properties.apply",
        "Apply properties",
        "Properties",
        "properties",
        ["Ctrl+Shift+Enter"],
        None,
        "properties_apply",
    ),
    ("rv.properties.find", "Find property", "Properties", "properties", ["Ctrl+Shift+F"], None, "properties_find"),
    ("rv.edit.move_up", "Move up", "Editing", "global", ["Alt+UpArrow"], None, "move_up"),
    ("rv.edit.move_down", "Move down", "Editing", "global", ["Alt+DownArrow"], None, "move_down"),
    (
        "rv.edit.mute",
        "Mute",
        "Mixer",
        "mixer",
        ["M"],
        ["F5"],
        None,
        "The mixer has no mute yet; the binding is stored for it.",
    ),
    (
        "rv.edit.solo",
        "Solo",
        "Mixer",
        "mixer",
        ["Shift+S"],
        ["F6"],
        None,
        "The mixer has no solo yet; the binding is stored for it.",
    ),
    # Selection
    ("rv.select.all", "Select all", "Selection", "waveform", ["Ctrl+A"], None, "select_all"),
    ("rv.select.none", "Select none", "Selection", "global", ["Escape"], None, "select_none"),
    ("rv.select.next", "Select next", "Selection", "global", ["Ctrl+DownArrow"], None, "select_next"),
    ("rv.select.prev", "Select previous", "Selection", "global", ["Ctrl+UpArrow"], None, "select_prev"),
    # View
    ("rv.view.zoom_in", "Zoom in", "View", "waveform", ["Equal", "KeypadAdd"], ["Equal", "UpArrow"], "zoom_in"),
    (
        "rv.view.zoom_out",
        "Zoom out",
        "View",
        "waveform",
        ["Minus", "KeypadSubtract"],
        ["Minus", "DownArrow"],
        "zoom_out",
    ),
    ("rv.view.zoom_fit", "Zoom to fit", "View", "waveform", ["F"], ["Ctrl+PageDown"], "zoom_fit"),
    ("rv.view.studio", "Switch to Studio (Authoring)", "View", "global", ["Alt+1"], None, "view_studio"),
    ("rv.view.mix", "Switch to Mix (Mixer)", "View", "global", ["Alt+2"], ["Ctrl+M"], "view_mix"),
    ("rv.view.hierarchy", "Show Hierarchy", "View", "global", ["Alt+3"], None, "view_hierarchy"),
    ("rv.view.routing", "Show Routing Matrix", "View", "global", ["Alt+4"], None, "view_routing"),
    ("rv.view.bank_browser", "Show Bank Browser", "View", "global", ["Alt+5"], None, "view_bank_browser"),
    ("rv.view.apex_live", "Show Live Apex Testing", "View", "global", ["Alt+6"], None, "view_apex_live"),
    ("rv.view.tab_events", "Workspace tab: Event Editor", "View", "global", ["Ctrl+1"], ["Ctrl+Alt+1"], "tab_events"),
    ("rv.view.tab_dsp", "Workspace tab: DSP Chains", "View", "global", ["Ctrl+2"], ["Ctrl+Alt+2"], "tab_dsp"),
    (
        "rv.view.tab_controls",
        "Workspace tab: Project Controls",
        "View",
        "global",
        ["Ctrl+3"],
        ["Ctrl+Alt+3"],
        "tab_controls",
    ),
    (
        "rv.view.tab_transitions",
        "Workspace tab: Transitions",
        "View",
        "global",
        ["Ctrl+4"],
        ["Ctrl+Alt+4"],
        "tab_transitions",
    ),
    ("rv.view.tab_bank", "Workspace tab: Bank Contents", "View", "global", ["Ctrl+5"], ["Ctrl+Alt+5"], "tab_bank"),
    ("rv.view.toggle_mixer_dock", "Dock/undock mixer", "View", "mixer", ["Ctrl+Shift+D"], None, "mixer_dock"),
    ("rv.view.find", "Find in explorer", "View", "global", ["Ctrl+F"], None, "find"),
    ("rv.view.palette", "Command palette", "View", "global", ["Ctrl+Shift+P"], None, "palette"),
    (
        "rv.view.actions",
        "Actions and shortcuts...",
        "View",
        "global",
        ["Ctrl+Shift+A"],
        ["Shift+Slash"],
        "actions_window",
    ),
    # Markers
    ("rv.marker.add", "Add marker at edit cursor", "Markers", "lanes", ["M"], None, None, LANES_NOTE),
    ("rv.marker.next", "Go to next marker", "Markers", "lanes", ["RightBracket"], None, None, LANES_NOTE),
    ("rv.marker.prev", "Go to previous marker", "Markers", "lanes", ["LeftBracket"], None, None, LANES_NOTE),
    # Project
    ("rv.project.open", "Open project...", "Project", "global", ["Ctrl+O"], None, "open"),
    ("rv.project.save", "Save project", "Project", "global", ["Ctrl+S"], None, "save"),
    ("rv.project.save_as", "Save project as...", "Project", "global", ["Ctrl+Shift+S"], ["Ctrl+Alt+S"], "save_as"),
    ("rv.project.validate", "Validate bank", "Project", "global", ["F7"], None, "validate"),
    ("rv.project.export", "Export bank", "Project", "global", ["Ctrl+E"], ["Ctrl+Alt+E"], "export"),
    ("rv.project.open_export", "Open last export folder", "Project", "global", [], None, "open_export"),
    # Explorer / authoring
    ("rv.explorer.new_event", "New event", "Explorer", "explorer", ["Ctrl+N"], ["Ctrl+Shift+N"], "add_event"),
    (
        "rv.explorer.add_source",
        "Add audio source...",
        "Explorer",
        "explorer",
        ["Ctrl+Shift+O"],
        ["Insert"],
        "add_source",
    ),
    ("rv.explorer.copy_name", "Copy name", "Explorer", "explorer", ["Ctrl+Shift+C"], None, "copy_name"),
    ("rv.explorer.open_folder", "Show source in folder", "Explorer", "explorer", ["Ctrl+Shift+E"], None, "open_folder"),
    ("rv.lanes.add_play", "Add play action", "Lanes", "lanes", ["P"], ["Insert"], "add_play"),
    ("rv.lanes.add_layer", "Add layer", "Lanes", "lanes", ["Shift+P"], None, "add_layer"),
    ("rv.lanes.add_reverb", "Add reverb", "Lanes", "lanes", ["Shift+R"], None, "add_reverb"),
    ("rv.lanes.action_editor", "Toggle action JSON editor", "Lanes", "lanes", ["Ctrl+J"], None, "action_editor"),
    ("rv.dsp.add_effect", "Add effect...", "DSP rack", "dsp", ["Insert"], ["Ctrl+Insert"], "dsp_add"),
    ("rv.dsp.editor", "Toggle DSP JSON editor", "DSP rack", "dsp", ["Ctrl+J"], None, "dsp_editor"),
)

# Mouse modifier contexts: id, label, gesture, available, behaviors {id: label}, ReAudition defaults,
# REAPER-like defaults (mods text -> behavior). Behaviors that the Tk editor cannot perform are kept
# for the native lanes editor and marked unavailable.
MOUSE_CONTEXTS = (
    (
        "waveform.body",
        "Source waveform",
        "left drag",
        True,
        {
            "move_cursor": "Move edit cursor",
            "move_cursor_play": "Move edit cursor and play from it",
            "none": "No action",
        },
        {"": "move_cursor", "Shift": "move_cursor_play"},
        {"": "move_cursor", "Shift": "move_cursor_play"},
    ),
    (
        "waveform.fade",
        "Waveform fade handle",
        "left drag",
        True,
        {"move_fade": "Move fade", "remove_fade": "Remove fade", "none": "No action"},
        {"": "move_fade", "Alt": "remove_fade"},
        {"": "move_fade", "Ctrl": "move_fade", "Alt": "remove_fade"},
    ),
    (
        "waveform.loop_edge",
        "Waveform loop marker",
        "left drag",
        True,
        {"move_edge": "Move loop edge", "move_loop": "Move loop (keep length)", "none": "No action"},
        {"": "move_edge", "Shift": "move_loop"},
        {"": "move_edge", "Alt": "move_loop"},
    ),
    (
        "waveform.selection",
        "Bank waveform",
        "left drag",
        True,
        {"select_range": "Select time range (loops on release)", "scrub": "Scrub audio", "none": "No action"},
        {"": "select_range", "Alt": "scrub"},
        {"": "select_range", "Alt": "scrub", "Ctrl": "scrub"},
    ),
    (
        "lanes.item",
        "Lane clip",
        "left drag",
        False,
        {
            "move": "Move clip",
            "copy": "Copy clip",
            "slip": "Slip contents",
            "move_nosnap": "Move ignoring snap",
            "none": "No action",
        },
        {"": "move", "Ctrl": "copy", "Alt": "slip", "Shift": "move_nosnap"},
        {"": "move", "Ctrl": "copy", "Alt": "slip", "Shift": "move_nosnap"},
    ),
    (
        "lanes.edge",
        "Lane clip edge",
        "left drag",
        False,
        {
            "trim": "Trim edge",
            "trim_one": "Trim edge (this clip only)",
            "stretch": "Stretch (rate)",
            "none": "No action",
        },
        {"": "trim", "Ctrl": "trim_one", "Alt": "stretch"},
        {"": "trim", "Ctrl": "trim_one", "Alt": "stretch"},
    ),
    (
        "lanes.fade",
        "Lane clip fade handle",
        "left drag",
        False,
        {
            "move_fade": "Move fade",
            "move_crossfade": "Move crossfade",
            "relative": "Move fade (relative edit)",
            "none": "No action",
        },
        {"": "move_fade", "Shift": "move_crossfade", "Ctrl+Alt": "relative"},
        {"": "move_fade", "Shift": "move_crossfade", "Ctrl+Alt": "relative"},
    ),
    (
        "lanes.fade_click",
        "Lane clip fade handle",
        "left click",
        False,
        {"none": "No action", "remove_fade": "Remove fade", "cycle_shape": "Cycle fade shape"},
        {"Alt": "remove_fade", "Ctrl": "cycle_shape"},
        {"Alt": "remove_fade", "Ctrl": "cycle_shape"},
    ),
)
MOUSE_MODS = ("", "Ctrl", "Shift", "Alt", "Ctrl+Shift", "Ctrl+Alt", "Shift+Alt", "Ctrl+Shift+Alt")


def _catalog():
    actions = {}
    for row in CATALOG:
        id, label, category, context, defaults, reaper, handler, *note = row
        actions[id] = Action(id, label, category, context, defaults, reaper, handler, note[0] if note else "")
    return actions


def _write_json(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    handle, temp = tempfile.mkstemp(prefix=path.name, suffix=".tmp", dir=path.parent)
    try:
        with os.fdopen(handle, "w", encoding="utf-8") as stream:
            json.dump(data, stream, indent=2)
            stream.write("\n")
        rut_scratch.replace(temp, path)
    except BaseException:
        try:
            os.unlink(temp)
        except OSError:
            pass
        raise


def default_file():
    env = os.environ.get("RUT_KEYBINDINGS_FILE")
    if env:
        return Path(env)
    return (Path(__file__).resolve().parents[3] / 'build/resource-keybindings.json')


class Report:
    def __init__(self):
        self.applied, self.unknown, self.invalid, self.conflicts, self.error = 0, [], [], [], ""

    @property
    def ok(self):
        return not self.error


class Registry:
    def __init__(self, path=None, *, load=True):
        self.actions = _catalog()
        self.bound = {id: list(a.defaults) for id, a in self.actions.items()}
        self.preset = DEFAULT_PRESET
        self.mouse = {}  # "context|mods" -> behavior, overrides of the mouse preset only
        self.mouse_preset = DEFAULT_PRESET
        self.scrub_mode = False
        self.path = Path(path) if path else None
        self.mtime = None
        self.listeners = []
        if load and self.path and self.path.exists():
            self.load()

    # ----- actions -----
    def base(self, id):
        return list(self.actions[id].defaults) if id in self.actions else []

    def bindings(self, id):
        return list(self.bound.get(id, ()))

    def label(self, id):
        return ", ".join(self.bound.get(id, ())) or "Unbound"

    def ordered(self):
        return list(self.actions.values())

    def set_bindings(self, id, chords):
        """Replaces the bindings. Returns an error string or ""."""
        if id not in self.actions:
            return f"Unknown action {id}"
        out = []
        for text in chords:
            chord = parse_chord(text)
            if chord is None:
                return f"Invalid shortcut {text!r}"
            if chord and chord not in out:
                out.append(chord)
        self.bound[id] = out
        self.changed()
        return ""

    def add_binding(self, id, chord, *, steal=False):
        chord = parse_chord(chord)
        if not chord:
            return "Invalid shortcut"
        if steal:
            for other in self.conflicts(id, chord):
                self.bound[other] = [c for c in self.bound[other] if c != chord]
        return self.set_bindings(id, self.bindings(id) + [chord])

    def replace_binding(self, id, chord, *, steal=False):
        self.bound[id] = []
        return self.add_binding(id, chord, steal=steal)

    def remove_binding(self, id, chord):
        return self.set_bindings(id, [c for c in self.bindings(id) if c != parse_chord(chord)])

    def reset(self, id):
        self.bound[id] = self.base(id)
        self.changed()

    def reset_all(self):
        self.bound = {id: self.base(id) for id in self.actions}
        self.mouse = {}
        self.preset = self.mouse_preset = DEFAULT_PRESET
        self.changed()

    @staticmethod
    def contexts_overlap(a, b):
        return a == b or a == "global" or b == "global"

    def conflicts(self, id, chord=None):
        """Other actions sharing a chord with id (or with the given chord) in an overlapping context."""
        context = self.actions[id].context
        chords = {parse_chord(chord)} if chord is not None else set(self.bound.get(id, ()))
        return [
            other
            for other, action in self.actions.items()
            if other != id
            and self.contexts_overlap(context, action.context)
            and chords.intersection(self.bound.get(other, ()))
        ]

    def all_conflicts(self):
        seen, out = set(), []
        for id in self.actions:
            for other in self.conflicts(id):
                pair = tuple(sorted((id, other)))
                if pair not in seen:
                    seen.add(pair)
                    out.append(pair)
        return out

    def lookup(self, chord, contexts):
        """Action bound to chord, searching the given contexts in order (most specific first)."""
        for context in contexts:
            for id, action in self.actions.items():
                if action.context == context and chord in self.bound.get(id, ()):
                    return id
        return None

    # ----- presets -----
    def presets(self):
        return {
            DEFAULT_PRESET: {id: list(a.defaults) for id, a in self.actions.items() if not a.custom},
            REAPER_PRESET: {id: list(a.reaper) for id, a in self.actions.items() if not a.custom},
        }

    def apply_preset(self, name):
        table = self.presets()[name]
        for id, chords in table.items():
            self.bound[id] = list(chords)
        self.mouse = {}
        self.preset = self.mouse_preset = name
        self.changed()

    # ----- custom actions -----
    def add_custom(self, label, steps, context="global", id=None):
        label = label.strip()
        if not label:
            return None, "Name the custom action"
        if not steps:
            return None, "Add at least one step"
        for step in steps:
            if step not in self.actions:
                return None, f"Unknown step {step}"
        if id is None:
            slug = re.sub(r"[^a-z0-9]+", "_", label.casefold()).strip("_") or "action"
            id, n = f"rv.custom.{slug}", 2
            while id in self.actions:
                id, n = f"rv.custom.{slug}_{n}", n + 1
        previous = self.actions.get(id)
        if previous is not None and not previous.custom:
            return None, f"{id} is a built-in action"
        self.actions[id] = Action(id, label, "Custom", context if context in CONTEXTS else "global", steps=list(steps))
        if self._cycle(id):
            if previous is None:
                del self.actions[id]
            else:
                self.actions[id] = previous
            return None, "A custom action cannot run itself"
        self.bound.setdefault(id, [])
        self.changed()
        return id, ""

    def remove_custom(self, id):
        if id in self.actions and self.actions[id].custom:
            del self.actions[id]
            self.bound.pop(id, None)
            for action in self.actions.values():
                if action.custom:
                    action.steps = [s for s in action.steps if s != id]
            self.changed()

    def _cycle(self, id, trail=()):
        if id in trail:
            return True
        action = self.actions.get(id)
        return bool(action and action.custom and any(self._cycle(s, trail + (id,)) for s in action.steps))

    def expand(self, id, trail=()):
        """Built-in action ids that a (custom) action runs, in order."""
        action = self.actions.get(id)
        if action is None or id in trail:
            return []
        if not action.custom:
            return [id]
        return [leaf for step in action.steps for leaf in self.expand(step, trail + (id,))]

    # ----- mouse modifiers -----
    @staticmethod
    def _mouse_defaults(context, preset=DEFAULT_PRESET):
        return context[6] if preset == REAPER_PRESET else context[5]

    def mouse_behavior(self, context_id, mods):
        mods = mods_text(mods) if not isinstance(mods, str) else mods
        key = f"{context_id}|{mods}"
        if key in self.mouse:
            return self.mouse[key]
        for context in MOUSE_CONTEXTS:
            if context[0] == context_id:
                return self._mouse_defaults(context, self.mouse_preset).get(mods, "none")
        return "none"

    def mouse_table(self):
        """Rows (context, mods, behavior, overridden) for every listed or customised combination."""
        rows = []
        for context in MOUSE_CONTEXTS:
            listed = set(self._mouse_defaults(context, self.mouse_preset)) | {
                k.split("|", 1)[1] for k in self.mouse if k.split("|", 1)[0] == context[0]
            }
            for mods in MOUSE_MODS:
                if mods in listed:
                    rows.append(
                        (context, mods, self.mouse_behavior(context[0], mods), f"{context[0]}|{mods}" in self.mouse)
                    )
        return rows

    def set_mouse(self, context_id, mods, behavior):
        context = next((c for c in MOUSE_CONTEXTS if c[0] == context_id), None)
        if context is None:
            return f"Unknown mouse context {context_id}"
        mods = parse_mods(mods)
        if mods is None:
            return "Invalid modifiers"
        if behavior not in context[4]:
            return f"Unknown behavior {behavior}"
        self.mouse[f"{context_id}|{mods}"] = behavior
        self.changed()
        return ""

    def reset_mouse(self, context_id=None, mods=None):
        for key in list(self.mouse):
            c, m = key.split("|", 1)
            if (context_id is None or c == context_id) and (mods is None or m == mods):
                del self.mouse[key]
        self.changed()

    # ----- persistence -----
    def changed(self):
        for listener in list(self.listeners):
            listener()

    def section(self):
        custom = [a for a in self.actions.values() if a.custom]
        return {
            "format": FORMAT,
            "version": VERSION,
            "preset": self.preset,
            "overrides": {
                id: chords for id, chords in self.bound.items() if id in self.actions and chords != self.base(id)
            },
            "custom_actions": [
                {"id": a.id, "label": a.label, "context": a.context, "steps": list(a.steps)} for a in custom
            ],
            "mouse_modifiers": dict(sorted(self.mouse.items())),
            "mouse_modifier_preset": self.mouse_preset,
            "catalog": [
                {
                    "id": a.id,
                    "label": a.label,
                    "category": a.category,
                    "context": a.context,
                    "defaults": list(a.defaults),
                }
                for a in self.actions.values()
            ],
        }

    def apply_section(self, data, *, reset_first=True, key="overrides"):
        report = Report()
        if not isinstance(data, dict):
            report.error = "Missing ReAudition section"
            return report
        if (
            data.get("format", FORMAT) != FORMAT
            or not isinstance(data.get("version", 1), int)
            or data.get("version", 1) > VERSION
        ):
            report.error = "Unsupported keybindings format or version"
            return report
        if reset_first:
            self.actions = {id: a for id, a in self.actions.items() if not a.custom}
            self.bound = {id: self.base(id) for id in self.actions}
            self.mouse, self.mouse_preset = {}, DEFAULT_PRESET
        for entry in data.get("custom_actions", []) or []:
            try:
                id, error = self.add_custom(
                    entry["label"], entry["steps"], entry.get("context", "global"), id=entry.get("id")
                )
            except (KeyError, TypeError):
                id, error = None, "bad entry"
            if error:
                report.invalid.append(str(entry.get("id", "custom action") if isinstance(entry, dict) else entry))
        table = data.get(key)
        if table is None and key == "overrides":
            table = data.get("bindings", {})
        for id, chords in (table or {}).items():
            if id not in self.actions:
                report.unknown.append(id)
                continue
            if isinstance(chords, str):
                chords = [chords]
            parsed = [parse_chord(c) for c in chords] if isinstance(chords, list) else [None]
            if any(p is None for p in parsed):
                report.invalid.append(id)
                continue
            self.bound[id] = list(dict.fromkeys(p for p in parsed if p))
            report.applied += 1
        mouse_preset = LEGACY_PRESETS.get(data.get("mouse_modifier_preset"), data.get("mouse_modifier_preset"))
        if mouse_preset in (DEFAULT_PRESET, REAPER_PRESET):
            self.mouse_preset = mouse_preset
        for key_, behavior in (data.get("mouse_modifiers") or {}).items():
            context_id, _, mods = str(key_).partition("|")
            context = next((c for c in MOUSE_CONTEXTS if c[0] == context_id), None)
            if context is None or behavior not in context[4] or parse_mods(mods) is None:
                report.invalid.append(str(key_))
                continue
            self.mouse[f"{context_id}|{parse_mods(mods)}"] = behavior
        if isinstance(data.get("preset") or data.get("name"), str):
            self.preset = LEGACY_PRESETS.get(data.get("preset") or data.get("name"), data.get("preset") or data.get("name"))
        report.conflicts = [f"{a} and {b}" for a, b in self.all_conflicts()]
        self.changed()
        return report

    def read_file(self):
        try:
            with open(self.path, encoding="utf-8") as stream:
                data = json.load(stream)
            return data if isinstance(data, dict) else {}
        except FileNotFoundError:
            return {}

    def load(self):
        if not self.path:
            return Report()
        try:
            data = self.read_file()
        except (OSError, ValueError) as error:
            report = Report()
            report.error = f"Cannot read {self.path}: {error}"
            return report
        self.mtime = self._stat()
        return self.apply_section(data.get(SECTION, {}))

    def reload_if_changed(self):
        if self.path and self._stat() != self.mtime:
            return self.load()
        return None

    def save(self):
        """Writes the ReAudition section, keeping RUT's own entries in the file untouched."""
        if not self.path:
            return "No keybindings file"
        try:
            data = self.read_file()
        except (OSError, ValueError) as error:
            return f"Cannot read {self.path}: {error}"
        if not data:
            data = {"format": FORMAT, "version": VERSION, "preset": "RUT default", "overrides": {}}
        data[SECTION] = self.section()
        try:
            _write_json(self.path, data)
        except OSError as error:
            return f"Cannot write {self.path}: {error}"
        self.mtime = self._stat()
        return ""

    def _stat(self):
        try:
            return os.stat(self.path).st_mtime_ns
        except OSError:
            return None

    def export_template(self, path, name):
        section = self.section()
        data = {
            "format": FORMAT,
            "version": VERSION,
            "name": name,
            "bindings": {id: self.bindings(id) for id in self.actions},
            "custom_actions": section["custom_actions"],
            "mouse_modifiers": section["mouse_modifiers"],
            "mouse_modifier_preset": section["mouse_modifier_preset"],
        }
        try:
            _write_json(path, data)
        except OSError as error:
            return f"Cannot write {path}: {error}"
        return ""

    def import_template(self, source):
        """Accepts a ReAudition template, a RUT keybindings file with a ReAudition section, or a RUT full
        export (whose "bindings" include the rv.* actions)."""
        report = Report()
        try:
            if isinstance(source, (str, bytes)) and str(source).lstrip().startswith("{"):
                data = json.loads(source)
            else:
                with open(source, encoding="utf-8") as stream:
                    data = json.load(stream)
        except (OSError, ValueError) as error:
            report.error = str(error)
            return report
        if not isinstance(data, dict) or data.get("format") != FORMAT:
            report.error = 'Not a RUT keybindings file (format must be "rut-keybindings")'
            return report
        if isinstance(data.get(SECTION), dict):
            return self.apply_section(data[SECTION])
        ours = dict(data)
        for key in ("bindings", "overrides"):
            if isinstance(data.get(key), dict):
                ours[key] = {k: v for k, v in data[key].items() if k.startswith("rv.")}
        key = "bindings" if "bindings" in data else "overrides"
        report = self.apply_section(ours, key=key)
        return report


def parse_mods(text):
    folded = re.sub(r"\s+", "", str(text)).casefold()
    if not folded or folded == "none":
        return ""
    mods = set()
    for token in folded.split("+"):
        if token not in _MODS or _MODS[token] in mods:
            return None
        mods.add(_MODS[token])
    return mods_text(mods)


_current = None


def current():
    return _current


def mouse_behavior(context_id, state):
    """Behavior id for a mouse gesture in a context with Tk event state (works without a registry)."""
    registry = _current or _fallback()
    return registry.mouse_behavior(context_id, event_mods(state))


def scrub_mode():
    return bool(_current and _current.scrub_mode)


_fallback_registry = None


def _fallback():
    global _fallback_registry
    if _fallback_registry is None:
        _fallback_registry = Registry(load=False)
    return _fallback_registry
