# Driving RUT's window with a script

```
resource_universal.exe ui-drive <script.json> [--out <folder>] [--workspace <folder>] [--processors <count>] [--set name=value]...
```

Starts the normal RUT on a desktop of its own, so there is no window, no taskbar entry and no focus change, and works it with window messages: the same window procedure, the same Dear ImGui back end and the same modules as for a person. The real mouse, keyboard, clipboard and speakers are never used.

| Part | Where |
|---|---|
| Settings, caches, recent files, projects, job logs | `<out>/workspace`, or `--workspace` to share or keep one between runs |
| Report | `<out>/report.json`, written after every step |
| Pictures | `<out>/pictures/NNN-name.png` |
| Exit code | 0 passed, 1 failed, 2 not run (no script, bad JSON) |

When the window stands still for 0.25 s or more, the next step's result says so under `stalls`: how long, the functions of RUT's window thread that held it with their share of the time, and the last stack.

A failed step stops the run and adds a picture and every text on the screen to the report; when RUT crashed, its call stack too. RUT and everything it started end with the run.

The run and everything it starts have below normal priority and use at most 8 logical processors, the last ones. `--processors` sets another number.

## The script

```json
{
  "about": "What this shows",
  "vars": {"scale": "2"},
  "size": [1600, 900],
  "steps": [
    {"module": "RePort"},
    {"click": "Convert", "name": "start the job", "timeout": 10}
  ]
}
```

| Key | Meaning |
|---|---|
| `vars` | values for `${name}` in any text; `--set` wins |
| `size` | inside of the window in pixels; without it RUT's own first size |
| `start` | `false`: the script opens RUT itself with an `open` step |
| `keep_going` | `true`: go on after a failed step; the run still fails |

Always set: `${out}`, `${workspace}`, `${script}` (folder of the script), `${rut}` (the program), `${game}` (the Season 3 folder RUT finds). Comments and trailing commas are allowed.

A new workspace is a first start: a module offers its tutorial. `{"click": {"tip": "Skip tutorial"}}` closes the offer.

Every step does 1 thing and may add:

| Key | Meaning |
|---|---|
| `name` | what the report calls it |
| `timeout` | seconds. Without it: 60 for `wait`, `open` and `close`, 600 for `run` and `find`, 2 for `expect`, 5 for the rest |
| `picture` | `true` or a name: a picture after the step |
| `fails` | the step must fail and the reason must contain this text |
| `in` | `"editor"`: the ReBuild editor, which is a window of its own inside RUT |

## Naming a widget

A text is tried as: tutorial target or full id, label, text or 1 line of the text drawn on the widget, tooltip, caption beside or above it, and at last any text on the screen. An object is exact:

| Key | Meaning |
|---|---|
| `id` | tutorial target such as `kit.button.Convert`, or the full Dear ImGui label with its `##` part |
| `label`, `text`, `tip`, `caption` | only this way of naming |
| `contains` | part of the label, the drawn text or the value |
| `name` | like a plain text, for use with the keys below |
| `kind` | `button`, `tick`, `field`, `list`, `segment`, `widget`, `region` ... as `list` shows it |
| `within` | a widget or window around it |
| `nth` | 1 is the first, -1 the last. 2 fitting widgets without `nth` are an error that names both |
| `at` | `[0.9, 0.5]`: where on the widget, as parts of its width and height |
| `scroll` | `false`: do not bring it into view with the wheel |

`[x, y]` is a point in the window. A widget out of view is brought there with the wheel, also in lists that only know the rows in view. A click fails, as for a person, when the widget is `disabled`, `covered` by something else, `off screen`, or not there.

## Steps, 1 example each

```json
{"module": "ReMDL"}
{"click": "Convert"}
{"click": {"label": "Row 3"}, "holding": ["Ctrl"], "button": "middle", "times": 3}
{"double_click": {"contains": "pilot"}}
{"right_click": {"contains": "pilot"}}
{"hover": "Convert", "for": 1.5}
{"drag": {"from": "Asset", "to": "Stage"}}
{"drag": {"from": [800, 400], "by": [120, 0], "button": "right"}, "holding": "Shift"}
{"widen": {"panel": {"id": "rebuild.editor.panel.place"}, "to": 400}}
{"wheel": {"on": "Preview", "up": 3}}
{"scroll_to": "Advanced"}
{"type": {"into": {"caption": "Name"}, "text": "my_model", "enter": true}}
{"type": "goes to the field that has the caret"}
{"keys": "Ctrl+Z"}
{"tick": "Write textures"}
{"untick": "Write textures"}
{"choose": {"in": {"caption": "Format"}, "value": "SMD"}}
{"drop": {"files": ["${pack}"], "on": "Drop files here"}}
{"answer": {"path": "${pack}"}}
{"answer": {"paths": ["${a}", "${b}"], "title": "Open"}}
{"answer": {"path": "${out}/new.rpak", "overwrite": true}}
{"answer": {"button": "Save"}}
{"answer": {"cancel": true}}
{"wait": {"text": "Finished"}, "timeout": 120}
{"wait": {"job": {"tool": "port", "title": "model", "state": "done"}}, "timeout": 600}
{"wait": {"file": "${out}/exports/**/*.smd", "at_least_bytes": 1000, "as": "smd"}}
{"wait": 1.5}
{"expect": {"disabled": "Convert", "no_text": "Error"}}
{"expect": {"count": {"of": {"kind": "tick"}, "at_least": 2}}}
{"expect": {"value": {"of": {"caption": "Name"}, "is": "my_model"}}}
{"expect": {"text_fits": true}}
{"expect": {"inside": {"id": "rebuild.editor.panel.place"}}}
{"expect": {"no_file": "${out}/exports/*.tmp"}}
{"list": {}}
{"list": {"kind": "button"}}
{"jobs": {"tool": "port", "log": 40}}
{"dialogs": true}
{"threads": true}
{"file_calls": true}
{"clipboard": "text that Ctrl+V pastes"}
{"size": [1280, 720]}
{"text_scale": 1.5}
{"picture": "result"}
{"find": {"install": "*Titanfall*", "files": "**/*.rpak", "pick": "smallest", "at_least_bytes": 100000, "as": "pack"}}
{"find": {"files": "${game}/paks/Win64/*.rpak", "pick": "smallest", "holds": "efct", "as": "pack"}}
{"set": {"target": "${out}/exports"}}
{"copy": {"from": "${script}/example.json", "to": "${out}/mine.json"}}
{"run": ["setup"], "contains": "Game:"}
{"close": true}
{"open": {"files": ["${pack}"]}}
{"kill": true}
```

