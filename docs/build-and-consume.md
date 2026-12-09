# Build & consume

How to build Snaggletooth, what targets it exposes, and how a program of your own links the library and drives a machine.

## Contents

- [Requirements](#requirements)
  - [Building a Release build](#building-a-release-build)
- [Targets](#targets)
- [Build modes](#build-modes)
  - [Build options](#build-options)
- [Consuming the library](#consuming-the-library)
  - [What the library is](#what-the-library-is)
  - [Driving the console](#driving-the-console)
  - [Driving the audio unit alone](#driving-the-audio-unit-alone)
  - [Consuming from C](#consuming-from-c)
  - [Linking a tool library](#linking-a-tool-library)
- [Versioning](#versioning)
- [Dependencies](#dependencies)
- [The test data](#the-test-data)
- [License](#license)

## Requirements

- CMake 3.24 or later
- A C++20 compiler, and the C compiler of the same toolchain, which builds the vendored zstd and the C API's C program. The suite runs on every push on GCC (Linux x64 and ARM64), Apple Clang (macOS ARM64) and MSVC from Visual Studio 2022 (Windows x64 and ARM64), each with warnings as errors on the project's own targets.
- Git. SDL3 and Dear ImGui are submodules, needed by the player alone; clone with `--recurse-submodules` when you want the player, and plainly when you do not. A plain clone fetches the two later with `git submodule update --init third_party/sdl third_party/imgui`; a build without the player needs neither.
- The shader tools, for the GPU PPU, which the library compiles into itself at build time ([gpu-ppu.md §Compiling the shader](gpu-ppu.md#compiling-the-shader)), and for the player's and Snaggles's fitted picture, which they compile into themselves whatever `SNAGGLETOOTH_GPU_PPU` says ([tools/player/README.md §A window of any size](../tools/player/README.md#a-window-of-any-size)): glslang on Linux (`apt install glslang-tools`); glslang, spirv-cross (`brew install glslang spirv-cross`) and the Metal toolchain (`xcodebuild -downloadComponent MetalToolchain`) on macOS; dxc from the Windows SDK on Windows. The configure stops and names the one it cannot find. A build with none of them is `-DSNAGGLETOOTH_GPU_PPU=OFF -DSNAGGLETOOTH_BUILD_PLAYER=OFF -DSNAGGLETOOTH_BUILD_SNAGGLES=OFF`: without the shader a machine given a GPU device throws.

### Building a Release build

These three commands build `Release` on every platform, with every generator — Linux, macOS and Windows alike:

```sh
git clone --recurse-submodules <repo-url>
cd Snaggletooth
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release
```

Keep all three flags. Which one takes effect depends on the generator, and the other is ignored:

- **Makefiles** (the default on Linux and macOS) **and Ninja** build one type per build directory, chosen at configure time by `-DCMAKE_BUILD_TYPE=Release`. The binaries land in `build/`.
- **Visual Studio** — the default on Windows — builds whichever type `cmake --build` is given, chosen by `--config Release`, and `ctest` runs the one named by `-C Release`. **Leave `--config` out and it builds `Debug`**, whatever the configure step said. The binaries land in `build\Release\`; a player in `build\Debug\` is the Debug build. In the Visual Studio IDE, set the configuration drop-down to `Release` before building.

A Debug build is unoptimized, with the compiler's runtime checks on. It runs the machine several times slower, and the player falls well short of the console's rate even on a fast desktop processor. A player built that way says so when it starts.

A build directory keeps the generator it was first configured with. To change generators, configure a new directory rather than reusing the old one.

## Targets

| Target | Alias | Purpose |
|---|---|---|
| `snaggletooth` | `snaggletooth::snaggletooth` | The library: both machines, both CPU cores, the S-DSP, the PPU and the cartridge functions. This is what a program of your own links. |
| `snaggletooth_c` | `snaggletooth::snaggletooth_c` | The C API: a shared library over the core that exports the functions `snaggletooth.h` declares and nothing else, for a program written in C or in a language that calls C ([c-api.md](c-api.md)). |
| `snaggletooth_spc`, `snaggletooth_video`, `snaggletooth_disasm`, `snaggletooth_assembler`, `snaggletooth_formats`, `snaggletooth_spc700`, `snaggletooth_cpu65816`, `snaggletooth_ir`, `snaggletooth_ir_lockstep`, `snaggletooth_ir_provenance`, `snaggletooth_ir_differential`, `snaggletooth_rom_render`, `snaggletooth_rom`, `snaggletooth_player_pads` | — | The tool libraries. Each command-line tool is a thin `main` over one of them, and a program that wants a tool's capability links the library rather than running the tool. [tools/README.md](../tools/README.md) lists which library carries what. |
| `snes_disasm`, `snes_render`, `snes_verify`, `snes_lift`, `snes_differential`, `snes_examples`, `cpu65816_disasm`, `cpu65816_asm`, `spc700_disasm`, `spc700_asm`, `rom_render`, `spc_render` | — | The command-line tools. They land in `build/`, or in `build\Release\` under Visual Studio (see [Building a Release build](#building-a-release-build)). |
| `snes_player` | — | The player: a cartridge in a window, driven by a keyboard, a controller or an input script, recorded as it runs, on the CPU or on the GPU, and disassembled as it is played. Links SDL and Dear ImGui. |
| `snaggles` | — | Snaggles, the emulator: the player's run with a menu bar, a Settings window, recent games and disassemblies kept as projects ([tools/snaggles/README.md](../tools/snaggles/README.md)). On the Mac it is `Snaggles.app`, with `snes_render` and `snes_verify` inside it. Links SDL and Dear ImGui. |
| `snes_gpu_verify` | — | A cartridge run headless on the GPU PPU with the machine's own frames drawn beside it and every frame compared ([tools/player/README.md](../tools/player/README.md#the-picture-on-the-gpu)). Links SDL. |
| `snaggletooth_tests` | — | The suite, one GoogleTest binary registered with `ctest`. |
| `snaggletooth_gpu_tests` | — | The GPU PPU's cases, a second GoogleTest binary registered with `ctest`, built wherever the player or Snaggles is; on a machine with no GPU device every case skips with a visible reason. Links SDL. |
| `snaggletooth_player_tests` | — | The panel the player draws over a stopped game and Snaggles's windows drawn with Dear ImGui — Settings, New Disassembly, the disassembly's stats, Linux's menu bar, the empty window and Linux's alert — a third GoogleTest binary registered with `ctest`, built wherever the player or Snaggles is: what each says, and its controls clicked in a Dear ImGui context with no window. Links Dear ImGui. |
| `snaggletooth_c_tests` | — | The C API's cases, a GoogleTest binary registered with `ctest`, built wherever the C API is: each drives a cartridge through the C surface and through the C++ one side by side and holds the two to the same bytes. |
| `snaggletooth_c_abi` | — | A C11 program registered with `ctest` as `SnagAbi.ACProgramDrivesTheMachine`, built wherever the C API is: `snaggletooth.h` compiled by the platform's C compiler, linked against `snaggletooth_c`, and run. |

The library ships as source, and the C API as a shared library a build produces. Everything public in C++ is in the `snaggletooth` namespace under [`include/snaggletooth/`](../include/snaggletooth): the console in `snes/`, the audio unit in `apu/`, the main CPU core in `cpu/`, and `version.h`; the C API is the one header `snaggletooth.h` beside them. Nothing under `src/` or `tools/` is a public header.

## Build modes

One source tree supports three configurations:

1. **Standalone.** Configure the repository as the top-level project, as above. This builds the library, the C API, the tool libraries and command-line tools, the player, which needs the two submodules under [Requirements](#requirements), and the suite. It is the configuration the suite runs in on every push.
2. **As a subproject.** A program of your own adds the repository with `add_subdirectory` and links `snaggletooth::snaggletooth`. The suite, the tools and the player are off in this configuration, so a parent's `ctest` shows only the parent's tests, no GoogleTest is fetched, and neither SDL nor Dear ImGui is configured. The parent's warning settings are its own: warnings-as-errors is set on Snaggletooth's targets only.
3. **As a subproject, with the tools.** The subproject above with `SNAGGLETOOTH_BUILD_TOOLS` on: the parent links a tool library — the cartridge disassembler, the assemblers, the codecs — without the suite. The player follows only when `SNAGGLETOOTH_BUILD_PLAYER` is on as well, and Snaggles when `SNAGGLETOOTH_BUILD_SNAGGLES` is.

### Build options

| Option | Default | Effect |
|---|---|---|
| `SNAGGLETOOTH_BUILD_TESTS` | ON when top-level, OFF as a subproject | Build the suite. Fetches GoogleTest 1.14.0 at configure time. |
| `SNAGGLETOOTH_BUILD_TOOLS` | ON when top-level, OFF as a subproject | Build the tool libraries and the command-line tools. The suite needs the tool libraries, so it builds them whether or not this is on. |
| `SNAGGLETOOTH_BUILD_PLAYER` | ON when top-level, OFF as a subproject | Build the player, the GPU verify tool, the GPU suite and the panel's suite. Takes effect only when the tools are built too. A build that already defines `SDL3::SDL3` supplies it; otherwise the submodule under `third_party/sdl` is built statically, with the subsystems a window does not need switched off. Dear ImGui is built from the submodule under `third_party/imgui`; a configure without that checkout stops and names the command that fetches it. |
| `SNAGGLETOOTH_BUILD_SNAGGLES` | ON when top-level, OFF as a subproject | Build Snaggles, with what it runs — the tool libraries, `snes_render` and `snes_verify` — whether or not the tools are on, and the GPU and player suites when the suite is built. Needs SDL3 and Dear ImGui as the player does, and builds SDL with its file dialogs. On the Mac, `SNAGGLES_CODESIGN_IDENTITY` names the identity `Snaggles.app` is signed with; `-`, its default, signs ad hoc ([tools/snaggles/README.md](../tools/snaggles/README.md#building-it)). |
| `SNAGGLETOOTH_C_API` | ON when top-level, OFF as a subproject | Build the C API, the shared library `snaggletooth_c`, and, when the suite is built, its cases and its C program. Off, the static library is exactly as it is with it on. |
| `SNAGGLETOOTH_GPU_PPU` | ON | Compile the GPU PPU's three shader passes into the library for this platform's format, which needs the shader tools under [Requirements](#requirements). Off, the library carries no shader and a machine given a GPU device throws. The C API carries no shader either way. The player and Snaggles compile their own fitted picture's shaders, and need the tools, whatever this says. |
| `SNAGGLETOOTH_SPC700_VECTORS` | empty | See [The test data](#the-test-data). |
| `SNAGGLETOOTH_65816_VECTORS` | empty | See [The test data](#the-test-data). |
| `SNAGGLETOOTH_BLARGG_ROMS` | empty | See [The test data](#the-test-data). |
| `SNAGGLETOOTH_PPU_ROMS` | empty | See [The test data](#the-test-data). |
| `SNAGGLETOOTH_BOOT_ROM` | empty | See [The test data](#the-test-data). |

Set any of them at configure time, e.g. `cmake -B build -DSNAGGLETOOTH_BUILD_PLAYER=OFF`. When `ccache` is installed and Snaggletooth is top-level, compilation routes through it.

## Consuming the library

Vendor the repository into your tree — a git submodule at a path of your choosing works — add it as a subdirectory, and link the library target:

```cmake
add_subdirectory(third_party/snaggletooth)
target_link_libraries(your_program PRIVATE snaggletooth::snaggletooth)
```

That is the whole of the build side. The library's include directory and its C++20 requirement travel with the target. No option needs setting: the suite, the tools and the player are off in a parent build, and the library itself links nothing but the standard library and the platform's thread library — no SDL, no Dear ImGui, no PNG decoder, no test framework. The thread library is `Threads::Threads`, which the target carries to every program that links it; a machine starts a thread only when it is built with `SnesConfig::apuThread` or `SnesConfig::ppuThread` on ([snes-machine.md](snes-machine.md#the-audio-thread)).

### What the library is

The library is the console and its parts as values a program holds and drives. A machine is built from a configuration value, advanced by a cycle budget or one instruction at a time, and snapshotted and restored whole. What it produces reaches you through observers you set — stereo frames, each finished picture, each frame's timeline, every bus access, each change to the save window — and what you hand it is a controller state, a snapshot, or a place to write. It opens no window, no audio device and no file, and it keeps no clock: the program that links it owns time, I/O and the files, and decides what the machine's output becomes. The same machine run twice from the same state under the same inputs produces the same bytes, whether or not a host is reaching into it.

The pages under [docs/](README.md) describe each surface in full. The two that a program linking the library reads first are [snes-machine.md](snes-machine.md) for the console and [apu-machine.md](apu-machine.md) for the audio unit on its own.

### Driving the console

```cpp
#include "snaggletooth/snes/snes.h"

#include <cstdint>
#include <vector>

using namespace snaggletooth;

std::vector<std::uint8_t> cartridge = /* a cartridge image, without a copier's 512 bytes ahead of it */;
Snes machine(SnesConfig{.rom = cartridge, .region = Region::Ntsc});

// One NTSC frame of master cycles, then the audio the frame produced.
machine.run(357'368);
std::vector<StereoFrame> sound = machine.takeFrames();
```

The image is copied in, so the span it comes from need not outlive the call. Which map the cartridge uses is read from its header; `SnesConfig::map` names one outright, and `SnesConfig::saveRamBytes` overrides the header's save size. A cartridge dump that carries a copier header is not stripped for you: `readCopierHeader` in [snes-cartridge.md](snes-cartridge.md) says whether one is there and how long it is.

A picture arrives through a `FrameObserver` set with `setFrameObserver`, each finished frame as it completes, and a host that draws the picture itself takes each frame as the `PpuTimeline` it is drawn from through a `PpuTimelineObserver` set with `setPpuTimelineObserver` ([ppu.md](ppu.md#the-picture-as-a-timeline)), or hands the machine a GPU device through `SnesConfig::gpuPpu` and the core draws every frame on it with its own shader ([gpu-ppu.md](gpu-ppu.md)); a controller is plugged into a port, or pulled, with `setJoypad`, its buttons given whole; a snapshot is `state()`, a reference to the machine's own value, and goes back with `restore()`, and travels as bytes with `asBytes()` and `fromBytes()`. [snes-machine.md](snes-machine.md) covers each of these, the save observer that tells you when the battery save changed, and the host face — reading and writing any place the machine holds, answering an access before it takes effect, and calling a routine the cartridge holds.

### Driving the audio unit alone

The audio unit is a machine of its own, with no console around it:

```cpp
#include "snaggletooth/apu/apu.h"

snaggletooth::Apu apu;

const std::uint8_t program[] = {0xE8, 0x2A};  // MOV A,#$2A
apu.loadRam(0x0200, program);
apu.setPc(0x0200);
std::uint32_t cycles = apu.step();  // 2
```

An `.spc` dump becomes a running machine through the loader in the `snaggletooth_spc` tool library ([spc-rendering.md](spc-rendering.md)); the library alone carries the machine, not the file format.

### Consuming from C

A program written in C, or in a language that calls C, drives the console through `snaggletooth/snaggletooth.h` and links `snaggletooth_c`, a shared library that exports the header's `snag_` functions and nothing else. The C++ the library is written in stays inside it: the program needs a C compiler and the header, and nothing it links carries a C++ requirement.

In a parent build the C API is off by default; the parent turns it on and links the target, whose include directory travels with it:

```cmake
set(SNAGGLETOOTH_C_API ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/snaggletooth)
target_link_libraries(your_program PRIVATE snaggletooth::snaggletooth_c)
```

The build produces `libsnaggletooth_c.so` on Linux, `libsnaggletooth_c.dylib` on macOS and `snaggletooth_c.dll` with its import library on Windows, built from the core's own sources with the code the C functions never reach left out and no local symbols. Built with GCC, the C++ runtime is linked into it, so the one file is the whole library; built with Clang on Linux or macOS, it runs on the system's C++ runtime; built with Visual C++, on the runtime the build used. On macOS, GCC adds four helpers of its runtime to the exports of every library it links, and this one carries them beside the `snag_` functions: `__emutls_get_address`, `__emutls_register_common`, `__gcc_nested_func_ptr_created` and `__gcc_nested_func_ptr_deleted`. A program that runs it from elsewhere ships the file beside it or where the platform's loader looks.

The C API is a surface over the console: building a machine, running it, its controllers, its picture, its audio, its save and its state as bytes; reaching into its memory and registers; the bus, instruction and audio callbacks; answering an access, standing in for a routine and calling into the guest; and the cartridge header, the board and the copier header. The timeline observer, the GPU device and the two standalone components are the C++ API's. [c-api.md](c-api.md) describes the surface, its statuses and its rules, with a complete program.

### Linking a tool library

A program that wants a tool's capability in process — disassembling a cartridge, assembling source, reading a tile sheet back into bytes — turns the tools on and links the library the tool is a `main` over:

```cmake
set(SNAGGLETOOTH_BUILD_TOOLS ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/snaggletooth)
target_link_libraries(your_program PRIVATE snaggletooth_rom)   # the cartridge disassembler and verifier
```

The tool libraries' headers are under [`tools/`](../tools) beside their sources, on the include path each target carries. Which library carries which capability, and the page that documents it, is the table in [tools/README.md](../tools/README.md). The tool libraries are not held to the same stability as the public headers: their surfaces are documented in place and each page's "Stability" section says how settled it is.

## Versioning

`snaggletooth::version()`, declared in `snaggletooth/version.h`, returns the library's version as a `std::string_view` in `"major.minor.patch"` form — `"0.9.0"` today. The view refers to static storage and is valid for the life of the process. It is an identity a program can log or display and carries no behavior. The status of each component sits in the [project README](../README.md#what-is-built), which is where "what does this build do" is answered.

## Dependencies

- **[SDL3](https://github.com/libsdl-org/SDL)** — the window, the audio device, the controllers and the GPU device of the player, and nothing else. A submodule at `third_party/sdl/`, pinned to release 3.4.16, built statically with `SDL_SHARED` off and the camera, haptic, power and dialog subsystems off. A parent build that already defines `SDL3::SDL3` supplies its own and the submodule is left unconfigured. The library never links it. zlib license.
- **[Dear ImGui](https://github.com/ocornut/imgui)** — the panel the player draws over the picture while the game is stopped or the disassembly closes, and nothing else. A submodule at `third_party/imgui/`, pinned to release v1.93.0; its core and its three SDL backends — the events, SDL's renderer and SDL's GPU API — are built statically into the player as two targets with system includes, so their warnings are their own, and its demo and its other backends are not compiled. Only the player's block of the build looks for it: a configure of the player without the checkout stops and names the command that fetches it, and a build with the player or the tools off never looks. The library never links it. MIT license.
- **[lodepng](https://github.com/lvandeve/lodepng)** — the PNG encoder and decoder behind the tile-sheet codec in the tool libraries. Vendored as single-file source at `third_party/lodepng/`, built as its own static target with a system include so its warnings are its own, and linked privately into `snaggletooth_formats`; no lodepng symbol reaches a header of this project. The library never links it. zlib license.
- **[zstd](https://facebook.github.io/zstd/)** — the compressor and decompressor a tree's run records are written and read through. Vendored as the release 1.5.7 library sources at `third_party/zstd/`, built from them on every platform as its own static C target, single- threaded and without its x86 assembly, with a system include so its warnings are its own, and linked privately into `snaggletooth_rom`; no zstd symbol reaches a header of this project. The library never links it. BSD license: a binary distribution of the tools reproduces its notice ([third_party/zstd/README.md](../third_party/zstd/README.md)).
- **[GoogleTest](https://github.com/google/googletest)** — fetched at configure time, version 1.14.0, only when `SNAGGLETOOTH_BUILD_TESTS` is on. Never part of the library or the tools.

A program that links the library alone ships the library's own objects, the standard library and the platform's thread library. There is no runtime dependency to install.

## The test data

Three bodies of third-party reference data and two kinds of third-party image are never vendored. The tests that use them register and skip, with a visible reason, until they are pointed at a local copy; `ctest` then reports them as skipped rather than passed.

| Option | Points at |
|---|---|
| `SNAGGLETOOTH_SPC700_VECTORS` | the SingleStepTests SPC700 `v1` directory |
| `SNAGGLETOOTH_65816_VECTORS` | the SingleStepTests 65816 `v1` directory |
| `SNAGGLETOOTH_BLARGG_ROMS` | a directory holding the four Blargg SPC test ROMs, searched recursively |
| `SNAGGLETOOTH_PPU_ROMS` | a directory holding the PPU test cartridges, searched recursively |
| `SNAGGLETOOTH_BOOT_ROM` | a 64-byte audio boot ROM you hold your own dump of |

```sh
cmake -B build -DSNAGGLETOOTH_65816_VECTORS=/path/to/65816/v1 \
               -DSNAGGLETOOTH_SPC700_VECTORS=/path/to/spc700/v1 \
               -DSNAGGLETOOTH_BLARGG_ROMS=/path/to/blargg
```

Without a boot ROM the acceptance tests boot on the built-in upload program and assert its outcome. Setting `SNAGGLETOOTH_REQUIRE_65816_VECTORS`, `SNAGGLETOOTH_REQUIRE_VECTORS`, `SNAGGLETOOTH_REQUIRE_BLARGG_ROMS` or `SNAGGLETOOTH_REQUIRE_PPU_ROMS` in the environment `ctest` runs under turns the matching skip into a failure, which is how a build that is meant to have the data is kept from passing without it.

## License

Snaggletooth is MIT licensed — see [LICENSE](../LICENSE) at the repository root. Vendored dependencies retain their own licenses.
