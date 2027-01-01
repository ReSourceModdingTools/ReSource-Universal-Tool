# Mods that come with RUT

Install the mods that RUT makes itself: tools for the game, and the soldiers, Titans, weapons and Pilots of Titanfall 1 and Titanfall 2.

Labels of buttons and panels are the ones RUT shows. For the numbers and names behind these jobs, see the [contents](../README.md). What each mod does is in [the full list](../lists/bundled-mods.md).

## Jobs on this page

- [Install a mod from the list](#install-a-mod-from-the-list)
- [Switch to the menus of Titanfall 1](#switch-to-the-menus-of-titanfall-1)
- [Choose the Titanfall folders](#choose-the-titanfall-folders)
- [Install again, or update](#install-again-or-update)
- [Backups and undo](#backups-and-undo)
- [Free the space again](#free-the-space-again)

## Install a mod from the list

RUT converts what the mod needs and puts it into the game.

1. **The game can stay open at first.** RUT makes the mod while you play. When it says "Waiting until the game is closed", close the game and it installs by itself.
2. **Open the list.** Open ReDeploy and click "Add" at the top right. The mods are under "Included with RUT". "Filter by name" finds 1.
3. **Read what comes with it.** "Also installs" names the other mods that it needs. RUT adds them by itself. The Plugin Loader is installed with your first mod.
4. **Install.** Click "Install".
5. **Wait.** Mods with models or sounds are made from your own files of Titanfall, so the first time takes longer. RUT shows the part that is done, the time so far and about how long it still takes. You can follow each item in the [job log](getting-started.md#follow-a-job-in-the-job-log).
6. **Play.** The mod now says "Installed". Many of these mods are needed on the server and by every player. The text of the mod says so.
7. **Take it out.** "Remove" in the same list takes the mod out of the game.

A mod that did not come from RUT can have a name that the install wants to use. RUT then asks whether to update that mod or keep it.

For a mod folder or a .zip from somewhere else, use "From somewhere else" at the end of the list. See [ReDeploy: undo with history](packages-and-mods.md#redeploy-undo-with-history).

## Switch to the menus of Titanfall 1

The mod "Titanfall 1 Menus" adds them beside those of Season 3. You choose which ones you see, and can change it while you play.

1. **All of them.** Open the console and enter `tf1_menus all`. The choice is kept for the next start.
2. **Only some.** Enter their names with a space between them, for example `tf1_menus "MainMenu InGameMenu"`. The names are `MainMenu`, `LobbyMenu` and `InGameMenu`. The menus that open from these come with them.
3. **Back to Season 3.** Enter `tf1_menus ""`.
4. **If a menu does not answer.** Press Back 4 times within 2 seconds. Season 3's menus come back and stay until you change the setting. A menu that does not open gives the screen back by itself.
5. **See what is going on.** The console shows a line that starts with `[Menus]` for everything that failed or is missing. With developer mode, the developer menu has "Titanfall 1 menus: state" and "Titanfall 1 menus: open each one".

What came from the online services of Titanfall 1 has its standard value there: your own list of matches, friends and the store is empty. What you choose in these menus is not saved yet.

## Choose the Titanfall folders

The mods from Titanfall are made from your own files of these games. RUT only reads them.

1. **Look at "Source games".** It is in the "Add" list and says for each game whether RUT found it. An installed Titanfall 2 is found by itself in most cases.
2. **Add a folder.** Click "Add folder" and choose the installed game, a folder with its packed files, or a folder with its unpacked files. RUT checks the folder, and then says "In use".
3. **Titanfall 1.** The mods from Titanfall 1 need a folder with your unpacked files of that game. They also need Titanfall 2, for the animations and the kinds of material.
4. **Or let the install ask.** If you install a mod and its game is missing, RUT says so. Choose the folder there, and the install goes on by itself.
5. **Several folders.** RUT looks through them from top to bottom. The order is in Settings, on the page Paths. See [Settings: game and tool paths](projects-and-settings.md#settings-game-and-tool-paths).

## Install again, or update

RUT keeps what it has made, so that it is not made twice.

1. **Install again.** Finished models, recolours and other parts are used again. RUT makes only what is missing or what a newer RUT makes differently.
2. **After an install that failed.** Install the mod again. The parts that were finished stay, and RUT goes on with the rest. The job log says which part failed.
3. **Only a part.** The command line can update only the packages and sounds of a mod, or add only what is missing as a mod of its own. See [Command line](../command-line.md#install-the-mods-of-rut).

## Backups and undo

A backup lets you undo an install. It is off at first, because backups take space.

1. **Switch it on.** Click More in ReDeploy, then "Keep a backup of each install". The same switch is in Settings, on the page Paths.
2. **What it does.** RUT keeps the files that an install replaces, compressed. Without a backup, the old files are deleted once the install has worked.
3. **Undo.** Open the history and click "Roll back" beside the install. A line that says "No backup" cannot be rolled back.
4. **Files that are not from RUT.** They are always kept, with or without a backup. "Put back" returns them.
5. **Delete 1.** "Delete backup" frees its space.
6. **See the files.** "Open mod backups" and "Open plugin backups" in More open the folders. The backups of mods are in the game, in `platform/RUT-backups`.

## Free the space again

RUT removes what it no longer needs by itself.

1. **What goes.** Old builds and old results in the workspace. RUT deletes only folders that it made and marked itself, never a folder that you chose.
2. **What stays.** The last 2 builds, the last failed build for 24 hours, and up to 2 GB of cache. RUT also tries to leave 20 GB of the drive free.
3. **Change it.** The amounts are set on the command line. See [Command line](../command-line.md#clean-up).
4. **Backups.** They are not removed by age. Delete those that you no longer need in the history. "Compress backups" in More makes those of older versions of RUT smaller.
