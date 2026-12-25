# Snaggles

Snaggles is Snaggletooth's emulator: a game in a window, with a menu bar, a Settings window, the games and disassemblies you opened most recently, and disassemblies kept as projects. It runs a game exactly as [`snes_player`](../player/README.md) does — the same machine, pacing, sound, controllers, recordings and disassembly — with menus and settings around it.

## Contents

- [Opening it](#opening-it)
- [The command line](#the-command-line)
- [The menus](#the-menus)
- [Playing a game](#playing-a-game)
- [The game window](#the-game-window)
- [Opening another game](#opening-another-game)
- [Speed](#speed)
- [The Settings window](#the-settings-window)
- [Your controller mapping](#your-controller-mapping)
- [The settings file](#the-settings-file)
- [Disassemblies](#disassemblies)
- [The disassembly's stats](#the-disassemblys-stats)
- [Quitting](#quitting)
- [Building it](#building-it)
- [See also](#see-also)

## Opening it

On the Mac, Snaggles is an application, `Snaggles.app`, opened from the Finder or the Dock with no terminal. The menu bar is the application: each game opens in a window of its own, and closing that window ends the game while Snaggles keeps running. With no game there is no window. Opened with no game, and when you click its Dock icon with no window showing, Snaggles shows the Open Game chooser; the menu bar works beside it, so you can open a recent game or a disassembly instead, and the chooser closes.

On Windows and Linux, Snaggles is one window that is always there. With no game it shows `Open a game to start playing.`, an `Open Game…` button, and the five games and disassemblies you opened most recently, each a button. A game opens in that window, and when the game ends the window shows this again. Closing the window quits Snaggles.

## The command line

```
snaggles [<image> | <disassembly folder>] [options]
snaggles --default-config
snaggles --user-files
```

On the Mac the command is the executable inside the application, `Snaggles.app/Contents/MacOS/Snaggles`, or `open Snaggles.app --args <arguments>`.

Snaggles takes every option `snes_player` takes, and each means what it means there ([tools/player/README.md](../player/README.md)); the image is optional. `--emulation-thread` changes nothing here: every game Snaggles runs has its machine on a thread of its own ([Playing a game](#playing-a-game)). With an image, Snaggles opens with that game running. With a folder holding a disassembly, it opens that disassembly ([Disassemblies](#disassemblies)). `--disasm <directory>` with an image disassembles into that directory as `snes_player` does, without making it a project.

The options override your settings for the first game alone. They are not written to the settings file, and the Settings window shows them while that game is open; once you change one of those settings yourself, your change is kept. `--unthrottled` opens the first game at Unlimited speed. `--default-config` and `--user-files` print what they print for `snes_player` and exit. A command line Snaggles refuses prints the option list and what was wrong, and exits with `snes_player`'s codes.

## The menus

The Mac's menu bar:

| Menu | Items |
|---|---|
| Snaggles | About Snaggles · Settings… ⌘, · Services · Hide Snaggles ⌘H · Hide Others ⌥⌘H · Show All · Quit Snaggles ⌘Q |
| File | Open Game… ⌘O · New Disassembly… · Open Disassembly… · Open Recent ▸ · Close Window ⌘W |
| Emulation | Resume ⌘P · Pause ⌘P · Stop · Reset ⌘R · Save State ⌘S · Load State ⌘L · Slot ▸ 1 ⌘1 to 9 ⌘9, 10 ⌘0 · Next Slot ⌘= · Previous Slot ⌘- · Speed ▸ |
| Input | Port 1 ▸ Automatic · Controller · Multitap · None · Port 2 ▸ the same |
| View | Window Size ▸ 1× to 6× · Enter Full Screen ⌘↩ |
| Window | Minimize ⌘M · Zoom · Show Disassembly Stats ⌘D · Attach Stats to Game Window · Bring All to Front |

Windows and Linux:

| Menu | Items |
|---|---|
| File | Open Game… Ctrl+O · New Disassembly… · Open Disassembly… · Open Recent ▸ · Close Game Ctrl+W · Settings… Ctrl+, · Exit (Windows) or Quit Ctrl+Q (Linux) |
| Emulation | Resume Ctrl+P · Pause Ctrl+P · Stop · Reset Ctrl+R · Save State Ctrl+S · Load State Ctrl+L · Slot ▸ 1 Ctrl+1 to 9 Ctrl+9, 10 Ctrl+0 · Next Slot Ctrl+= · Previous Slot Ctrl+- · Speed ▸ |
| Input | Port 1 ▸ Automatic · Controller · Multitap · None · Port 2 ▸ the same |
| View | Window Size ▸ 1× to 6× · Full Screen F11 |
| Window | Show Disassembly Stats Ctrl+D · Attach Stats to Game Window |

On Windows the menu bar is the window's own and Alt opens it; on Linux it is drawn across the top of the window, with the game's picture under it. In full screen neither is there ([The game window](#the-game-window)).

Window Size checks the preset the window is at, and none while the window is at a size of your own; its sizes are dimmed in full screen. Enter Full Screen reads Exit Full Screen in full screen on the Mac, and Full Screen is checked there on Windows and Linux. On Windows and Linux Alt+Return is full screen beside F11.

Input sets what is in each of the console's two controller ports, as plugging something into the console does. Automatic, the default, is a controller while the keyboard or a controller drives the port, and nothing otherwise. Controller is a controller whether or not anything drives it; with nothing driving it, the game sees a controller with no button pressed. Multitap is Nintendo's multitap, with four sockets, A to D, each a controller while the keyboard or a controller drives it. None is an empty port, whatever is connected to the computer. The kind in use is checked. A choice applies to the running game at once and is kept for every game after it. A multitap's sockets fill as the ports do, in the order your mapping's `port` gives: with a multitap in port 2, the first controller takes port 1 and the next four take sockets A to D ([pad-config.md §5](../../docs/pad-config.md#5-ports)). Port 1 and Port 2 are `snes_player`'s `--port1` and `--port2`. A game replayed from a recorded run has what the run says is in each port, whatever Input says.

Resume and Pause carry your controller mapping's first pause chord, Reset its first reset chord, and Save State, Load State, each slot, Next Slot and Previous Slot their own hotkey's first chord, so the menus show the keys the game takes; a mapping with no such chord leaves the item without one. Slot lists the ten slots, each saying whether a state is kept in it — `3 — Saved`, `4 — Empty` — with the slot standing checked. Save State and Load State are dimmed with no game and while the game closes, and Load State in a game being disassembled or replayed from a recorded script or recording one. Close Window and Close Game end the game; on the Mac, Close Window closes the Settings, New Disassembly or Disassembly window instead when that window has the keyboard. Show Disassembly Stats reads Hide Disassembly Stats while the stats show.

Open Recent lists the games you opened most recently, then a separator and the disassemblies, each newest first, and Clear Menu last. A game is listed by its file name and a disassembly by its folder's name followed by ` — Disassembly`; two that would read the same add the name of the folder each is in. Snaggles keeps ten. An entry whose file or folder is gone is said to be missing and leaves the list.

## Playing a game

The keyboard and every controller connected drive the game as they do in `snes_player`: the controllers connected before the game opens are taken as it opens, each in the lowest place free, and the keyboard drives the game while the game's window has the keyboard. What is in each port — a controller, a multitap or nothing — is the Input menu's ([The menus](#the-menus)). Your controller mapping is the one Settings ▸ Controls has in use ([Your controller mapping](#your-controller-mapping)), or for the launch's first game the file `--config` names ([pad-config.md](../../docs/pad-config.md)).

Emulation ▸ Pause stops the game between two runs of the machine: no cycle runs, the last picture stays, and the title says `Paused`. Resume, or the pause chord, plays it on. While the game is being disassembled, Pause and Resume are the disassembly's own pause, with its panel over the game ([Disassembling as you play](../player/README.md#disassembling-as-you-play)). Reset is the console's reset button; a game replayed from a recorded script, or recording one, leaves it alone, as `snes_player` does. Stop ends the game.

Emulation ▸ Save State keeps the game's whole state in the slot standing, and Load State puts the game back in it; Slot, Next Slot and Previous Slot choose the slot, and so do your mapping's slot hotkeys. Each says what it did in a line at the bottom left of the game for two seconds: `Slot 3 — Saved` or `Slot 3 — Empty` for a slot chosen, `State Saved in Slot 3`, `State Loaded from Slot 3`, `Slot 3 Is Empty`. The slot you chose last is kept for every game after it. A state is of one game on one region's console: a file that is another's, or that Snaggles can't read, or a disk that refuses a save, shows an alert — `The State Can't Be Loaded` or `The State Can't Be Saved` — saying why, and the game plays on as it was. Load State does nothing in a game being disassembled, or replayed from a recorded script or recording one, and says so. The files and what each refusal says are [user-files.md §A saved state](../../docs/user-files.md#a-saved-state); the keys and what a load does are `snes_player`'s ([Saving a state](../player/README.md#saving-a-state)).

Settings ▸ General ▸ Pause When Snaggles Is in the Background pauses the game when you switch to another application and resumes it when you come back, unless you paused it yourself. It is off by default.

The game plays on, picture and sound, while a menu is open, while a window — the game's, Settings, the stats — is moved or resized, and while an alert is up, the `Close “<running>”?` alert among them. On Linux an alert is a small window Snaggles draws itself, as it draws its menu bar there, with the same title, text and buttons; Return answers the button that goes on and Escape answers Cancel. Pause, a disassembly's stop and Pause When Snaggles Is in the Background are what stop a game; nothing else does. Every game runs with its machine on a thread of its own for this ([The machine on its own thread](../player/README.md#the-machine-on-its-own-thread)), and there is no setting for it.

While a menu is open the keyboard does not drive the game: a key you were holding lets go as the menu opens, and drives the game again once the menu is closed and you press it again. A controller drives the game throughout.

## The game window

The game's window takes any size. The picture is fitted to it: 256 pixels across to the picture's 224 or 239 lines, as large as the window holds, centered, with black around it, drawn at your display's own pixels. Each pixel of the window shows the part of the picture it covers: a window pixel inside one of the picture's pixels shows that pixel, and one across two shows the two mixed by how much of it each covers. At a whole multiple every window pixel lies inside one, and the picture is exactly the console's pixels, each a block of the same size.

**Window Size** puts the window at the picture times 1 to 6, and the window follows the picture there: a game that moves between 224 and 239 lines grows and shrinks it. Drag an edge and the window keeps the size you gave it, the picture fitted inside; Snaggles keeps that size and opens the next game's window at it, at this launch and the next. Choosing a Window Size puts the window back at that preset. A game's hi-res and interlaced pictures fill the same rectangle as its others, each pixel half as wide or half as tall, as a television showed them, and the window does not change size for them.

**Full screen** is the same picture fitted to the screen. On the Mac it is View ▸ Enter Full Screen, ⌘Return or the window's green button, and the game's window gets a space of its own, the menu bar showing when the pointer reaches the top of the screen and the stats window showing over the game. On Windows and Linux it is View ▸ Full Screen, F11 or Alt+Return, and the menu bar is gone until you leave full screen; every key works there. A game opens in full screen where the last one was left in it, and on Windows and Linux the window starts in full screen where Snaggles was left so. Leaving full screen puts the window back at its preset, or at the size you gave it.

**Pixel Shape**, in Settings ▸ General, is Square — every pixel as wide as it is tall — or TV, the width a television gave each pixel: 8:7 on a 60 Hz console and about 1.386 on a 50 Hz one, so a 50 Hz game is wider. A window at a preset takes the new shape's width at once.

**Interface Size**, in Settings ▸ General, is the size of what Snaggles draws over the game in its window — the disassembly's panel, the attached stats and, on Linux, the menu bar and the empty window's buttons: Small, Medium (the default, the Settings window's own size), Large or Extra Large. It does not change with the window's size. The Settings, New Disassembly and stats windows keep their size.

The picture is drawn on the GPU. Where no GPU device opens for it, it is drawn with SDL's pixel-art filter, which is close to it, and the status lines say so ([A window of any size](../player/README.md#a-window-of-any-size)).

## Opening another game

Opening a game or a disassembly while another is running asks first: `Close “<running>”?`, with `Cancel` and `Close and Open`. The running game then ends as Stop ends it — a disassembly finishes its close in full, writing its last tree — and the new one opens after it. A game already ending is not asked about again.

## Speed

Emulation ▸ Speed runs the game at 50%, 75%, 100%, 150%, 200% or 300% of the console's rate, or Unlimited, as fast as the machine runs. Away from 100% the game is not held to your display's refresh: its frames are paced to the speed you chose, the window is drawn at most once a refresh, and the sound plays at the same speed, its pitch moving with it as a tape's does. The speed takes effect at the next frame. A recording, `Stop After` and the disassembly count the console's own time, which a speed does not change.

Every game opens at 100%, or at Unlimited where the command line gave `--unthrottled`. The speed is not kept between games.

## The Settings window

Settings… opens a window of its own with six tabs. Each setting has a line under it saying what it does. Play Sound, Window Size, Pixel Shape, Interface Size, Pause When Snaggles Is in the Background and the controller mapping apply at once; everything else applies to the next game you open, and while a game is open the window says `Changes take effect the next time you open a game.`

| Tab | Settings |
|---|---|
| General | Region (Automatic, NTSC, PAL) · Sync to Display (Automatic, On, Off) · Interlaced Games (Weave, Bob, Off) · Play Sound · Window Size (1× to 6×, Custom at a size of your own) · Pixel Shape (Square, TV) · Interface Size (Small, Medium, Large, Extra Large) · Pause When Snaggles Is in the Background |
| Controls | [The controller mapping](#your-controller-mapping) (Preset, Reset All to Default, Device, each button, Port, the hotkeys) · Replay a Recorded Run (Off, a script, or a folder of scripts) |
| Recording | Record Each Game · Folder |
| Performance | Draw the Picture on Its Own Thread · Run the Sound Chip on Its Own Thread · Draw the Picture on the GPU |
| Disassembly | Create a Git Repository · Commit Each Session · RAM · Files · Snapshots · Buffer Folder · Threads · Resume At |
| Diagnostics | Check Every Picture Line · Compare the GPU and CPU Pictures · Stop After · Print Status Lines |

Each is the `snes_player` option of the same purpose: Region is `--region`, Sync to Display `--vsync`, Interlaced Games `--interlace`, Play Sound off is `--mute`, Window Size `--scale`, a mapping file `--config`, a replay `--input` or `--input-dir`, recording `--out`, the three Performance boxes `--ppu-thread`, `--apu-thread` and `--gpu-ppu`, the Disassembly sizes and folder the `--disasm-*` options, Check Every Picture Line `--ppu-verify`, Compare the GPU and CPU Pictures `--gpu-verify`, Stop After `--seconds`, and Print Status Lines off `--quiet`. Pixel Shape and Interface Size are Snaggles's own and have no option. While a disassembly is open, the two thread boxes show checked and dimmed: a disassembly runs both. The Disassembly tab's settings apply to every disassembly you open. A size field reads as the `--disasm-*` options do, in GB; one that does not read is marked in red and changes nothing.

## Your controller mapping

The Settings window's Controls tab holds the controller mapping: what holds each of the console's twelve buttons on the keyboard and on controllers, which port each goes to, and the sixteen hotkeys. A change applies at once, to the running game and to the chords the menus show, and is kept.

**Presets.** The Preset pop-up at the top shows the mapping in use. Default is the shipped mapping, and choosing it puts the shipped mapping in use. A change made while Default is selected is your own mapping, which the pop-up shows as Custom until you choose Default again or save it as a preset. Save as Preset… asks for a name, keeps the mapping in use under it and selects it; a preset already of that name is replaced, which the window says, and Default and Custom are the pop-up's own names. Import File… asks for a mapping file, keeps it as a preset named after the file and selects it. Choosing a preset puts it in use, and a change made while it is selected is made to that preset. Delete removes the preset selected, once you confirm, and selects Default. Reset All to Default selects Default, as choosing it does; a preset you were on is left as it was.

**Devices.** The Device pop-up chooses what the rows show: Keyboard; Controller, every controller by where its buttons sit; or one family, Nintendo, Sony, Xbox, GameCube, Standard or Unknown. A family's row shows Controller's binding, dimmed, until the family binds that button itself. The shipped mapping binds the GameCube's A, B, X and Y by the letters printed on them.

**Binding.** The rows go Up, Down, Left, Right, Start, Select, A, B, X, Y, L, R. Each button's row has a field showing what holds it — a key as the keyboard names it, `Z`; a place on a controller, `South`, `Dpad Up`, `Left Stick Up`; or a letter a controller prints, `B` — then Add and Reset. Click the field and it reads `Press a key or a controller button…`: the next key, or the next controller button, stick or trigger you press, replaces what holds the row. Add keeps what is there and adds the press. Escape stops without a change. With Keyboard shown only a key binds, and with a controller device shown only a controller does. For a family that binds by letters, as the GameCube does, a face button binds as the letter the controller prints there. Reset puts the row back to the shipped mapping's and is dimmed where the row already is; on a family's row that the shipped mapping leaves to Controller, Reset takes the family's own binding away.

**Port and hotkeys.** Port is where the device's controllers go: for Keyboard a port or a multitap socket, `1`, `2`, `1a` to `2d`; for Controller Automatic or one of those; for a family Same as Controller, Automatic or one of those ([pad-config.md §5](../../docs/pad-config.md#5-ports)). Under Hotkeys a row each, in this order: Reset, Pause, Save State, Load State, Next Slot, Previous Slot and Slot 1 to Slot 10 ([pad-config.md §6](../../docs/pad-config.md#6-hotkeys)). Each takes the key you press with the modifier keys you hold, read as `Cmd+Shift+R`; a chord written `cmdorctrl` in the file reads `Cmd or Ctrl+R` and stays until you change it. Port and each hotkey have a Reset of their own.

**What is refused.** A change the mapping cannot carry is not made, and the reason shows in red under its row: a hotkey with no modifier on a key that also holds a button, one chord given to two hotkeys (`` `cmd+9` is both slot 9 and slot 10 ``), a family pinned to the same port or socket as the keyboard or another family, or a key whose name the mapping file cannot hold.

**The files.** The mapping in use is your own `config/input/default.snagpad` under Default and Custom, and `config/input/presets/<name>.snagpad` under a preset ([user-files.md](../../docs/user-files.md)). Snaggles writes it whole, in the mapping file's form ([pad-config.md](../../docs/pad-config.md)), so comments you wrote in it are not kept; the Controls tab says so under the file's name. A mapping file `--config` names is the one in use, and the one written, while the launch's first game runs, until you choose a preset. A mapping that does not read shows why, with the Preset pop-up and Reset All to Default, so you can choose another or go back to Default.

## The settings file

The settings are kept in `config/snaggles.snagsettings` among your files — `snaggles --user-files` prints where ([user-files.md](../../docs/user-files.md)). Snaggles reads the file at launch and writes it whole when you change a setting, a window's size or place, or the recent list. Its form is the controller mapping's: `#` begins a comment, `[section]` opens a section, and each setting is `name = value`:

```
# Snaggles's settings. Snaggles writes this file; the Settings window changes it.
[general]
region = automatic
sync to display = automatic
interlaced games = weave
sound = on
window size = 3
window width = automatic
window height = automatic
full screen = off
pixel shape = square
interface size = medium
pause in background = off
state slot = 1
[controls]
mapping = automatic
replay = off
replay path =
[input]
port 1 = automatic
port 2 = automatic
[recording]
record = off
folder =
[performance]
picture thread = off
sound thread = off
gpu = off
[disassembly]
git repository = on
commit each session = on
ram = 1
files = 10
snapshots = 10
buffer folder = automatic
threads = automatic
resume at = 50
[stats window]
attached = off
x = automatic
y = automatic
in game x = automatic
in game y = automatic
collapsed = off
[diagnostics]
check lines = off
compare gpu = off
stop after = 0
status lines = on
[recent]
game = /path/one.sfc
disassembly = /path/to/a disassembly
```

`window size` is the preset, 1 to 6. `window width` and `window height` are the size you gave the window, in points, which the next window opens at in the preset's place; both are `automatic` at a preset, and the two stand together or not at all. `full screen` is whether the last game was left in full screen. `pixel shape` is `square` or `tv`, and `interface size` one of `small`, `medium`, `large` and `extra large`. `state slot` is the slot Save State and Load State work, 1 to 10, as you last chose it from the Slot menu or a slot's hotkey; no option on the command line gives it. A `--scale` on the command line opens the first game at that preset over a size you gave. `port 1` and `port 2` are what is in each controller port, as Input sets it: `automatic`, `controller`, `multitap` or `none`. `mapping` is the mapping in use: `automatic` for Default and your own mapping, or the path of the preset selected.

Sizes are in GB of a billion bytes. A path is the rest of its line, its spaces at either end dropped. A line Snaggles cannot read is skipped and its setting keeps its default, so a settings file never keeps Snaggles from opening.

## Disassemblies

A disassembly is a folder holding the tree the disassembly writes as you play ([snes-disassembler.md](../../docs/snes-disassembler.md)), a copy of the game, and the disassembly's own file, `<folder name>.snagdism`:

```
# A Snaggles disassembly. Snaggles writes this file; open the folder with File ▸ Open Disassembly…
[project]
game = Some Game (USA).sfc
sha1 = 0123456789abcdef0123456789abcdef01234567
```

`game` is the game's copy, by its file name in the folder, and `sha1` is the SHA-1 of the game without any copier header — the hash the No-Intro catalogs give. Snaggles finds a disassembly by the one `.snagdism` file in its folder, whatever it is called, so renaming the folder or the file changes nothing.

**New Disassembly…** opens a small window: choose the game and the folder — the folder chooser can make a new folder — then Create. Snaggles copies the game into the folder, so the disassembly has everything it needs in one place, writes the `.snagdism` file, and opens the disassembly. A folder that holds other files, or another game's disassembly, is refused. A folder holding this game's tree keeps it, and gains the copy and the `.snagdism` file.

**Open Disassembly…**, an Open Recent entry, or a folder on the command line opens a disassembly. Every open hashes the game's copy again: a copy that is not the game the disassembly was made from is refused, and nothing is opened, written or committed. A folder holding a tree made by `snes_disasm` or `snes_player --disasm`, with no `.snagdism` file, asks for the game it was made from; the game you choose is checked against the tree, copied in, and the folder becomes a Snaggles disassembly.

**Its history.** With Settings ▸ Disassembly ▸ Create a Git Repository on, a new disassembly's folder becomes a local Git repository, with a `.gitignore` that leaves out the game's copy and the buffer's folder. A folder already inside a repository gets none of its own, and a folder with a `.gitignore` keeps it. Snaggles never adds a remote. With Commit Each Session on, the end of each session commits what it wrote — the close's last step, named `committing the session` in the title and the close's panel — with the message `Session <n>: <files> files, <instructions> instructions, <entries> entries`, where `n` is the run records the tree holds. A folder inside a larger repository commits its own paths alone. Nothing changed is no commit, and the commit's author is your Git configuration's. Where Git cannot be run, Snaggles says so and the tree on disk is whole either way. The game's copy stays out of the history; the source files are the game's code whatever the `.gitignore` leaves out, so a repository you share carries them.

While a disassembly is open, the game runs as `snes_player --disasm` runs it: the buffer, the stops at its ceilings, the pause panel, the trees made as you play, `snes_render` and `snes_verify` after each, and the close. The Disassembly tab's settings are its buffer's; the buffer folder on Automatic is `buffer` inside the disassembly's folder, removed when the game closes.

## The disassembly's stats

While a disassembly is open, its stats show in a window titled `Disassembly`:

```
Speed        60.1 fps
RAM          412 MB of 1.0 GB
Files        0 MB of 10.0 GB
Snapshots    1.2 GB of 10.0 GB
Last tree    12 files, 4,301 instructions, 38 entries, 2 stops, 98% of bytes placed, 0 notes
Status       Working…
```

Speed is the game's rate while it runs, and the disassembly's own phrase while it is stopped or finishing. Last tree reads `None yet` until a tree is written. Status is `Working…` while the disassembly makes a tree, runs a command over it or prepares, and `Idle` while it only watches the game.

The stats come in two styles, chosen by Window ▸ Attach Stats to Game Window and kept between launches:

- **A window of their own** (the default), beside the game's window, or where you last left it. On the Mac it floats over Snaggles's other windows while Snaggles is the application in use, and hides while it is not; on Windows and Linux it stays above the game's window.
- **Attached to the game's window**, over its picture: move it by its title bar, collapse it with the arrow there, and close it with its close button. Where you leave it, and whether it is collapsed, are kept.

Either way, Window ▸ Show Disassembly Stats, ⌘D on the Mac and Ctrl+D elsewhere, shows and hides them. The stats show each time a disassembly opens.

## Quitting

Quit Snaggles, ⌘Q, the system's own quit and, on Windows and Linux, the window's close button end the game first and then Snaggles. A game ending this way ends as Stop ends it: a disassembly plays out its buffer, writes its last tree, runs the two commands and commits its session, with its close panel over the game, and the cartridge's save is written.

## Building it

Snaggles is the `snaggles` target, built with `SNAGGLETOOTH_BUILD_SNAGGLES`, which is on when Snaggletooth is the top-level project. It needs SDL3 and Dear ImGui, which the submodules provide; SDL is built with its file dialogs, which give Snaggles the system's own file and folder choosers. It compiles the game window's shaders as it builds, so it needs the shader tools [Requirements](../../docs/build-and-consume.md#requirements) lists, whatever `SNAGGLETOOTH_GPU_PPU` says. To build Snaggles alone — with the tool libraries, `snes_render` and `snes_verify` it runs, and nothing else:

```
cmake -B build -DCMAKE_BUILD_TYPE=Release -DSNAGGLETOOTH_BUILD_SNAGGLES=ON \
      -DSNAGGLETOOTH_BUILD_TOOLS=OFF -DSNAGGLETOOTH_BUILD_TESTS=OFF \
      -DSNAGGLETOOTH_BUILD_PLAYER=OFF -DSNAGGLETOOTH_C_API=OFF
cmake --build build --target snaggles
```

On the Mac the build is `build/Snaggles.app`, with `snes_render` and `snes_verify` inside it, signed with the hardened runtime and verified. `SNAGGLES_CODESIGN_IDENTITY` names the signing identity, a Developer ID Application certificate in your keychain by name or hash; its default, `-`, signs ad hoc, which runs on the Mac that built it. On Windows and Linux the build is `snaggles` beside `snes_render` and `snes_verify`. Outside a Debug build, Snaggles drops the code nothing reaches and carries no local symbols. A Debug build runs the machine several times slower and says so when it starts.

## See also

- [tools/player/README.md](../player/README.md) — the run Snaggles wraps: every option, the pacing, the controllers, recordings and disassembling as you play.
- [user-files.md](../../docs/user-files.md) — where the settings file, your controller mapping and the cartridges' saves are kept.
- [snes-disassembler.md](../../docs/snes-disassembler.md) — the tree a disassembly writes.
- [build-and-consume.md](../../docs/build-and-consume.md) — the build's targets and options.
