# Input script

An input script is a text file that says which buttons are held on which controller port from which frame. The [cartridge disassembler](snes-disassembler.md) replays one into the machine while it [runs the cartridge](snes-disassembler.md#running-the-cartridge), so the run exercises what a player would — a title screen left behind, a menu entered, a level begun — and the trace reaches the code those things run.

> **Status.** `snes_disasm --input <script>` replays a script through both of the
> machine's controller paths, the auto-read and the serial ports. Scripts are
> written by hand or recorded: [`snes_player`](../tools/player/README.md) writes the
> run it just played beside its other recordings, so a run performed once replays
> forever.

---

## Contents

- [1. Form](#1-form)
- [2. Frames](#2-frames)
- [3. Ports](#3-ports)
- [4. Buttons](#4-buttons)
- [5. Refusals](#5-refusals)
- [6. Library](#6-library)
- [7. Stability](#7-stability)
- [See also](#see-also)

## 1. Form

A script is UTF-8 text in a file whose extension is `.snaginput`, one line per change:

```
frame <n> <port> <buttons>    ; comment
```

`frame` is the keyword every line begins with. `<n>` is the frame the line takes effect on, `<port>` is `1` or `2`, or one of a multitap's sockets, `1a` to `1d` and `2a` to `2d` ([§3](#3-ports)), and `<buttons>` is the set held from that frame on — one or more button names, or `none` for a controller holding nothing, `unplugged` for a port or socket with no controller in it, or `multitap` for a multitap in the port. Fields are separated by spaces or tabs. A semicolon begins a comment that runs to the end of the line, and a blank line is nothing.

A script that leaves a title screen with Start, walks a menu, and runs right through a level with a jump every so often:

```
; through the title and one menu
frame 300 1 start
frame 310 1 none
frame 480 1 start
frame 490 1 none

; into the level
frame 720 1 a
frame 730 1 none
frame 900 1 right
frame 1080 1 right b
frame 1090 1 right
```

A line replaces what the port held: `frame 1080 1 right b` holds Right and B; `frame 1090 1 right` releases B and keeps Right. Nothing is held between lines that the last line did not name.

## 2. Frames

Frames are counted from power-on, the first being frame 0, and a frame begins as the beam wraps to the top of the picture. A line's buttons are what that frame's auto-read latches, in the vertical blank at the frame's end: a button named on frame `n` is what the program reads on frame `n` through the auto-read.

Where in the frame a line is presented depends on the tool, and only a program that reads the serial ports inside the picture sees the difference. `snes_disasm` presents a line as its frame begins, so a serial read anywhere in frame `n` reads frame `n`'s buttons. `snes_player`, replaying a script or recording one, presents a line as the frame's vertical blank begins, the latest point ahead of the auto-read, so a serial read in frame `n`'s vertical blank reads frame `n`'s buttons and one inside its picture reads frame `n − 1`'s. `snes_gpu_verify` presents a line as its frame begins, as `snes_disasm` does.

Lines run in frame order. One frame may carry a line for each port and for each socket.

## 3. Ports

A port the script names anywhere holds from power-on what its first line puts in it, with nothing pressed until that line: a controller, where the line holds buttons or `none`. A port the script never names has no controller, and a program reading it sees exactly what the machine reads with an empty port: every bit zero. The distinction is the console's — a standard pad answers a read past its sixteenth bit with ones, and an empty port with zeros — so a program that checks for a controller sees one on a named port and none on an unnamed one.

A port whose buttons are `unplugged` has no controller from that line until its next one, which is how a run where a pad was plugged in or pulled out part-way replays as it happened. A port whose **first** line is `unplugged` has none from power-on either, so a program that looks for a second controller before one arrived sees on replay what it saw live.

```
frame 0 2 unplugged      ; port 2 is empty from power-on
frame 900 2 none         ; a pad is plugged in, holding nothing
frame 960 2 start
```

### A multitap

A port's line `multitap` puts a multitap in the port from that frame: Nintendo's Multiplayer 5, with four sockets, each a controller or nothing, as [the machine](snes-machine.md#the-controller-ports) models it. The sockets are named by the port's number and a letter, `2a` to `2d` for the multitap in port 2 and `1a` to `1d` for one in port 1, and a socket's line says what that socket holds exactly as a port's line says what a port holds: buttons, `none` or `unplugged`.

```
frame 0 1 none           ; a controller in port 1
frame 0 2 multitap       ; a multitap in port 2
frame 0 2a none          ; controllers in sockets A, B and C
frame 0 2b none
frame 0 2c none
frame 0 2d unplugged     ; socket D is empty
frame 300 2b start       ; the third player presses Start
frame 310 2b none
```

A socket's lines belong to the `multitap` line before them. A socket a line names under that multitap holds a controller from the multitap's frame, with nothing pressed until its own first line, unless that first line is `unplugged`; a socket no line names under it is empty. A socket's line needs a `multitap` line for its port earlier in the script, or earlier on the same frame, with no line for the port itself between: a port's own line with buttons, `none` or `unplugged` takes the multitap out, and puts a controller or nothing in its place. Before the port's first line, the port holds what that line puts in it, so a script whose first line for port 2 is `multitap` has the multitap from power-on.

`2` and `2a` are two words: `2` is the port and `2a` its multitap's first socket, and a frame may carry a line for each.

## 4. Buttons

The twelve buttons of a standard controller, in the order the pad shifts them out:

```
b  y  select  start  up  down  left  right  a  x  l  r
```

Names are read in any case, and so are the port and socket words. `none` stands alone and means a controller with nothing pressed; `unplugged` stands alone and means no controller at all; `multitap` stands alone and means a multitap in the port, on a port's own line only. The identity bits a pad shifts out after its buttons are the standard pad's, and are not scriptable.

## 5. Refusals

A script is read whole before the run starts, and a line that cannot be read refuses the whole script, naming the line:

- a line that does not begin with `frame`, or lacks a frame, a port or a button word;
- a frame that is not a number, or is lower than the line before it;
- a port that is not `1` or `2` and a socket that is not `1a` to `1d` or `2a` to `2d`, or a port or socket given twice for one frame;
- a word that is not a button, a button named twice, or `none`, `unplugged` or `multitap` beside a button or beside each other;
- `multitap` on a socket's line;
- a socket's line where its port holds no multitap.

```
$ snes_disasm cartridge.sfc -o cartridge --input play.snaginput
play.snaginput: line 4: `fire` is not a button; the buttons are b y select start up down left right a x l r, or none
 cartridge.sfc -o cartridge --input party.snaginput
party.snaginput: line 2: `2a` is a socket of a multitap, and port 2 holds none; say `frame <n> 2 multitap` first
```

## 6. Library

```cpp
#include "rom/input_script.h"

std::string error;
const std::optional<snaggletooth::disasm::InputScript> script =
    snaggletooth::disasm::parseInputScript(text, error);
if (!script) std::cerr << error << "\n";

request.input = *script;  // a CartridgeRequest; observeRun replays it
```

A directory of scripts, as `--input-dir` takes, holds one file per image named `scriptPathFor(directory, image)` — the image's file name without its extension, exactly as it is, then `.snaginput` — and may hold a `default.snaginput`. `scriptFor` picks the one to play: the image's own when it exists, else `default.snaginput`, else the image's own path so a caller finds nothing to replay. A `default.snaginput` that leaves a title and a menu behind is what lets every cartridge in a corpus be played before any has a run of its own; `tools/inputs/` holds one, so `--input-dir tools/inputs` plays a whole library.

`parseInputScript` returns the `InputScript` — its `events` in frame order, each an `InputEvent` of `frame`, `port`, `socket` (nothing on a port's own line, 0 to 3 for sockets A to D), `multitap` (a `multitap` line), `plugged` (whether a controller is in the port or socket), and the `Joypad` held — or nothing, with `error` naming the line. `InputScript::portAt(port, frame)` is what a port holds at a frame, as a `PortState`: its `kind` (`PortKind::Empty`, `Pad` or `Multitap`) and four `pads`, the port's pad in `pads[0]` or a multitap's sockets A to D in all four, each a `Joypad` or nothing. `presentPort(machine, port, held)` puts a `PortState` into a machine, through `Snes::setJoypad` or `Snes::setMultitap`. `padAt(port, frame)` is the pad in a port that holds one, and nothing where the port is empty or holds a multitap. `names(port)` says whether the script says anything about the port at all, by the port's word or a socket's.

```cpp
for (const snaggletooth::JoypadPort port : {snaggletooth::JoypadPort::One, snaggletooth::JoypadPort::Two}) {
  snaggletooth::disasm::presentPort(machine, port, script->portAt(port, frame));
}
```

 `observeRun(rom, masterCycles, script, notes)` in `rom/rom_observe.h` is the replay; `CartridgeRequest::input` carries a script into `disassembleCartridge`. The `Joypad` value and the ports are the [machine's](snes-machine.md#the-controller-ports).

`writeInputScript(script)` is the other direction: one `frame <n> <port> <buttons>` line per event in event order, the port word `1`, `2` or a socket's `1a` to `2d`, buttons in the order the pad shifts them out, `none` for a controller with nothing pressed, `unplugged` for a port or socket with none and `multitap` for a multitap, lower case, single spaces, no comments. Two laws hold over it, and the suite pins both: parsing what it writes presents the same thing in every port and every socket at every frame as the script it was given, and writing that parse back is byte for byte the same text.

The library target is `snaggletooth_rom`.

## 7. Stability

This document defines a published surface, held to the same rule as the [assembly language](assembly-lexicon.md#8-stability): once a release replays a script, a later release replays it to the same effect. New line kinds and new words may be added — `unplugged`, `multitap` and the socket words `1a` to `2d` are such additions, and every script written before them means exactly what it always did — and the meaning of a line this page describes does not change, and nothing described here is removed. `writeInputScript` is bound by the same rule: a script this release writes replays under every later one.

## See also

- [Cartridge disassembler §Running the cartridge](snes-disassembler.md#running-the-cartridge) — the run a script is replayed into, and what it yields.
- [The SNES machine §The controller ports](snes-machine.md#the-controller-ports) — how the machine presents a pad to the program.
- [Project manifest](project-manifest.md) — the `reached` lines a run writes.
- [tools/inputs/README.md](../tools/inputs/README.md) — the scripts that ship, and the one a cartridge with no run of its own is played through.
- [Pad configuration](pad-config.md) — the keys and the places on a controller a live run takes its buttons from, which a recorded run replaces.
