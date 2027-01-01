# Test in a running game

RUT reads the log of a running Season 3 game as it comes, sends console commands and script code, and gives back what the game printed because of them. So you, or an AI agent, can look at an answer and decide the next step in the same game.

## Jobs on this page

- [Get ready](#get-ready)
- [In which order to test](#in-which-order-to-test)
- [Start and stop a game](#start-and-stop-a-game)
- [Send a command and read the answer](#send-a-command-and-read-the-answer)
- [Use your own debug prints](#use-your-own-debug-prints)
- [Say what you expect](#say-what-you-expect)
- [Read everything since the last answer](#read-everything-since-the-last-answer)
- [Change script without a new start](#change-script-without-a-new-start)
- [Look at players and entities](#look-at-players-and-entities)
- [See what changed in the picture](#see-what-changed-in-the-picture)
- [When something fails](#when-something-fails)
- [Watch a job of RUT](#watch-a-job-of-rut)
- [Save a session and play it again](#save-a-session-and-play-it-again)
- [Add your own fields and logs](#add-your-own-fields-and-logs)

Every command here starts with `resource_universal.exe runtime-diagnostics`. Add `--json` for an answer that a program reads. `--game-root` names the folder of the game and is not needed while only 1 game runs. A command that did not work ends with exit code 1.

## Get ready

1. **Install the plugin.** Install "Live Console" in ReDeploy. Pictures also need "RSGD GPU Debugger".
2. **Know what it does.** It works only in a game started with `-dev` or `-devsdk`. It opens no network connection: RUT and the game exchange files in `platform\ReSourceLiveConsole` in the folder of the game.

## In which order to test

1. **Look it up.** Find out what the function or command should do and print.
2. **Print it.** Add debug prints with a mark of your own and the values as `name=value`, for example `[heat] value=40`.
3. **Run it.** Send the command or the code with `--tag` and `--expect`.
4. **Compare the text.** Output, errors, position, health, entities and console variables answer most questions.
5. **Take a picture last.** Use one only when the result is visual and cannot be predicted or read as text: HUD, effects, light, models, materials. Nobody needs a picture to know what `+forward` does.
6. **Look at 1 picture.** The answer says in words what changed and where. If you still need to look, open the small crop (`look.png`), not every picture.

## Start and stop a game

1. **Start.** The command comes back when the level can be played, or says why it cannot, with the last lines of the log.

   ```text
   start --game-root "D:\Games\R5" --map mp_testingsandbox --mod MyMod
   ```

2. **See what runs.** `games` lists every running game with its map and whether RUT started it.
3. **Stop.** `stop` closes only a game that `start` has started, and puts back the video settings and the mod list.

## Send a command and read the answer

1. **Send.** Give 1 or several commands, each in quotes.

   ```text
   send "sv_gravity 400" "sv_cheats"
   ```

2. **Read the answer.** Each command has its own output. An unknown command, one that needs `sv_cheats 1` and one that printed nothing are named as such. What the game printed right after it, warnings and script errors with their call stack follow.
3. **Listen longer.** `--listen 5` goes on for 5 seconds. `--until "Round started"` goes on until such a line or a script error comes, for 60 seconds unless `--listen` says another time.
4. **Read the times.** In the JSON, `times` has when the command was sent, when the game ran it, when its first line came and when it was done.
5. **Know the limit of the game.** 1 console command has at most 511 characters and 64 words. RUT sends the commands of a line with `;` one by one, so the limit counts for each. Longer work goes into `script`, which has no such limit.
6. **Find a name.** `commands gravity` searches all commands and console variables.
7. **Change a console variable for a while.** `convar --set sv_gravity=400` keeps the value from before, and `convar --restore` puts it back.

## Use your own debug prints

Give your mark with `--tag`. RUT waits until a line with it comes, and gives only the lines with it and script errors. In the JSON, `tagged` has the values of each line as numbers, texts and vectors.

```text
script "MyMod_AddHeat( GetPlayerArray()[0], 40 )" --tag "[heat]"
```

## Say what you expect

`--expect` takes a line, or a name with a value. The name is looked for in the printed values, then in the value the code returned, then in the console variables. The answer says met or not met, with the real value.

```text
script "MyMod_AddHeat( GetPlayerArray()[0], 40 )" --tag "[heat]" --expect value=40 --expect left=10..60 --expect "sv_gravity>=700"
```

## Read everything since the last answer

Every answer ends with a cursor. `read --since CURSOR` gives everything the game printed after it, also what no command caused. `read --reader NAME` remembers the place for you. `--errors` counts each different script error once. `--wait "text"` waits for a line, and `--follow` prints lines as they come.

## Change script without a new start

1. **Run new code.** `script` runs code on the server, or with `--side client` and `--side ui` on the others. `--file` reads it from a file. Code with `return` and a single expression give their value back.
2. **Read changed files.** `reload level` loads the level again with the changed server and client script. `reload ui` does it for UI script, and `reload weapons` for the weapon files.
3. **What does not work.** Code sent with `script` cannot define a named function or replace one of the game, because the game compiles it on its own. Change the file and use `reload level`. New RPAKs and plugins need a new start.

## Look at players and entities

`state` gives the map, the game state and every player with position, view, health and weapon. `entities` lists entities by class, name or distance, with their key values:

```text
entities --class "prop_*" --near 1 --radius 500 --keys --first 10
```

`--near 1` is the entity with the index 1, or give 3 numbers for a position.

## See what changed in the picture

1. **Ask for it.** `send` and `script` take pictures only with `--pictures`. RUT takes 8 before (`--before` changes it, 3 is the least), runs the command, and takes as many as you say after it.

   ```text
   send "cl_drawhud 0" --pictures 1 --still
   ```

2. **Read the answer.** It says whether the picture changed, how much of it, and where. A game also moves by itself. RUT measures that with the pictures from before, and only what goes beyond it counts.
3. **Choose the moment.** `--delay` is the time until the first picture, 0.5 seconds if you leave it out. With `--until` or `--tag` the picture comes when that line comes.
4. **Keep the view still.** `--still` holds the players while the pictures are taken. `--slow 0.1` runs the game at a tenth of its speed. Both are put back afterwards.
5. **Look closer.** `--area X Y WIDTH HEIGHT` compares only this part at full size. `look.png` shows the largest changed area before and after, `sheet.png` the whole pictures with the changed parts marked.

## When something fails

- **A part of the answer.** A field, log or picture that does not work is named under `notRead` or `pictures.failed` with the reason. The rest of the answer still comes.
- **The game ends or crashes.** The answer has the last lines, the last errors and the cause of the crash with its call stack. `start` begins a new game right away and first puts back the files the old one changed.

## Watch a job of RUT

`read --job NAME` reads the live log of a job of RUT, such as a port or a map build, with the same cursors, filters and waiting. The name is a part of what `jobs` lists.

```text
read --job porting --since start --wait "texture"
```

The answer also has the status of the job: step, progress, items at work, failures and the time left.

## Save a session and play it again

1. **Several steps at once.** `run` does commands, script, waiting and pictures in the order you give them.

   ```text
   run --set sv_gravity=400 --script "MyMod_Jump()" --wait "[jump] landed" --restore --save jump.json
   ```

2. **Save what you did.** `record` shows what was sent to this game and what came back, and `record --save test.json` keeps it.
3. **Play it again.** `replay test.json` runs the steps and says which of them gave something else. `--exact` also compares values and output.

## Add your own fields and logs

Put a file `live-test.json` in the folder of your mod. It works while the mod is on, and RUT does not have to change. The code is script code of your mod.

```json
{
  "format": "resource-live-test-data-v1",
  "state": {
    "players": { "fields": { "heat": "MyMod_GetHeat( player )" } },
    "turrets": {
      "side": "server",
      "each": "GetEntArrayByScriptName( \"my_turret\" )",
      "as": "turret",
      "fields": { "index": "turret.GetEntIndex()", "ammo": "MyMod_GetAmmo( turret )" }
    }
  },
  "logs": [ { "name": "my plugin", "path": "platform/MyPlugin*.log", "kind": "my plugin" } ],
  "kinds": [ { "kind": "heat", "pattern": "^\\[heat\\]" } ]
}
```

- **state**: new fields in `players`, `level` and `entities`, or a new group. `side` is server, client or ui. `each` is the list and `as` the name of 1 of its entries in the code; without them the group is 1 set of values. A field that cannot be read is named with the reason, and the others still come.
- **logs**: more text files that are read together with the log of the game. `time` can be a pattern for the time in each line.
- **kinds**: a name for lines that fit a pattern, for `read --kind`.
