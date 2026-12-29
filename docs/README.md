# Snaggletooth documentation

Snaggletooth is a clean-room SNES implementation, built audio-first. These pages describe what is built and how to use it. Every value in them is derived from public hardware documentation and validated against it; where the published documentation disagrees with the hardware, the pages that settle the case are [s-dsp-behavior.md](s-dsp-behavior.md) for the audio chip and [ppu-behavior.md](ppu-behavior.md) for the picture processor.

The [project README](../README.md) carries the status table — what is live, what is partial, and what is unstarted.

## Contents

- [Where to start](#where-to-start)
- [The machine](#the-machine)
- [The audio unit](#the-audio-unit)
- [The coprocessors](#the-coprocessors)
- [Tools](#tools)
- [Reading these pages](#reading-these-pages)

## Where to start

| If you want to | Read |
|---|---|
| Build the project, or link the library into a program of your own | [build-and-consume.md](build-and-consume.md) |
| Drive the console from C, or from a language that calls C | [c-api.md](c-api.md) |
| Hear a cartridge or a dump | [spc-rendering.md](spc-rendering.md) |
| Run a whole SNES machine | [snes-machine.md](snes-machine.md) |
| See what a program put into the PPU — its registers, their latches, the memories and when they can be reached | [ppu.md](ppu.md) |
| Add the sub screen or the fixed color to the picture, and shape where that happens | [ppu.md §The sub screen and color math](ppu.md#the-sub-screen-and-color-math), [ppu-behavior.md §Color math](ppu-behavior.md#color-math) |
| Watch a cartridge run, play it with a controller, and record the run | [tools/player/README.md](../tools/player/README.md) |
| Disassemble a cartridge by playing it | [tools/player/README.md §Disassembling as you play](../tools/player/README.md#disassembling-as-you-play) |
| Play a game from a menu bar with settings kept between launches, save and load its state in ten slots, choose what is in each controller port — a controller, a multitap or nothing — map the keyboard and controllers with presets, and keep disassemblies as projects with a Git history | [tools/snaggles/README.md](../tools/snaggles/README.md) |
| Keep a game playing while a menu is open, its window is dragged or an alert is up, in the player, in Snaggles or in a host of your own | [tools/player/README.md §The machine on its own thread](../tools/player/README.md#the-machine-on-its-own-thread) |
| Show a game in a window of any size or in full screen, the picture fitted by area at square pixels or a television's, in Snaggles or in a host of your own | [tools/player/README.md §A window of any size](../tools/player/README.md#a-window-of-any-size) |
| Plug in a controller and play a cartridge, or write an input mapping of your own | [pad-config.md](pad-config.md) |
| Find where your configs and saves are kept, or keep them somewhere else | [user-files.md](user-files.md) |
| Keep a cartridge's battery save from a program of your own | [snes-machine.md §The save observer](snes-machine.md#the-save-observer) |
| Carry a machine's state as bytes, and bring it back | [snes-machine.md §The state as bytes](snes-machine.md#the-state-as-bytes) |
| Take the picture the machine draws | [ppu.md §The picture](ppu.md#the-picture) |
| Hand the frame to a GPU as the registers, memories and writes it is made of | [ppu.md §The picture as a timeline](ppu.md#the-picture-as-a-timeline), [snes-machine.md §The timeline observer](snes-machine.md#the-timeline-observer) |
| Have the core draw the picture on a GPU with its own shader, from a program of your own or in the player | [gpu-ppu.md](gpu-ppu.md), [tools/player/README.md §The picture on the GPU](../tools/player/README.md#the-picture-on-the-gpu) |
| See how a line is drawn in half-pixels, and how an interlaced frame reads its half-lines | [ppu.md §The half-pixel line](ppu.md#the-half-pixel-line), [ppu.md §The interlaced picture](ppu.md#the-interlaced-picture), [ppu-behavior.md §Hires](ppu-behavior.md#hires) |
| See how a line's sprites are found and drawn, what a mid-line write to `$2101` reaches, and what a crowded line loses | [ppu.md §The sprites](ppu.md#the-sprites), [ppu-behavior.md §The sprites](ppu-behavior.md#the-sprites) |
| Place an access at an exact dot, or know what a line and a frame are worth | [snes-machine.md §The video counters and interrupts](snes-machine.md#the-video-counters-and-interrupts) |
| Run the audio unit alone | [apu-machine.md](apu-machine.md) |
| Understand how sound is produced | [dsp.md](dsp.md) |
| Read the code a dump contains | [spc700-disassembler.md](spc700-disassembler.md) |
| Read the code a cartridge contains | [65816-disassembler.md](65816-disassembler.md) |
| Turn a whole cartridge into a source tree | [snes-disassembler.md](snes-disassembler.md) |
| Prove a source tree rebuilds its cartridge | [snes-disassembler.md §Verifying the tree](snes-disassembler.md#verifying-the-tree) |
| Trace a cartridge past the jumps the bytes cannot name | [snes-disassembler.md §Running the cartridge](snes-disassembler.md#running-the-cartridge) |
| Trace a cartridge past a return to an address the code put on the stack, and see what the registers were at every site the run executed | [snes-disassembler.md §Where the CPU arrived, and what it saw](snes-disassembler.md#where-the-cpu-arrived-and-what-it-saw), [project-manifest.md §2.13](project-manifest.md#213-where-the-cpu-arrived) |
| Trace a cartridge past a jump table whose index the bytes bound, without running it | [snes-disassembler.md §What every path proves](snes-disassembler.md#what-every-path-proves) |
| Play a cartridge through the disassembler so the trace reaches what a player does | [input-script.md](input-script.md) |
| Keep what every run over a tree found — one session after another, each adding to the tree and none taking from it — and see the files no line names | [snes-disassembler.md §Running the cartridge](snes-disassembler.md#running-the-cartridge), [run-record.md](run-record.md) |
| Play a whole library of cartridges, none of which has a recorded run of its own | [tools/inputs/README.md](../tools/inputs/README.md) |
| See where the bytes the hardware received came from — every range the transfer engines moved as the cartridge ran | [snes-disassembler.md §What a run moved](snes-disassembler.md#what-a-run-moved), [project-manifest.md §2.11](project-manifest.md#211-what-a-run-moved) |
| Get the bytes the hardware received as files of their own — tile sheets as PNG, palettes, tilemaps, sprite tables and HDMA tables as text, where the run's facts name the form — with the bank file including each where it was, a preview beside a file the run cannot turn into a source, and a WAV of every sample the DSP was told to play | [snes-disassembler.md §The assets](snes-disassembler.md#the-assets), [asset-formats.md](asset-formats.md), [project-manifest.md §2.12](project-manifest.md#212-assets), [§2.20](project-manifest.md#220-samples) |
| See where every transfer landed — which words of VRAM, which palette entries, which sprite bytes — and what the picture used them as, so a tileset and a map are told apart | [snes-disassembler.md §What a run moved](snes-disassembler.md#what-a-run-moved), [project-manifest.md §2.17](project-manifest.md#217-where-a-transfer-landed) |
| See what hardware a cartridge's code drives, which routine drives what, and what each transfer the code sets up carries — its source, step and count — with a transfer the run never took lifted from the code's word | [snes-disassembler.md §What the code reaches](snes-disassembler.md#what-the-code-reaches), [snes-disassembler.md §The assets](snes-disassembler.md#the-assets) |
| See what the direct register, the data bank and the stack pointer are at a label, and what a store writes | [snes-disassembler.md §What every path proves](snes-disassembler.md#what-every-path-proves), [project-manifest.md §2.9](project-manifest.md#29-what-every-path-proves) |
| Get the entries of a table the run never selected — a loader run again for every value every path bounds its index to, in a register at its entry or loaded from work RAM inside — as files of their own | [snes-disassembler.md §What the toolkit ran](snes-disassembler.md#what-the-toolkit-ran), [project-manifest.md §2.21](project-manifest.md#221-what-the-toolkit-ran) |
| Assemble source back into bytes | [assemblers.md](assemblers.md) |
| Edit a tile sheet, palette, tilemap, OAM or HDMA table as a file, and include it back | [asset-formats.md](asset-formats.md) |
| Lift a cartridge's code into a form with no bytes in it, and run that form | [ir.md](ir.md) |
| Read a tree's program files — the main CPU's or the sound program's — whole or one source file's regions at a time | [ir.md §Reading a program](ir.md#reading-a-program), [snagir.md](snagir.md) |
| Write SNES assembly back from the lifted form, with registers, labels and routines named | [ir.md §Rendering source](ir.md#rendering-source), [snes-disassembler.md §The tree](snes-disassembler.md#the-tree) |
| Prove the lifted form runs as the machine does, over a whole recorded run | [ir.md §Running beside the machine](ir.md#running-beside-the-machine) |
| Watch every access a running machine makes | [snes-machine.md §The bus observer](snes-machine.md#the-bus-observer), [apu-machine.md §The observer](apu-machine.md#the-observer) |
| Run a directory of cartridges through every tool | [tools/README.md](../tools/README.md) |
| Get the example cartridges the pages' output comes from | [tools/examples/README.md](../tools/examples/README.md) |

## Building and consuming

| Page | Covers |
|---|---|
| [build-and-consume.md](build-and-consume.md) | Building the project — the requirements, every target, the three configurations one tree supports and the options between them — and consuming it: linking the library from a parent build, what the library is and is not, driving the console and the audio unit from a program of your own, consuming the C API, linking a tool library in process, the version identity, the dependencies and what each is for, the third-party test data and how it is pointed at, and the license |
| [c-api.md](c-api.md) | The C API — the console from C and from any language that calls C: linking the shared library, the header and its two versions, the statuses, building a machine from one options value and the size rule that lets the value grow, running it to a cycle budget or one instruction and holding a run to the console's rate, the controllers and the button vocabulary, the picture, the audio drain and the save handed over through callbacks, the state as bytes and the two ways bytes are refused, reaching into the machine's memory, registers and register file, the bus, instruction and audio callbacks, answering an access, standing in for a routine, calling into the guest, the counts of how the picture lines were drawn, the cartridge header, board and copier header, and a complete program |

## The machine

| Page | Covers |
|---|---|
| [snes-machine.md](snes-machine.md) | The machine — the cartridge under its map and its save RAM, work RAM and its data port, the APU ports, region-by-region cycle cost at both clock rates, the beam with its dot map and the master offset of every event a line carries, vertical blank under the taller picture, interlace, the two interrupts' trigger points and the memory refresh, the controller ports, the multiply/divide unit, the PPU's memory ports, DMA and HDMA, the boot handshake, the bus observer, the save and timeline observers, and stepping, running and snapshotting |
| [ppu-behavior.md](ppu-behavior.md) | Where the published PPU documentation is incomplete, ambiguous or wrong — the tilemap and character bases, a sprite's own wrap and the two undocumented size pairs, the schedule the two sprite passes keep and the opposite directions their counts run in, the sprite a program can put in front of every other and the one paragraph that states it three ways, the picture's edges, the brightness law, the latch flag, the window-area field values one source prints wrong, what color math does and does not consult, direct color's channel order, Mode 7's three — the multiplier's ports while it draws, the truncation of the transform's products, the flipped line's row — how offset-per-tile finds an entry, and what mosaic does with a size written part-way down a row and with Mode 7's two layers — and what settles each case |
| [gpu-ppu.md](gpu-ppu.md) | The GPU PPU — the picture drawn on a GPU by the core's own compute shader from each frame's timeline, every pixel the dot renderer's: the device a host implements over its GPU API and hands `SnesConfig::gpuPpu`, the three passes and what each binds, the packed frame's layout word by word, the scratch buffer, the texture and the row mapping that places an interlaced field, compiling the shader for each platform's format, and how it is held to the dot renderer |
| [ppu.md](ppu.md) | The PPU — the picture it draws and the frame observer it hands each one to, each frame handed over as a timeline of the registers, memories and writes it is drawn from for a host that draws it on a GPU, and the compute shader that draws it on a GPU, the backgrounds of all eight modes at their depths, the offset table modes 2, 4 and 6 read their backgrounds through, Mode 7's field read through its matrix with the second layer EXTBG makes of it, the line drawn in half-pixels and the color math that reaches both halves of it, the interlaced picture and sprites at half height, mosaic, direct color, and the sprites over them all in the order each mode puts them in, the two passes that find a line's sprites during the line before it under the counts the chip can afford, the converter; and the register file beneath: every write with the latches it passes through, the dot map the counter latch answers, the frame's shape under interlace and the taller picture, the two masking windows that take layers away, the sub screen and the color math that reads it, the windows in which VRAM, the sprite table and the palette can be reached, the multiplier, the H/V counter latch, the status registers, the three open-bus values a read can answer with, the power-on state, and what the documentation leaves open |
| [snes-cartridge.md](snes-cartridge.md) | The cartridge as a value — a copier's header ahead of a dump, the header and its vectors, the LoROM, HiROM and ExHiROM maps, where every bus address lands in the image, and the save windows |
| [65816-cpu.md](65816-cpu.md) | The main CPU core — its bus and state, the operand-width and emulation-mode machinery, what each cycle drives, and the vector suite |

## The audio unit

| Page | Covers |
|---|---|
| [apu-machine.md](apu-machine.md) | The audio machine — memory map, timers, communication ports, the boot-ROM window, stepping, and the observer told every access the sound CPU makes and every instruction boundary |
| [spc700-cpu.md](spc700-cpu.md) | The audio CPU core — its surface, usage, and how to run the vector suite |
| [dsp.md](dsp.md) | The S-DSP — voices, the output mixer, the echo unit, and its stereo output |
| [s-dsp-behavior.md](s-dsp-behavior.md) | Where the published S-DSP documentation is incomplete, ambiguous or wrong, what the hardware does instead, and the measurement that settles each case |

## The coprocessors

The chips a cartridge carries on its own board have their pages in [coprocessors/](coprocessors/).

| Page | Covers |
|---|---|
| [coprocessors/upd77c25-cpu.md](coprocessors/upd77c25-cpu.md) | The NEC µPD77C25 core, the chip inside the DSP-1 to DSP-4 — the program it is handed, its state, one instruction a cycle, the three instruction forms, the ALU and its flags, the sources and destinations, the pointers, the multiplier, the jumps and the stack, reset, the host's two ports, and the readings fullsnes alone carries |
| [coprocessors/dsp-1-behavior.md](coprocessors/dsp-1-behavior.md) | The DSP-1's behavior and the evidence for it — the evidentiary standard, the sources and their standing, and what is not settled: the chip's clock, the commands, and the core's single-source readings |

## Tools

| Page | Covers |
|---|---|
| [spc-rendering.md](spc-rendering.md) | Rendering audio to a WAV from an SPC dump or from a cartridge, and what a dump does and does not carry |
| [disassembly-framework.md](disassembly-framework.md) | The tracing disassembler's chip-independent half — the backend interface, 24-bit addresses, the per-path context and conflict reporting, the listing format, and the entry points a cartridge header names |
| [spc700-disassembler.md](spc700-disassembler.md) | The SPC700 disassembler — tracing from entry points, the register and patched-byte annotations, and the library surface |
| [65816-disassembler.md](65816-disassembler.md) | The 65816 disassembler — the register widths carried along every path, what it reports rather than guesses, the costs measured under each mode, and the registers named by bank, each with the part of the machine it belongs to |
| [snagir.md](snagir.md) | The program file — one chip's whole program in the intermediate representation as text that stands alone, the main CPU's as `program.snagir` and the sound program's as `apu.snagir`: the image, each region with its labels and data runs, every node with its effects, the interrupt sequences; the sound CPU's header word, addresses and node header; the C-style form, the records, refusals, library and stability |
| [snes-disassembler.md](snes-disassembler.md) | The cartridge disassembler, renderer and verifier — a whole cartridge traced across its banks from the vectors into its program files and manifest, and `snes_render`, which writes one source file per bank from the program file with the registers as operands, labels across files and a header per routine, the sound program captured from the machine, lifted into a program file of its own and its source written from that file, the stops a person answers with entries, what is placed, `snes_verify`, which assembles the tree back and reports the difference from the image, what the traced code reaches and which routine reaches it, the cartridge run on the machine — unattended or played from a script — so its indirect jumps' destinations become entries, every instruction it executes is lifted from its fetches and checked so that where it landed without an instruction naming it becomes an entry too and the registers seen at every site are recorded, and every range the transfer engines moved is recorded with where it came from and where it landed — the words, palette entries or sprite bytes, and what the picture used them as — every such range that begins in the image lifted into a file of its own kind — a VRAM file under `maps/` or `tiles/` where the picture used it as one, written as a tile sheet, a palette, a tilemap, a sprite table or an HDMA table where the run's facts name the form, with the depth the picture used the tiles at, the palette it held and the unit a table was walked under, and a preview beside a source the run cannot turn back — every range built in work RAM — carried out by an engine or by the CPU itself — traced to the image bytes it was built from and the routine that built it and lifted as that source, every run of bytes the CPU carried from the image lifted as the run its carrier read, every sample the run's key-ons named matched to the image and written as a WAV the machine's own decoder produced, and what every path proves: the registers at each label, the values stored, and the jump tables the bytes bound, traced past without running |
| [project-manifest.md](project-manifest.md) | The project manifest — the lines that name the image, the files and their ranges, the sound program's blocks, the entries, stops and warnings, the hardware the code reaches and the routines that reach it, the destinations a run reached and the places it landed, the bytes derived, the ranges a run saw the transfer engines move, where each landed and at what depth, how each HDMA table was walked, the files lifted out of the banks and the previews beside them, the samples the key-ons named and the WAV written of each, where every range built in work RAM came from and what was built from each file, the runs of bytes the CPU carried, what every path proves at each label and what a run saw at each site; what each tool reads back; stability |
| [run-record.md](run-record.md) | The run record — what one run of a cartridge saw, as the text a tree keeps under `runs/`: its form, the head, the counts, the notes, the lines for where the run went, what the engines moved and where it landed, what the run saw at each site, what was staged and where it came from, what the CPU streamed, the samples and what the toolkit ran; the numbered files, how a tree is made from them and its own run, how records join, library and stability |
| [input-script.md](input-script.md) | The input script — the recorded run `snes_disasm --input` replays into the controller ports and the player writes of the run it just played: its line form, frames, ports, buttons, the word for a port with no controller, refusals, the writer and its two round-trip laws, library and stability |
| [pad-config.md](pad-config.md) | The pad configuration — the plain-text file that is the player's whole input mapping: its form, the keyboard, a pad read by where its buttons sit, a family section for the one pad read by its printed letters, ports, hotkeys, refusals, library and stability |
| [user-files.md](user-files.md) | Where the player and Snaggles keep a person's files — the directory the platform names and how to ask for it, the layout under it, the order a mapping is looked for in, a cartridge's battery save as the file other emulators read, what is never overwritten, a saved state's file and what is refused, Snaggles's settings file, and moving the lot elsewhere |
| [ir.md](ir.md) | The intermediate representation — a 65816 program and an SPC700 program as their meaning: the instruction layer and the effect layer, the vocabulary, every wrap and flag rule the effects follow on each chip, the measured cost, the lift from a listing, the two interpreters, the program files written and read back, SNES assembly rendered back from the instruction layer for both chips, the shadow that follows where every value came from, the run replayed beside the machine with every access, register and cycle checked and the lockstep the cartridge disassembler's own run shares, the dataflow that says what every path proves, and how all of it is held to the core |
| [assemblers.md](assemblers.md) | The two assemblers — the command lines, what is written, the diagnostics, how the 65816's widths are followed, the library and how an included file is read, and writing a dialect |
| [assembly-lexicon.md](assembly-lexicon.md) | The assembly language's common layer — source format, numbers, symbols, directives, round-trip, diagnostics and stability |
| [asset-formats.md](asset-formats.md) | The asset file formats — tiles as an indexed PNG, and palettes, tilemaps, OAM and HDMA tables as text, each exact both ways; which form a lifted file takes, the previews beside the rest and the WAV written of every sample the DSP was told to play; and the reader that includes them back into an assembly |
| [spc700-assembly.md](spc700-assembly.md) | The SPC700 dialect — its addressing modes and what its encoding needs |
| [65816-assembly.md](65816-assembly.md) | The 65816 dialect — its addressing modes, the width and mode directives, regions, and the long, jump, block-move and stack forms |

The tools themselves, and the libraries behind them, are described beside their sources in [tools/README.md](../tools/README.md).

## Reading these pages

Each page opens with what its subject is and what it is for, then the surface, then worked examples, then the gotchas worth knowing before they cost an afternoon. Every page carries a Contents list under its opening.

A page describes what the code does now. Where a subject is modeled but incomplete, the page says so in place rather than leaving the reader to infer it, and each page's "What remains open" lists what the documentation leaves undecided.