| Step | Notes |
|---|---|
| `type` | with `into` it replaces the text of the field (`"replace": false` adds) and checks what the field holds afterwards. It fails when the field loses the caret on the way. Sliders are opened with Ctrl+click, as by hand. A code editor is a `field` too; `{"kind": "field", "label": "##source"}` names one without a caption |
| `answer` | file, folder and message boxes. Checks like the real dialog: the file must exist, a file that is there needs `"overwrite": true`, the button must exist. While a box is open every other step fails and names it |
| `wait`, `expect` | the same conditions; `wait` has the longer time. Several keys must all hold; a list means each of them. `text`, `no_text`, `widget`, `gone`, `enabled`, `disabled`, `on`, `off`, `value`, `count`, `inside`, `module`, `state`, `typing`, `clipboard`, `text_fits`, `pictured`; `dialog`, `job`, `file`, `no_file` and `closed` stand alone |
| `text_fits` | `true`: no text on screen runs out of its widget, is cut off without an ellipsis, or is drawn over other text of its window. Text boxes and panes that scroll are left out; `{"but_in": {"id": "##canvas"}}` instead of `true` also leaves out a canvas whose content is dragged about. `self/text_fits.json` checks every module's start page with it |
| `pictured` | a widget whose rectangle really shows a picture: at least `at_least` of its pixels (.05 without it) differ clearly from its most common colour. A black stage or an empty card does not pass |
| `text_scale` | the size of all text and of the controls sized by it, as a factor of the normal size |
| `inside` | no widget in the window of this one goes past its left or right edge |
| `widen` | drags the edge of a docked window, as a person does, until it is `to` pixels wide |
| `job` | the first job of the run that fits and was not waited for yet. A failed job fails the step at once with its error. `log`: text the job's log must have |
| `file` | `*` and `?` stay in 1 folder, `**` crosses folders. Only files written since the script began, unless `"old": true`. `count`, `contains` |
| `find` | without `in` or `install`, `files` is a full path. `pick` is `first`, `smallest` or `largest`, `nth` goes on from there. `holds` takes only packages with an asset of that type; `{"type", "match", "at_least", "nth"}` says more, and `${as.asset}`, `${as.guid}` and `${as.assets}` are the name and GUID of the chosen asset and the number of them. Also sets `${as.name}`, `${as.stem}` and `${as.folder}` |
| `copy` | a file or folder into `${out}`, for a script that saves over what it opened |
| `run` | RUT's own command line with the workspace of the run, to judge a result. `exit`: the expected code |
| `close` | the close button. When RUT asks something first, the next step answers it and `{"wait": {"closed": true}}` waits for the end |
| `threads` | how many threads RUT has now and which code each of them runs |
| `file_calls` | the first one starts the count. Each later one lists the functions of RUT's window thread that waited for a file or folder since the one before, in about milliseconds. A page that stands still must list nothing |
| `dialogs` | the open dialogs, and the files, folders and links RUT gave to Windows to open. They are noted, never opened |

## Dialogs in RUT's code

Code in RUT opens message boxes and file dialogs through `foundation/dialogs.hpp`, never with the Windows calls:

```cpp
const int answer = rsr::dialogs::ask_unsaved(owner, L"The list has unsaved changes. Save them first?", L"RePackage");
```

```json
{"click": "New"}
{"answer": {"button": "Discard", "title": "RePackage", "text": "Save them"}}
```

| Function | Instead of |
|---|---|
| `dialogs::message` | `MessageBoxW` |
| `dialogs::open_file`, `dialogs::save_file` | `GetOpenFileNameW`, `GetSaveFileNameW` |
| `dialogs::create_open`, `dialogs::create_save` | `CoCreateInstance(CLSID_FileOpenDialog ...)`, `CoCreateInstance(CLSID_FileSaveDialog ...)` |
| `dialogs::browse_folder` | `SHBrowseForFolderW` |

A dialog the script does not answer fails the next step with its title and text. `tests/dialog_calls_tests.py`, also part of `build.ps1 -SelfTest`, fails on a direct call.

## What only a person can do

Minimise, maximise and resize by the window frame (use `size`), look inside the real Windows file dialog, hear sound, drag something out of RUT into another program, use a program that RUT opens, and answer the windows of the Python tools RUT starts (they stay on the hidden desktop).

## Tests

`self/` needs no game: `resource_universal.exe ui-drive-self-test` runs every script there; the ones ending in `_fails` must fail. The scripts beside this file need the games and pick their files by kind and size. `self/unsaved_*` change something in 1 module and close RUT with every answer; `files/` holds the small files made for them.
