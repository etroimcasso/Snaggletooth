# The C API

The C API is the console from C and from any language that calls C: Python through ctypes or cffi, Rust, Go, Zig, C#, Swift, Lua and the rest. It is one header, [`include/snaggletooth/snaggletooth.h`](../include/snaggletooth/snaggletooth.h), and one shared library, `snaggletooth_c`, that exports the header's functions and nothing else.

It is a thin layer over the C++ library. Each function checks its arguments, converts each value to the C++ one and makes one call into the same machine [snes-machine.md](snes-machine.md) describes, its memory, its observers and its watchers among it, so a machine driven through C is the machine driven through C++: the same cartridge under the same budgets, pads and callbacks gives the same state bytes at every return, the same audio, the same pictures, the same save reports and the same reports to every observer and watcher. One handle is one machine. Every value crosses as a fixed-width integer or a `size_t`, and a function that can refuse a call answers a status.

## Contents

- [Linking](#linking)
- [The header and its versions](#the-header-and-its-versions)
- [Statuses](#statuses)
- [Building a machine](#building-a-machine)
  - [The size rule](#the-size-rule)
  - [The map and the save](#the-map-and-the-save)
- [Running](#running)
  - [Holding a run to the console's rate](#holding-a-run-to-the-consoles-rate)
  - [The beam](#the-beam)
- [The controllers](#the-controllers)
  - [The multitap](#the-multitap)
- [The picture](#the-picture)
- [The audio](#the-audio)
- [The save](#the-save)
- [The state as bytes](#the-state-as-bytes)
- [Reaching into the machine](#reaching-into-the-machine)
  - [Memory by bus address](#memory-by-bus-address)
  - [A register's value](#a-registers-value)
  - [The byte an address reaches](#the-byte-an-address-reaches)
  - [The memories the bus cannot name](#the-memories-the-bus-cannot-name)
  - [The audio unit's port, RAM and DSP register](#the-audio-units-port-ram-and-dsp-register)
  - [The CPU's register file](#the-cpus-register-file)
- [The bus callbacks](#the-bus-callbacks)
- [The instruction callback](#the-instruction-callback)
- [The audio unit's callbacks](#the-audio-units-callbacks)
- [How the picture lines were drawn](#how-the-picture-lines-were-drawn)
- [Answering an access](#answering-an-access)
  - [A watch is on the byte](#a-watch-is-on-the-byte)
- [Standing in for a routine](#standing-in-for-a-routine)
- [Calling into the guest](#calling-into-the-guest)
- [The cartridge header, the board and the copier header](#the-cartridge-header-the-board-and-the-copier-header)
  - [The header](#the-header)
  - [The map, the save and the board](#the-map-the-save-and-the-board)
  - [Where an address lands](#where-an-address-lands)
  - [The copier header](#the-copier-header)
- [A complete program](#a-complete-program)
- [Gotchas](#gotchas)
- [What the C surface does not cover](#what-the-c-surface-does-not-cover)
- [See also](#see-also)

## Linking

A build of the repository as the top-level project builds the C API; a parent build turns it on with `SNAGGLETOOTH_C_API` and links `snaggletooth::snaggletooth_c` ([build-and-consume.md §Consuming from C](build-and-consume.md#consuming-from-c)). The build produces `libsnaggletooth_c.so` on Linux, `libsnaggletooth_c.dylib` on macOS, and `snaggletooth_c.dll` with its import library `snaggletooth_c.lib` on Windows.

The library is compiled from the core's own sources, with the code the C functions never reach left out and no local symbols. The C++ it is written in stays inside it: a program that links it needs a C compiler and the header. Built with GCC, the C++ runtime is linked into the file, so it is the whole library; built with Clang on Linux or macOS, the library runs on the system's C++ runtime; built with Visual C++, the DLL runs on the runtime the build used.

The C API carries no GPU shader. A machine built through it draws its picture on the CPU, the way a C++ machine with no `SnesConfig::gpuPpu` does ([gpu-ppu.md](gpu-ppu.md)).

## The header and its versions

The header compiles as C11 and as C++, where it wraps its declarations in `extern "C"`. Its names begin with `snag_`, its constants and enum values with `SNAG_`.

Two versions identify what a program runs against:

| | Is | Answered by |
|---|---|---|
| `SNAG_API_VERSION` | The version of the header's declarations: 1 for the first, one more each time a function or a struct field is added. A macro, so a program reads the one it was compiled against. | `snag_api_version()`, the value the library was built with |
| The library's version | The `"major.minor.patch"` string the C++ library carries ([build-and-consume.md §Versioning](build-and-consume.md#versioning)), an identity to log or display | `snag_version()`, a string in static storage valid for the life of the process |

A program that wants to know it is running on a library at least as new as its header compares the two API versions at start-up:

```c
if (snag_api_version() < SNAG_API_VERSION) {
  fprintf(stderr, "libsnaggletooth_c is older than the header this program was built with\n");
  return 1;
}
```

## Statuses

A function that can refuse a call answers a `snag_status`, and a refused call changes nothing. `snag_status_text(status)` answers a sentence for each, in static storage, and `"unknown status"` for a value past the last.

| Status | Answered when |
|---|---|
| `SNAG_OK` | the call did what it says |
| `SNAG_NULL_ARGUMENT` | a handle or a required pointer is `NULL` |
| `SNAG_SHORT_STRUCT` | an options struct's `size` is less than the first version's ([The size rule](#the-size-rule)) |
| `SNAG_BAD_ARGUMENT` | a value outside its range: an enum value past its last, a port past the second, a flag or a button byte other than 0 or 1, a `NULL` image with a length, an address past a memory's end, a map that names no map where one is read, an access watcher's two callbacks not set together |
| `SNAG_OUT_OF_MEMORY` | the machine, the state a restore reads into, the text a cartridge function builds, or the table a watch arms could not be allocated |
| `SNAG_REFUSED_BYTES` | state bytes `snag_snes_state_bytes` could not have written ([The state as bytes](#the-state-as-bytes)), or a register file `snag_snes_cpu_state` could not have written ([The CPU's register file](#the-cpus-register-file)) |
| `SNAG_SAVE_SIZE_DIFFERS` | a state whose save is another size than the machine's |
| `SNAG_NOT_FOUND` | nothing is at the place the arguments name: an address that is not memory, or not a register, an image with no header, a file that begins with its image, an address no image or save byte answers, an offset no address reads |

The functions that answer a count or a value instead of a status — `snag_snes_run`, `snag_snes_step`, `snag_snes_take_audio`, `snag_snes_state_size`, `snag_snes_state_bytes`, `snag_snes_cpu_state`, `snag_joypad_bits`, `snag_frame_owed_at`, `snag_frame_whole_nanos`, `snag_copier_header_bytes`, `snag_declared_save_ram_bytes` — answer 0 for a `NULL` handle or buffer, and for a region past the last. `snag_snes_poke`, `snag_snes_addressable`, `snag_snes_call_in_context` and `snag_snes_call_on_stack` answer 1 or 0, and 0 for `NULL`; `snag_snes_vram`, `snag_snes_cgram` and `snag_snes_oam` answer `NULL` for `NULL`. Nothing here throws, and a status is the whole of what a failure says: there is no error string kept on a handle.

## Building a machine

A machine is built from one `snag_snes_options` value: the cartridge image, the clock rate, the map, the save's size, the audio unit's boot, and the two threads. The caller sets `size`, fills the rest with their defaults, sets what it wants and creates:

```c
#include "snaggletooth/snaggletooth.h"

snag_snes_options options;
options.size = sizeof options;
snag_snes_options_default(&options);
options.rom = image;             /* the cartridge image, copied in */
options.rom_size = image_size;
options.region = SNAG_REGION_NTSC;

snag_snes* snes = NULL;
snag_status status = snag_snes_create(&options, &snes);
if (status != SNAG_OK) {
  fprintf(stderr, "%s\n", snag_status_text(status));
  return 1;
}
/* ... */
snag_snes_destroy(snes);
```

The image and the boot ROM are copied in, so neither need outlive `snag_snes_create`. The machine starts at power-on: work RAM cleared, the audio unit in its post-boot ready state, the CPU in emulation mode at the cartridge's reset vector. `snag_snes_destroy` stops the machine's threads, where it runs any, and frees it; `NULL` is ignored.

| Field | Default | Is |
|---|---|---|
| `size` | — | `sizeof(snag_snes_options)` as the caller's header declares it; always the first field |
| `rom`, `rom_size` | `NULL`, 0 | The cartridge image under any map. `NULL` with 0 is an empty image; `NULL` with a length is `SNAG_BAD_ARGUMENT`. |
| `region` | `SNAG_REGION_NTSC` | The clock rate: the master clock and so the length of a frame |
| `map` | `SNAG_MAP_FROM_HEADER` | The cartridge's map ([The map and the save](#the-map-and-the-save)) |
| `ipl_stub` | 1 | 1 seeds the audio unit with its upload stub and runs its boot sequence; 0 skips the boot sequence |
| `save_ram_set`, `save_ram_bytes` | 0, 0 | With `save_ram_set` 1, `save_ram_bytes` is the save's size; with 0, the cartridge header's |
| `boot_rom` | `NULL` | 64 bytes of an audio boot ROM to run in place of the stub, or `NULL` for the stub; not read when `ipl_stub` is 0 |
| `apu_thread` | 0 | 1 runs the audio unit's cycles on a thread the machine owns, during each call ([snes-machine.md §The audio thread](snes-machine.md#the-audio-thread)) |
| `ppu_thread` | 0 | 1 draws the picture on a thread the machine owns, during each call; the first thread to turn on for a host whose cores are each too slow |
| `ppu_verify` | 0 | 1 draws every picture line and checks it against the frame before: for proving the machine, never for running it |
| `thread_start`, `thread_start_context` | `NULL`, `NULL` | Called with the context on each of the machine's own threads as it starts, before the thread runs anything, for a host that schedules them as it schedules its calling thread ([snes-machine.md §Scheduling the machine's threads](snes-machine.md#scheduling-the-machines-threads)). Once for each start: at the first call, and at the first call after a move; never with neither thread on. It must not call into the machine. `NULL` runs the threads as they are created. |

A flag field is 0 or 1, and any other value is `SNAG_BAD_ARGUMENT`. The bytes, the pictures and the audio are the same with each thread on or off.

### The size rule

`size` lets the struct grow without breaking a program built against an older header. Fields are only ever added at the end. `snag_snes_options_default` fills every field that fits in `size` with its default and leaves `size` as it is; `snag_snes_create` reads the fields that fit, and gives a field past `size` its default. A `size` greater than the library's is read as the library's. A `size` less than the first version's — the struct up to and including `ppu_verify` — is `SNAG_SHORT_STRUCT` from both, and nothing is written.

So a program always writes `options.size = sizeof options` before anything else, and always calls `snag_snes_options_default` before setting fields: a field a newer header adds then starts at its default rather than at whatever the stack held.

### The map and the save

`SNAG_MAP_FROM_HEADER` reads the map from the image's own header, which boots any cartridge without the caller knowing its layout; an image with no header is read as LoROM. `SNAG_MAP_LOROM`, `SNAG_MAP_HIROM` and `SNAG_MAP_EXHIROM` name the map, to run an image whose header is wrong, absent, or not a header at all. [snes-cartridge.md](snes-cartridge.md) describes the three maps and where every address lands.

The save's size is the header's unless `save_ram_set` is 1. With it, `save_ram_bytes` is the size: 0 runs the cartridge without its save, and a size past 128 KB is held to 128 KB. The save's size is fixed for the machine's life, like the cartridge.

## Running

```c
uint64_t ran = snag_snes_run(snes, 357366);  /* one NTSC frame of master cycles; answers 357366 */
uint32_t cost = snag_snes_step(snes);        /* one instruction; answers its master cycles */
```

`snag_snes_run` runs exactly the master cycles it is given and answers that count. A cycle is priced by its memory region, so the machine may pass the budget part-way through a cycle; the overshoot is carried into the next call, so a run of a then a run of b lands where a run of a + b does. A run of 0 runs nothing.

`snag_snes_step` runs to the end of one CPU instruction and answers the master cycles it took. After a `snag_snes_run` that stopped inside an instruction, it finishes that instruction. A halted CPU runs one idle cycle and answers its cost, so the audio unit keeps going while the CPU sits.

`snag_snes_reset` is the console's reset line, pulled and let go: the CPU starts again at the reset vector and the beam at the top left, while work RAM, the save and the pads in the ports keep what they hold. The callbacks stay set. `snag_snes_region` answers the clock rate the machine was built at.

### Holding a run to the console's rate

The machine keeps no clock: a host decides how fast a run goes. To show a run at the console's own rate, a host runs a frame's master cycles and waits until the frame is due.

| Function | Answers |
|---|---|
| `snag_console_clock_of(region, &clock)` | The master cycles of one frame and the master clock as the exact ratio `hertz_numerator / hertz_denominator`: 357366 cycles at 236,250,000 / 11 Hz for NTSC, 425568 at 21,281,370 Hz for PAL |
| `snag_frame_owed_at(region, n)` | The nanosecond, counted from a run's start, at which frame `n` is owed, exact out past 150 billion frames |
| `snag_frame_whole_nanos(region)` | One frame's interval in whole nanoseconds, the fraction left over not counted |

`snag_frame_owed_at` reads no clock and does not wait, so the waiting stays in the host's own loop. A host that keeps its own clock — one stepping the machine a tick at a time — spends cycle budgets instead.

```c
snag_console_clock clock;
snag_console_clock_of(SNAG_REGION_NTSC, &clock);
const uint64_t start = now_nanos();               /* the host's own clock */
for (uint64_t frame = 1; frame <= 60; ++frame) {
  snag_snes_run(snes, clock.master_cycles_per_frame);
  sleep_until(start + snag_frame_owed_at(SNAG_REGION_NTSC, frame));
}
```

The frame is the one a picture that is not interlaced draws. An interlaced picture carries a line more on one field of every pair, so a run that interlaces drifts a line every two frames against this pacing; a host that must hold an interlaced run to the picture paces on the frame callback instead.

### The beam

`snag_snes_beam(snes, &hpos, &vpos, &field)` answers where the beam is: `hpos` the master cycles into the current line, `vpos` the line (0 to 261 on NTSC, 0 to 311 on PAL, one more under interlace), and `field` the frame parity, 0 for the first frame of an interlaced pair and 1 for the second. Any of the three pointers may be `NULL`. A host that does something once a frame at the top of the picture — setting the pads, as a recorded input does — does it when `vpos` comes back to 0.

## The controllers

A standard controller is a `snag_joypad`: twelve bytes, one a button in the order the pad shifts them out — B, Y, Select, Start, Up, Down, Left, Right, A, X, L, R — each 1 pressed and 0 not.

```c
snag_joypad pad = {0};
pad.start = 1;
snag_snes_set_joypad(snes, SNAG_PORT_ONE, &pad);   /* a controller with Start held */
snag_snes_set_joypad(snes, SNAG_PORT_TWO, NULL);   /* no controller in port two */
```

A `NULL` pad is an empty port, which is how the machine starts, and a program can tell it apart from a pad with nothing pressed. Either form replaces a multitap standing in the port. The program sees the pad as it sees a real one, through the auto-read once a frame and through the serial ports whenever it clocks them, so a pad set before a frame's vertical blank is what that frame's auto-read returns. What the ports hold is part of the machine's state: the state's bytes carry it and a restore puts it back. A port past the second, or a button byte other than 0 or 1, is `SNAG_BAD_ARGUMENT` and changes nothing. `snag_snes_joypad(snes, port, &pad, &present)` reads a port back: `present` 1 and the pad's bytes, or 0 and twelve zeros for a port that is empty or holds a multitap.

### The multitap

A `snag_multitap` is Nintendo's Multiplayer 5: four sockets A to D, `present[i]` 1 with a pad in socket i and 0 without, and `pads[i]` that pad. In port 2 beside a pad in port 1, the sockets are the ones the device's face labels players 2 to 5.

```c
snag_multitap tap;
memset(&tap, 0, sizeof tap);
tap.present[0] = 1;                                 /* socket A: player 2, nothing pressed */
tap.present[1] = 1;
tap.pads[1].a = 1;                                  /* socket B: player 3, A held */
snag_snes_set_multitap(snes, SNAG_PORT_TWO, &tap);  /* sockets C and D empty */

snag_port_kind kind;
snag_snes_port_kind(snes, SNAG_PORT_TWO, &kind);    /* SNAG_PORT_MULTITAP */
snag_multitap back;
snag_snes_multitap(snes, SNAG_PORT_TWO, &back);     /* the four sockets as set */
```

`snag_snes_set_multitap` puts a multitap in the port, replacing a pad. Every byte of the struct is 0 or 1, the buttons of a socket whose `present` is 0 included, which are otherwise disregarded; any other byte, or a port past the second, is `SNAG_BAD_ARGUMENT` and changes nothing, and a `NULL` `tap` is `SNAG_NULL_ARGUMENT`. `snag_snes_port_kind` writes `SNAG_PORT_EMPTY`, `SNAG_PORT_PAD` or `SNAG_PORT_MULTITAP`. `snag_snes_multitap` writes the sockets, or four empty ones, `present` 0 and twelve zeros each, where the port holds no multitap. `snag_snes_set_joypad` replaces a multitap with a pad or, given `NULL`, with nothing.

The program reaches the sockets as it does on the console. While the port's I/O bit is 1 — `$4201` bit 7 for port 2, bit 6 for port 1, as reset leaves them — socket A is on the port's first data line and B on its second; while it is 0, C and D. The serial ports give both lines in bits 0 and 1 of `$4016` or `$4017`, and the auto-read fills port 2's first line into `$421A/$421B` and its second into `$421E/$421F`, port 1's into `$4218/$4219` and `$421C/$421D`. With the strobe held high the second line reads 1, which is how a program finds the multitap. [snes-machine.md §The multitap](snes-machine.md#the-multitap) gives the whole protocol.

The button vocabulary is the core's, so every tool and host spells the buttons alike:

| Function | Answers |
|---|---|
| `snag_button_name(SNAG_BUTTON_SELECT)` | `"select"`: the name in lowercase, in static storage; `NULL` for a value past the last |
| `snag_button_from_name("Select", &button)` | 1 with `SNAG_BUTTON_SELECT` written, the name read in any case; 0 for a word that names no button |
| `snag_joypad_bits(&pad)` | The sixteen bits the pad shifts out, as the auto-read registers hold them: bit 15 is B down to bit 4 for R, bits 3 to 0 the standard pad's identity code, all zero |

## The picture

A frame callback is handed every frame the picture processor finishes:

```c
static void on_frame(void* user, const snag_video_frame* frame) {
  /* frame->pixels: frame->width * frame->height pixels, four bytes each */
  memcpy(user, frame->pixels, (size_t)frame->width * frame->height * 4u);
}

snag_snes_set_frame_callback(snes, on_frame, picture);
```

The pixels are row-major from the top line, four bytes a pixel: red, green, blue, then 255. A frame is 256 wide, or 512 when any line of it was drawn in half-pixels; 224 tall, or 239 when the program asks for the taller picture. `field` is the frame's parity, for a host that weaves the two fields of an interlaced picture. [ppu.md §The picture](ppu.md#the-picture) describes the half-pixel frame and the interlaced field.

The callback is called from inside `snag_snes_run` or `snag_snes_step`, on the calling thread whichever thread drew the frame, at the end of the cycle in which the frame's vertical blank begins. It comes before the frame's NMI handler runs and before its auto-read begins, so a pad set inside it is what that frame's auto-read latches. `frame` and its pixels are the machine's own and valid for the call: a host that keeps the picture copies it.

The machine draws pixels only while a frame callback is set. With none, it keeps its registers, its memories and its state exactly as a watched machine does and draws nothing, so a host that wants only the sound pays nothing for the picture. A `NULL` callback clears it.

## The audio

```c
int16_t audio[2 * 1024];
size_t frames = snag_snes_take_audio(snes, audio, 1024);   /* left, right, left, right, ... */
```

`snag_snes_take_audio` drains the 32 kHz stereo frames the audio unit has produced since the last drain into the caller's buffer, at most `max_frames` of them, each two `int16_t`, left then right, and answers how many it wrote. Frames past `max_frames` stay queued for the next drain, and nothing is allocated, so a host producing sound on a callback that must not allocate drains here. One NTSC frame produces about 532 stereo frames; the machine paces the audio unit, so the queue grows as the machine runs, and a host drains often enough to bound it.

## The save

A save callback is told when a frame changed the cartridge's battery-backed save window:

```c
static void on_save(void* user, const uint8_t* save, size_t size) {
  memcpy(user, save, size);   /* the whole window, the size the cartridge declares */
}

snag_snes_set_save_callback(snes, on_save, kept_save);
```

It is called once a frame however many stores landed in the window, and not at all in a frame where none did, at the end of the cycle in which the frame's vertical blank begins, on the calling thread. `save` is the whole window as it now stands, the machine's own storage, valid for the call. Where the save is kept, what it is called and whether it is written at all are the host's: the machine keeps no file. A restore replaces the window, so the callback is called with the restored window at the end of the next frame; it is not called inside the restore. A `NULL` callback clears it.

## The state as bytes

The whole machine travels as bytes — the CPU, work RAM, the save, the audio unit, the picture processor and its three memories, the pads in the ports — the same on every platform. The image is configuration, not state, and is not in them.

```c
size_t size = snag_snes_state_size(snes);         /* 268956 plus the save's size */
uint8_t* bytes = malloc(size);
snag_snes_state_bytes(snes, bytes, size);         /* answers size */
/* ... run on ... */
snag_status status = snag_snes_restore_bytes(snes, bytes, size);
```

`snag_snes_state_bytes` writes the bytes and answers how many it wrote, or writes nothing and answers 0 when the buffer is shorter than `snag_snes_state_size`. `snag_snes_restore_bytes` puts the machine in the state the bytes hold and resumes exactly there, the cartridge and the clock rate kept; the same machine run on from there gives the same bytes again. It refuses two kinds of bytes, leaving the machine as it was:

- `SNAG_REFUSED_BYTES`: bytes `snag_snes_state_bytes` could not have written — another layout version, a length that disagrees with the save's, a flag byte other than 0 or 1, an enum byte past its last, an empty socket with a button pressed, a port whose kind disagrees with its sockets.
- `SNAG_SAVE_SIZE_DIFFERS`: a state whose save is another size than this machine's. The save's size is the cartridge's, fixed for the machine's life, so such a state is not a state of this machine.

The layout of the bytes is [snes-machine.md §The state as bytes](snes-machine.md#the-state-as-bytes): they begin with the layout version and the save's length, and work RAM follows at byte 6, so a host that reads a work-RAM byte between calls reads it there.

## Reaching into the machine

A host reads and writes the machine's memory by bus address without spending a cycle and without a register's side effect, reads a register's value with nothing moved, reaches the memories the bus cannot name, and reads and writes the CPU's register file. Each function is called between calls, or from inside a callback on the calling thread. The C++ face these forward to is [snes-machine.md §Reaching into the machine](snes-machine.md#reaching-into-the-machine).

### Memory by bus address

```c
uint8_t byte;
if (snag_snes_peek(snes, 0x7E0010u, &byte) == SNAG_OK) {
  printf("$7E:0010 holds %02X\n", byte);
}
snag_snes_poke(snes, 0x7E0010u, 0x42u);                 /* answers 1: work RAM takes it */
int whole = snag_snes_addressable(snes, 0x7E0000u, 16u); /* 1: every one of the 16 bytes is memory */
```

`snag_snes_peek` writes the byte a 24-bit bus address holds: work RAM, the cartridge's image, or its save. A register, and an address the cartridge leaves open, are `SNAG_NOT_FOUND` with `out` untouched; [A register's value](#a-registers-value) reads the registers. On a machine built with an empty image, the image's addresses read 0.

`snag_snes_poke` writes the same byte and answers 1, or 0 with nothing written for a register, open bus, and an image address of a machine built with an empty image. A poke to the image changes the machine's own copy, never a file, and the state's bytes do not carry it, since they do not carry the image. A poke to the save is the host's own write, and the save callback is not told of it.

`snag_snes_addressable(snes, address, bytes)` answers 1 when each of the `bytes` bytes from `address` is a byte `snag_snes_peek` answers, so the two never disagree about an address; 0 bytes answer 1.

### A register's value

```c
uint8_t status_byte;
snag_snes_peek_register(snes, 0x004210u, &status_byte);  /* $4210 read, its flag left set */
```

`snag_snes_peek_register` writes the byte a read of the register would return, computed as the read computes it, with nothing moved: no flag cleared, no port clocked, no address stepped, no latch or flip-flop touched, no counter latched, and the data bus left holding what it held. A read ticks the beam before it answers and this does not, so a bit the beam decides — `$4212`'s blank flags, the field bit of `$213F` — is answered at the position the machine stands at. An address that is not a register, memory and open bus alike, is `SNAG_NOT_FOUND`.

### The byte an address reaches

`snag_snes_physical(snes, address, &place)` writes the memory a bus address reaches, a `snag_space`, and where in it, `index`:

| `space` | `index` is |
|---|---|
| `SNAG_SPACE_WORK_RAM` | the byte's offset in the 128 KB of work RAM |
| `SNAG_SPACE_REGISTER` | the register's 16-bit offset |
| `SNAG_SPACE_SAVE_RAM` | the offset into the save |
| `SNAG_SPACE_CARTRIDGE_ROM` | the offset into the image |
| `SNAG_SPACE_OPEN_BUS` | the address itself: an address that reaches no byte |

Two addresses that reach the same byte classify the same: the low 8 KB of work RAM at `$7E:0000-$1FFF` and at `$0000-$1FFF` of every system bank, a register at its offset in every system bank, the save reduced to its size across its window, the image at the offset the map and its mirroring reach. Every address classifies, and no cycle is spent.

```c
snag_physical a, b;
snag_snes_physical(snes, 0x000010u, &a);
snag_snes_physical(snes, 0x7E0010u, &b);
/* a and b are both SNAG_SPACE_WORK_RAM, index 0x10 */
```

### The memories the bus cannot name

The picture processor's three memories are read in place:

```c
const uint8_t* vram = snag_snes_vram(snes);    /* SNAG_VRAM_BYTES, 65536: 32K words of tiles and tilemaps */
const uint8_t* cgram = snag_snes_cgram(snes);  /* SNAG_CGRAM_BYTES, 512: 256 palette words */
const uint8_t* oam = snag_snes_oam(snes);      /* SNAG_OAM_BYTES, 544: 128 sprite entries, then their high bits */
uint16_t color0 = (uint16_t)(cgram[0] | (cgram[1] << 8));
```

Each pointer is the machine's own storage, the same pointer for the handle's life. The bytes move as the machine runs, and a restore replaces them in place, so a host reads them between calls or from inside a callback on the calling thread and copies what it keeps.

Four functions each write one byte the way the chip reads it, with no port address stepped and no latch moved: `snag_snes_write_vram`, `snag_snes_write_cgram`, `snag_snes_write_oam`, and `snag_snes_write_apu_ram` for the audio unit's 64 KB of RAM. The picture reads the three video memories at every dot, so a write shows at the next one. Every 16-bit address is in VRAM and in the audio RAM; a CGRAM address past 511 or an OAM address past 543 is `SNAG_BAD_ARGUMENT` with nothing written. Each waits for the thread that draws the picture or runs the audio unit, on a machine that runs one.

### The audio unit's port, RAM and DSP register

| Function | Does |
|---|---|
| `snag_snes_write_apu_port(snes, index, value)` | Sets comm port `index` from the console's side, exactly as the CPU's store to `$2140 + index` does: the byte the sound CPU reads at `$F4 + index`. The byte the sound CPU wrote, which `snag_snes_peek_register` reads at `$2140 + index`, stays as it stands. `index` is taken modulo 4, as the bus mirrors the four ports across `$2140-$217F`. |
| `snag_snes_write_apu_dsp_register(snes, index, value)` | Writes DSP register `index` (`0x00-0x7F`) as the sound CPU's write through DSPDATA does: a write to ENDX (`0x7C`) acknowledges every end flag, a write to KON (`0x4C`) arms the key-on the DSP's next poll takes, and a write to a register the DSP itself writes wins over the DSP's own write in the two cycles after it. It spends no cycle. An index past `0x7F` is `SNAG_BAD_ARGUMENT`. |
| `snag_snes_peek_apu(snes, address, &byte)` | The audio unit's byte without a fetch: its RAM, or the boot ROM where one is mapped, and at `0x00F0-0x00FF` the RAM beneath the registers |
| `snag_snes_peek_apu_register(snes, address, &byte)` | The byte the sound CPU's read of a register at `0x00F0-0x00FF` would return, with nothing moved; `SNAG_NOT_FOUND` for any other address |

Each waits for the audio unit's thread to reach the console's time, on a machine built with `apu_thread` 1. [snes-machine.md §A communication port from the console's side](snes-machine.md#a-communication-port-from-the-consoles-side) and [§A DSP register from the host's side](snes-machine.md#a-dsp-register-from-the-hosts-side) describe the two writes in full.

### The CPU's register file

The 65816's registers cross as the 31 bytes the machine's state carries them in, `SNAG_CPU_STATE_BYTES`, each word little-endian:

| Byte | Field | Is |
|---|---|---|
| 0 | `pc` | the program counter, within the program bank (a word) |
| 2 | `s` | the stack pointer (a word) |
| 4 | `a` | the accumulator, A the low byte and B the high (a word) |
| 6 | `x` | X (a word) |
| 8 | `y` | Y (a word) |
| 10 | `d` | the direct-page register (a word) |
| 12 | `p` | the processor status |
| 13 | `dbr` | the data bank |
| 14 | `pbr` | the program bank |
| 15 | `e` | emulation mode, 0 or 1 |
| 16 | `ir` | the instruction being executed |
| 17 | `tcu` | the cycle within it, 0 when the next cycle fetches |
| 18 | `ea` | the effective address being formed (four bytes) |
| 22 | `ptr` | the indirect pointer being read (a word) |
| 24 | `tmp` | a low data byte held while the high one is read (a word) |
| 26 | `page_cross` | an index addition carried past a page, 0 or 1 |
| 27 | `nmi_pending` | an NMI edge latched, 0 or 1 |
| 28 | `irq_line` | the IRQ line's level, 0 or 1 |
| 29 | `servicing` | the hardware interrupt sequence in progress: 0 none, 1 IRQ, 2 NMI |
| 30 | `run` | 0 running, 1 waiting at `WAI`, 2 stopped at `STP` |

Bytes 16 to 29 are how far into an instruction or an interrupt sequence the CPU is, so a file taken part-way through one resumes exactly there. [65816-cpu.md §State](65816-cpu.md#state) describes each field.

```c
uint8_t file[SNAG_CPU_STATE_BYTES];
snag_snes_cpu_state(snes, file, sizeof file);    /* answers SNAG_CPU_STATE_BYTES */
file[0] = 0x00u;                                 /* the program counter to $8100 */
file[1] = 0x81u;
snag_status status = snag_snes_set_cpu_state(snes, file, sizeof file);
```

`snag_snes_cpu_state` writes nothing and answers 0 when the buffer is shorter. `snag_snes_set_cpu_state` loads the file, live for the next cycle; the interrupt lines are taken again from the machine's own registers and nothing else moves. Bytes `snag_snes_cpu_state` could not have written — another length, a flag byte other than 0 or 1, an enum byte past its last — are `SNAG_REFUSED_BYTES` and change nothing. Set it between calls, or from inside an instruction-watcher callback, where the file it loads is the one the watched instruction runs under ([Standing in for a routine](#standing-in-for-a-routine)).

## The bus callbacks

Two callbacks tell a host every access the machine's bus carries and every CPU cycle that drives an address without one. Between them they are the machine's whole observable behavior: which addresses were read and written in what order, and how many cycles the CPU spent between two instruction boundaries. A halted cycle drives nothing and is not told, and neither are a transfer engine's overhead cycles; the transfer's bytes are. The C++ observer these forward to is [snes-machine.md §The bus observer](snes-machine.md#the-bus-observer).

```c
static void on_access(void* user, const snag_bus_access* access) {
  unsigned long* stores = user;
  if (access->write && access->address == 0x7E0010u) *stores += 1u;
}

unsigned long stores = 0;
snag_snes_set_bus_callbacks(snes, on_access, NULL, &stores);
snag_snes_run(snes, 357366u);                       /* a frame: every store to $7E:0010 counted */
snag_snes_set_bus_callbacks(snes, NULL, NULL, NULL);
```

The access callback is handed each access after its value settled, as a `snag_bus_access` valid for the call:

| Field | Is |
|---|---|
| `address` | the 24-bit bus address |
| `value` | a read's byte as the bus answered it, a write's as the source drove it |
| `write` | 1 for a write, 0 for a read |
| `kind` | what the cycle was for, a `snag_cycle_kind`: `SNAG_CYCLE_OPCODE_FETCH`, `_OPERAND_FETCH`, `_DATA_READ`, `_DATA_WRITE`, `_RMW_READ`, `_RMW_WRITE`, `_RMW_MODIFY_WRITE` or `_VECTOR_READ`. A transfer engine's accesses and the work-RAM port's are plain data reads and writes. |
| `source` | who made it, a `snag_access_source`: `SNAG_SOURCE_CPU`; `SNAG_SOURCE_DMA` or `SNAG_SOURCE_HDMA`, the two transfer engines, which make their accesses while the CPU is held off the bus; or `SNAG_SOURCE_WRAM_PORT`, the work-RAM port reaching work RAM on its own behalf when a program or a transfer moves a byte through `$2180` |
| `channel` | the channel a transfer engine's access served, 0 to 7; 0 for the CPU's and the port's |
| `table` | 1 for the HDMA engine reading its table — a line count, a direct table's value, an indirect entry's pointer — rather than a byte an indirect entry points at |
| `past_table_end` | 1 for a table read past the table's end: the one or two bytes an indirect channel whose count came up `0x00` reads where a pointer would be |
| `landed_set`, `landed` | for a write to a video data port, `landed_set` is 1 and `landed` says where the byte went, which the address and the value alone cannot: the VRAM word for `$2118` or `$2119` after any address translation, the palette word for `$2122`, the OAM byte for `$2104` within the 544; 0 and 0 on every other access |

The internal callback is handed each CPU cycle that drove an address without a valid access: `internal(user, address, has_kind, kind)`. `has_kind` is 1 when the pins say what the cycle was for — `SNAG_CYCLE_RMW_MODIFY`, a read-modify-write's modify cycle, where the byte changes inside the chip and nothing crosses the bus — and 0 for a plain internal cycle, with `kind` `SNAG_CYCLE_OPCODE_FETCH`.

Either callback may be `NULL`; both `NULL` clear them, which is how the machine starts. Both are called on the calling thread, from inside `snag_snes_run`, `snag_snes_step` and the calls into the guest. With neither set an access costs one test.

## The instruction callback

The instruction callback is told every boundary `snag_snes_step` returns at, and told it from `snag_snes_run` and the calls into the guest alike, so a machine run a budget at a time is told the boundaries a stepped one returns at. A boundary is the end of a CPU instruction; one idle cycle of a halted core; or a cycle a transfer engine held the bus for while the CPU stood between instructions, an HDMA event, told with the program counter where it was. A memory refresh is not one, and its cycles count toward the boundary after it. The C++ observer is [snes-machine.md §The instruction observer](snes-machine.md#the-instruction-observer).

```c
static void on_instruction(void* user, const uint8_t* before, const uint8_t* after,
                           uint32_t master_cycles) {
  (void)before;
  FILE* trace = user;
  /* where the CPU stands now: the program bank (byte 14) and the program counter (bytes 0-1) */
  fprintf(trace, "%02X:%04X +%u\n", after[14], (unsigned)(after[0] | (after[1] << 8)),
          (unsigned)master_cycles);
}

snag_snes_set_instruction_callback(snes, on_instruction, stdout);
```

`before` and `after` are the register file as `SNAG_CPU_STATE_BYTES` bytes in the layout of [The CPU's register file](#the-cpus-register-file), valid for the call. `after` is the file at this boundary; `before` is the file at the boundary before, or as it stood when the callback was set or after the last restore, reset or `snag_snes_set_cpu_state`, so the file the machine holds as the callback is set is the first call's `before`. `master_cycles` is the master cycles from the one to the other, which is what `snag_snes_step` answers for the instruction it runs.

The call comes on the calling thread once the cycle has closed, after any frame or save callback that cycle owed. Inside it `snag_snes_cpu_state` reads `after`. Nothing that moves the machine is called from it — no run, step, restore, reset or `snag_snes_set_cpu_state` — and a call into the guest made from it is refused. A `NULL` callback clears it; with none set, `snag_snes_step` and `snag_snes_run` each pay one test a call, never one a cycle.

## The audio unit's callbacks

Two callbacks tell a host what the audio unit's sound CPU does: every access it makes through its bus, after the value settled, and every instruction boundary it crosses. The C++ observer is [apu-machine.md §The observer](apu-machine.md#the-observer).

```c
static void on_apu_access(void* user, uint16_t address, uint8_t value, uint8_t write) {
  uint8_t* last_port0 = user;
  if (write && address == 0x00F4u) *last_port0 = value;   /* what the sound CPU sends on port 0 */
}

uint8_t last_port0 = 0;
snag_snes_set_apu_callbacks(snes, on_apu_access, NULL, &last_port0);
```

The access callback is handed the 16-bit address, the byte and `write`, 1 for a write: a read carries what the bus answered — a register's value at `0x00F0-0x00FF`, the boot ROM where it is mapped — and a write what the CPU drove. The instruction's own fetches are told like any other read.

The instruction callback is handed the register file at the boundary before and at this one, `SNAG_SPC700_STATE_BYTES` bytes each, valid for the call, and the cycles between: the whole cost of the instruction that ran, however many calls into the machine it spanned. A halted core crosses a boundary every cycle, told with no access between and the same file on both sides. The file's layout, each word little-endian:

| Byte | Field | Is |
|---|---|---|
| 0 | `pc` | the program counter (a word) |
| 2 | `a` | the accumulator |
| 3 | `x` | X |
| 4 | `y` | Y |
| 5 | `sp` | the stack pointer, within page `0x01` |
| 6 | `psw` | the program status word |
| 7 | `run` | 0 running, 1 sleeping at `SLEEP`, 2 stopped at `STOP` |
| 8 | `ir` | the instruction being executed |
| 9 | `tcu` | the cycle within it, 0 when the next cycle fetches |
| 10 | `ea` | the effective address being formed (a word) |
| 12 | `ptr` | a pointer or a second address (a word) |
| 14 | `tmp` | a byte in flight, an operand or a value (a word) |
| 16 | `taken` | a branch condition, settled before the cycles it prices, 0 or 1 |

Bytes 8 to 16 are how far into an instruction the CPU is. [spc700-cpu.md §State](spc700-cpu.md#state) describes each field.

The callbacks are called from inside `snag_snes_run`, `snag_snes_step` and the calls into the guest, in the order the sound CPU made its accesses and crossed its boundaries, on the thread the audio unit's cycles run on. That is the calling thread, or, on a machine built with `apu_thread` 1, the machine's audio thread while the calling thread runs on beside it. There a callback must be safe to call on that thread, and the only functions it calls on the handle are `snag_snes_peek_apu` and `snag_snes_peek_apu_register`, which answer the audio unit as it stands. A call into the guest made from either callback is refused on either thread. Either callback may be `NULL`; both `NULL` clear them. Setting them waits for the audio thread, on a machine that runs one.

## How the picture lines were drawn

The machine draws a picture line again only when it changes, and takes it from the frame before otherwise ([snes-machine.md §A line drawn again only when it changes](snes-machine.md#a-line-drawn-again-only-when-it-changes)). `snag_snes_line_reuse` writes how the lines of the last finished frame were drawn:

```c
snag_line_reuse counts;
snag_snes_line_reuse(snes, &counts);
printf("%u lines taken from the frame before, %u drawn\n", counts.reused, counts.drawn);
```

| Field | Counts the lines |
|---|---|
| `reused` | taken from the frame before, nothing drawn |
| `drawn` | drawn dot by dot; the counts below say why, and the reasons sum to it |
| `first_drawn` | with nothing to take: the first frame, a restore or a reset since, or a line last drawn by a machine nobody watched |
| `registers` | where a register the picture reads changed |
| `scroll_only` | of `registers`, where the ten scroll words alone changed |
| `sprites` | where the sprites gathered for the line changed |
| `vram` | where a VRAM page the line reads was written |
| `cgram` | where a palette group the line reads was written |
| `mid_line` | where a write the line's dots read landed inside its picture dots, so it was drawn to its end and not kept |
| `returned` | where the frame before could stand in, but a call returned inside the line, so it was drawn up to the beam there and on to its end |
| `mismatches` | with `ppu_verify` 1: drawn and found to disagree with what the frame before recorded |

The counts are read between calls or from inside a frame callback. On a machine built with `ppu_thread` 1 the call waits for the picture thread.

## Answering an access

A host arms a watch on a place and is told before each access to it takes effect, and answers what happens: let it happen, prevent it, or put another byte in its place. The C++ face is [snes-machine.md §Answering an access](snes-machine.md#answering-an-access).

```c
/* Every read of $7E:0DBE answers 9, whatever work RAM holds. */
static snag_access_action read_nine(void* user, uint32_t address, uint8_t value,
                                    snag_access_source source, snag_cycle_kind kind, uint8_t cycle,
                                    uint8_t* instead) {
  (void)user; (void)address; (void)value; (void)source; (void)kind; (void)cycle;
  *instead = 9u;
  return SNAG_ACCESS_INSTEAD;
}

static snag_access_action let_write(void* user, uint32_t address, uint8_t value,
                                    snag_access_source source, snag_cycle_kind kind, uint8_t cycle,
                                    uint8_t* instead) {
  (void)user; (void)address; (void)value; (void)source; (void)kind; (void)cycle; (void)instead;
  return SNAG_ACCESS_PROCEED;
}

snag_snes_set_access_watcher(snes, read_nine, let_write, NULL);
snag_snes_watch_access(snes, 0x7E0DBEu, 1u, 1u, 0u);   /* reads only */
```

| Action | A read | A write |
|---|---|---|
| `SNAG_ACCESS_PROCEED` | delivers its own byte | stores the value the source drove |
| `SNAG_ACCESS_VETO` | still delivers its own byte: nothing stops a CPU receiving a byte | stores nothing |
| `SNAG_ACCESS_INSTEAD` | delivers the byte the callback left in `*instead` | stores that byte |

`*instead` holds the access's own value on entry, and is read only for `SNAG_ACCESS_INSTEAD`. An action other than the three is read as `SNAG_ACCESS_PROCEED`.

The read callback is called before a watched read takes effect, where the machine would answer `value`; the write callback before a watched write of `value`. Both are handed the 24-bit address the access drove, the `source` that made it and the `kind` of cycle, so an opcode fetch and a data read of one address are told apart, and the read half of a read-modify-write from a load. `cycle` is which cycle of the instruction the access is, counted as the chip spends them: 0 is the opcode fetch, and every cycle counts whether or not it reaches the bus, so a 16-bit load's low byte is at one cycle and its high byte at the next, a 16-bit push writes its high byte first, a native 16-bit read-modify-write reads low then high and writes back high then low, and an emulation-mode read-modify-write writes its address twice, the byte it read (`SNAG_CYCLE_RMW_MODIFY_WRITE`) and then the new one (`SNAG_CYCLE_RMW_WRITE`). For a transfer engine, `cycle` is the byte's position in the channel's transfer pattern, and a table read carries 0 for a line count or a pointer's low byte and 1 for its high byte. The work-RAM port's own access carries the cycle of the access to `$2180` that drove it. Width is not told — the chip does not know it at the bus — so a host answering one byte of a two-byte access answers that byte alone.

A register with a read side effect has had it when its read is told: a read of `$4210` has cleared the NMI flag, a read of `$2140-$2143` has taken the port's byte. The answer changes only what the program receives; no answer undoes the effect.

`snag_snes_set_access_watcher(snes, read, write, user)` sets both callbacks, which are set together or cleared together with both `NULL`; one `NULL` and the other not is `SNAG_BAD_ARGUMENT`. The bus callbacks still tell every settled access after the watcher has answered it.

`snag_snes_watch_access(snes, address, bytes, on_read, on_write)` arms `bytes` bytes from `address` for reads where `on_read` is 1 and for writes where `on_write` is 1, and `snag_snes_unwatch_access` with the same arguments disarms them. The two directions are independent, so a host that wants writes does not make the machine pay for reads. Arming a place already armed, or disarming one not armed, does nothing; a flag other than 0 or 1 is `SNAG_BAD_ARGUMENT`. A machine that has never armed a place holds no table at all, and disarming the last place frees it; arming answers `SNAG_OUT_OF_MEMORY` when the table cannot be allocated. With no watcher set, or nothing armed, an access pays one test.

### A watch is on the byte

A watch is on the byte an address reaches, the place [`snag_snes_physical`](#the-byte-an-address-reaches) names, not on the address. The low 8 KB of work RAM answers at `$7E:0000-$1FFF` and at `$0000-$1FFF` of every system bank, every register at its offset in all 128 system banks, and the image and the save repeat across the banks the map gives them, so arming any one of a byte's addresses arms every access to it through any of them, and disarming through another alias disarms it. The callback is told the address the access drove, whichever alias it was. A watch sees every access to the place: the CPU's, either transfer engine's, and the work-RAM port's.

## Standing in for a routine

An instruction watch tells a host that the CPU has reached a watched instruction, before it runs, and can stand a return in its place so the routine there never runs. The C++ face is [snes-machine.md §Standing in for a routine](snes-machine.md#standing-in-for-a-routine).

| `snag_standin` | Stands at the watched instruction |
|---|---|
| `SNAG_STANDIN_NONE` | nothing: the instruction runs after the host is told |
| `SNAG_STANDIN_NEAR` | a return within the bank (`RTS`), for a routine a `JSR` entered |
| `SNAG_STANDIN_LONG` | a return across banks (`RTL`), for one a `JSL` entered |

A return answers the fetch that begins the instruction with the return's opcode in place of the byte the cartridge holds, so the one instruction that runs is the return: the routine's body never runs, the caller resumes as it would after the routine returned, and the return spends exactly what a real one spends. The cartridge is never written: `snag_snes_peek` and a data read of the byte answer the cartridge, and disarming has nothing to put back.

```c
/* The routine at $00:8100 replaced by the host: A becomes 1 and the routine returns at once. */
static void on_reached(void* user, uint32_t address) {
  snag_snes* snes = user;
  uint8_t file[SNAG_CPU_STATE_BYTES];
  (void)address;
  snag_snes_cpu_state(snes, file, sizeof file);   /* live at the instruction */
  file[4] = 1u;                                   /* A */
  snag_snes_set_cpu_state(snes, file, sizeof file);
}

snag_snes_set_instruction_watcher(snes, on_reached, snes);
snag_snes_watch_instruction(snes, 0x008100u, SNAG_STANDIN_NEAR);
```

The callback is told once for each instruction the CPU begins at a watched address — a block move begins each byte it moves as an instruction of its own — at a boundary the CPU takes as one: not while a transfer engine holds the bus, not while the core is halted, and not at a boundary a hardware interrupt takes, where the interrupted instruction is told when the handler returns to it. A watch is on the byte the address reaches, as an access watch is, so a routine is heard entered through any alias, and the callback is told the 24-bit address the fetch drives.

The machine's clock has not moved for the call. Inside it `snag_snes_cpu_state` reads the register file live at the instruction, `snag_snes_set_cpu_state` loads the file the instruction, or the return standing in for it, runs under, and the two calls into the guest run.

`snag_snes_watch_instruction(snes, address, standin)` arms the place, or replaces what stands at an armed one; a stand-in past the last is `SNAG_BAD_ARGUMENT`, and `SNAG_OUT_OF_MEMORY` answers a table that cannot be allocated. `snag_snes_unwatch_instruction(snes, address)` disarms it, and disarming a place not armed does nothing. A stand-in stands whether or not a callback is set. A `NULL` callback clears the watcher; with none set, or nothing armed, a cycle pays one test.

## Calling into the guest

A host runs one of the guest's routines and is answered 1 when it returned, 0 when the guard tripped or the call was refused. The routine is the machine running: its cycles are real and priced by region, the beam moves, the audio unit is paced, a transfer the routine arms runs and a hardware interrupt due is taken. The cycles are spent from the budget the host runs, so the next `snag_snes_run` runs that much less, and the audio unit stands at the console's time when the call returns. The C++ face is [snes-machine.md §Calling into the guest](snes-machine.md#calling-into-the-guest).

```c
/* The routine at $00:8100, which ends with RTS, run in the guest's own context. */
if (snag_snes_call_in_context(snes, 0x008100u, SNAG_STANDIN_NEAR, 10000u) != 1) {
  fprintf(stderr, "the routine did not return within 10000 instructions\n");
}
```

| Form | Runs the routine | Afterwards |
|---|---|---|
| `snag_snes_call_in_context(snes, entry, returns, guard)` | in the guest's own context: the registers and the stack pointer as they stand, the landing pushed where the guest's own call would push it | the whole register file is put back, so the interrupted program carries on unaware; what the routine changed in memory stands |
| `snag_snes_call_on_stack(snes, entry, stack_top, returns, guard)` | in a frame of the host's own: the register file the host loaded with `snag_snes_set_cpu_state`, the stack pointer starting at `stack_top` | nothing is put back: `snag_snes_cpu_state` reads the file the routine left, or the one where it was abandoned |

A host that wants the registers a routine leaves under `snag_snes_call_in_context` reads them live inside an instruction watch on the routine's return (`SNAG_STANDIN_NONE`), before the file goes back.

`returns` names the return the routine ends with: `SNAG_STANDIN_NEAR` pushes two bytes for a routine an `RTS` leaves, `SNAG_STANDIN_LONG` three for one an `RTL` leaves. The landing is the program counter as it stands, in the entry's bank for a near return and the current bank for a long one, and nothing there runs. The call ends at the first instruction boundary where the stack pointer is back at its value before the push and the program counter is at the landing — both, so a routine that branches through the landing without returning does not end it, and an interrupt taken inside the routine returns into it. The landing's bytes are pushed as `snag_snes_poke` writes, spending no cycle.

`guard` bounds a routine that never returns, in instructions the routine may run, its return counted and an idle cycle of a halted core counting as one. On overrun the routine is abandoned at its boundary and the call answers 0; a guard of 0 runs nothing. A machine a `snag_snes_run` stopped inside an instruction, a refresh, a transfer or an interrupt sequence is first run to the next instruction boundary, as `snag_snes_step` runs it; those cycles are the guest's own, and `snag_snes_call_in_context` puts back the file at that boundary.

The call is refused, answering 0 with nothing done, for `returns` `SNAG_STANDIN_NONE` or past the last, for an entry its own bank does not map (`snag_snes_addressable(snes, entry, 1)` is 0), for `NULL`, and for a call made from inside a bus callback, an access-watcher callback, an audio callback or the instruction callback. From inside an instruction-watcher callback, a frame callback or a save callback it runs, and a frame the routine finishes is told inside the call. A call is refused after the finishing cycles, with them spent and nothing pushed, when the stack the landing would land on is not memory `snag_snes_poke` reaches.

## The cartridge header, the board and the copier header

A cartridge image read as a value: its header, the map it uses, the board it is on, where each bus address lands, and the header a copier wrote ahead of a dump. These functions read only the bytes they are handed and need no machine, so a tool reads an image before it builds one. An image is a pointer and a length; `NULL` with a length of 0 is the empty image, and `NULL` with any other length is `SNAG_NULL_ARGUMENT`. [snes-cartridge.md](snes-cartridge.md) describes the header's layout, the three maps and the boards in full.

### The header

```c
snag_cartridge_header header;
if (snag_cartridge_header_of(image, image_size, &header) == SNAG_OK) {
  printf("%s, %s, checksum %s\n", header.title, header.map == SNAG_MAP_HIROM ? "HiROM" : "LoROM",
         header.checksum_agrees ? "agrees" : "does not agree");
}
```

`snag_cartridge_header_of` writes the header the image carries, read from the site that reads best as one: each map puts it at its own site (LoROM at `$7FC0`, HiROM at `$FFC0`, ExHiROM at `$40FFC0`), and a header whose checksum agrees with its complement, whose map-mode byte names the site it sits in, and whose title reads as text is the real one. The bytes at the winning site are reported as they are, so `checksum_agrees` and `title` say how much to trust them. Only an image too small to hold a header at any site, the empty image among them, is `SNAG_NOT_FOUND`.

`snag_cartridge_header` carries every field of the C++ `CartridgeHeader` ([snes-cartridge.md §The header](snes-cartridge.md#the-header)), each byte as written beside what it declares: the map-mode byte and `fast_rom`, the chipset byte and the `coprocessor`, `has_ram`, `has_battery` and `has_clock` it names, the two size codes and the bytes they declare, the country and the `video` standard it implies, the checksum pair, and the native and emulation vectors. `title` is the 21-byte title with trailing spaces and zero bytes removed, and NUL-terminated; a zero byte inside the title ends the C string there. A cartridge whose developer byte is `0x33` carries an extended header: `extended_set` is 1 and `extended` holds the two-character `maker_code`, the four-character `game_code`, the two expansion size codes and the special version; otherwise `extended_set` is 0 and `extended` is zeroed.

### The map, the save and the board

| Function | Answers |
|---|---|
| `snag_cartridge_map(image, size, &map)` | the map the image uses, read from its header: `SNAG_MAP_LOROM`, `SNAG_MAP_HIROM` or `SNAG_MAP_EXHIROM`, never `SNAG_MAP_FROM_HEADER`; an image with no header is LoROM |
| `snag_declared_save_ram_bytes(image, size)` | the bytes of save RAM the header declares: 0 for none, otherwise 1 KB shifted by the size code, clamped to 128 KB |
| `snag_cartridge_board_of(image, size, &board)` | the board: the map, the coprocessor and the save, each as the three above read them; an image with no header is a plain LoROM board with no save |

These are what `snag_snes_create` reads from an image under `SNAG_MAP_FROM_HEADER` with `save_ram_set` 0, so a host that reads the board first knows the map and the save the machine will be built with.

### Where an address lands

A `snag_cartridge_board` is all the four functions below need. A host writes one with `snag_cartridge_board_of`, or fills one itself to ask about a board no image declares. A map that is not `SNAG_MAP_LOROM`, `SNAG_MAP_HIROM` or `SNAG_MAP_EXHIROM`, or a coprocessor past the last, is `SNAG_BAD_ARGUMENT`.

```c
snag_cartridge_board board;
snag_cartridge_board_of(image, image_size, &board);
size_t offset;
if (snag_rom_offset(&board, 0x008000u, image_size, &offset) == SNAG_OK) {
  /* image[offset] is the byte the CPU reads at $00:8000 */
}
uint32_t address;
snag_rom_address(board.map, 0x1234u, &address);   /* an address that reads offset 0x1234 */
```

| Function | Answers |
|---|---|
| `snag_cartridge_region_of(&board, address, &region)` | what the address reaches: `SNAG_CARTRIDGE_SYSTEM` (the lower half of a system bank), `SNAG_CARTRIDGE_WORK_RAM`, `SNAG_CARTRIDGE_ROM`, `SNAG_CARTRIDGE_SAVE_RAM`, or `SNAG_CARTRIDGE_COPROCESSOR` (the lower half of a LoROM cartridge bank a coprocessor's board gives to the chip) |
| `snag_rom_offset(&board, address, image_bytes, &offset)` | the image offset a ROM address reads, repeating a chip past the image's end as the board does; `SNAG_NOT_FOUND` where the address is not the image or the image is empty |
| `snag_rom_address(map, offset, &address)` | the bus address that reads the offset whole, in the banks that carry the image without a gap; `SNAG_NOT_FOUND` for an offset beyond what the map addresses or one that lands where the console keeps its work RAM |
| `snag_save_ram_offset(&board, address, &offset)` | the offset into the save, before it is reduced to the save's size; `SNAG_NOT_FOUND` outside the save window or on a board with no save |

[snes-cartridge.md §Where an address lands](snes-cartridge.md#where-an-address-lands) and [§Save RAM](snes-cartridge.md#save-ram) give the rules each map follows.

### The copier header

A copier wrote 512 bytes of its own ahead of a cartridge dump, `SNAG_COPIER_HEADER_BYTES`, which the console never sees. `snag_copier_header_bytes(file, size)` answers 512 when the file carries one and 0 when it begins with the image, so a host hands `snag_snes_create` the file from that offset on:

```c
const size_t skip = snag_copier_header_bytes(file, file_size);
options.rom = file + skip;
options.rom_size = file_size - skip;
```

A header is named by a copier's own bytes, or, where none signed it, by the file's length being 512 past a multiple of 1 KB ([snes-cartridge.md §A copier's header](snes-cartridge.md#a-copiers-header)). A file shorter than a header, and `NULL`, answer 0.

`snag_copier_header_of(file, size, &copier)` reads the header whole: the `copier` that wrote it, the ROM size it declares, and each copier's own fields. A field a copier may leave unwritten comes with a flag that is 1 when it is written: `program_mapping_set`, `save_mapping_set` and `save_ram_set`. A file that begins with its image is `SNAG_NOT_FOUND`. `snag_copier_header_text` writes one line saying what the header is and declares, for a tool's report:

```c
snag_copier_header copier;
if (snag_copier_header_of(file, file_size, &copier) == SNAG_OK) {
  char line[256];
  size_t length;
  snag_copier_header_text(&copier, file_size - SNAG_COPIER_HEADER_BYTES, line, sizeof line, &length);
  printf("%s\n", line);   /* e.g. "a Super Wild Card header: 1 MB, LoROM, no save RAM, a program" */
}
```

The line is cut to the buffer's size less one and ended with a NUL, and `length` is its whole length without the NUL, so a `NULL` buffer with a size of 0 measures it. The second argument is the length of the image that follows: where it is not the size declared, the line says by how much. A header the reader could not have written — a copier past the last, a flag other than 0 or 1, a mapping that is not one of the three maps, a Super Wild Card header with a save but no save mapping — is `SNAG_BAD_ARGUMENT`.

## A complete program

This program boots a cartridge file, holds a run to the console's rate for sixty frames while it drains the audio and keeps the picture and the save, and writes the save to a file when it stops.

```c
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "snaggletooth/snaggletooth.h"

static uint64_t now_nanos(void) {
  struct timespec ts;
  timespec_get(&ts, TIME_UTC);
  return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void sleep_until(uint64_t due) {
  const uint64_t now = now_nanos();
  if (due <= now) return;
#if defined(_WIN32)
  Sleep((DWORD)((due - now) / 1000000u));
#else
  const uint64_t wait = due - now;
  struct timespec ts = {(time_t)(wait / 1000000000u), (long)(wait % 1000000000u)};
  nanosleep(&ts, NULL);
#endif
}

struct host {
  uint8_t picture[512 * 239 * 4];
  uint8_t* save;
  size_t save_size;
  unsigned frames_seen;
};

static void on_frame(void* user, const snag_video_frame* frame) {
  struct host* host = user;
  memcpy(host->picture, frame->pixels, (size_t)frame->width * frame->height * 4u);
  host->frames_seen += 1u;
}

static void on_save(void* user, const uint8_t* save, size_t size) {
  struct host* host = user;
  uint8_t* kept = realloc(host->save, size);
  if (kept == NULL) return;
  memcpy(kept, save, size);
  host->save = kept;
  host->save_size = size;
}

static uint8_t* read_file(const char* path, size_t* size) {
  FILE* f = fopen(path, "rb");
  if (f == NULL) return NULL;
  fseek(f, 0, SEEK_END);
  const long length = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t* bytes = length > 0 ? malloc((size_t)length) : NULL;
  if (bytes != NULL && fread(bytes, 1, (size_t)length, f) != (size_t)length) {
    free(bytes);
    bytes = NULL;
  }
  fclose(f);
  *size = bytes != NULL ? (size_t)length : 0u;
  return bytes;
}

int main(int argc, char** argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: %s <cartridge> <save file>\n", argv[0]);
    return 2;
  }
  size_t file_size = 0;
  uint8_t* file = read_file(argv[1], &file_size);
  if (file == NULL) {
    fprintf(stderr, "cannot read %s\n", argv[1]);
    return 1;
  }

  const size_t skip = snag_copier_header_bytes(file, file_size);
  snag_snes_options options;
  options.size = sizeof options;
  snag_snes_options_default(&options);
  options.rom = file + skip;
  options.rom_size = file_size - skip;

  snag_snes* snes = NULL;
  const snag_status status = snag_snes_create(&options, &snes);
  free(file);  /* the image was copied in */
  if (status != SNAG_OK) {
    fprintf(stderr, "%s\n", snag_status_text(status));
    return 1;
  }

  static struct host host;
  snag_snes_set_frame_callback(snes, on_frame, &host);
  snag_snes_set_save_callback(snes, on_save, &host);

  snag_console_clock clock;
  snag_console_clock_of(SNAG_REGION_NTSC, &clock);
  static int16_t audio[2 * 2048];
  size_t audio_frames = 0;
  const uint64_t start = now_nanos();
  for (uint64_t frame = 1; frame <= 60; ++frame) {
    snag_snes_run(snes, clock.master_cycles_per_frame);
    audio_frames += snag_snes_take_audio(snes, audio, 2048);  /* hand these to an audio device */
    sleep_until(start + snag_frame_owed_at(SNAG_REGION_NTSC, frame));
  }
  printf("%u pictures, %zu stereo frames of audio\n", host.frames_seen, audio_frames);

  if (host.save != NULL) {
    FILE* f = fopen(argv[2], "wb");
    if (f != NULL) {
      fwrite(host.save, 1, host.save_size, f);
      fclose(f);
    }
  }
  free(host.save);
  snag_snes_destroy(snes);
  return 0;
}
```

Built against the shared library on macOS or Linux:

```sh
cc -std=c11 -I include example.c -L build -lsnaggletooth_c -Wl,-rpath,build -o example
./example cartridge.sfc cartridge.srm
```

The program sees one picture a frame and about 532 stereo frames of audio a frame, 60 pictures over the run.

## Gotchas

- **Set the callbacks between calls**, never from inside one. A callback returns normally: it never unwinds through the machine with `longjmp` or an exception, which would leave the machine in the middle of a cycle.
- **Reset, restore and destroy between calls**, never from inside a callback.
- **A frame's pixels and a save's bytes are valid for the call.** A host that keeps either copies it.
- **`NULL` is an empty port**, not a pad with nothing pressed, and a program can tell the two apart.
- **Write `size` first and call `snag_snes_options_default` before setting fields**, so a field a newer header adds starts at its default.
- **`snag_snes_step` after a `snag_snes_run` that stopped inside an instruction finishes that instruction**, so it answers the cycles left of it, not a whole instruction's.
- **Drain the audio.** The queue grows by about 532 frames a frame until it is drained.
- **No picture is drawn with no frame callback set**, and the state is the same either way, so a callback set part-way through a run sees the next frame the machine finishes.
- **The three video memories are read in place.** The pointers `snag_snes_vram`, `snag_snes_cgram` and `snag_snes_oam` answer are the machine's own storage, valid for the handle's life, and their bytes move as the machine runs and are replaced by a restore: copy what you keep.
- **A poke to the image is not in the state's bytes**, which never carry the image, and a poke to the save is not reported to the save callback.
- **A handle is driven from one thread at a time.** The machine's own threads, where `apu_thread` or `ppu_thread` turns them on, are inside the calls; every callback arrives on the thread that made the call, except the audio unit's two on a machine built with `apu_thread` 1, and `thread_start`, which arrives on each of the machine's threads as it starts.
- **An audio callback on the audio thread calls only the two audio peeks on the handle**, `snag_snes_peek_apu` and `snag_snes_peek_apu_register`, and must itself be safe to run on that thread.
- **A stand-in or a `returns` past the last is refused, not reported**: `snag_snes_watch_instruction` answers `SNAG_BAD_ARGUMENT`, and the two calls into the guest answer 0 with nothing done.
- **`*instead` holds the access's own byte on entry**, so a callback that answers `SNAG_ACCESS_INSTEAD` without writing it puts the same byte back.
- **A call into the guest from inside a callback made during a cycle is refused** — the bus callbacks, the access watcher, the audio callbacks and the instruction callback — and runs from inside an instruction-watcher, frame or save callback.

## What the C surface does not cover

The C API covers the console as this page describes it. The rest of the console's surface is the C++ API's, on the pages that carry it:

- the timeline observer and the GPU device ([snes-machine.md §The timeline observer](snes-machine.md#the-timeline-observer), [gpu-ppu.md](gpu-ppu.md));
- the audio unit alone ([apu-machine.md](apu-machine.md));
- the S-DSP alone ([dsp.md](dsp.md)).

## See also

- [snes-machine.md](snes-machine.md) — the machine every function here drives, in full
- [build-and-consume.md](build-and-consume.md) — building the library and linking it, from C++ and from C
- [ppu.md §The picture](ppu.md#the-picture) — the picture a frame callback is handed
- [snes-cartridge.md](snes-cartridge.md) — the maps, the header, the boards and the copier headers
- [65816-cpu.md §State](65816-cpu.md#state) — the fields of the 65816's register file
- [apu-machine.md](apu-machine.md) — the audio unit, its observer and its register overlay
- [spc700-cpu.md §State](spc700-cpu.md#state) — the fields of the sound CPU's register file
