# Where your files are kept

`snes_player` and [Snaggles](../tools/snaggles/README.md) keep your files in one directory: the controller mappings you write, the save a cartridge with a battery writes for itself, the states you save, and Snaggles's settings. The directory is the one your operating system sets aside for an application's per-user files — the player asks the platform where that is rather than deciding for itself, so it is the right place on every system it runs on. `snaggles --user-files` prints the same directory.

Ask it:

```
snes_player --user-files
```

It prints the directory and exits, opening nothing. Everything below is relative to what it printed.

## Contents

- [The layout](#the-layout)
- [Your controller mapping](#your-controller-mapping)
- [A cartridge's save](#a-cartridges-save)
- [A saved state](#a-saved-state)
- [Snaggles's settings](#snaggless-settings)
- [Keeping it somewhere else](#keeping-it-somewhere-else)
- [See also](#see-also)

## The layout

| Directory | Holds | Written by |
|---|---|---|
| `config/input/` | `.snagpad` files — controller mappings. `default.snagpad` here is the mapping the player runs with when you give it no `--config` | you, and Snaggles from Settings ▸ Controls |
| `config/input/presets/` | `<name>.snagpad` — the controller mapping presets Snaggles saves and imports | Snaggles, from Settings ▸ Controls |
| `sram/` | `<cartridge>.srm` — a cartridge's battery-backed save | the player and Snaggles, while you play |
| `states/<cartridge>/` | `1.snagstate` to `10.snagstate` — the states saved of a game, one a slot | the player and Snaggles, at Save State |
| `config/snaggles.snagsettings` | Snaggles's settings, the places of its windows and the games and disassemblies opened most recently | Snaggles, when you change one |

No directory is made until something is put in it, so a fresh install has nothing in it at all and a cartridge without a battery leaves no `sram/` behind.

## Your controller mapping

The player takes its mapping from the first of these it finds:

1. `--config <file>`, whatever you name.
2. `config/input/default.snagpad`, where your files are kept.
3. The mapping built into the tool.

It says at the start which one it took. To begin from the shipped mapping and change it:

```
snes_player --default-config > "$(snes_player --user-files)/config/input/default.snagpad"
```

Make `config/input/` yourself if it is not there. The file's form is [pad-config.md](pad-config.md); a line it cannot read is refused by name, and the run stops rather than starting with half a mapping.

## A cartridge's save

A cartridge whose header declares a battery keeps what it writes, in `sram/<cartridge>.srm` — the cartridge's own file name with `.srm` for its extension, wherever you opened the image from. That is the same file bsnes, snes9x and Mesen read and write, so a save made here opens there and one made there opens here.

The file is read into the cartridge before its first instruction and written while you play, each time the machine reports that the save changed — which it does once a frame, as the frame's picture is finished, when that frame changed it, and not at all in a frame that did not. Closing the window writes whatever the last moments left.

Two things it will not do. A file whose size is not the size the cartridge declares is **left exactly as it is** — the cartridge boots on its own power-on memory and that run keeps nothing, so a save belonging to something else is never overwritten on a guess; the player says so when it starts. And a save that would be written with the bytes it already holds is not written at all.

If the disk refuses a write, the run carries on and the player tells you once. Your game is not interrupted for it.

## A saved state

Save State keeps the whole machine — the processors, the memory, the picture and sound chips, what is in each controller port, and the cartridge's save — in a file, and Load State puts it back, so the game carries on from that moment. A game has ten slots. The file for a slot is `states/<cartridge>/<slot>.snagstate`: the cartridge's own file name with its extension dropped, wherever you opened the image from, so `game.sfc` in slot 3 is `states/game/3.snagstate`. The directory is made by the first save into it, and a save replaces the slot's file whole, as the store writes every file.

The keys, the menus and what each says on screen are in [tools/player/README.md](../tools/player/README.md#saving-a-state) and [tools/snaggles/README.md](../tools/snaggles/README.md#playing-a-game).

A state belongs to one game on one console. The file begins with a header that names the game, by the SHA-1 of its image without any copier header (the hash the No-Intro catalogs give it, so a copy with a header and one without are the same game), and the console's region; then come the machine's own bytes. A state is not loaded, and the game carries on untouched, where:

| The file | What is said |
|---|---|
| is not a saved state at all | This file isn't a saved state. |
| belongs to another game | This state belongs to another game. |
| was saved on the other region's console | This state was saved on a PAL console. (or an NTSC one) |
| is shorter or longer than its header says | This file is cut short. |
| was written by another version's form | This state was saved by another version of Snaggletooth. |

Loading a state puts the cartridge's save back as it was when the state was saved, and the next frame writes that to `sram/<cartridge>.srm`, so a save the game made after the state was saved is replaced. What each controller port holds is what you hold: the devices are read again at the next frame.

Load State leaves the game alone in two kinds of run, and says so: a run that disassembles as it plays, whose disassembly is of the run as it was played from power-on, and a run that reads a recorded script or writes one, which a state would make a run nobody can replay. Save State works in every run.

The form of the file is the player's own: [tools/player/state_file.h](../tools/player/state_file.h) gives the header field by field. A program embedding the core takes and restores the same state as bytes through `SnesState::asBytes`, `SnesState::fromBytes` and `Snes::restore` ([snes-machine.md](snes-machine.md)).

## Snaggles's settings

Snaggles keeps every setting of its Settings window, the speeds aside, in `config/snaggles.snagsettings`, with where its stats window was left and the ten games and disassemblies opened most recently. It reads the file at launch and writes it whole, as the store writes every file, whenever you change a setting, a window's size or place, or the recent list. Options given on Snaggles's command line apply to the first game alone and are never written. The file's form, and what each line means, is [tools/snaggles/README.md](../tools/snaggles/README.md#the-settings-file); a line Snaggles cannot read is skipped and keeps its default, so the file never keeps Snaggles from opening.

## Keeping it somewhere else

`SNAGGLETOOTH_USER_FILES` replaces the directory whole:

```
SNAGGLETOOTH_USER_FILES=/Volumes/stick/snaggletooth snes_player game.sfc
```

Everything above then happens under that directory instead, and `--user-files` prints it. A name inside the store is always a relative path: one that begins at a root, carries a drive, or climbs out with `..` is refused, so nothing the player writes lands outside the directory it was given.

## See also

- [pad-config.md](pad-config.md) — the form of a `.snagpad` mapping.
- [tools/snaggles/README.md](../tools/snaggles/README.md) — Snaggles, its settings and the settings file's form.
- [input-script.md](input-script.md) — recording and replaying a run.
- [snes-machine.md](snes-machine.md) — the machine's own report that a save changed, which is what a program embedding the core watches, and the state as bytes.
