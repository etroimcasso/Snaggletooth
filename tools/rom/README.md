# Cartridge tools

Five things live here: `snes_disasm`, which disassembles a whole cartridge into its program file and manifest; `snes_render`, which writes the source tree from that program file; `snes_verify`, which assembles the tree back and compares it with the image; `rom_render`, which boots a cartridge on the whole SNES machine and writes what the audio unit plays; and `cartridge_entries.h`, where a disassembly of a whole cartridge starts.

## Contents

- [`snes_disasm`](#snes_disasm)
- [`snes_render`](#snes_render)
- [`snes_verify`](#snes_verify)
- [`rom_render`](#rom_render)
- [`cartridge_entries.h`](#cartridge_entriesh)
- [See also](#see-also)

## `snes_disasm`

```
snes_disasm <image> -o <directory> [--no-sound] [--boot-seconds N] [--no-run] [--run-seconds N] [--input <script> | --input-dir <directory>] [--quiet]
```

Writes `program.snagir`, the main CPU's whole program in the intermediate representation ([docs/snagir.md](../../docs/snagir.md)), first; then `apu.snagir`, the sound program the cartridge uploads at boot in the same representation, where one was captured; `project.snagifest`, which names the files, where the trace began, and where it stopped; and the bytes the run saw the cartridge send from the image to the hardware — and the ones the code proves a channel was set up to send — as files of their own under `vram/`, `cgram/`, `oam/`, `apu/` and `hdma/` — a VRAM file under `maps/` or `tiles/` where the run saw the picture use every landing of it as one or the other — each in its editable form where the run's facts name one ([docs/asset-formats.md](../../docs/asset-formats.md)): a tile sheet as an indexed PNG at the depth the picture used it, with the palette the run held; a palette, a tilemap, a sprite table and an HDMA table as text; bytes with a preview beside them for a source a routine built its data from and for a Mode 7 block; and a WAV of every sample the run's key-ons named, beside the file holding its bytes. It writes no bank file and no sound file: `snes_render` writes those from the program files. The trace starts at the vectors and follows control flow across banks; the sound program is captured by booting the cartridge on the machine, matched back to the image bytes it was read from, and lifted from its listing as the banks are. A manifest already in the directory supplies entries a person added and the file split, which is how the trace is carried past a jump table. A bank file's instructions are written from the [intermediate representation](../ir/README.md) the listing lifts to, with what the tree knows attached as names: an `EQU` prologue for the hardware registers the file addresses and the labels other files define, registers as operands (`STA !INIDISP`), labels across files (`JSL >sub_018000`), and a comment above each routine with its size, its role, what it calls and what calls it.

```
snes_disasm game.sfc -o game
16 files, 1371 instructions, 5 entries, 1 stops
sound program: entry $0500, 3 blocks, 3 matched to the image
524288 of 524288 bytes placed -> game
```

While it works, standard error says what it is doing — each of the directory's run records as it is decompressed, the run and each boot with the seconds of the master clock spent against their bound, refreshed in place on a terminal and one line per ten seconds in a log, and the trace, the analysis, the writing and the compressing of the run's record each as a line; `--quiet` turns it off, and the results on standard output are the same either way. The library reports through `CartridgeRequest::progress`, a `ProgressSink` from `rom/progress.h`, and prints nothing itself; `ProgressPrinter` there is what the command line prints with.

It also runs the cartridge: `rom/rom_observe.h`'s `observeRun` boots the machine and steps it, recording the destination of every indirect jump or call the run took, and the trace starts from each — see the [Running the cartridge](../../docs/snes-disassembler.md#running-the-cartridge) section — lifting every instruction the CPU executes from the bytes it fetched, and every instruction the sound CPU executes from the bytes at its program counter, and holding each to the machine through the representation's lockstep, so that every place the CPU arrived without an instruction naming it is a `ran` line the trace starts from too, and the direct register and the data bank the run saw at every site are `seen` lines beside what the paths prove — see [Where the CPU arrived, and what it saw](../../docs/snes-disassembler.md#where-the-cpu-arrived-and-what-it-saw) — and recording every range of bytes the two transfer engines moved, with the instruction that started it, the channel, the register it reached, the memory address it began at, its length and how many times the run saw it, as `moved` lines the manifest keeps, with where each landed on the other side of the port, what the PPU used that memory as at the first frame drawn after and at what depth, as `landed` lines, and how each HDMA table was walked, as `walked` lines — see [What a run moved](../../docs/snes-disassembler.md#what-a-run-moved) — and lifting every such range that begins in the image out of its bank into a file of its own, the bank file including it with `INCBIN` and the manifest recording it as an `asset` line, read back so a name a person gives a file survives — see [The assets](../../docs/snes-disassembler.md#the-assets) — and, through the shadow beside the interpreter (`ir/ir_provenance.h`), where every range carried out of work RAM came from — by an engine, or by the CPU a store at a time: the image bytes each routine built it from as `origin` lines, each source lifted as a `staged` file with a `staged` line saying what was built from it, and every run of bytes the CPU carried from the image to a data register as a `streamed` line and a `stream` file holding the run its carrier read, each source with a preview of what the buffer built from it became, as `preview` lines — see [Where the bytes came from](../../docs/snes-disassembler.md#where-the-bytes-came-from) — and, from a copy of the DSP's register file the audio observer keeps, every sample a key-on named, matched whole to the image and written as a WAV the machine's own decoder produced, as `sample` lines — see [The sound program](../../docs/snes-disassembler.md#the-sound-program). `--no-run` skips the run: the tree is made from the records the directory holds, and a sheet no landing describes and a table no walk describes take their depth and palette or unit from the files already on disk; `--run-seconds N` bounds it; `--input <script>` plays it, replaying an [input script](../../docs/input-script.md) — which buttons are held on which port from which frame — into the controller ports, so the run reaches what a player would; `--input-dir <directory>` plays the script named for the image under that directory when there is one, and the directory's `default.snaginput` when there is not. `rom/input_script.h` reads the script (`parseInputScript`), says what a port holds at a frame (`InputScript::portAt`: nothing, a pad, or a multitap and its four sockets; `padAt` for the pad alone) and puts it into the machine (`presentPort`), names the file a directory keeps for an image (`scriptPathFor`: the image's name without its extension, exactly as it is, then `.snaginput`), and picks the one to play (`scriptFor`: the image's own, else `default.snaginput`).

A run's observation and its notes are kept as a file through `rom/rom_record.h`: `writeRecord` writes a `RunRecord` as the next numbered `.snagrun.zst` file under a tree's `runs/`, its text compressed through the vendored [zstd](../../third_party/zstd/README.md), `readRecords` reads every one there back, folding each into one as it is decompressed and keeping its file and its counts, telling a `ProgressSink` each file as it is decompressed and refusing one that is not a whole zstd file or was written for another image, `readRecord` reads one, `checkRecords` reads each only as far as its head, to refuse a record of another image in a fraction of a second, `foldRecords` joins records a caller holds into one, counting two records of one run once, and `joinObservation` joins two observations by the identity the run keeps each kind under ([docs/run-record.md](../../docs/run-record.md)). The disassembler keeps each run this way: `treeRequest` reads a tree's records into `CartridgeRequest::records` as one fold, `disassembleCartridge` makes the tree from an observation over the fold — its contents shared, its table of origin sets standing on the fold's — and its own run together, so a second run over a directory keeps everything the first found and adds what it finds itself, and `writeProject` writes the run's record (`CartridgeDisassembly::record`) beside the manifest. A host that makes several trees from one run clears `CartridgeRequest::recordRun` for all but the last. No file in a tree is removed.

The run is also an object a host binds to a machine of its own: `rom/rom_observe.h`'s `ObservedRun` takes a machine at power-on, sets its bus, audio and instruction observers, and records from the boundaries the machine reports while the host runs it with `step()` or `run()`, either thread on or off, its own pads and pictures and all; `reset()` takes the console's reset line through it, `observation()` reads what has closed so far, and `finish()` answers the whole `RunObservation`. `observeRun` is that run over a machine it builds and steps itself. A disassembly handed the observation through `CartridgeRequest::observed` boots nothing for a run and writes the tree from it, with no routine run again for its values: its outcomes are those the tree's records hold.

A host that must not wait for any of that binds `rom/rom_buffered_run.h`'s `BufferedRun` instead: its observers copy each report into a buffer and do nothing else, and the run works through the buffer on threads of its own — the instruction checks on a pool, the shadow and the recorder on one thread, the sound CPU's registers and samples on another — to the same observation, with `keyframe()` putting the whole machine into the buffer once a frame for the run to check its work RAM against. `rom/rom_buffer.h` is the buffer: the records the observers copy, and the stream that holds them in memory and then in files under a directory, so the thread that writes them never waits. Built to keep (`AtLimit::Keep`), a stream at the ceilings takes the records of the write in flight all the same, in blocks that stay in RAM, and the host learns from `atLimit()` and `memoryOver()` that it has reached them and stops writing. `setLimits` gives the buffer new ceilings while it runs. A planned routine's snapshot goes to a file under the buffer's directory as it is taken, up to a ceiling of its own (`BufferedRunOptions::snapshotBytes`, `setSnapshotLimit`), and is read back when the routine's values are run; past the ceiling it stays in RAM instead. The thread that plays the main CPU's blocks works at the class a thread starts with; the run's other threads work at a class under the host's thread's while the host runs its machine (`ThreadClass`), and at the class a thread starts with once the host says it has stopped (`hostStopped`).

The facts it attaches to addresses — the hardware each instruction reaches, the DMA transfers those add up to (one per start, with the channel's registers as they stood: the destination, the source and its step, the count, and the write that started it), the routines the instructions belong to, each with what it calls and what it drives, and what every path proves about the direct register, the data bank and the stack pointer at each label — come from `rom/rom_facts.h`: `proveProgram(disassembly, rom)` runs the [dataflow](../ir/README.md) over the disassembly's program — every region lifted once, `CartridgeDisassembly::program` — then `hardwareAccesses(disassembly, &proven)`, `dmaTransfers(accesses)`, `routines(disassembly)` and `stateFacts(disassembly, proven)`, written into the manifest as `access`, `dma`, `routine` and `state` lines. A transfer the code proves whole that the run never started is lifted from the code's word as a file of kind `proven`, and one the run did start is checked against the range the run moved — see [The assets](../../docs/snes-disassembler.md#the-assets). `derivedTargets(disassembly, proven)` is every destination of a jump through a table whose index the bytes bound; the disassembler traces from each and writes it as a `derived` line, so a bounded table is traced past without running the cartridge.

With a run, the routines that built what the run carried are run again for the entries of their tables the run never selected. `rom/rom_enumerate.h`'s `enumerationPlan(disassembly, proven, notes)` names every routine the shadow saw build a staged extent and every routine whose calls reach one, and, for each one a call enters, the registers every path bounds at its entry and the work-RAM addresses it loads and bounds inside; a second `observeRun`, given that plan and the first run's instruction and divergence counts, runs the cartridge again, keeps a copy of the machine at each routine's first invocation, and runs each value from it on a machine of its own. A host that plays the cartridge itself hands `CartridgeRequest::enumerate`, and `BufferedRun::plan` and `BufferedRun::enumerate` run the values from the play, each planned routine's machine rebuilt from the buffer's keyframe before its first entry. What each kept value built is lifted as files of kind `enumerated`, or into the run's own files, whose `asset` lines then say `also` which other classes the toolkit built from them, with an `enumerated` line per file, extent, class and outcome, and every routine or value not run or not kept is a `note` — see [What the toolkit ran](../../docs/snes-disassembler.md#what-the-toolkit-ran). `noteProvenFromWorkRam(disassembly)` notes every transfer the code proves from work RAM that the run never started. The summary on standard output counts the values, where there are any: `16 of 16 variants run, 13 confined, 5 enumerated files`, and standard error says `running the cartridge again` and `enumerating` as they go.

The library behind it is `rom/rom_disasm.h`: `treeRequest` for the request a tree's directory gives — its files, its manifest's entries, file split and earlier runs' findings, and the records under its `runs/` — `disassembleCartridge` for the whole run, `captureUpload` for the boot alone, `placeBytes` for the count, `renderProgramFile`, `renderSoundProgramFile` and `renderManifest` for the three files, and `writeProject` for everything it writes, the run's record, the lifted files (`AssetFile`, each in its form), the previews (`PreviewFile`) and the samples' WAVs (`SampleFile`) included. Full page: [docs/snes-disassembler.md](../../docs/snes-disassembler.md); the manifest's grammar: [docs/project-manifest.md](../../docs/project-manifest.md).

## `snes_render`

```
snes_render <directory>
```

Reads the directory's `program.snagir` and `project.snagifest` and writes one source file per region the program file names: the instructions from their nodes, the data runs and the labels from the file's records, and the register names, the routine comments and the `INCBIN` lines from the manifest's `access`, `seen`, `routine`, `asset`, `moved`, `dma`, `sound` and `block` lines. Where the manifest names a sound program it reads `apu.snagir` as well and writes the sound program's file from it — `apu/driver.asm`, the header from the `sound` and `block` lines, a region per run of uploaded addresses under its own `ORG`. It reads no image and runs nothing. Standard output names how many files were written; the exit status is 0 when every file was, 1 when the tree does not read.

```
snes_render game
33 files rendered from game
```

The library behind it is `rom/rom_render.h`: `readRenderInput` for the files, `renderRegion` for one bank file from that input and the program, `renderSoundFile` for the sound program's, and `renderTree` for the whole directory. It links the representation, the two chip backends, the listing types and the cartridge map, and nothing that can trace, run or lift a cartridge — so a source file it writes can only have come from a program file — and `rom/rom_manifest.cpp` beside it reads the manifest for it and for the disassembler.

## `snes_verify`

```
snes_verify <directory> <image> [-o <rebuilt>] [--unlisted]
```

Reads the directory's `project.snagifest`, assembles every file it names — the bank files with the 65816 dialect, the sound program with the SPC700 dialect, an included tile sheet or table read back to its bytes through the encoding reader of [`../formats/`](../formats/README.md) — places each range and each placed block where the manifest says, and compares the whole with the image. One line per file, one per run that differs with its first differing byte, then the totals and the verdict; the exit status is 0 only when the tree assembles to the image. `-o` writes the rebuilt image.

```
snes_verify game game.sfc
bank_00.asm: 1 range, 32768 bytes, identical
…
apu/driver.asm: 3 blocks, 11974 bytes, identical
524288 of 524288 bytes compared, 0 differ
the tree assembles to the image
```

A file under a directory the manifest's lifted files, previews and samples lie in that no line of the manifest names — what an earlier disassembly wrote and the latest did not write again — is counted after the verdict, and `--unlisted` prints each path after the count. The exit status does not change for one, and no tool removes one. The `drawing` example cartridge's tree, with a tile sheet an earlier tree left beside the others:

```
snes_verify drawing-tree drawing.smc --unlisted
bank_00.asm: 3 ranges, 32652 bytes, identical
apu/driver.asm: 2 blocks, 116 bytes, identical
32768 of 32768 bytes compared, 0 differ
the tree assembles to the image
1 file under the tree is named by no line of the manifest
tiles/00_8F00.png
```

The library behind it is `rom/rom_verify.h`: `verifyTree` for a directory, which fills `VerifyReport::unlisted`, `verifyProject` for a parsed manifest and a file reader, `renderReport` for the text. Full page: [docs/snes-disassembler.md §Verifying the tree](../../docs/snes-disassembler.md#verifying-the-tree).

## `rom_render`

```
rom_render <in.smc> (--seconds N | --samples N) -o <out.wav> [--quiet]
```

Boots the cartridge, runs it for the requested length, and writes the S-DSP's 32 kHz stereo output as a canonical PCM WAV. Rendering starts at power-on and runs forward verbatim — no warm-up, no skip, no fade — so the opening seconds are whatever the game does before it starts its sound driver, silence included. A copier's header ahead of the image is dropped and reported, as every tool here does ([docs/snes-cartridge.md §A copier's header](../../docs/snes-cartridge.md#a-copiers-header)).

```
rom_render game.sfc --seconds 90 -o game.wav
```

The audio carries the command stream the game's own code sends its driver, which a standalone `.spc` image does not have. The tool links `snaggletooth_spc` for the WAV writer.

## `cartridge_entries.h`

A cartridge's header names the handlers the CPU jumps to on reset and on every interrupt — the addresses execution reaches before the program has run an instruction — and those are the entry points a trace of the cartridge begins from.

```cpp
#include "rom/cartridge_entries.h"
#include "snaggletooth/snes/cartridge.h"

const std::optional<snaggletooth::CartridgeHeader> header =
    snaggletooth::parseCartridgeHeader(image);
for (const snaggletooth::disasm::VectorEntry& entry :
     snaggletooth::disasm::vectorEntries(*header)) {
  entry.address;  // in bank $00
  entry.name;     // "reset", "nmi", "irq", "cop", "brk", "abort"; "_native" on the native set
}
```

`vectorEntries` returns the vectors that land in ROM on the header's board, in vector-table order with reset first; a vector pointing at RAM or a register is left out. `codeOwner(board, address)` says which disassembler owns the bytes at a bus address on a `CartridgeBoard` — the main CPU's for cartridge ROM, a LoROM save window with no save behind it included, and none for RAM, registers, a save, a coprocessor's half and open bus. Both read the cartridge through the library's own cartridge functions, so a tool and the machine never disagree about a byte.

The library target is `snaggletooth_rom`; `tools/` is on its public include path, and it links both chip backends, the representation the bank files are rendered from, and the lockstep the run holds its nodes to the machine with.

## See also

- [docs/snes-disassembler.md](../../docs/snes-disassembler.md) — the whole cartridge as a source tree and its verification, and [docs/project-manifest.md](../../docs/project-manifest.md), the manifest one writes and both read.
- [docs/run-record.md](../../docs/run-record.md) — a run's record, the file a tree keeps of what one run saw.
- [docs/input-script.md](../../docs/input-script.md) — the recorded run `snes_disasm --input` replays.
- [docs/spc-rendering.md](../../docs/spc-rendering.md) — `rom_render` beside `spc_render`, and what each source carries.
- [docs/disassembly-framework.md §Cartridges](../../docs/disassembly-framework.md#cartridges) — the entry points in the framework's terms.
- [docs/snes-cartridge.md](../../docs/snes-cartridge.md) — the header, the three maps, and where every bus address lands in the image.
- [`../ir/`](../ir/README.md) — the representation the bank files are written from, and the renderer that writes them.
