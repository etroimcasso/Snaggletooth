# The player

`snes_player` runs a cartridge in a window, with its sound and your controller, and records the same run when asked to, and disassembles the cartridge as you play it when asked to.

```
snes_player <image> [--out <directory>] [--seconds N] [--scale N]
                    [--input <script> | --input-dir <directory>] [--config <file>]
                    [--port1 automatic|controller|multitap|none] [--port2 automatic|controller|multitap|none]
                    [--region ntsc|pal] [--vsync on|off|auto] [--unthrottled]
                    [--interlace weave|bob|off] [--apu-thread] [--ppu-thread] [--emulation-thread]
                    [--ppu-verify] [--gpu-ppu] [--gpu-verify] [--mute] [--quiet]
                    [--disasm <directory>] [--disasm-buffer-memory <GB>] [--disasm-buffer-disk <GB>]
                    [--disasm-snapshot-disk <GB>] [--disasm-buffer-dir <directory>] [--disasm-threads <n>]
                    [--disasm-resume-at <percent>]
snes_player --default-config
snes_player --user-files
snes_gpu_verify <image> <seconds> <input-dir|-> [frames] [--ppu-thread] [--pass-times]
```

The window shows the picture the machine draws, frame by frame, at the rate the run is held to — a frame drawn in half-pixels, 512 wide, fills the same window as a 256-wide one, each half-pixel half a scaled pixel, and an interlaced run is woven into its full-height picture (see below), with the rate it achieves in its title so what the run costs is visible while it runs. It closes when the window is closed or when `--seconds` of the master clock have been spent; nothing else stops it. A run started with `--disasm` closes when its disassembly is finished ([Disassembling as you play](#disassembling-as-you-play)).

The machine runs at the rate the cartridge's own country byte asks for, so a 50 Hz cartridge boots rather than refusing, and is paced at 50 Hz. `--region` sets it by hand for an image that does not say, or one patched to run at the other rate while still declaring the first.

[Snaggles](../snaggles/README.md) is the emulator built on this same run: a game opened from a menu bar, every option here a setting kept between launches, the games and disassemblies opened most recently, pause and speeds in its menus, and disassemblies kept as projects.

## The rate it runs at

A television took whatever the console sent it. A fixed-refresh panel does not, and the two rates are not the same number: the 60 Hz console draws 60.0988 frames a second and a 60 Hz panel refreshes 60.000 times, so a run paced to the console alone puts a frame on the wrong side of a refresh about once every ten seconds — shown twice, or torn — for as long as it runs, with nothing to pull the phase back once something has moved it.

So the run is held to the panel instead, wherever the panel is within one part in a hundred of the console: the window waits for a refresh and every refresh carries one new frame. With [the machine on its own thread](#the-machine-on-its-own-thread) a held run follows the display: the window says when each frame reached the display, and the run moves its schedule a little each frame to keep its frames half a refresh ahead of it, so every refresh carries one new frame and none lands on a refresh's edge. The sound follows in turn: the device plays within half a percent of the rate it is told, as its queue asks, so the run's rate and the device's never drift apart. The first thing a run says is which of the two rates it took —

```
held to the display at 60.000 Hz
the console's own 60.099 Hz
```

**A held run is a sixth of a percent slow by the wall clock, and exact in every other sense.** Every cycle is emulated as it always was and a recording of a held run is byte-identical to a recording of an unheld one; what changes is the rate at which frames are asked for. A panel at another rate entirely — 50 Hz, 144 Hz — is not one a run can be held to, so the run keeps the console's own rate there and the beat comes back with it.

`--vsync` names the arrangement outright: `on` holds the run to whatever the panel reports, `off` keeps the console's rate and hands every present straight back, and `auto`, the default, decides by the rule above.

`--unthrottled` turns the pacing off: no frame waits for its deadline and vsync is off, so the machine runs as fast as the host allows. The window is drawn no faster than the panel refreshes, because a present past that rate waits for the display — on macOS the Metal layer hands out one drawable per refresh whether or not the present is asked to wait — and that wait would hold the run to the display's rate, the very thing the flag turns off. So each refresh shows the frame current at that moment, the frames between are emulated and counted and not drawn, and `--out` keeps every one of them. The run's first line says so —

```
unthrottled: no frame pacing, no vsync
```

— and the mean rate is printed at exit, as for every run.

## The audio unit on its own thread

`--apu-thread` runs the audio unit on a thread of the machine's own, beside the one that steps the console ([The audio thread](../../docs/snes-machine.md#the-audio-thread)). It is for a host whose cores are each too slow to run the whole machine at speed: the thread that steps the console does less work per frame, the audio unit's work moves to a second core, and the waits where the two threads meet add to it. The process as a whole uses a little more CPU in total, and each thread has less to do, so each core carries a lighter load and a slower device keeps up by running the work in parallel. Turn on [`--ppu-thread`](#the-picture-on-its-own-thread) first, which takes the larger share of the work off the thread that steps the console, and add `--apu-thread` only where `--ppu-thread` alone does not hold the console's frame rate; on a host that already runs the console at speed, leave it off. The picture and the sound are the same bytes either way, and the run says which way it took —

```
the audio unit on its own thread
```

## The picture on its own thread

`--ppu-thread` draws the picture on a thread of the machine's own, beside the one that steps the console ([The picture thread](../../docs/snes-machine.md#the-picture-thread)). It is for the same host as `--apu-thread` and is the one to turn on first; `--apu-thread` joins it only where it alone does not hold the console's frame rate. With it on the thread that steps the console keeps the chip's registers, its memories, the beam and the sprite passes, and the drawing moves to another core. The process as a whole uses a little more CPU in total, and each thread has less to do, so each core carries a lighter load and a slower device keeps up by running the work in parallel. The pixels are the same either way, each frame is whole before the window shows it, and the run says which way it took —

```
the picture on its own thread
```

## The machine on its own thread

`--emulation-thread` steps the machine on a thread of the player's own, apart from the thread the window is on, so the game plays on while the system holds the window's thread. The system holds that thread inside a loop of its own for as long as a menu is held open on macOS, and for as long as the window is dragged by its title bar or its menu is open on Windows; on Linux nothing holds it. Without the option the game stands still for that long and resumes where it stood. With it the machine runs and its sound plays throughout, and the window shows the newest frame as soon as the system lets go. The run says which way it took —

```
the machine on its own thread
```

What moves to that thread is everything that needs no window: the machine's steps, the wait for each frame's deadline, the reading of the controllers and the keyboard at each frame's sample point, the sound handed to the device, the recording, its table and its script, the cartridge's save, the copying a disassembly does between two runs of the machine, a stop played out, and under `--gpu-ppu` each frame's upload and dispatch to the device. What stays on the window's thread is what the system asks to be done there: the events, the plugging in and pulling out of controllers, each present, the window's size and title, and the panel over a stopped game. On macOS the game's thread runs under the system's time-constraint policy, as a thread due every console frame (`scheduleAsGame` in `thread_schedule.h`): its wait for each deadline ends within tens of microseconds, and ordinary work on the machine never leaves it unscheduled. The machine's own threads under `--apu-thread` and `--ppu-thread` are scheduled the same way as each starts (`SnesConfig::threadStart`), since the game's thread waits for them inside every frame; elsewhere every thread runs as it is created.

Two things cross between the two threads, and the pads do not.

| What | How it crosses |
|---|---|
| The picture | Each frame shown is copied for the window, and the window presents the newest one it finds. A frame still waiting when the next arrives is replaced by it and not presented; `--out` keeps every frame all the same. Under `--gpu-ppu` no pixels cross: the window presents the device's texture as it stands. |
| What you ask for | A close, the reset and pause chords, a save or a load of the state and what you do in the disassembly's panel are handed to the game, which takes them between two runs of the machine, as it does without the option; the state's file is read and written on the window's thread. |
| The pads | Nothing crosses. At each frame's sample point the game's thread reads what each port holds itself — every controller from its device, and the keyboard as the window's thread last heard it — exactly as the run on the window's thread does, and waits for nothing. A run a script drives reads nothing. |

A run held to the display waits, in each frame, until the window has presented that frame, as a run on the window's thread waits in its present for the display. A frame waits no longer than its own deadline, so a window the system presents late or seldom — one in the background, one being resized — never slows the run or its sound: the machine keeps its rate, and the window shows what it can. Where the window has not presented a frame within two frame intervals — the system is holding its thread — the frames after it do not wait again until the window next presents one. Each present the window reports carries the time it was made, and the game takes the newest at each frame's end: a window presenting on time sets where in a refresh the frames land, each frame moving the schedule by at most a four-hundredth of a frame, so the machine keeps within a quarter of a percent of its own clock and a window presenting late never slows it past what its sound can follow; a window that reports nothing leaves the schedule where it is.

While the system holds the window's thread the player presents nothing, so the picture stands at the last frame presented; the controllers are read as always, and the keyboard stays as the window last heard it until the hold ends. A host with code of its own running inside the system's loop presents from there (`GameSession::whileHeld` in `run.h`), and its picture keeps moving: [Snaggles](../snaggles/README.md#playing-a-game) does.

**The recording, the sound's file, the script and a disassembly's tree are the same bytes with the option and without it.** The machine is stepped the same way on either thread, and what is kept is what the machine made. The cost is one copy of each picture shown, and the window's thread woken for each frame's picture.

It is the player's thread, where `--apu-thread` and `--ppu-thread` are the machine's: those two divide the machine's own work between cores for a host whose cores are slow, and this one is for the window. It combines with either, with both, and with every other option. `--disasm` turns those two on and leaves this one as you gave it.

The run is in two parts for this. `game_loop.h` is the game's side, which calls into no windowing library and reaches its window through the calls of `frame_port.h`; `emulation_thread.h` is the thread it is stepped on and the port that posts between the two threads; and `run.h` is the session a host opens, steps and closes the same way in both forms. Snaggles runs every game with the machine on its own thread.

## The lines it draws

The machine draws a picture line only when something the line reads has changed since the frame before — a register the picture reads, the sprites on the line, a page of video memory or a group of palette words the line reads, or a write landing inside the line — and takes the line from that frame otherwise ([A line drawn again only when it changes](../../docs/snes-machine.md#a-line-drawn-again-only-when-it-changes)). The picture is the same either way. The run's last line says how many lines it took and how many it drew —

```
lines: 76188 taken from the frame before, 23436 drawn (76 % taken)
```

Under `--gpu-ppu`, without `--gpu-verify` or `--ppu-verify`, the machine draws no picture line on the CPU, and the line says so: `lines: every picture line drawn on the GPU`.

`--ppu-verify` draws every line and compares it with what the frame before would have stood in with, and the last line adds the count of lines that disagreed, which is 0 on a machine that reuses exactly. It costs the reuse, so it is for proving a run, not for playing one; the run says so —

```
every line drawn and checked against the frame before
```

## The picture on the GPU

`--gpu-ppu` hands the machine a GPU device and the picture is drawn there, by the core's own compute shader from each frame's timeline ([gpu-ppu.md](../../docs/gpu-ppu.md)): every pixel the one the dot renderer draws, and nothing drawn on the CPU. The window shows the texture the shader leaves, scaled by a whole number as before; an interlaced run is placed in it the way `--interlace` asks. The pads, the sound, the pacing, `--out` and the rest of the run are as they are without the flag. The run says which shader format and driver the device took and how the window is presented — at the display's refresh where the run is held to the display, and handed straight back where it is not —

```
the picture drawn on the GPU (metallib, metal), presented vsync
```

and the last lines add what the GPU cost: the microseconds the thread that steps the console spent uploading, dispatching and submitting a frame, mean, least and most —

```
gpu: 29 µs a frame to upload and draw (22–1096)
```

`--gpu-verify` turns the GPU on and keeps the CPU drawing too: every frame is drawn both ways and compared pixel for pixel, a 512-wide frame column for column and a 256-wide one position for position, and the last line says how many frames differed and where the first difference stood, as `frame:line:x` —

```
gpu-verify: 3606 frames, 0 differed, 0 shapes differed, first at -
```

It costs the CPU's drawing and a read-back a frame, so it is for proving a run, not for playing one; the run says so. A shape that differs is a frame whose width, height or parity the two sides disagree on.

`snes_gpu_verify` is the same comparison with no window, for a whole library: one cartridge run for N seconds under its input script, as the sweep harness runs it, and one tab-separated row — the image, the frame digest, the frames, the timelines, the frames whose pixels differed, the frames whose shape differed, the frames with no timeline in their cycle, the first difference as `frame:line:x` or `-`, the median and the largest nanoseconds the stepping thread spent on a frame's upload and dispatch, the median and the largest nanoseconds from that entry until the device had finished drawing the frame, and the median packed frame in bytes. With `frames` the digest folds only the first that many frames, as the sweep harness's does; `--ppu-thread` draws on the picture thread. A machine with no GPU device prints `<image> NO GPU <reason>` and exits 0.

`--pass-times` divides a frame's device time between its parts: the device submits the upload and each of the three passes on a command buffer of its own and waits for each on a fence, and the row gains ten columns — the median and the largest nanoseconds of the upload, the sprite pass, the tile pass and the pixel pass, then the register events and the palette events of the frame whose device time was the largest. Each part carries a fence's round trip of its own, so under the flag the device columns say where a frame's time goes, not what the frame costs; the row without the flag says that.

The device is the player's own code over SDL's GPU API, `sdl_gpu_device.h`: it is what the core's `gpu::Device` interface looks like implemented, with the present and the read-back a host adds for itself, and the GPU suite (`snaggletooth_gpu_tests`) opens it with no window. It records a frame's upload and its three passes on one command buffer and submits it once. Once its three pipelines are made it clears the texture and runs the three passes over a frame header that draws nothing, waited for, inside the machine's constructor: a GPU's first use of a texture and of each pipeline costs milliseconds, and paid there the first frame costs what any frame does.

## Interlacing

A cartridge that turns interlace on (SETINI bit 0) draws one field a frame — half the picture's lines, the two fields alternating — and the SNES's signal wove them into one full-height picture. The player does the same, and `--interlace` names how:

| Mode | What it shows |
|---|---|
| `weave` | the two fields interleaved into the full-height picture the console drew — 448 lines, or 478 with overscan — field F's line at row `2i+F`. Sharp; it combs where the two fields differ under motion. The **default**. |
| `bob` | each field on its own, its lines doubled to full height, a new picture every field. No combing; a shimmer where the fields differ. |
| `off` | the field as the machine made it, half height — what the player did before this. |

A run the cartridge did **not** interlace draws a whole picture a frame and is shown unchanged whatever the mode; there is nothing to weave. The window's size does not change — the full-height picture fills the same area, at double the vertical resolution, the way 480i filled the same screen as 240p. `--out` keeps whatever is shown, so a recording of an interlaced run is the woven picture.

The sound goes to the default playback device as the machine makes it, 32 kHz stereo. The device is told the rate the run *delivers* at rather than the rate the chip makes: a held run makes its samples that same sixth of a percent slower, and a device consuming 32,000 a second would run dry every few minutes. A run on the console's own rate is handed the chip's own 32 kHz. The device plays within half a percent of the rate it is told, as its queue asks (`SoundFollow` in `sound_follow.h`): the run's pace and the device's crystal differ by parts in a million, so the sound queued ahead of the speakers is held at two and a half frames, about 42 ms, by playing a shade faster where it stands above that and a shade slower where it stands below, a pitch change no one can hear. `--mute` opens no device at all, and a machine that has none runs silent and says why. Where the queued sound runs more than a quarter of a second ahead of the speakers a chunk is left out rather than added to the delay, which ends a queue that has run away.

## Playing it

The keyboard and every gamepad plugged in drive the ports. Each pad is taken as it arrives, given the lowest port free, and named on the way in — where it went, the family it belongs to and what the system calls it — so you can see which controller went where. Pulling one out empties its port at once, and the next pad plugged in takes the port that came free. With the ports as they start, a third pad is reported and left idle.

`--port1` and `--port2` say what is in each of the console's two controller ports:

| Kind | What the port holds |
|---|---|
| `automatic` | a controller while the keyboard or a pad drives the port, and nothing while neither does. The **default**. |
| `controller` | a controller whether or not anything drives it, so the game sees a pad with nothing pressed |
| `multitap` | a multitap with four sockets, A to D, each a controller while something drives it |
| `none` | nothing, whatever is plugged in |

A port set to anything but `automatic` is said at the start —

```
port 2: a multitap
```

A multitap's sockets fill as pads arrive, as the ports do: with one in port 2, the first pad takes port 1, the next four sockets A to D, and a sixth is reported and left idle. Each is named with where it went —

```
port 2, socket b: a sony pad, <name>
```

A mapping's `port` puts a family, or the keyboard, in a socket of its own with `2b`, `2c` or `2d`, and `1b` to `1d` for a multitap in port 1 ([pad-config.md §5](../../docs/pad-config.md#5-ports)). A game made for the multitap finds it as it finds one on the console. A recorded run says what was in each port itself, so either option beside `--input` or `--input-dir` is refused, and a run recorded with a multitap in a port replays with it there.

A pad is read by **where its buttons sit** rather than by the letters printed on them, so every family plays the same way round: the button under your thumb at the south position is B, east is A, west is Y, north is X. The keyboard's default puts the four face buttons at the same positions — `Z` is B, `X` is A, `A` is Y, `S` is X, with `Q` and `W` for L and R, `Return` for Start, `Backspace` for Select, and the arrows for the d-pad.

The keyboard and a pad on one port add together, so a hand on each is one player.

A key held with a modifier is not that key: while Control, Shift, Alt (Option) or Command, left or right, is down and the mapping gives it to no button, the keyboard holds no button, so `Alt+Return` does not press Start. A modifier key the mapping gives to a button is that button ([pad-config.md §2](../../docs/pad-config.md#2-the-keyboard)).

Command and `R` on a Mac, Control and `R` everywhere else, is the console's reset button. The cartridge starts again from its reset vector with work RAM and its save as they were, the way it does on the console. A run replayed from a script or recorded to one leaves the button alone, since a script has no word for it.

Command and `P` on a Mac, Control and `P` everywhere else, is the pause chord: under `--disasm` it stops the game and resumes it ([When the buffer reaches its ceilings](#when-the-buffer-reaches-its-ceilings)).

Command and `S` saves the game's state and Command and `L` loads it, Command and a digit chooses a slot, and Command and `=` or `-` steps through them ([Saving a state](#saving-a-state)); Control in place of Command everywhere but a Mac.

`--config <file>` hands the tool a mapping of your own, and `--default-config` prints the one it ships with so you have something to copy. The whole form is [pad-config.md](../../docs/pad-config.md).

With no `--config`, a mapping kept at `config/input/default.snagpad` where your files go is what the run takes, and the built-in one when there is none. The tool says which it took. `--user-files` prints that directory and exits — see [user-files.md](../../docs/user-files.md).

## Keeping a save

A cartridge whose header declares a battery keeps what it writes, in `sram/<cartridge>.srm` beside your configuration: the file [bsnes, snes9x and Mesen](../../docs/user-files.md#a-cartridges-save) read and write for the same cartridge. It is read in before the cartridge's first instruction and written as the machine reports the save changed, with whatever the last moments left written as the run closes. A file whose size is not the one the cartridge declares is left exactly as it is and that run keeps nothing, so a save belonging to something else is never overwritten; the tool says so when it starts. A disk that refuses is reported once and the run carries on.

The window asks to be raised when it opens. A window opened from a terminal does not take the keyboard on every platform, and a run you cannot press a button on is not a run — if the keys are going to the terminal instead, click the window once.

A run driven by a recorded script leaves the keyboard and the pads alone: `--input` names a script and `--input-dir` a directory of them, from which the one named for the image is replayed, or the directory's `default.snaginput` when the image has none — the same [input scripts](../../docs/input-script.md) the cartridge disassembler replays. Two runs of one cartridge are then the same run, which is what makes two recordings worth setting beside each other, and the tool says so at the start rather than leaving you pressing buttons at a replay.

## Saving a state

A state is the whole machine at one moment, the cartridge's save with it, kept in a file; loading it puts the game back at that moment. A game has ten slots, and the slot standing is the one saved to and loaded from. The run starts at slot 1.

| Keys | What it does |
|---|---|
| Command-S (Control-S) | saves the state to the slot standing, replacing what was there |
| Command-L (Control-L) | loads the state kept in the slot standing |
| Command-1 to Command-9, Command-0 | slots 1 to 9, and Command-0 slot 10 |
| Command-= or the keypad's Command-+ | the next slot, from 10 to 1 |
| Command-- or the keypad's Command-- | the previous slot, from 1 to 10 |

Each says what it did in a line at the bottom left of the picture, for two seconds — over a stopped game and its panel too — and on standard error:

| On screen | On standard error |
|---|---|
| `Slot 3 — Saved`, `Slot 3 — Empty` | `state: slot 3, saved`, `state: slot 3, empty` |
| `State Saved in Slot 3` | `state: saved in states/game/3.snagstate` |
| `State Loaded from Slot 3` | `state: loaded from states/game/3.snagstate` |
| `Slot 3 Is Empty` | `state: slot 3 is empty` |
| `The State Can't Be Saved` | `state: ` and what the disk said |
| `The State Can't Be Loaded` | `state: ` and why: `This state belongs to another game.`, `This state was saved on a PAL console.`, and the rest of [user-files.md §A saved state](../../docs/user-files.md#a-saved-state) |

`--quiet` keeps the ordinary lines off standard error; a state that can't be saved or loaded is said whatever it says. The state is taken out of the machine, and put back into it, between two runs of the machine, a quarter of a frame apart; a save or a load pressed while the game is paused is taken as it resumes. `--seconds` counts the game time the run played, so a load moves no bound.

The file is `states/<cartridge>/<slot>.snagstate` where your files go ([user-files.md](../../docs/user-files.md#a-saved-state)). A state belongs to the game and the region's console it was saved on, and any other is refused with the game left as it was.

Load State is left alone in two runs, which say so the first time it is pressed: under `--disasm` (`Load State Is Off While Disassembling`; `load state: a disassembly keeps the run as it was played; it is left alone`), and in a run replayed from a script or recorded to one (`Load State Is Off in a Recorded Run`; `load state: a recorded run has no word for it; it is left alone`). Save State works in every run. The keys are lines of the mapping's `[hotkeys]` section, so a mapping of your own can move them ([pad-config.md §6](../../docs/pad-config.md#6-hotkeys)).

## Recording it

`--out` writes what the run produced into a directory, named after the image. Without it the run keeps none of it — the sound goes to the speakers and is let go rather than held for a file nobody asked for:

| File | What it holds |
|---|---|
| `<image>.avi` | every frame exactly as the machine drove it, uncompressed, at the largest shape the run produced (`../video/README.md`) |
| `<image>.csv` | a row a frame: wall and emulation time in nanoseconds, master cycles, dots drawn, the rate instantaneous and mean, and under `--gpu-ppu` the nanoseconds the frame's upload and dispatch took, 0 otherwise |
| `<image>.wav` | the sound the run produced, 32 kHz stereo — the chip's own rate, whatever the panel showing it runs at |
| `<image>.snaginput` | the buttons, as a script that replays the run — under the name every replay looks for, so `--input-dir` on this directory, here or in the toolkit, replays the run |

They come together — one run, one set of evidence. The script is written whatever drove the run, so a run you played by hand replays exactly, and one driven by a script is written back in the same canonical form.

## Disassembling as you play

`--disasm <directory>` disassembles the cartridge while you play it, into a tree in that directory: the tree [`snes_disasm`](../../docs/snes-disassembler.md) writes, made from the run you are playing. The game waits for none of it. The thread that steps the console copies what the machine reports into a buffer and does nothing else for the disassembly; the disassembly's own threads work through the buffer, checking every instruction of both CPUs and following where each byte came from; and one more makes the tree, one tree after another, each from everything the run has seen by then. After each tree the player runs `snes_render` and then `snes_verify` from its own directory, so the directory holds source files that assemble back to the image while you are still playing. When the run closes, the last tree is made from the whole session.

```
snes_player drawing.smc --disasm drawing-tree
```

The flag turns `--apu-thread` and `--ppu-thread` on, so the thread that steps the console carries the copying and little else. The run says what it started, and each tree as it is written —

```
disassembling into drawing-tree on 8 threads; the buffer takes up to 1.0 GB of RAM and 10.0 GB of files under drawing-tree/buffer
tree: 1 files, 430 instructions, 3 entries, 0 stops, 32768 of 32768 bytes placed, 0 notes -> drawing-tree
```

A second session over the same directory reads the tree that is there and adds what it reaches ([Running the cartridge](../../docs/snes-disassembler.md#running-the-cartridge)). Each session's run is kept in the tree as a record when the session closes, and every tree of a later session is made from all of them ([run-record.md](../../docs/run-record.md)). A session ended by a forced kill keeps no record.

The records are read on the disassembly's own thread, before the session's first tree, so the window opens at once however many the tree holds: before it opens they are only checked, each as far as the image it names. They are folded into one as they are read, and only the fold is held for the session. Each is said in the terminal as it is decompressed, an earlier one as it is read again to be compared with a record of the same counts, and the title shows it until the records are read. At the close the session's run is compressed into its record as a step of the last tree, which the title shows and the terminal says, and the record's file is named once it is written — here the `drawing` example cartridge's second session over its tree:

```
decompressing runs/0001.snagrun.zst (2 kB)
read 1 run record in 1 s
…
compressing the run's record
kept the session's run as runs/0002.snagrun.zst (2 kB)
```

The routines the toolkit runs for the entries of their tables the game never selected ([What the toolkit ran](../../docs/snes-disassembler.md#what-the-toolkit-ran)) are run from the play. When a session opens over a tree with run records, the game waits while the disassembly prepares: it reads the records of the earlier sessions, then makes the plan from the tree as it stands. A violet loading sheet over the picture, `Preparing Disassembly`, says so in plain words, fills its meter as the sessions are read (`3 of 14`, `Reading earlier sessions…`), the fill gliding to each new count with a soft highlight sweeping across it every 1.6 seconds, and then moves it while the program is traced (`Tracing the program…`) and while what every path reaches is worked out (`Working out what every path reaches…`); under the meter a thinner bar holds one segment for each of those three steps, the split between them visible and the segments up to the step in progress filled, with that step's number beside it (`1/3` while the sessions are read, `2/3` while the program is traced, `3/3` after); and says what playing now costs: everything you play goes to the buffer until preparation finishes, and a full buffer pauses the game until the disassembly catches up. Its one button, `Run in Background`, or the pause chord, plays on before then; the title keeps showing how far preparation has come (`preparing disassembly: reading session 3 of 14`). The game starts by itself once preparation finishes. A stop while the disassembly is still preparing — the pause chord, or the buffer's ceilings — shows the stop's own panel with its one `Resume`, and above it, as one group, a window with the preparation's progress alone. From then on the run keeps a copy of the machine at each planned routine's first entry, rebuilt from the buffer's own copy of the machine the frame before, and every tree runs each value from it, so the trees of a second session over a directory hold what the toolkit's run would have built. A routine the tree plans for the first time during a session — because what you played staged something no earlier session saw — is run from the next session on. A game played for the first time into an empty directory has no plan when it opens, and does not wait: its trees hold the plan's notes and no `enumerated` line until the next session.

A session whose run a record already holds, its text the same, writes no new file and says `the session's run is already kept as` that record. A directory whose tree or records were written for another image refuses the run before the window opens. A tree made while you play counts each sighting as of that tree; the closing tree's counts are the session's and every earlier session's together.

### The buffer

The buffer holds what the disassembly's threads have not reached: in RAM first, then in files. You set the ceiling on each.

| Flag | What it sets | Default |
|---|---|---|
| `--disasm-buffer-memory <GB>` | the most RAM the buffer takes | 1 |
| `--disasm-buffer-disk <GB>` | the most its files hold | 10 |
| `--disasm-snapshot-disk <GB>` | the most the snapshot files hold | 10 |
| `--disasm-buffer-dir <directory>` | the directory the files go in, used as given | `buffer` under the tree's directory |
| `--disasm-threads <n>` | the threads that check the instructions | two fewer than the computer's cores, at least 1 |
| `--disasm-resume-at <percent>` | how far the buffer drains before a stopped game resumes, and how far its RAM is written to files once RAM passes its ceiling | 50 |

A size is in GB of 1,000,000,000 bytes and takes a fraction: `0.5` is 500,000,000 bytes. A file holds 64 blocks, 67 MB, and is removed once every block in it has been read back, so it counts against the files' ceiling until then; the directory is removed when the run closes. On a computer whose threads keep up with the game the buffer stays in RAM; on a slower one it grows through the files while you play and drains while you do not. The files never hold more than their ceiling. RAM takes what the game writes up to its ceiling. One block past it, the buffer writes its newest blocks to files until RAM is down at `--disasm-resume-at` percent of the RAM ceiling, and it reads them back only up to that level, so the room above the level takes what the game writes next: a higher percent writes less at a time and leaves less room. Where RAM stands past its ceiling by more than the blocks being written and one more while the files have room, the game stops until the files have taken RAM down to that level, or the buffer holds nothing, and the run says so —

```
stopped: the disassembly's buffer holds 503 MB of RAM, past its 500 MB ceiling, while its files are written; the game resumes at 250 MB of RAM
```

A RAM ceiling of a few tens of megabytes is less than the disassembly's threads hold for themselves, and a stop there lasts until the buffer holds nothing.

The routines the disassembly runs for the values the game never selected are run from a snapshot of the machine and the shadow at each one's first entry. Each snapshot goes to a file under the buffer's directory as it is taken, up to `--disasm-snapshot-disk`; past that ceiling a snapshot stays in RAM, and the title's `snapshots` part and the closing line say how many did. The files are removed when the run closes, and any a forced kill left are removed when the next run starts.

### When the buffer reaches its ceilings

Nothing the run copies is dropped. When the buffer holds both of its ceilings the game stops: the window asks for attention, its title says what the buffer holds and when the game resumes, and the run says — here a run started with `--disasm-buffer-memory 2 --disasm-buffer-disk 0` —

```
stopped: the disassembly's buffer holds 1.9 GB of 2.0 GB (2.0 GB of RAM, 0 MB of files); the game resumes at 1.0 GB
resumed after 1 s
```

While the game is stopped the picture dims and a panel over it says the same: a heading in the color of the stop — amber at the ceilings, orange for RAM, blue when you pause it, under `Disassembly paused`, violet at a session's opening — and when the game resumes; a meter of what the buffer holds against its ceilings, with a tick at the resume level, its fill gliding and highlighted as the loading sheet's is; how the buffer splits between RAM and files, and the snapshot files against their ceiling; the rate it is draining at and the time to empty; and how long the game then plays before it stops again at the rate the last stretch of play filled it. A stop before the session's first tree says first which stage it waits on, the run records being read or the routines to run being planned, since the buffer is played only once the plan is made. A stop with RAM past its ceiling meters RAM against its own ceiling and resumes at the RAM level. The controls change what the flags set, for the rest of the session. Under *When the buffer is full*, `Resume at` moves the resume level and `Stay stopped until I resume` holds the game until you resume it. Under *Buffer ceilings*, the RAM, Files and Snapshots fields take a size in GB, and `Apply`, lit once one of them differs from the ceiling it shows, raises or lowers the three. A snapshot ceiling raised or lowered takes the snapshots taken from then on; one already in a file stays there. `Resume`, at the bottom with the pause chord beside it, resumes the game. It is offered where the run grants a resume: from a stop at the ceilings once the buffer has drained to the resume level or stands under its ceilings again, from a stop for RAM once RAM is down at its level, and from a stop by hand always — there, with the buffer at its ceilings, it turns the stop into one at the ceilings, as the pause chord does. A ceiling lowered under what the buffer holds stops the game until it has drained. The panel is not drawn while the game runs. It is set in the platform's UI font — San Francisco on macOS, Segoe UI on Windows, DejaVu Sans or Noto Sans on Linux, Dear ImGui's own where none is there — at its own size up to the default `--scale 3` and larger in a larger window, a third of the scale: twice its size at `--scale 6`. A rate under 10 MB a second is said in tenths, and one under a tenth as `under 0.1 MB a second`.

A stop that lasts past two seconds also says, once, how fast the buffer is draining and about how long it has to the resume level: `draining at <n> MB a second: about <time> to <level>`.

While the game runs, one of the disassembly's threads works at the game's own scheduling class — the one that plays the main CPU's records in order, which the rest wait on — and the others work under it. While the game is stopped they all work at the game's class, so a stop drains faster than play does. The game resumes when the buffer has drained to `--disasm-resume-at` percent of its ceilings: a lower level is a longer stop and a longer stretch of play after it, and `0` waits for the buffer to empty.

The pause chord pauses the game and resumes it, so a stop can be taken when it suits you and not when the buffer calls it. A resume asked for while the buffer stands at its ceilings is refused, and the run says where the game resumes. A stop runs no cycle of the machine: a recording, the sound, a script and `--seconds` do not see it.

The ceilings are where the game stops. The call into the machine that reaches them is finished first — the player cannot interrupt one — and what it copies past them stays in RAM, under a megabyte for an ordinary quarter frame.

### Closing

A run with `--disasm` closes when its work is done. Every request to close — the window's close button, Command-Q, Ctrl-C, a `kill` — stops the game and starts the close: the buffer is worked through to its end, the last tree written, and the two commands run. The window stays up and its title says what is left ([The window's title](#the-windows-title)). The panel stays over the picture through the close, in green and with no control, and meters the close itself: while the buffer still holds anything, how much of it the close has played, counted from the most it held once the close began, the fill gliding and highlighted as the loading sheet's is, with the drain under it; once the buffer is empty, a stripe that moves while the work goes on, beside the stage the title names, and under the meter the same step bar for the close's steps — playing the buffer, ending the run, each step of the last tree, the two commands and closing the buffer — with the count beside it (`4/12`) — reading the run records, planning the routines to run, writing the last tree with its step and, where the session's last tree gives one, its time left, `snes_render`, `snes_verify`, closing the buffer. A save and an `--out` recording are written before the close begins. A second request ends nothing and is answered —

```
still finishing the disassembly: 462 MB to play, then the last tree. It ends by itself when that is done; kill -9 47432 ends it without the last tree
```

When the close is done the run says what the session cost the buffer: the most it held beside its two ceilings, how much went through its files, the snapshots it took and how much of their ceiling their files took, and how often and how long the game stopped —

```
disassembly: the buffer held at most 412 MB against 1.0 GB of RAM and 10.0 GB of files; 0 MB went through its files; the game never stopped
```

A session whose buffer stays under its RAM ceiling writes nothing to the disk; one that reads `2.6 GB went through its files; 38 snapshots, 1.2 GB in files against 10.0 GB; the game stopped 2 times for 1 min 40 s` fell behind the game by that much. A session that ran values says how many snapshots it took and how much of their ceiling the files took; one that kept any in RAM says so, as `, 2 kept in RAM`.

A forced kill — `kill -9`, Force Quit, Task Manager's End Task — is the one thing that ends it early, and it can leave the tree's files part-written. On Windows, closing the console window, logging off and shutting down end the process a few seconds later whatever it does; the player says so when one arrives.

### The window's title

Under `--disasm` the title says four things after the game's name, in this order: the rate — or, while the game is stopped, why and when it resumes — then the buffer's RAM against its ceiling, its files against theirs, and the snapshot files against theirs.

```
drawing — 60.1 fps — RAM 412 MB of 1.0 GB — files 0 MB of 10.0 GB — snapshots 1.2 GB of 10.0 GB ⠹
```

The dot at the end turns while the disassembly is working — its threads playing the buffer, the buffer filling or draining, a tree being written or checked — and stands still when none of that changes, so a disassembly that has stalled shows as a dot that has stopped. The three sizes are read every two seconds.

A window too narrow for all four shows them a page at a time: as many in order as fit, each page for four seconds, the first again after the last. The game's name stays in place and the dot ends every page. Whether a title fits is an estimate from the window's width and a width for each character, since no window system says how wide it draws a title. The first page is shown at once when the game stops or resumes, when the close begins, and at each stage of the close.

While the run closes, the first of the four is the close's progress:

```
drawing — finishing: 3.2 GB of 12.4 GB played, 25 %, about 1 min 40 s left — RAM 1.0 GB of 1.0 GB — files 8.2 GB of 10.0 GB — snapshots 1.2 GB of 10.0 GB ⠼
```

It counts from the most the buffer has held since the close began, and a close with nothing in the buffer says `finishing: nothing left to play`. The time is the buffer's alone, at the rate it is draining.

The last tree and the two commands follow, and the title names each as it runs. The tree names the step it is at — `tracing`, `proving what every path reaches`, `lifting the files`, `drawing the previews`, `writing the files` — and how long it has left:

```
drawing — finishing: writing the last tree, proving what every path reaches, about 40 s left
drawing — finishing: writing the last tree, drawing the previews, 2 min 10 s
drawing — finishing: snes_render, 12 s
```

The time left is what the last tree the session wrote spent in the step this one is in and in each step after it. The last tree is made from more of the run than that one was, so it tends to run past the figure; once a step has run longer than it did in that tree, and in a session that wrote no tree before its close, the title says how long the stage has run, as it does for `snes_render`, `snes_verify` and `closing the buffer`.

A tree being made when the close is asked for is given up at its next step, since the last tree is made from the whole run after it, and the two commands of one already written are not begun; the run says `quit during a mid-session tree: skipped it, the final tree covers the whole session`.

## A window of any size

`snes_player`'s window is each frame's texels times `--scale`, as above. A host that lets the person size its window — [Snaggles](../snaggles/README.md#the-game-window) — hands its session a fit (`SessionHooks::fit` in `run.h`), and the picture is fitted to the window whatever size it is: 256 pixels across to the picture's lines, at the pixel shape the fit names, as large as the window holds under the host's band, centered, black around it. The shape is square, or the width a television gave a pixel — 8:7 on a 60 Hz console and 2950000:2128137, about 1.386, on a 50 Hz one, each worked from the console's dot clock (`fit.h`). A hi-res frame's texels are half as wide and an interlaced frame's half as tall, in the same rectangle a normal frame fills.

Each pixel of the window shows the texels it covers, by area: a pixel inside one texel shows that texel, and a pixel across a boundary shows the two mixed by the share of it each covers. At a whole number of pixels a texel every pixel lies inside one texel, and the picture is the nearest copy. The window is drawn at the display's own pixels where the host makes it with `SDL_WINDOW_HIGH_PIXEL_DENSITY`.

The window follows a preset — the picture times a whole multiple — until the person drags an edge, and from then on keeps their size. Full screen is the same fit to the screen, and what stood before it stands after it.

```cpp
player::SessionHooks hooks;
hooks.fit = player::Fit{
    .shape = player::PixelShape::Television, .interfaceScale = 1.0f, .followsScale = true, .follow = std::nullopt};
player::GameSession session(options, hooks);
// ... prepare and build as `run.h` shows ...
SDL_Window* window = SDL_CreateWindow(title, width, height, session.windowFlags() | SDL_WINDOW_RESIZABLE |
                                                                SDL_WINDOW_HIGH_PIXEL_DENSITY);
if (auto refused = session.open(window)) return refuse(*refused);
session.setScale(4u);                               // the preset 4x, held from now on
session.setPixelShape(player::PixelShape::Square);  // from the next present
session.setInterfaceScale(1.25f);                   // the panel and the host's overlay a quarter larger
if (!session.preset()) { /* the person sized the window */ }
```

| Call | What it does |
|---|---|
| `Fit::shape`, `setPixelShape` | The pixel shape; a window at a preset takes the new shape's size at once. |
| `Fit::interfaceScale`, `setInterfaceScale` | What is drawn over the game — the disassembly's panel and the host's overlay — as a factor of Dear ImGui's own size in the window's points. |
| `Fit::followsScale` | The window opens held to `--scale` as a preset; off, it opens at the size the host made it, as a size of the person's. |
| `setScale` | Chooses a preset; in full screen the window takes it once full screen ends. |
| `preset` | The preset standing, or nothing once the person sized the window. |
| `windowFollow`, `Fit::follow` | What the window is held to — its preset, a size of the person's and its full screen — answered by one session and handed to the next that opens over the same window. |

The fitted picture is drawn on the GPU. Under `--gpu-ppu` the GPU device's present draws it through the fitted draw's pipeline (`FitPipeline` in `fit_gpu.h`). Otherwise the session opens a GPU device for the picture and draws through SDL's `gpu` renderer with the fitted draw's render state (`FitState`). Where no device or renderer opens, the picture is drawn through SDL's default renderer with SDL's pixel-art filter, close to the fitted draw and not the same, and the run says so whatever `--quiet` says —

```
no GPU device for the picture: <reason>; drawn with SDL's pixel-art filter
```

A device that refuses the fitted draw's pipeline under `--gpu-ppu` is said once, `the GPU device cannot draw the fitted picture: <reason>`, and its present copies the picture as `snes_player`'s does. `fitPicture` in `fit.h` computes the same drawing on the CPU, operation for operation, and the GPU suite holds both draws to it pixel for pixel.

## What it is built on

The library draws on the CPU only while a frame observer is set (`snaggletooth/snes/video_frame.h`), so the tool sets one, or under `--gpu-ppu` hands the machine its GPU device and sets a timeline observer instead, which is told of each frame once the device has drawn it. The library hands each finished frame over as the frame's vertical blank begins, and the frame goes to the window, the recording and the table in turn before the machine runs on; under [`--emulation-thread`](#the-machine-on-its-own-thread) the window's share of that is a copy left for the window's thread. The controllers are read after that frame's wait rather than before it and presented there, ahead of the frame's auto-read, so what you are holding is sampled immediately ahead of the moment the console latches it, and the script records it as that frame's line ([input-script.md §2](../../docs/input-script.md#2-frames)). The sound is taken from the machine between frames, a quarter of a frame at a time, and handed straight to the device.

The mapping is `snaggletooth_player_pads`, which holds no reference to any windowing library and opens no device: it turns a controller's reported state into the `Joypad` the machine takes. The rate arithmetic in `display.h` is the same kind of thing — it is handed what a panel reports and answers with the rate to pace by, when each frame of that pacing is owed, and the rate to open a device at, so all of it is checked by the suite. Every call that touches a real device is in this tool.

The player, `snes_gpu_verify` and the GPU suite are the targets that link SDL. They are built when `SNAGGLETOOTH_BUILD_PLAYER` and `SNAGGLETOOTH_BUILD_TOOLS` are both on — the default for a top-level build — and takes SDL from a parent build that already defines `SDL3::SDL3`, or from the pinned submodule at `third_party/sdl`, built statically with the subsystems a window, a speaker and a gamepad do not need switched off. The library itself never links SDL. The player and Snaggles compile the fitted draw's three shader stages at build time into `snaggletooth_player_fit`, so their build needs the shader tools whatever `SNAGGLETOOTH_GPU_PPU` says ([build-and-consume.md §Requirements](../../docs/build-and-consume.md#requirements)).

The panel over a stopped game is drawn with [Dear ImGui](https://github.com/ocornut/imgui), built from the pinned submodule at `third_party/imgui` into the player alone, through SDL's renderer or, under `--gpu-ppu`, in a pass the GPU device's present opens for it (`SdlGpuDevice::setOverlay`), set for the panel's own presents alone, so a present of a running game is the device's as it is without the panel. A build with the player off needs no checkout of it, and a configure of the player without one stops and names the command that fetches it. The panel's suite, `snaggletooth_player_tests`, draws and clicks it in a Dear ImGui context with no window and no backend.

**Run a `Release` build.** A `Debug` build of the machine is several times slower, and the player built that way falls well short of the console's rate, so the rate in the window's title reads as a slow emulator when it is only the build. A Debug player says so before anything else when it starts. These commands build the player as `Release` on every platform:

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target snes_player
```

The player is then `build/snes_player`, or `build\Release\snes_player.exe` on Windows. On Windows, `--config Release` is the flag that matters: without it the build is `Debug`, and the player lands in `build\Debug\`. [docs/build-and-consume.md](../../docs/build-and-consume.md#building-a-release-build) says which flag each generator reads.
