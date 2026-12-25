# Snaggletooth

A clean-room, MIT-licensed implementation of the SNES — deterministic, embeddable, and audio-first — with a toolkit that turns a cartridge into a source tree and proves the tree rebuilds it.

Three things live in this repository:

- **The library**, `snaggletooth::snaggletooth`: the audio unit (SPC700, APU machine, S-DSP) and the main machine (65816, cartridge, work RAM, DMA, timers, the audio handshake, and the PPU), each stepped by a cycle budget the host supplies. The PPU resolves each visible dot — one pixel, or two half-pixels on a line drawn in half-pixels — and hands each finished frame to a frame observer, or draws it on a GPU the host hands it with the core's own compute shader.
- **The tools**, under [`tools/`](tools/README.md): a player that shows a cartridge running in a window, records the same run and disassembles the cartridge as it is played, two tracing disassemblers and two assemblers, a whole-cartridge disassembler and its verifier, an intermediate representation with an interpreter and a renderer, and two audio renderers — every one a thin command over a library a front end can link instead.
- **The documentation**, under [`docs/`](docs/README.md): a page per component, every value in it derived from public hardware documentation and validated against it.

The library also runs inside RetroArch and every other libretro frontend through [Snaggletooth for libretro](https://github.com/etroimcasso/Snaggletooth-libretro), a core built on it in a repository of its own: the console's behavior is entirely this library's, and the core is the application around it.

> [!IMPORTANT]
> **Build and run Snaggletooth as a Release build.** A Debug build of the core runs
> several times slower, and the player cannot hold the console's frame rate in one, even on a
> fast desktop processor. On Windows, CMake builds Debug unless you pass `--config Release`.
> [Building](#building) has the commands for every platform.

## Contents

- [Why this exists](#why-this-exists)
- [Design commitments](#design-commitments)
- [What is built](#what-is-built)
  - [The audio unit](#the-audio-unit)
  - [The main machine](#the-main-machine)
  - [The coprocessors](#the-coprocessors)
  - [The toolkit](#the-toolkit)
  - [Validation](#validation)
- [Media](#media)
  - [Screenshots](#screenshots)
  - [Videos](#videos)
- [Getting started](#getting-started)
  - [Building](#building)
  - [Embedding the library](#embedding-the-library)
  - [Running the tools](#running-the-tools)
  - [The test data](#the-test-data)
- [Documentation](#documentation)
- [Roadmap](#roadmap)
- [License](#license)

## Why this exists

There is no MIT-compatible, embeddable SNES core. The established emulators are exceptional work, but their licenses (GPL, LGPL, non-commercial terms) keep them out of permissively-licensed engines, tools, and commercial products. Snaggletooth fills that gap: a SNES implementation you can vendor into anything, under MIT, with clean provenance.

The name: older sound hardware produced clean, repeating trigonometric waveforms. The SNES's SPC700 is an 8-bit sampler — its waveforms are snaggletoothed in comparison.

## Design commitments

- **Clean-room.** Implemented from public hardware documentation only. No emulator source is consulted, and no copyrighted bytes (game ROMs, the boot ROM) are ever included — the audio unit boots by seeding the documented post-boot state, and where it runs the console's upload handshake it maps an original boot program written to the published protocol, never Sony's boot code. Nothing here needs a console boot ROM; a host holding its own dump may supply one through `SnesConfig::bootRom`, which is the only way bytes like those ever reach the machine.
- **Deterministic and steppable.** Components advance by an externally supplied cycle budget — no wall clock, and no thread inside the core unless a host asks for one to run the audio unit or draw the picture beside the console (`SnesConfig::apuThread`, `SnesConfig::ppuThread`), each of which stands with it at one master time and one picture whenever a call returns. The same starting state and the same inputs produce the same bytes, every run, with the threads or without; whole-machine state snapshots and restores as a value. A thread takes its work off the stepping thread for a host whose cores are each too slow to run the whole machine at speed: the process spends a little more CPU in total and each thread has less to do, so a slower device keeps up by running the work in parallel. The picture thread comes first; the audio thread joins it only where the picture thread alone does not hold the console's frame rate. A picture line is drawn again only when something it reads has changed since the frame before, and taken from that frame otherwise, the same pixels either way.
- **Embeddable.** A C++20 static library with a declarative API: no UI, no audio device, no file formats required at the boundary. The host owns time, I/O, and the output samples.
- **Accurate.** Behavior is held to public hardware documentation and validated against real program output. Accuracy is never traded away for API convenience.
- **Provable.** A tool that writes something also proves it: the disassembler's tree is assembled back and compared with the image byte for byte; the lifted form is run beside the machine and held to every access, register and cycle.

## What is built

One row per component. The status is one of three — **complete**, **in progress**, **not started** — followed by what the component does today and, where it is in progress, what it does not do. Each row links to the page that describes the component in full.

### The audio unit

| Component | Status |
|---|---|
| [SPC700 CPU core](docs/spc700-cpu.md) | **complete** — 256 opcodes, cycle-stepped, every cycle checked against the SingleStepTests vectors |
| [APU machine](docs/apu-machine.md) | **complete** — the RAM and its register overlay, three timers on their documented slots, the communication ports, exact cycle budgets |
| [S-DSP](docs/dsp.md) | **in progress** — the whole voice pipeline, the echo delay line and the intra-sample register schedule; three sub-tests of the DSP test ROM report a wrong checksum ([Validation](#validation)) |
| [SPC dump loader and WAV renderer](docs/spc-rendering.md) | **in progress** — loads a dump and renders 32 kHz WAV; the output is not compared against a reference render |

### The main machine

| Component | Status |
|---|---|
| [65816 CPU core](docs/65816-cpu.md) | **complete** — 256 opcodes, cycle-stepped, both operand widths and emulation mode, every cycle checked against recorded hardware traces |
| [SNES machine](docs/snes-machine.md) | **in progress** — the bus and its region pricing, the complete beam with every per-line event at its own master offset, eight DMA/HDMA channels, the controller and APU ports, the boot handshake, the reset line, the audio unit on a thread of the machine's own and the picture on another when a host asks for them; no [coprocessor](#the-coprocessors) |
| [Cartridge](docs/snes-cartridge.md) | **complete** — the header, LoROM, HiROM and ExHiROM, a copier's header read and dropped, the board — its map, its chip and its save — and where every bus address lands on it: the save windows, the lower halves a plain LoROM board repeats and the ones a coprocessor's board keeps for the chip |
| [PPU](docs/ppu.md) | **complete** — each background's tiles read ahead of the beam on the console's own schedule and each pixel drawn from them at its own dot, each frame handed to an observer; the backgrounds of all eight modes at their depths, the offset table modes 2, 4 and 6 read their backgrounds through, Mode 7's field through its matrix with EXTBG's second layer and direct color, the 512-half-pixel line of modes 5 and 6 and of `$2133` bit 3 with color math reaching both halves, the interlaced picture and sprites at half height, mosaic on every background they draw, the sprites under the counts the chip can afford, the two windows, the sub screen and color math; frames 256 or 512 wide, one field a frame; the register file complete beneath them; the dots drawn on the stepping thread or, when a host asks, on a thread of the machine's own, a line drawn again only when something it reads changed since the frame before, the same pixels either way; and each frame handed over as a timeline of what it was drawn from, for a host that draws it on a GPU, and drawn on a GPU by the core's own compute shader, held equal to the dot renderer over the library. Verified against hand-built cartridges and the staged test ROMs; verification against the library of commercial cartridges is ahead |
| [GPU PPU](docs/gpu-ppu.md) | **complete** — the picture drawn on a GPU by the core's own compute shader from each frame's timeline, every pixel the dot renderer's, on a device the host hands the machine through a four-function interface over its own GPU API; three passes the way the chip divides the work, compiled at build time for Metal, Vulkan and Direct3D 12; held to the dot renderer frame for frame in the suite and over every cartridge of the library |
| Public embedding API | **in progress** — a machine is built from one value, with its audio unit and its picture each on the calling thread or on a thread of its own, run to a cycle budget or a single access at a time, and snapshotted and restored whole, and carried as bytes the same on every platform; it hands over stereo frames, each finished picture, each frame's timeline, every bus access, each instruction boundary and each change to the save window through observers of their own, takes a whole controller state at once, lets a host reach into any place it holds — reading or writing the bus, the three video memories, the palette, the sprite table, the audio machine's RAM and its registers, and the register file of both processors, without spending a cycle — answers any access to a watched place before it takes effect, letting it through, preventing it, or standing a byte in its place, tells a host before a chosen instruction runs and stands a return in for the routine there, calls a routine the machine holds — in the guest's own context with its register file put back, or in a frame of the host's own — and drains audio into the caller's own buffer without allocating; the whole face is exercised together on one running cartridge and on one running sound program, and a machine with a host in the loop stays deterministic — the same state and the same trace give the same bytes. The surface is not settled and may still change |
| [C API](docs/c-api.md) | **in progress** — the console handle over the embedding API from C and from any language that calls C: a machine built from one options value, run to a cycle budget or one instruction, snapshotted and restored as bytes, its controllers presented whole, its picture, its audio and its save handed over, its memory, registers and register file reached into, the bus, instruction and audio callbacks, an access answered, a routine stood in for or called, and the cartridge header, board and copier header read; the timeline observer, the GPU device and the two standalone components are the C++ API's |

### The coprocessors

The cartridge header names which chip a cartridge carries beside the CPU, and the machine reports it; the machine runs none of them. A cartridge that needs one does not boot.

| Component | Status |
|---|---|
| [DSP-1](docs/coprocessors/dsp-1-behavior.md) | **in progress** — the [NEC µPD77C25 core](docs/coprocessors/upd77c25-cpu.md) it runs on: one instruction a chip cycle, the ALU and its flags, the multiplier, the jumps and the stack, the host's two ports, checked word by word against fullsnes; the machine has no DSP-1 board and the chip has no program |
| DSP-2, DSP-3, DSP-4 | **not started** — the same µPD77C25, each with its own program |
| SuperFX (GSU-1, GSU-2) | **not started** — the RISC coprocessor with its own ROM and RAM windows |
| SA-1 | **not started** — a second 65816 at four times the clock, with its own memory map and DMA |
| S-DD1 | **not started** — a decompression chip fed through DMA |
| S-RTC | **not started** — the real-time clock |
| OBC1 | **not started** — the sprite-attribute controller |
| SPC7110 | **not started** — decompression and data-ROM banking, with an optional real-time clock |
| ST010, ST011 | **not started** — the NEC µPD96050 DSPs |
| ST018 | **not started** — the ARM coprocessor |
| CX4 | **not started** — the Hitachi HG51B DSP |

### The toolkit

| Component | Status |
|---|---|
| [Disassembly framework](docs/disassembly-framework.md) | **complete** — traces control flow so data is never read as code, carries a per-path context, and reports a conflict rather than guessing |
| [SPC700 disassembler](docs/spc700-disassembler.md) | **complete** — names hardware registers, marks run-time-patched bytes, cycle costs measured from the core |
| [65816 disassembler](docs/65816-disassembler.md) | **complete** — carries the register widths through `REP`, `SEP` and `XCE`, and reports an operand nothing settled |
| [Cartridge disassembler](docs/snes-disassembler.md) | **in progress** — a whole cartridge into a source tree: a file per bank, the sound program the boot uploads as a program file and source of its own, and a manifest of the entries, the stops, the registers, the transfers and the routines; the cartridge is run — unattended, under an [input script](docs/input-script.md), or played in the [player](tools/player/README.md#disassembling-as-you-play) — and every run is kept in the tree as a [record](docs/run-record.md) the next tree is made from, so a tree holds what every run over it found; the jumps only a run resolves become entries, every executed instruction is lifted from the bytes the CPU fetched and checked against the chip, and every range a transfer engine moved is written as a file of its kind — tile sheet, palette, tilemap, sprite table, HDMA table — that the assembler includes back, and a loader is run again for the entries of its table the run never selected. The coprocessors have no backend |
| [Cartridge verifier](docs/snes-disassembler.md#verifying-the-tree) | **complete** — reassembles a tree and reports every difference from the image; thirty-one cartridges across all three maps rebuild byte for byte |
| [Assemblers](docs/assemblers.md) | **complete** — both dialects over one [common layer](docs/assembly-lexicon.md), each built from its disassembler's own table so every opcode round-trips |
| [Intermediate representation](docs/ir.md) | **complete** — both instruction sets lifted into one form with no bytes in it, with an interpreter per chip, a renderer back to source, and a dataflow that proves the registers, the stored values and the bounded jump tables over every path |
| [Player](tools/player/README.md) | **complete** — a cartridge in a window, held to the display where the display is close enough to the console and to the console's own rate where it is not, with its sound at the rate the run delivers, driven by a keyboard, a controller or an input script, recorded as it runs, its state saved and loaded in ten slots a game, drawn on the GPU when asked, and disassembled as it is played |
| [Snaggles](tools/snaggles/README.md) | **in progress** — the emulator: the player's run under the platform's own menu bar, every option a setting kept between launches, recent games, pause, reset, speeds from 50% to Unlimited, saved states in ten slots a game from the Emulation menu and the keys, and disassemblies kept as projects — a folder with the game's copy and its SHA-1, a Git history committed each session, and the disassembly's stats beside the game or attached to it; on the Mac an application, `Snaggles.app`. A game plays on, picture and sound, while a menu is open, a window is moved or resized, or an alert is up. The game's window takes any size and full screen, the picture fitted to it by area at square pixels or a television's, and an interface size sets the panels drawn over the game. The Input menu puts a controller, Nintendo's multitap or nothing in each controller port, the multitap's four sockets filled by the controllers connected; Settings ▸ Controls binds each button to a key or a controller press, with presets saved, imported and chosen |

### Validation

Beyond the per-cycle vector suites, the machine runs self-checking SPC test ROMs end-to-end. The CPU, timer and memory-access-timing ROMs pass in full. Every sub-test of the DSP ROM passes but three, which report a wrong checksum.

| Sub-test still failing | What it exercises |
|---|---|
| `Random/envelope` | envelope rates and phase transitions under randomized writes |
| `Random/kon pitch` | eight voices keyed together and re-keyed at random, read back through the echo ring |
| `Random/brr while playing` | BRR sample content decoded while voices are already sounding |

All three drive long randomized sequences and compare a single checksum at the end, so each run reports only whether the whole sequence matched. [s-dsp-behavior.md](docs/s-dsp-behavior.md) records what the sub-tests constrain and what they leave open; the three above turn on a rare coincidence — a voice re-keyed at the instant its own output crosses zero — which ordinary music does not reach, so a rendered comparison cannot arbitrate them either.

The suite is built and run on macOS, Linux and Windows, on x64 and ARM64, before any change reaches `main`.

## Media

The machine running, as the player shows it. Every capture is the core's own output — the frames the PPU hands to its observer and the audio the S-DSP mixes — with nothing composited or retouched.

### Screenshots

<p align="center">
  <img src="media/SMW-Title.png" width="400" alt="Super Mario World's title screen in the player window">
  <img src="media/Chrono-Trigger-Title.png" width="400" alt="Chrono Trigger's title screen in the player window">
  <img src="media/Illusion-of-Gaia-Title.png" width="400" alt="Illusion of Gaia's title screen in the player window">
  <img src="media/Actraiser-Title.png" width="400" alt="ActRaiser's title screen in the player window">
  <img src="media/DKC-Title.png" width="400" alt="Donkey Kong Country's title screen in the player window">
  <img src="media/Mega-Man-X-Title.png" width="400" alt="Mega Man X's title screen in the player window">
  <img src="media/Super-Mario-All-Stars-Title.png" width="400" alt="Super Mario All-Stars' title screen in the player window">
  <img src="media/Secret-of-Mana-Forest.png" width="400" alt="Secret of Mana in the forest, in the player window">
  <img src="media/Tales-of-Phantasia-Epilogue-Battle.png" width="400" alt="Tales of Phantasia's epilogue battle in the player window">
</p>

### Videos


https://github.com/user-attachments/assets/afff5e21-05fb-463f-a442-cc2e41fa95cb

https://github.com/user-attachments/assets/db34386b-d83d-4ed5-a2a3-bb37578f9cd1

https://github.com/user-attachments/assets/474434ae-519b-4e1f-b379-b4cfbcfffa22

https://github.com/user-attachments/assets/b300d0fc-e591-425a-a2a0-2003db7bcb64


## Getting started

### Building

Requires a C++20 toolchain and CMake 3.24 or later.

**The core is meant to run as a Release build.** These commands build `Release` on Linux, macOS and Windows alike:

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release
```

**Keep every flag.** On Windows, `cmake --build` without `--config Release` builds `Debug` whatever the configure step said, and the player lands in `build\Debug\` instead of `build\Release\`. A Debug build runs the machine several times slower, and the player cannot hold the console's 60 frames a second in one. The frame rate it shows then measures the build, not the core. A Debug player warns about this when it starts. In the Visual Studio IDE, set the configuration drop-down to `Release`. [docs/build-and-consume.md](docs/build-and-consume.md#building-a-release-build) says which flag each generator reads.

The tools build whenever Snaggletooth is the top-level project and land in `build/` — `build\Release\` on Windows; each is its own target, listed in [tools/README.md](tools/README.md#building).

### Embedding the library

Vendor the repository (a git submodule works) and link the library target. The test suite and the tools are off when Snaggletooth is built inside a parent project.

```cmake
add_subdirectory(snaggletooth)
target_link_libraries(your_target PRIVATE snaggletooth::snaggletooth)
```

The tools are off in a parent build unless it sets `SNAGGLETOOTH_BUILD_TOOLS`, which builds the tool libraries and command-line tools without the suite.

The public headers are under [`include/snaggletooth/`](include/snaggletooth); the pages under [`docs/`](docs/README.md) describe each component's surface and how to drive it, and [docs/build-and-consume.md](docs/build-and-consume.md) covers the build, the targets, the options and what a program that links the library owns. A host with a GPU hands the machine a device and the core draws the picture there ([docs/gpu-ppu.md](docs/gpu-ppu.md)); the [libretro core](https://github.com/etroimcasso/Snaggletooth-libretro) is one such host, complete.

### Running the tools

A cartridge into its program files and manifest, the source tree rendered from the program files, the tree proved against the image, and the program file printed back with a summary:

```
snes_disasm game.sfc -o game
snes_render game
snes_verify game game.sfc
snes_lift game
```

`spc_render` and `rom_render` write what the audio unit plays, from a dump or from a cartridge, as a WAV. Every page's example output comes from the hand-built cartridges under [`tools/examples/`](tools/examples/README.md), which `snes_examples` writes to disk so anyone can produce the same output.

### The test data

Three bodies of third-party reference data are never vendored; the tests that use them register and skip, with a visible reason, until they are pointed at a local copy:

| Option | Points at |
|---|---|
| `SNAGGLETOOTH_SPC700_VECTORS` | the SingleStepTests SPC700 `v1` directory |
| `SNAGGLETOOTH_65816_VECTORS` | the SingleStepTests 65816 `v1` directory |
| `SNAGGLETOOTH_BLARGG_ROMS` | a directory holding the four Blargg SPC test ROMs |

```
cmake -B build -DSNAGGLETOOTH_65816_VECTORS=/path/to/65816/v1 \
               -DSNAGGLETOOTH_SPC700_VECTORS=/path/to/spc700/v1 \
               -DSNAGGLETOOTH_BLARGG_ROMS=/path/to/blargg
```

`SNAGGLETOOTH_BOOT_ROM` names a 64-byte audio boot ROM a host holds its own dump of; without it the acceptance tests boot on the built-in upload program instead. `SNAGGLETOOTH_BUILD_TESTS` turns the suite on or off explicitly, and `SNAGGLETOOTH_BUILD_TOOLS` the tools.

## Documentation

[docs/README.md](docs/README.md) indexes every page with what it covers and says where to start for a given task. By subject:

- **Building and consuming** — [build-and-consume.md](docs/build-and-consume.md): the targets, the build options, linking the library or a tool library from a program of your own, the dependencies and the test data.
- **The machine** — [snes-machine.md](docs/snes-machine.md), [snes-cartridge.md](docs/snes-cartridge.md), [65816-cpu.md](docs/65816-cpu.md), [ppu.md](docs/ppu.md), [gpu-ppu.md](docs/gpu-ppu.md).
- **The audio unit** — [apu-machine.md](docs/apu-machine.md), [spc700-cpu.md](docs/spc700-cpu.md), [dsp.md](docs/dsp.md), [s-dsp-behavior.md](docs/s-dsp-behavior.md), [spc-rendering.md](docs/spc-rendering.md).
- **Disassembly** — [disassembly-framework.md](docs/disassembly-framework.md), [spc700-disassembler.md](docs/spc700-disassembler.md), [65816-disassembler.md](docs/65816-disassembler.md), [snes-disassembler.md](docs/snes-disassembler.md), [project-manifest.md](docs/project-manifest.md), [run-record.md](docs/run-record.md), [input-script.md](docs/input-script.md).
- **Assembly** — [assemblers.md](docs/assemblers.md), [assembly-lexicon.md](docs/assembly-lexicon.md), [spc700-assembly.md](docs/spc700-assembly.md), [65816-assembly.md](docs/65816-assembly.md).
- **The intermediate representation** — [ir.md](docs/ir.md).
- **The tools** — [tools/README.md](tools/README.md), with a README beside each tool, and [tools/examples/README.md](tools/examples/README.md), the cartridges the pages' output comes from.

## Roadmap

Snaggletooth is built audio-first:

1. **The audio unit** — the SPC700 CPU, the APU machine state, and the S-DSP, composing into a complete SNES audio core that plays real sound-driver programs and SPC dumps. It ships as an embeddable component and as the SNES sound backend for the Polyrhythm engine.
2. **The full machine** — the 5A22 (the main CPU with its DMA and timing hardware), the PPU, and the system glue that binds them to the audio core.

The PPU is built. What it draws is in its row under [What is built](#the-main-machine); what remains is verifying it across the library of cartridges, and every wrong picture that pass finds is fixed in the chip. After that, the machine is taken through the range of cartridge types until they boot, and the DSP's three failing sub-tests are closed with the wider body of real software then available to exercise it.

**1.0 means a fully-featured, accurate SNES emulator core.** No dates are promised; each component ships when it meets the accuracy bar.

3. **A desktop app that unifies the tooling** — after the 1.0 release, because the core being complete comes first. The command-line tools here are what it will drive; its release packages will carry the app, which owns the toolkit's file types and their icons on each platform, and the source it was built from.

## License

MIT — see [LICENSE](LICENSE).
