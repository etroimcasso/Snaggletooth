# Pad configuration

A pad configuration is a text file that says which keys and which places on a controller hold each of the machine's twelve buttons, and which port, or which socket of a multitap, a controller goes to. [`snes_player`](../tools/player/README.md) ships with one and uses it unless you hand it another.

> **Status.** `snes_player` reads the keyboard and every gamepad plugged in, and
> maps both through this file. The file's extension is `.snagpad`.

---

## Contents

- [1. Form](#1-form)
- [2. The keyboard](#2-the-keyboard)
- [3. The gamepad](#3-the-gamepad)
- [4. A family of its own](#4-a-family-of-its-own)
- [5. Ports](#5-ports)
- [6. Hotkeys](#6-hotkeys)
- [7. Refusals](#7-refusals)
- [8. Library](#8-library)
- [9. Stability](#9-stability)
- [See also](#see-also)

## 1. Form

A configuration is UTF-8 text in a file whose extension is `.snagpad`, in the shape of a Unix configuration file:

```
# a comment, to the end of the line

[section]
key = value
key = value, second value
```

A `#` begins a comment, a blank line is nothing, and section headers and keys are read in any case. A value is one or more entries separated by commas, and a button with more than one is held when any of them is.

Start from the one the tool ships with:

```
$ snes_player --default-config > mine.snagpad
$ snes_player cartridge.sfc --config mine.snagpad
```

`--default-config` prints the built-in configuration and exits, opening no window. What it prints is the file the tool was built from, so what you copy is what runs.

To have it picked up with no flag at all, put it at `config/input/default.snagpad` where your files are kept — [user-files.md](user-files.md) says where that is and `snes_player --user-files` prints it:

```
$ mkdir -p "$(snes_player --user-files)/config/input"
$ snes_player --default-config > "$(snes_player --user-files)/config/input/default.snagpad"
```

A `--config` on the command line still stands over it, and the tool says at the start which mapping it took.

Snaggles edits a configuration on its Settings window's Controls tab and writes the file whole in this form, `default.snagpad` and each preset under `config/input/presets/`; a comment in a file it writes is not kept ([Snaggles](../tools/snaggles/README.md#your-controller-mapping)).

The twelve buttons are named as the machine names them, which is also how a [recorded run](input-script.md) names them:

```
b  y  select  start  up  down  left  right  a  x  l  r
```

## 2. The keyboard

```
[keyboard]
port = 1
b = z
a = x
y = a
x = s
l = q
r = w
start = return
select = backspace
up = up
down = down
left = left
right = right
```

Each button names one or more keys. **Keys are named as the system names them** — `Z`, `Return`, `Backspace`, `Up` — because a key's name belongs to the keyboard rather than to this tool, and one table of two hundred names is enough. A name the keyboard does not have refuses the run and says which one.

The default puts the four face buttons where they sit on a pad rather than where their letters fall on the keyboard: `Z` is south and so holds B, `X` is east and holds A, `A` is west and holds Y, `S` is north and holds X.

The keyboard is always in play, so a person with a pad in one hand and a hand on the keyboard is one player: both feed the port, and a button either of them holds is held.

A key held with a modifier is not that key. While Control, Shift, Alt (Option on a Mac) or Command (the Windows or Super key elsewhere), left or right, is held and the mapping gives it to no button, the keyboard holds no button at all: `Alt+Return` does not press Start, and `Cmd+P` does not press whatever `P` holds. A modifier key the mapping gives to a button is that button, held with the other keys as any key is. Nothing is held back or delayed: what the keyboard holds is worked from the keys down at that moment.

## 3. The gamepad

```
[gamepad]
port = auto
b = south
a = east
y = west
x = north
l = left shoulder
r = right shoulder
start = start
select = back
up = dpad up, left stick up
down = dpad down, left stick down
left = dpad left, left stick left
right = dpad right, left stick right
```

**A pad is read by where its buttons sit, not by what is printed on them.** The letters move between families and the positions do not: the button under your thumb at the south position is the machine's B on every pad, whichever letter that pad prints there. One configuration therefore plays the same way round on every controller, and no pad needs a section of its own to be usable.

The places a button may name:

| | |
|---|---|
| face positions | `south` `east` `west` `north` |
| d-pad | `dpad up` `dpad down` `dpad left` `dpad right` |
| shoulders | `left shoulder` `right shoulder` |
| triggers | `left trigger` `right trigger` |
| sticks | `left stick up` `left stick down` `left stick left` `left stick right`, and the same four for `right stick` |
| stick buttons | `left stick click` `right stick click` |
| the rest | `start` `back` `guide` |
| printed letters | `a` `b` `x` `y` — see below |

A stick counts as pointing somewhere once it is past half of its range, and a trigger counts as held past half of its travel. Runs of spaces in a phrase read as one, so `left stick up` is `left stick up`.

The four **printed letters** are the exception to reading a pad by position: `a` means the button this pad prints an A on, wherever that is. They exist for the one family whose letters are the machine's own, and resolve per pad — a pad that prints something else on its face, a cross or a circle, prints no such letter, and a button bound to one holds nothing. The tool says so once when the pad is opened rather than leaving a button quietly dead.

## 4. A family of its own

A `[gamepad <family>]` section overrides the plain one **key by key** for that family, and leaves every key it does not name. The families are `nintendo`, `sony`, `xbox`, `gamecube`, `standard` and `unknown`.

The shipped configuration has exactly one, because exactly one pad needs it:

```
# The GameCube pad prints the same four letters the machine does, in the same
# places, so it is the one family read by its letters instead of its positions.
[gamepad gamecube]
a = a
b = b
x = x
y = y
l = left trigger
r = right trigger
```

A GameCube pad prints A at south, X at east, B at west and Y at north — so read by position its face would be wrong, and read by its letters it is exactly a controller for this machine. Its L and R are its analog triggers. Start, Select and the d-pad are not named here, so they come from the section above.

That is also how you give one family a port of its own without repeating a whole mapping:

```
[gamepad sony]
port = 2
```

## 5. Ports

`port` is `auto`, `1` or `2`, or a multitap's socket: `1b`, `1c` and `1d` for the multitap in port 1, `2b`, `2c` and `2d` for the one in port 2. `1a` and `2a` read as `1` and `2`, since a port's own place is its multitap's socket A. Under `[keyboard]` it is any of them but `auto` — the keyboard is on a port or socket of its own.

What each port holds is the run's to say: `snes_player`'s `--port1` and `--port2` ([tools/player/README.md](../tools/player/README.md#playing-it)) set a port to a controller while something drives it (the default), a controller always, a multitap, or nothing. A port that holds a controller offers one place, the port itself; a multitap offers four, its sockets A to D; a port that holds nothing offers none.

A pad set to `auto` takes the lowest place free when it is plugged in, in the order port 1, then port 2, each port's sockets in order where it holds a multitap. With the two ports as they start, the first pad to arrive takes port 1, the next takes port 2, a third is reported and left idle, and pulling one out frees its port for the next. With a multitap in port 2, the second pad takes its socket A, and the third, fourth and fifth its sockets B, C and D. A pad whose family pins a port or a socket takes it, even if it is the first to arrive; one pinned to `2b` where port 2 holds no multitap is reported and left idle, and so is one whose pinned place is taken.

```
[gamepad sony]
port = 2c
```

A pad left idle is kept. When what a port holds changes, every pad is seated again, in the order they arrived, each by its own `port`: one left idle for want of a place takes one when a multitap is put in, and one in socket C is left idle when the multitap is taken out. The keyboard on a socket of a port that holds no multitap drives nothing, and the run says so.

A port with no controller on it is **empty**, which a program can tell from a controller with nothing pressed — the machine answers an empty socket with zeros and a pad with its own idle word.

## 6. Hotkeys

```
[hotkeys]
reset = cmdorctrl+r
pause = cmdorctrl+p
save state = cmdorctrl+s
load state = cmdorctrl+l
next slot = cmdorctrl+=, cmdorctrl+keypad +
previous slot = cmdorctrl+-, cmdorctrl+keypad -
slot 1 = cmdorctrl+1
slot 2 = cmdorctrl+2
slot 3 = cmdorctrl+3
slot 4 = cmdorctrl+4
slot 5 = cmdorctrl+5
slot 6 = cmdorctrl+6
slot 7 = cmdorctrl+7
slot 8 = cmdorctrl+8
slot 9 = cmdorctrl+9
slot 10 = cmdorctrl+0
```

The chords that work the console and the run, where the other sections work a pad in one of its ports. There are sixteen, and a file writes them in this order.

| Key | What it is |
|---|---|
| `reset` | the reset button on the console's front: `Snes::reset()` ([snes-machine.md §The reset line](snes-machine.md#the-reset-line)) |
| `pause` | stops the game and resumes it, in a run that disassembles as it plays; the player's page says what a stop is ([When the buffer reaches its ceilings](../tools/player/README.md#when-the-buffer-reaches-its-ceilings)) |
| `save state` | keeps the whole machine in the slot standing ([user-files.md §A saved state](user-files.md#a-saved-state)) |
| `load state` | puts the machine back in the state kept in the slot standing |
| `next slot`, `previous slot` | the slot after the one standing, or the one before it, from 10 to 1 and from 1 to 10 |
| `slot 1` to `slot 10` | that slot, standing from then on |

The `+` key beside Backspace is the key `[keyboard]` names `=`, so the next slot's chord is written `cmdorctrl+=`; the keypad's is `keypad +`, and its `-` is `keypad -`.

A hotkey takes chords, as many as the line lists. A chord is a key, named as `[keyboard]` names it, with any of four modifiers joined to its front by `+`:

| Modifier | The key |
|---|---|
| `cmdorctrl` | the key a platform's own shortcuts use: Command on a Mac, Control everywhere else — one of the two on any machine, never both |
| `cmd` | Command on a Mac; the Windows or Super key elsewhere |
| `ctrl` | Control |
| `alt` | Alt; Option on a Mac |
| `shift` | Shift |

Left and right of a modifier are one key. A chord is pressed by exactly its modifiers: `cmd+r` is not pressed by `r` alone, nor by `cmd+shift+r`. A press is one reset, one save or one step of the slot; holding the chord down does not repeat it. A key may stand with no modifier, unless `[keyboard]` gives it to a button. A key whose own name carries a `+` reads as that key: every word before a `+` that is not one of the modifiers begins the key's name, so `cmdorctrl+keypad +` is the modifier and the key `keypad +`.

Every shipped chord is `cmdorctrl` and a key: on a Mac Command and the key, where Control and the key does nothing, and everywhere else Control and the key. So the reset button is Command and R on a Mac, the pause chord Command and P, Save State Command and S, Load State Command and L, the next and the previous slot Command and `=` or `-` on the main row or `+` or `-` on the keypad, and slots 1 to 9 Command and the digit, with Command and 0 the tenth.

A hotkey the file does not name comes from the shipped default, so a file with an empty `[hotkeys]` section, or with none, still has all sixteen, and one that names only `reset` still has the shipped chord of every other.

A run that is read from an input script, or written to one, leaves the button alone and says so the first time it is pressed: a script is pads and frames and has no word for the reset line, so a run reset part-way through could not be played back. Load State is left alone in such a run, and in one that disassembles as it plays, for the same reason; the others work in every run.

## 7. Refusals

A configuration is read whole before the window opens, and a line that cannot be read refuses it, naming the line:

- a section that is not one of the above, or `[keyboard]` or `[gamepad]` twice;
- a key that is not one of the twelve buttons and is not `port`, or one given twice;
- a button given nothing to be held by;
- a phrase that names no place on a pad;
- a `port` that is not one of the eleven words — `auto`, `1`, `2`, `1a` to `1d` and `2a` to `2d` — or `auto` under `[keyboard]`;
- two sections pinned to the same port or socket;
- a key under `[hotkeys]` that is not one of the sixteen, which the refusal lists, or one given twice;
- one chord given to two hotkeys, naming both: `` `cmdorctrl+p` is both pause and save state ``;
- a key name the keyboard does not have;
- a key with no modifier that a hotkey and one of the twelve buttons both name — one press would do both.

A present `[keyboard]` or `[gamepad]` section says what holds **every one of the twelve**. Those two sections are the whole mapping rather than a patch, so nothing hidden fills a gap — a section that leaves a button unnamed is refused, naming it. A `[gamepad <family>]` section is the patch, and says as little as it likes.

```
$ snes_player cartridge.sfc --config mine.snagpad
mine.snagpad: line 4: `elbow` is not a place on a pad
```

A file that leaves out `[keyboard]` or `[gamepad]` entirely takes that section from the shipped default, so a file that changes one thing can be four lines long. That and an unnamed hotkey are the places the default reaches into a configuration of your own.

## 8. Library

```cpp
#include "player/pad_config.h"

std::string error;
const std::optional<snaggletooth::player::PadConfig> config =
    snaggletooth::player::parsePadConfig(text, error);
if (!config) std::cerr << error << "\n";

const snaggletooth::player::GamepadMap map =
    snaggletooth::player::resolve(*config, family, labels);
const snaggletooth::Joypad held = snaggletooth::player::padFromGamepad(input, map);
machine.setJoypad(snaggletooth::JoypadPort::One, held);
```

`resolve` takes the pad's family and the four letters it prints, and answers the mapping for that pad, its `port` a `PortChoice`; `resolveKeyboard` answers the keyboard's, its `port` a `Socket` — a port and a slot, 0 for the port itself and 1 to 3 for sockets B to D. `padFromGamepad` turns a `PadInput` — the pad's state as the application that owns the device reports it — into the `Joypad` the machine takes. `padFromKeyboard` does the same for the keys held down; its form that also takes the modifier keys holds no button while one of them the mapping does not use is down, as [The keyboard](#2-the-keyboard) describes, and is the form the player reads the keyboard through. `either` adds two together for a port they share.

`PortSetting` is what a port is set to hold — `Automatic`, `Controller`, `Multitap` or `None`, named `automatic`, `controller`, `multitap` and `none`. `PortAssignment` seats controllers as [Ports](#5-ports) describes: `setKinds` takes the two ports' settings and seats every controller again, `plug(controller, choice)` answers the `Socket` a controller took or nothing where it is left idle, and `unplug`, `on(socket)` and `socketOf(controller)` take it out and say who is where. `portState(kind, seated)` is what a port set to `kind` holds, given the buttons of whatever is seated in each of its four sockets: a `disasm::PortState`, nothing, a pad or a multitap, as the [input script](input-script.md#6-library) carries it, and `disasm::presentPort` puts it into the machine. `PortsHeld` is the two ports' states together, which `PadRecorder::frame` takes to write a run as a script.

```cpp
snaggletooth::player::PortAssignment ports;
ports.setKinds({snaggletooth::player::PortSetting::Automatic, snaggletooth::player::PortSetting::Multitap});
const std::optional<snaggletooth::player::Socket> seat = ports.plug(pad, map.port);

std::array<std::optional<snaggletooth::Joypad>, 4> seated{};
if (seat && seat->port == snaggletooth::JoypadPort::Two) seated[seat->slot] = held;
snaggletooth::disasm::presentPort(machine, snaggletooth::JoypadPort::Two,
                                  snaggletooth::player::portState(ports.kinds()[1], seated));
```

Nothing in the library opens a device, reads an event or touches a file: it holds no reference to any windowing or input library, and an application supplies the state. The machine's own `Button`, `Joypad` and `JoypadPort` are the [machine's](snes-machine.md#the-controller-ports).

`writePadConfig` writes a configuration as a file in the form the shipped one has: a comment saying Snaggles writes it, then `[keyboard]`, `[gamepad]`, each family's section in the order Nintendo, Sony, Xbox, GameCube, Standard, Unknown, and `[hotkeys]`, each where the configuration has it, a section's `port` first and its buttons in the machine's order. Two laws hold: `parsePadConfig` reads what it writes back to an equal configuration, wherever no key name holds a `#` or a `,`, and writing that again gives the same text. A file's comments, order and spelling are not kept.

```cpp
snaggletooth::player::PadConfig edited = *config;
edited.keyboard.keys[static_cast<std::size_t>(snaggletooth::Button::B)] = {"z", "space"};
const std::string text = snaggletooth::player::writePadConfig(edited);  // `b = z, space` under [keyboard]
```

The hotkeys are the enumeration `Hotkey` — `Reset`, `Pause`, `SaveState`, `LoadState`, `NextSlot`, `PreviousSlot` and `Slot1` to `Slot10` — and `allHotkeys()` lists them in the file's order. `hotkeyName` answers a hotkey's word in the file (`save state`), `hotkeyTitle` its label in a row (`Save State:`), `hotkeyOfName` the hotkey a word names, in any case, and `slotOf` the slot `Slot1` to `Slot10` choose. `PadConfig::hotkeys.of(hotkey)` is a hotkey's chords as the file named them and `isGiven(hotkey)` whether the file gave its line. `resolveHotkeys` turns every chord into the application's own key ids for one keyboard, `cmdorctrl` becoming Command on a Mac and Control elsewhere, and refuses as [Refusals](#7-refusals) lists; `pressed` says whether a key with exactly the modifiers held is one of a hotkey's chords.

```cpp
std::string error;
const std::optional<snaggletooth::player::KeyboardMap> keys =
    snaggletooth::player::resolveKeyboard(*config, idFor, error);
const std::optional<snaggletooth::player::HotkeyMap> hotkeys = snaggletooth::player::resolveHotkeys(
    *config, *keys, snaggletooth::player::thisKeyboard(), idFor, error);
if (snaggletooth::player::pressed(hotkeys->of(snaggletooth::player::Hotkey::SaveState), key, modifiers)) save();
```

The library target is `snaggletooth_player_pads`.

## 9. Stability

This document defines a published surface, held to the same rule as the [input script](input-script.md#7-stability): once a release reads a configuration, a later release reads it to the same effect. New sections, new keys and new phrases may be added — the socket words `1a` to `2d` under `port` and the fourteen hotkeys after `reset` and `pause` are such additions, and every file written before them reads to the same effect — and the meaning of a line this page describes does not change, and nothing described here is removed.

## See also

- [Input script](input-script.md) — a recorded run, which the player writes and replays, and which names the same twelve buttons.
- [tools/player/README.md](../tools/player/README.md) — the player itself: what it shows, what it records, and what it takes on the command line.
- [The SNES machine §The controller ports](snes-machine.md#the-controller-ports) — how the machine presents a controller to the program.
