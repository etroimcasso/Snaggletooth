# The C API

The C API is the console from C and from any language that calls C: Python through ctypes or cffi, Rust, Go, Zig, C#, Swift, Lua and the rest. It is one header, [`include/snaggletooth/snaggletooth.h`](../include/snaggletooth/snaggletooth.h), and one shared library, `snaggletooth_c`, that exports the header's functions and nothing else.

It is a thin layer over the C++ library. Each function checks its arguments, converts each value to the C++ one and makes one call into the same machine [snes-machine.md](snes-machine.md) describes, so a machine driven through C is the machine driven through C++: the same cartridge under the same budgets, pads and callbacks gives the same state bytes at every return, the same audio, the same pictures and the same save reports. One handle is one machine. Every value crosses as a fixed-width integer or a `size_t`, and a function that can refuse a call answers a status.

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
- [The picture](#the-picture)
- [The audio](#the-audio)
- [The save](#the-save)
- [The state as bytes](#the-state-as-bytes)
- [The copier header](#the-copier-header)
- [A complete program](#a-complete-program)
- [Gotchas](#gotchas)
- [What the C surface does not cover](#what-the-c-surface-does-not-cover)
- [See also](#see-also)

## Linking

A build of the repository as the top-level project builds the C API; a parent build turns it on with `SNAGGLETOOTH_C_API` and links `snaggletooth::snaggletooth_c` ([build-and-consume.md §Consuming from C](build-and-consume.md#consuming-from-c)). The build produces `libsnaggletooth_c.so` on Linux, `libsnaggletooth_c.dylib` on macOS, and `snaggletooth_c.dll` with its import library `snaggletooth_c.lib` on Windows.

The library is compiled from the core's own sources, with the code the C functions never reach left out and no local symbols. The C++ it is written in stays inside it: a program that links it needs a C compiler and the header. On Linux the C++ runtime is linked into the file, so it is the whole library; on Windows the DLL runs on the Visual C++ runtime the build used; on macOS on the system's.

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
| `SNAG_BAD_ARGUMENT` | a value outside its range: an enum value past its last, a port past the second, a flag or a button byte other than 0 or 1, a `NULL` image with a length |
| `SNAG_OUT_OF_MEMORY` | the machine, or the state a restore reads into, could not be allocated |
| `SNAG_REFUSED_BYTES` | state bytes `snag_snes_state_bytes` could not have written ([The state as bytes](#the-state-as-bytes)) |
| `SNAG_SAVE_SIZE_DIFFERS` | a state whose save is another size than the machine's |

The functions that answer a count or a value instead of a status — `snag_snes_run`, `snag_snes_step`, `snag_snes_take_audio`, `snag_snes_state_size`, `snag_snes_state_bytes`, `snag_joypad_bits`, `snag_frame_owed_at`, `snag_frame_whole_nanos`, `snag_copier_header_bytes` — answer 0 for a `NULL` handle or buffer, and for a region past the last. Nothing here throws, and a status is the whole of what a failure says: there is no error string kept on a handle.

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

A `NULL` pad is an empty port, which is how the machine starts, and a program can tell it apart from a pad with nothing pressed. The program sees the pad as it sees a real one, through the auto-read once a frame and through the serial ports whenever it clocks them, so a pad set before a frame's vertical blank is what that frame's auto-read returns. The pads are part of the machine's state: the state's bytes carry them and a restore puts them back. A port past the second, or a button byte other than 0 or 1, is `SNAG_BAD_ARGUMENT` and changes nothing. `snag_snes_joypad(snes, port, &pad, &present)` reads a port back: `present` 1 and the pad's bytes, or 0 and twelve zeros.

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
size_t size = snag_snes_state_size(snes);         /* 268858 plus the save's size */
uint8_t* bytes = malloc(size);
snag_snes_state_bytes(snes, bytes, size);         /* answers size */
/* ... run on ... */
snag_status status = snag_snes_restore_bytes(snes, bytes, size);
```

`snag_snes_state_bytes` writes the bytes and answers how many it wrote, or writes nothing and answers 0 when the buffer is shorter than `snag_snes_state_size`. `snag_snes_restore_bytes` puts the machine in the state the bytes hold and resumes exactly there, the cartridge and the clock rate kept; the same machine run on from there gives the same bytes again. It refuses two kinds of bytes, leaving the machine as it was:

- `SNAG_REFUSED_BYTES`: bytes `snag_snes_state_bytes` could not have written — another layout version, a length that disagrees with the save's, a flag byte other than 0 or 1, an enum byte past its last, an empty port with a button pressed.
- `SNAG_SAVE_SIZE_DIFFERS`: a state whose save is another size than this machine's. The save's size is the cartridge's, fixed for the machine's life, so such a state is not a state of this machine.

The layout of the bytes is [snes-machine.md §The state as bytes](snes-machine.md#the-state-as-bytes): they begin with the layout version and the save's length, and work RAM follows at byte 6, so a host that reads a work-RAM byte between calls reads it there.

## The copier header

A copier wrote 512 bytes of its own ahead of a cartridge dump, which the console never sees. `snag_copier_header_bytes(file, size)` answers 512 when the file carries one and 0 when it begins with the image, so a host hands `snag_snes_create` the file from that offset on:

```c
const size_t skip = snag_copier_header_bytes(file, file_size);
options.rom = file + skip;
options.rom_size = file_size - skip;
```

A header is named by a copier's own bytes, or, where none signed it, by the file's length being 512 past a multiple of 1 KB ([snes-cartridge.md](snes-cartridge.md)). A file shorter than a header, and `NULL`, answer 0.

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
- **A handle is driven from one thread at a time.** The machine's own threads, where `apu_thread` or `ppu_thread` turns them on, are inside the calls; the callbacks arrive on the thread that made the call.

## What the C surface does not cover

The C API covers the console as this page describes it. The rest of the console's surface is the C++ API's, on the pages that carry it:

- the host face — reading and writing any place the machine holds, its registers, the video memories and the audio unit's memory — and calling a routine the cartridge holds ([snes-machine.md](snes-machine.md));
- the bus, instruction, timeline and audio observers, and the access and instruction watchers ([snes-machine.md](snes-machine.md), [apu-machine.md §The observer](apu-machine.md#the-observer));
- the GPU device ([gpu-ppu.md](gpu-ppu.md));
- the audio unit alone ([apu-machine.md](apu-machine.md)) and the S-DSP alone ([dsp.md](dsp.md)).

## See also

- [snes-machine.md](snes-machine.md) — the machine every function here drives, in full
- [build-and-consume.md](build-and-consume.md) — building the library and linking it, from C++ and from C
- [ppu.md §The picture](ppu.md#the-picture) — the picture a frame callback is handed
- [snes-cartridge.md](snes-cartridge.md) — the maps, the header and the copier headers
