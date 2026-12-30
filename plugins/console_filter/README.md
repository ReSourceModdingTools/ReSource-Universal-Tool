# Console Filter

Hides the console lines you choose. Whatever printed them keeps running, and hidden lines are still written to the
log files in `platform/logs`.

## Use

Type these in the console. The text is any part of the line. Upper and lower case are the same and `*` stands for any
text.

| Command | What it does |
|---|---|
| `console_filter_hide <text>` | Hides every line that contains the text |
| `console_filter_keep <text>` | Shows lines with this text even when a hide rule matches them |
| `console_filter_list` | Shows the rules with their numbers and how many lines each one hid |
| `console_filter_toggle <number>` | Turns a rule on or off |
| `console_filter_remove <number>` | Removes a rule |
| `console_filter_reload` | Reads the rules file again after an edit by hand |

Example with `miles_debug 1`: hide the sounds of doors but keep the big door.

```
console_filter_hide queuing audio event 'door_
console_filter_keep 'door_big
```

| Variable | Default | What it does |
|---|---|---|
| `console_filter_enabled` | 1 | 0 shows every line again |
| `console_filter_keep_log` | 1 | 0 also leaves hidden lines out of the log files |
| `console_filter_notice` | 60 | Seconds between lines that say how many were hidden, 0 for never |
| `console_filter_file` | `platform/cfg/user/console_filter.txt` | The rules file, from the game folder |

A line that ends the game is always shown.

## Rules file

Rules are saved here and stay after a restart. 1 rule per line, and `#` starts a comment:

```
hide queuing audio event 'door_
keep 'door_big
off hide a rule that is turned off
```

Put double quotes around a text that starts or ends with a space.

## Install

Press Add in ReDeploy, then Plugin file, and pick `bin/ResourceConsoleFilter.dll`.

## Build

`build.ps1` writes `bin/ResourceConsoleFilter.dll`. It needs the source of the SDK, already built once. Pass `-SdkRoot`
or set `RUT_SDK_ROOT`. The `build.ps1` of RUT runs it too with `-BuildModules`.

## Files

`rules.cpp` reads, matches and saves rules. `sink.cpp` finds the function every console line goes through by following
the SDK's own code, without fixed addresses. `console_filter.cpp` has the commands and the filter. When the function
cannot be found for certain the plugin says why and does not load.
