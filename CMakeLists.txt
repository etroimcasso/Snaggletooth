cmake_minimum_required(VERSION 3.24)

project(Snaggletooth VERSION 0.9.0 LANGUAGES CXX)

# A build is optimized by default: an empty CMAKE_BUILD_TYPE (CMake's default when nothing
# supplies one) would produce an unoptimized, unstripped library. Multi-config generators
# ignore this and select the configuration at build time.
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Route compilation through ccache when it is installed, so warm rebuilds on a
# persistent runner (or a developer's machine) are fast. A no-op when absent.
if(PROJECT_IS_TOP_LEVEL)
  find_program(CCACHE_PROGRAM ccache)
  if(CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
  endif()
endif()

# On by default when Snaggletooth is the top-level project; off when it is vendored into a
# parent build (the parent runs its own suite). Override with -DSNAGGLETOOTH_BUILD_TESTS=ON/OFF.
option(SNAGGLETOOTH_BUILD_TESTS "Build the test suite" ${PROJECT_IS_TOP_LEVEL})

# On by default when Snaggletooth is the top-level project; off when it is vendored into a
# parent build. A parent build sets it on to link the tool libraries and command-line tools
# without the test suite. Override with -DSNAGGLETOOTH_BUILD_TOOLS=ON/OFF.
option(SNAGGLETOOTH_BUILD_TOOLS "Build the tool libraries and command-line tools" ${PROJECT_IS_TOP_LEVEL})

# The player shows a running cartridge in a window, which is the one thing here that needs
# SDL and Dear ImGui. It follows the tools, and switching it off leaves everything else — and
# the library, which links neither — exactly as it was.
option(SNAGGLETOOTH_BUILD_PLAYER "Build the player, which needs SDL3 and Dear ImGui" ${PROJECT_IS_TOP_LEVEL})

# Snaggles is the emulator: the player's run with menus, settings and recent games around it.
# It needs SDL3 and Dear ImGui and stands apart from the other switches: on alone, it builds
# Snaggles and what it runs — the tool libraries, snes_render and snes_verify — and nothing
# else. Build only it with -DSNAGGLETOOTH_BUILD_SNAGGLES=ON and the others OFF.
option(SNAGGLETOOTH_BUILD_SNAGGLES "Build Snaggles, the emulator, which needs SDL3 and Dear ImGui" ${PROJECT_IS_TOP_LEVEL})
# Snaggles's menu bar on the Mac is AppKit's, written in Objective-C++. The language is enabled
# here, before any subdirectory is added, so every directory of the build knows it.
if(APPLE AND SNAGGLETOOTH_BUILD_SNAGGLES)
  enable_language(OBJCXX)
endif()

# The GPU PPU's compute shader (shaders/ppu_*.comp.hlsl, three passes) is compiled at build time for this
# platform's shader format and carried in the library, so a host that hands the machine a
# GPU device (SnesConfig::gpuPpu) gets the picture drawn there. It needs the shader tools
# shaders/SnaggletoothShaders.cmake finds; switching it off builds the library without the
# shader, and a machine given a device then throws.
option(SNAGGLETOOTH_GPU_PPU "Compile the GPU PPU's shader into the library (needs the shader tools)" ON)

# The C API (include/snaggletooth/snaggletooth.h) is a shared library, snaggletooth_c, built over
# the core for a program written in C or a language that calls C. On by default when Snaggletooth
# is the top-level project; off when it is vendored into a parent build, which asks for it with
# -DSNAGGLETOOTH_C_API=ON. Switching it off leaves the static library exactly as it was.
option(SNAGGLETOOTH_C_API "Build the C API, a shared library over the core" ${PROJECT_IS_TOP_LEVEL})

# The core's sources: the core's objects below, which the static library archives, and the C
# API's shared library, which compiles them a second time.
set(SNAGGLETOOTH_CORE_SOURCES
  src/version.cpp
  src/cpu65816.cpp
  src/spc700.cpp
  src/apu.cpp
  src/dsp.cpp
  src/cartridge.cpp
  src/snes.cpp
  src/snes_dma.cpp
  src/snes_ipl_stub.cpp
  src/ppu.cpp
  src/ppu_timeline.cpp
  src/gpu_ppu.cpp
  src/upd77c25.cpp
)
# The core's objects, compiled once: the static library below archives them, and the
# player and Snaggles link them directly, ahead of their own objects, so the core's code
# keeps its place in each program whatever the program's own code does.
add_library(snaggletooth_core_objects OBJECT ${SNAGGLETOOTH_CORE_SOURCES})
# The library a program of your own links: the core's objects as one archive. Its
# requirements — the headers, C++20, the thread library — are what a consumer binds to.
add_library(snaggletooth STATIC $<TARGET_OBJECTS:snaggletooth_core_objects>)
set_target_properties(snaggletooth PROPERTIES LINKER_LANGUAGE CXX)
add_library(snaggletooth::snaggletooth ALIAS snaggletooth)

target_compile_features(snaggletooth_core_objects PUBLIC cxx_std_20)
set_target_properties(snaggletooth_core_objects PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(snaggletooth_core_objects PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_compile_features(snaggletooth PUBLIC cxx_std_20)
target_include_directories(snaggletooth PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
if(SNAGGLETOOTH_GPU_PPU)
  include(shaders/SnaggletoothShaders.cmake)
  snaggletooth_find_shader_tools()
  # The three passes, each with the bindings its file declares.
  snaggletooth_compile_shader(snaggletooth_core_objects STEM ppu_sprites.comp
    SRC "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ppu_sprites.comp.hlsl" STAGE comp
    INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/shaders" READONLY_BUFFERS 1)
  snaggletooth_compile_shader(snaggletooth_core_objects STEM ppu_tiles.comp
    SRC "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ppu_tiles.comp.hlsl" STAGE comp
    INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/shaders" READONLY_BUFFERS 1)
  snaggletooth_compile_shader(snaggletooth_core_objects STEM ppu_pixels.comp
    SRC "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ppu_pixels.comp.hlsl" STAGE comp
    INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/shaders" UNIFORMS 1 READONLY_BUFFERS 1 READWRITE_TEXTURES 1)
  target_compile_definitions(snaggletooth_core_objects PRIVATE SNAGGLETOOTH_GPU_PPU=1)
endif()
# A machine built with SnesConfig::apuThread on runs the audio unit's cycles on a thread it
# owns, so the library links the platform's thread library, and so does everything that links it.
find_package(Threads REQUIRED)
target_link_libraries(snaggletooth PUBLIC Threads::Threads)

# Warnings are errors on Snaggletooth's own targets only — never imposed on a parent build or
# on fetched dependencies.
if(MSVC)
  target_compile_options(snaggletooth_core_objects PRIVATE /W4 /WX)
else()
  target_compile_options(snaggletooth_core_objects PRIVATE -Wall -Wextra -Werror)
endif()

# The C API: the core's sources compiled again, position-independent, with the C surface over
# them, into one shared library that exports the snag_ symbols and nothing else. The C++ it is
# written in is the target's own and reaches no consumer, which needs only a C compiler and the
# header. GCC's C++ runtime is linked into it, so the one file is the whole library; on Windows it
# runs on the Visual C++ runtime the build used. The shader is not compiled in, so a machine built
# through the C API draws on the CPU. The surface's sources are under src/c_api/, one a part of
# the surface, over a private header holding the handle and the adapters.
if(SNAGGLETOOTH_C_API)
  enable_language(C)
  add_library(snaggletooth_c SHARED ${SNAGGLETOOTH_CORE_SOURCES} src/c_api/console.cpp
    src/c_api/memory.cpp src/c_api/cartridge.cpp src/c_api/observers.cpp src/c_api/watchers.cpp)
  add_library(snaggletooth::snaggletooth_c ALIAS snaggletooth_c)
  target_compile_features(snaggletooth_c PRIVATE cxx_std_20)
  set_target_properties(snaggletooth_c PROPERTIES
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
  target_include_directories(snaggletooth_c PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
  target_compile_definitions(snaggletooth_c PRIVATE SNAG_BUILD)
  target_link_libraries(snaggletooth_c PRIVATE Threads::Threads)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # The runtime's own symbols stay inside the library, so the snag_ functions are its only
    # exports there too: Apple's linker is given the snag_ names to export, GNU ld told to export
    # nothing from the archives it links. On macOS GCC's driver adds four helpers of its runtime
    # to the exports of every library it links: __emutls_get_address, __emutls_register_common,
    # __gcc_nested_func_ptr_created and __gcc_nested_func_ptr_deleted.
    target_link_options(snaggletooth_c PRIVATE -static-libstdc++ -static-libgcc)
    if(APPLE)
      target_link_options(snaggletooth_c PRIVATE "-Wl,-exported_symbol,_snag_*")
    else()
      target_link_options(snaggletooth_c PRIVATE -Wl,--exclude-libs,ALL)
    endif()
  endif()
  # Outside a debug build the library drops the code nothing reaches from the snag_ functions and
  # carries no local symbols. MSVC's release link already drops unreferenced code and keeps its
  # symbols in a separate file.
  if(APPLE)
    target_link_options(snaggletooth_c PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,-dead_strip -Wl,-x>)
  elseif(NOT MSVC)
    target_compile_options(snaggletooth_c PRIVATE
      $<$<NOT:$<CONFIG:Debug>>:-ffunction-sections -fdata-sections>)
    target_link_options(snaggletooth_c PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,--gc-sections -s>)
  endif()
  if(MSVC)
    target_compile_options(snaggletooth_c PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_c PRIVATE -Wall -Wextra -Werror)
  endif()
endif()

# The .spc tooling — the loader, the WAV writer, and the spc_render command-line
# renderer. A small static helper carries the loader and writer so the CLI and the
# tests both link them. Built when the tools are on — the default for a top-level
# build — or whenever the tests are on, which need them; a parent build that vendors
# the library gets none of them unless it asks with SNAGGLETOOTH_BUILD_TOOLS. Snaggles
# needs the libraries, snes_render and snes_verify, so with it on those are built too;
# every other command follows the tools and the tests alone.
if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS OR SNAGGLETOOTH_BUILD_SNAGGLES)
  add_library(snaggletooth_spc STATIC
    tools/spc/spc_loader.cpp
    tools/spc/wav_writer.cpp
  )
  target_link_libraries(snaggletooth_spc PUBLIC snaggletooth::snaggletooth)
  target_include_directories(snaggletooth_spc PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  target_compile_features(snaggletooth_spc PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_spc PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_spc PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_spc PRIVATE -Wall -Wextra -Werror)
  endif()

  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(spc_render tools/spc/spc_render_main.cpp)
    target_link_libraries(spc_render PRIVATE snaggletooth_spc)
    if(MSVC)
      target_compile_options(spc_render PRIVATE /W4 /WX)
    else()
      target_compile_options(spc_render PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  # rom_render renders a cartridge instead of an .spc image: it boots the whole
  # machine, so the audio carries the command stream the game's own code sends its
  # sound driver. It shares the WAV writer with spc_render.
  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(rom_render tools/rom/rom_render_main.cpp)
    target_link_libraries(rom_render PRIVATE snaggletooth_spc)
    if(MSVC)
      target_compile_options(rom_render PRIVATE /W4 /WX)
    else()
      target_compile_options(rom_render PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  # The video writer — the machine's pictures as an uncompressed AVI, hand-written
  # the way the WAV writer is, so a recording is exactly what the machine drove and
  # no encoder is linked in. The player records with it and the suite pins its bytes.
  add_library(snaggletooth_video STATIC
    tools/video/avi_writer.cpp
  )
  target_link_libraries(snaggletooth_video PUBLIC snaggletooth::snaggletooth)
  target_include_directories(snaggletooth_video PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  target_compile_features(snaggletooth_video PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_video PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_video PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_video PRIVATE -Wall -Wextra -Werror)
  endif()

  # The disassembly framework — the tracer and the renderer, which do not depend on
  # which chip the bytes are for. Each chip's disassembler is a backend over it.
  add_library(snaggletooth_disasm STATIC
    tools/disasm/disasm.cpp
  )
  target_include_directories(snaggletooth_disasm PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  target_compile_features(snaggletooth_disasm PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_disasm PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_disasm PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_disasm PRIVATE -Wall -Wextra -Werror)
  endif()

  # The assembler — the common layer of the assembly language, which does not
  # depend on which chip the code is for: lines, numbers, symbols, expressions,
  # ORG and the data directives, the two passes, the diagnostics. Each chip's
  # assembler is a dialect over it, beside that chip's disassembler, built from
  # the same instruction table. The shared command-line shape lives here too.
  add_library(snaggletooth_assembler STATIC
    tools/assembler/assembler.cpp
    tools/assembler/asm_main.cpp
  )
  target_include_directories(snaggletooth_assembler PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  # The command-line assemblers include an asset back through the encoding
  # reader, so an edited tile sheet or table assembles as its bytes.
  target_link_libraries(snaggletooth_assembler PRIVATE snaggletooth_formats)
  target_compile_features(snaggletooth_assembler PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_assembler PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_assembler PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_assembler PRIVATE -Wall -Wextra -Werror)
  endif()

  # lodepng, vendored under third_party/lodepng, is the PNG encoder and decoder the
  # tile codec reads and writes through. It is built as its own static library with
  # a SYSTEM include so its warnings are not the toolkit's, and it is linked
  # privately into the codec library so no lodepng symbol reaches a toolkit header.
  add_library(snaggletooth_lodepng STATIC third_party/lodepng/lodepng.cpp)
  target_include_directories(snaggletooth_lodepng SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/lodepng>
  )
  target_compile_features(snaggletooth_lodepng PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_lodepng PROPERTIES CXX_EXTENSIONS OFF)

  # zstd, vendored under third_party/zstd, is the compressor and decompressor a
  # tree's run records are written and read through. It is built from those sources
  # on every platform, single-threaded and without its x86 assembly, so a record's
  # bytes are the same wherever they are written; as its own static C library with
  # a SYSTEM include so its warnings are not the toolkit's; and linked privately into
  # the cartridge library so no zstd symbol reaches a toolkit header.
  enable_language(C)
  file(GLOB SNAGGLETOOTH_ZSTD_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/zstd/lib/common/*.c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/zstd/lib/compress/*.c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/zstd/lib/decompress/*.c)
  add_library(snaggletooth_zstd STATIC ${SNAGGLETOOTH_ZSTD_SOURCES})
  target_compile_definitions(snaggletooth_zstd PRIVATE ZSTD_DISABLE_ASM)
  target_include_directories(snaggletooth_zstd SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/zstd/lib>
  )

  # The asset codecs — the tile sheet, the palette, the tilemap, the OAM and HDMA
  # tables, the WAV of a BRR sample, and the reader that turns an included asset
  # back into the SNES bytes it was made from. Its own library over the standard
  # library, lodepng, the machine's BRR decoder and the .spc tooling's WAV writer,
  # so a tool that writes a tree and a tool that assembles one share one set of
  # codecs.
  add_library(snaggletooth_formats STATIC
    tools/formats/png.cpp
    tools/formats/tiles.cpp
    tools/formats/text.cpp
    tools/formats/palette.cpp
    tools/formats/tilemap.cpp
    tools/formats/oam.cpp
    tools/formats/hdma.cpp
    tools/formats/brr.cpp
    tools/formats/reader.cpp
  )
  target_link_libraries(snaggletooth_formats PRIVATE snaggletooth_lodepng snaggletooth_spc)
  target_include_directories(snaggletooth_formats PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  target_compile_features(snaggletooth_formats PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_formats PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_formats PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_formats PRIVATE -Wall -Wextra -Werror)
  endif()

  # The SPC700 tooling — the disassembler and the assembler. Separate from the .spc
  # tooling above because that reads a file format and this reads the instruction
  # set; the test tree already draws the same line between tests/spc and
  # tests/spc700. The disassembler is the SPC700 backend over the framework, and it
  # links the library because it measures each opcode's cost by running the
  # interpreter rather than carrying a table beside it. The assembler is the
  # dialect over the assembler library, the inverse of the backend over the same
  # table.
  add_library(snaggletooth_spc700 STATIC
    tools/spc700/spc700_disasm.cpp
    tools/spc700/spc700_asm.cpp
  )
  target_link_libraries(snaggletooth_spc700 PUBLIC
    snaggletooth::snaggletooth snaggletooth_disasm snaggletooth_assembler)
  target_include_directories(snaggletooth_spc700 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools/spc700>
  )
  target_compile_features(snaggletooth_spc700 PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_spc700 PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_spc700 PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_spc700 PRIVATE -Wall -Wextra -Werror)
  endif()

  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(spc700_disasm tools/spc700/spc700_disasm_main.cpp)
    target_link_libraries(spc700_disasm PRIVATE snaggletooth_spc700)
    if(MSVC)
      target_compile_options(spc700_disasm PRIVATE /W4 /WX)
    else()
      target_compile_options(spc700_disasm PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(spc700_asm tools/spc700/spc700_asm_main.cpp)
    target_link_libraries(spc700_asm PRIVATE snaggletooth_spc700)
    if(MSVC)
      target_compile_options(spc700_asm PRIVATE /W4 /WX)
    else()
      target_compile_options(spc700_asm PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  # The 65816 tooling — the main CPU's disassembler and assembler. The
  # disassembler is the 65816 backend over the framework, and links the library
  # for the same reason the SPC700 one does: every opcode's cost is measured by
  # running the core, under each setting of the mode flags, rather than carried in
  # a table beside it. The assembler is the dialect over the assembler library,
  # following the register widths through the same function the backend does.
  add_library(snaggletooth_cpu65816 STATIC
    tools/cpu65816/cpu65816_disasm.cpp
    tools/cpu65816/cpu65816_asm.cpp
  )
  target_link_libraries(snaggletooth_cpu65816 PUBLIC
    snaggletooth::snaggletooth snaggletooth_disasm snaggletooth_assembler)
  target_include_directories(snaggletooth_cpu65816 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools/cpu65816>
  )
  target_compile_features(snaggletooth_cpu65816 PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_cpu65816 PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_cpu65816 PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_cpu65816 PRIVATE -Wall -Wextra -Werror)
  endif()

  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(cpu65816_disasm tools/cpu65816/cpu65816_disasm_main.cpp)
    target_link_libraries(cpu65816_disasm PRIVATE snaggletooth_cpu65816)
    if(MSVC)
      target_compile_options(cpu65816_disasm PRIVATE /W4 /WX)
    else()
      target_compile_options(cpu65816_disasm PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(cpu65816_asm tools/cpu65816/cpu65816_asm_main.cpp)
    target_link_libraries(cpu65816_asm PRIVATE snaggletooth_cpu65816)
    if(MSVC)
      target_compile_options(cpu65816_asm PRIVATE /W4 /WX)
    else()
      target_compile_options(cpu65816_asm PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  # The intermediate representation — a program as its meaning, with no bytes in
  # it: the model, the two lifts from a listing (the only consumers of bytes: the
  # 65816's and the SPC700's), the two interpreters that run the effects and
  # nothing else, the text form for reading, and the renderer that writes SNES
  # assembly from the instruction layer. The lifts link the two backends because
  # each reads a listing and its measured cycle table; the renderer links the
  # 65816's for the opcode table and the mode tracker it shares with the
  # assembler; the interpreters' own translation units include neither.
  add_library(snaggletooth_ir STATIC
    tools/ir/cpu65816_lift.cpp
    tools/ir/spc700_lift.cpp
    tools/ir/ir_interpret.cpp
    tools/ir/ir_interpret_spc700.cpp
    tools/ir/ir_render.cpp
    tools/ir/ir_text.cpp
    tools/ir/ir_dataflow.cpp
  )
  target_link_libraries(snaggletooth_ir PUBLIC snaggletooth_cpu65816 snaggletooth_spc700)
  target_include_directories(snaggletooth_ir PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  target_compile_features(snaggletooth_ir PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_ir PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_ir PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_ir PRIVATE -Wall -Wextra -Werror)
  endif()

  # The cartridge side of the toolkit — the entry points a header names, which
  # disassembler owns each part of the bus, the whole-cartridge disassembly that
  # traces across banks and writes a source tree, and the verification that
  # assembles the tree back and compares it with the image. It reads the
  # cartridge through the library's own header functions, so a tool and the
  # machine agree on every byte, and it links both chip backends because a
  # cartridge carries both chips' programs: the main CPU's in its banks, the
  # audio CPU's uploaded at boot. It links the representation because the bank
  # files are rendered from it.
  # The back end of the cartridge toolkit — the manifest read back, and the bank
  # files rendered from the program file and the manifest. Its own target,
  # below the disassembler, because a tree's source must come from the program
  # file and from nowhere else: this library links the representation, the
  # 65816 backend, the listing types and the cartridge map, and nothing that can
  # trace a cartridge, run one or lift one. `snes_render` links this and only
  # this, so a bank file it writes can only have been rendered from the file.
  add_library(snaggletooth_rom_render STATIC
    tools/rom/rom_manifest.cpp
    tools/rom/rom_render.cpp
  )
  target_link_libraries(snaggletooth_rom_render PUBLIC
    snaggletooth::snaggletooth snaggletooth_disasm snaggletooth_cpu65816 snaggletooth_spc700
    snaggletooth_ir)
  target_include_directories(snaggletooth_rom_render PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  target_compile_features(snaggletooth_rom_render PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_rom_render PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_rom_render PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_rom_render PRIVATE -Wall -Wextra -Werror)
  endif()

  add_executable(snes_render tools/rom/snes_render_main.cpp)
  target_link_libraries(snes_render PRIVATE snaggletooth_rom_render)
  if(MSVC)
    target_compile_options(snes_render PRIVATE /W4 /WX)
  else()
    target_compile_options(snes_render PRIVATE -Wall -Wextra -Werror)
  endif()

  add_library(snaggletooth_rom STATIC
    tools/rom/cartridge_entries.cpp
    tools/rom/input_script.cpp
    tools/rom/rom_buffer.cpp
    tools/rom/rom_buffered_run.cpp
    tools/rom/rom_byte_origins.cpp
    tools/rom/rom_disasm.cpp
    tools/rom/rom_enumerate.cpp
    tools/rom/rom_facts.cpp
    tools/rom/rom_observe.cpp
    tools/rom/rom_record.cpp
    tools/rom/rom_verify.cpp
  )
  target_link_libraries(snaggletooth_rom PUBLIC
    snaggletooth::snaggletooth snaggletooth_disasm snaggletooth_cpu65816 snaggletooth_spc700
    snaggletooth_ir snaggletooth_ir_lockstep snaggletooth_ir_provenance snaggletooth_rom_render)
  # The codecs: the disassembler writes a lifted file in its form, and the
  # verifier reads one back through the encoding reader.
  target_link_libraries(snaggletooth_rom PRIVATE snaggletooth_formats)
  # The run records are zstd files: the cartridge library writes and reads them
  # through zstd.
  target_link_libraries(snaggletooth_rom PRIVATE snaggletooth_zstd)
  target_include_directories(snaggletooth_rom PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
  )
  target_compile_features(snaggletooth_rom PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_rom PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_rom PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_rom PRIVATE -Wall -Wextra -Werror)
  endif()

  # The pad library — turning what a person holds into what a controller port holds.
  # It opens no device and makes no windowing-library call, so it builds and is tested
  # wherever the suite is, whether or not the player itself is being built.
  add_library(snaggletooth_player_pads STATIC
    tools/player/pads.cpp
    tools/player/pad_config.cpp
  )
  # The shipped configuration is embedded as the built-in default, read at configure
  # time so the file and the default cannot say different things. Editing the file
  # re-configures; nothing generated is committed.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/player/default.snagpad")
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tools/player/default.snagpad" SNAGGLETOOTH_DEFAULT_SNAGPAD)
  file(CONFIGURE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/player/default_snagpad.h"
    CONTENT "#pragma once

// The shipped tools/player/default.snagpad, as the text the player parses when it is
// handed no configuration of its own. Written at configure time from that file, so
// the two are one thing.

namespace snaggletooth::player {

inline constexpr const char* kDefaultPadConfig = R\"SNAGPAD(${SNAGGLETOOTH_DEFAULT_SNAGPAD})SNAGPAD\";

}  // namespace snaggletooth::player
"
    NEWLINE_STYLE LF)

  target_link_libraries(snaggletooth_player_pads PUBLIC snaggletooth_rom)
  target_include_directories(snaggletooth_player_pads PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>)
  target_compile_features(snaggletooth_player_pads PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_player_pads PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_player_pads PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_player_pads PRIVATE -Wall -Wextra -Werror)
  endif()

  # The lockstep — the interpreter held to one step of the machine: the observer
  # that collects a step, the bus that answers the interpreter with what the
  # machine read and checks every access, and the register and cycle checks
  # after. Its own target because it links the machine, which the representation
  # does not, and because two things drive it: the differential below, and the
  # cartridge tools' observed run, which lifts what the CPU executes from its own
  # fetches and holds it to the same check.
  add_library(snaggletooth_ir_lockstep STATIC
    tools/ir/ir_lockstep.cpp
  )
  target_link_libraries(snaggletooth_ir_lockstep PUBLIC snaggletooth_ir snaggletooth::snaggletooth)
  target_compile_features(snaggletooth_ir_lockstep PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_ir_lockstep PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_ir_lockstep PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_ir_lockstep PRIVATE -Wall -Wextra -Werror)
  endif()

  # The differential — a recorded run replayed on the machine beside the
  # interpreter. Its own target because it links the cartridge tools for the run
  # it replays, and the cartridge tools link the representation for the files
  # they render.
  # The provenance shadow: the origin beside every value the interpreter
  # computes and the shadow of work RAM, read by the observed run. It links the
  # representation and the machine's cartridge map, nothing else.
  add_library(snaggletooth_ir_provenance STATIC
    tools/ir/ir_provenance.cpp
  )
  target_link_libraries(snaggletooth_ir_provenance PUBLIC snaggletooth_ir snaggletooth::snaggletooth)
  target_compile_features(snaggletooth_ir_provenance PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_ir_provenance PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_ir_provenance PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_ir_provenance PRIVATE -Wall -Wextra -Werror)
  endif()

  add_library(snaggletooth_ir_differential STATIC
    tools/ir/ir_differential.cpp
  )
  target_link_libraries(snaggletooth_ir_differential PUBLIC snaggletooth_ir_lockstep snaggletooth_rom)
  target_compile_features(snaggletooth_ir_differential PUBLIC cxx_std_20)
  set_target_properties(snaggletooth_ir_differential PROPERTIES CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(snaggletooth_ir_differential PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_ir_differential PRIVATE -Wall -Wextra -Werror)
  endif()

  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(snes_differential tools/ir/snes_differential_main.cpp)
    target_link_libraries(snes_differential PRIVATE snaggletooth_ir_differential)
    if(MSVC)
      target_compile_options(snes_differential PRIVATE /W4 /WX)
    else()
      target_compile_options(snes_differential PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  # `snes_lift` links the representation alone: it reads a program file back
  # and prints it, and cannot trace a cartridge.
  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(snes_lift tools/ir/snes_lift_main.cpp)
    target_link_libraries(snes_lift PRIVATE snaggletooth_ir)
    if(MSVC)
      target_compile_options(snes_lift PRIVATE /W4 /WX)
    else()
      target_compile_options(snes_lift PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  # The example cartridges — the images the tests read and the documentation's
  # examples are produced from, written to disk by one command. Header-only
  # beside it, on the same include path as the other tools.
  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(snes_examples tools/examples/snes_examples_main.cpp)
    target_include_directories(snes_examples PRIVATE
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tools>
    )
    target_compile_features(snes_examples PRIVATE cxx_std_20)
    set_target_properties(snes_examples PROPERTIES CXX_EXTENSIONS OFF)
    if(MSVC)
      target_compile_options(snes_examples PRIVATE /W4 /WX)
    else()
      target_compile_options(snes_examples PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  if(SNAGGLETOOTH_BUILD_TOOLS OR SNAGGLETOOTH_BUILD_TESTS)
    add_executable(snes_disasm tools/rom/snes_disasm_main.cpp)
    target_link_libraries(snes_disasm PRIVATE snaggletooth_rom)
    if(MSVC)
      target_compile_options(snes_disasm PRIVATE /W4 /WX)
    else()
      target_compile_options(snes_disasm PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  add_executable(snes_verify tools/rom/snes_verify_main.cpp)
  target_link_libraries(snes_verify PRIVATE snaggletooth_rom)
  if(MSVC)
    target_compile_options(snes_verify PRIVATE /W4 /WX)
  else()
    target_compile_options(snes_verify PRIVATE -Wall -Wextra -Werror)
  endif()
endif()

# The player — a window showing a cartridge as it runs, recording the same run — the GPU
# PPU's verify tool, and Snaggles. With the GPU suite and the panel's suite, they are the only
# targets that touch SDL or Dear ImGui, and they need the tool libraries as well: the player
# and the verify tool follow the player's switch and the tools', and Snaggles its own.
if((SNAGGLETOOTH_BUILD_PLAYER AND SNAGGLETOOTH_BUILD_TOOLS) OR SNAGGLETOOTH_BUILD_SNAGGLES)
  # A parent build that already has SDL supplies it; otherwise the pinned submodule is
  # built from source, statically, with the subsystems a window does not need switched off.
  # Added SYSTEM so SDL's headers are not held to this project's warning bar.
  if(NOT TARGET SDL3::SDL3)
    set(SDL_SHARED       OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC       ON  CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_AUDIO        ON  CACHE BOOL "" FORCE)  # the player puts the run's sound out as it runs
    set(SDL_CAMERA       OFF CACHE BOOL "" FORCE)
    set(SDL_HAPTIC       OFF CACHE BOOL "" FORCE)
    set(SDL_JOYSTICK     ON  CACHE BOOL "" FORCE)  # the gamepad API a live run reads its pads through
    set(SDL_POWER        OFF CACHE BOOL "" FORCE)
    # Snaggles's file and folder choosers are the system's, through SDL's dialog API.
    set(SDL_DIALOG       ${SNAGGLETOOTH_BUILD_SNAGGLES} CACHE BOOL "" FORCE)
    add_subdirectory(third_party/sdl EXCLUDE_FROM_ALL SYSTEM)
  endif()

  # The panel the player draws over the picture is Dear ImGui's, built from the pinned
  # submodule. Only this block looks for it, so a build without the player needs no checkout
  # of it; a build of the player without one stops here and says how to fetch it.
  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/imgui.h")
    message(FATAL_ERROR
      "The player and Snaggles draw with Dear ImGui, and third_party/imgui is empty. Fetch it with\n"
      "  git submodule update --init third_party/imgui\n"
      "or configure without either: -DSNAGGLETOOTH_BUILD_PLAYER=OFF -DSNAGGLETOOTH_BUILD_SNAGGLES=OFF")
  endif()
  # Dear ImGui's core, which draws with no backend, and its three backends over SDL: the
  # events, SDL's renderer and SDL's GPU API. Its demo and its other backends are not
  # compiled, and neither library is held to this project's warning bar.
  add_library(snaggletooth_imgui STATIC
    third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp)
  target_include_directories(snaggletooth_imgui SYSTEM PUBLIC third_party/imgui)
  target_compile_features(snaggletooth_imgui PUBLIC cxx_std_20)
  add_library(snaggletooth_imgui_sdl STATIC
    third_party/imgui/backends/imgui_impl_sdl3.cpp
    third_party/imgui/backends/imgui_impl_sdlrenderer3.cpp
    third_party/imgui/backends/imgui_impl_sdlgpu3.cpp)
  target_include_directories(snaggletooth_imgui_sdl SYSTEM PUBLIC third_party/imgui/backends)
  target_link_libraries(snaggletooth_imgui_sdl PUBLIC snaggletooth_imgui SDL3::SDL3)

  # The fitted picture: the two draws that fit the picture to a window of any size on a GPU
  # device (tools/player/fit_gpu.h), with their three shader stages compiled at build time for
  # this platform's shader format and carried in this library. The player, Snaggles and the GPU
  # suite link it. It needs the shader tools shaders/SnaggletoothShaders.cmake finds whatever
  # SNAGGLETOOTH_GPU_PPU says, so the tools are looked for here as well.
  if(NOT COMMAND snaggletooth_compile_shader)
    include(shaders/SnaggletoothShaders.cmake)
  endif()
  snaggletooth_find_shader_tools()
  add_library(snaggletooth_player_fit STATIC tools/player/fit_gpu.cpp)
  target_link_libraries(snaggletooth_player_fit PUBLIC snaggletooth_player_pads SDL3::SDL3)
  if(MSVC)
    target_compile_options(snaggletooth_player_fit PRIVATE /W4 /WX)
  else()
    target_compile_options(snaggletooth_player_fit PRIVATE -Wall -Wextra -Werror)
  endif()
  snaggletooth_compile_shader(snaggletooth_player_fit STEM blit.vert
    SRC "${CMAKE_CURRENT_SOURCE_DIR}/shaders/blit.vert.hlsl" STAGE vert)
  snaggletooth_compile_shader(snaggletooth_player_fit STEM blit_fractional.frag
    SRC "${CMAKE_CURRENT_SOURCE_DIR}/shaders/blit_fractional.frag.hlsl" STAGE frag
    INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/shaders" UNIFORMS 1)
  snaggletooth_compile_shader(snaggletooth_player_fit STEM blit_fractional_renderer.frag
    SRC "${CMAKE_CURRENT_SOURCE_DIR}/shaders/blit_fractional_renderer.frag.hlsl" STAGE frag
    INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/shaders" UNIFORMS 1)

  # The store the player keeps a person's files in is the player's own code rather
  # than a library of its own: one tool uses it, and the suite compiles the same
  # source directly so it is tested without a window or a device anywhere near it. So
  # are a saved state's file and the hash that names its game, which a Snaggles
  # disassembly records too: neither calls into SDL.
  # The GPU PPU's device over SDL's GPU API is the player's own code, as the store is: the
  # player hands it to the machine, and the verify tool and the GPU suite compile the same
  # source. So are the disassembly the player runs as you play, its pause control and the
  # requests to close it counts: none of the three calls into SDL, and the suite compiles
  # them too. The panel over a stopped game is two files: its model and drawing over Dear
  # ImGui's core, which the panel's suite compiles, and the context over SDL's backends.
  # The run itself is five more: its options, the game's session over the window, the
  # game's side of the session, the thread that side runs on with the port that posts
  # between the two, and how that thread is scheduled; the last three call into neither
  # SDL nor Dear ImGui, and the suite compiles them too. The run's objects are compiled
  # once and linked into both the player and Snaggles.
  set(SNAGGLETOOTH_PLAYER_RUN_SOURCES tools/player/run.cpp tools/player/run_options.cpp tools/player/game_loop.cpp
    tools/player/emulation_thread.cpp tools/player/thread_schedule.cpp tools/player/user_files.cpp
    tools/player/state_file.cpp tools/player/sha1.cpp tools/player/sdl_gpu_device.cpp tools/player/pause.cpp
    tools/player/close_requests.cpp tools/player/live_disasm.cpp tools/player/panel.cpp tools/player/panel_sdl.cpp)

  # The compile settings of every object the player and Snaggles are linked from: the
  # libraries whose headers the sources include, SDL's own main left out (the programs call
  # SDL_SetMainReady before SDL_Init and keep a plain main() of their own), the warning bar,
  # and outside a debug build on Linux each function and datum in a section of its own so
  # the link drops what nothing reaches.
  function(snaggletooth_player_object_settings target)
    target_link_libraries(${target} PRIVATE
      snaggletooth_player_fit snaggletooth_player_pads snaggletooth_video snaggletooth_imgui_sdl SDL3::SDL3)
    target_compile_definitions(${target} PRIVATE SDL_MAIN_HANDLED)
    if(MSVC)
      target_compile_options(${target} PRIVATE /W4 /WX)
    else()
      target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
    endif()
    if(NOT APPLE AND NOT MSVC)
      target_compile_options(${target} PRIVATE $<$<NOT:$<CONFIG:Debug>>:-ffunction-sections -fdata-sections>)
    endif()
  endfunction()

  # The run's objects, compiled once and linked into both programs.
  add_library(snaggletooth_player_run_objects OBJECT ${SNAGGLETOOTH_PLAYER_RUN_SOURCES})
  snaggletooth_player_object_settings(snaggletooth_player_run_objects)

  if(SNAGGLETOOTH_BUILD_PLAYER AND SNAGGLETOOTH_BUILD_TOOLS)
    # The player's own object, and the player linked from objects alone, the core's first: a
    # linker lays a program's code out in the order its objects are given and puts an archive's
    # members after every object, so a program built from its own objects and the core's archive
    # moves the core's code whenever its own code grows or shrinks. With the core's objects
    # named first the core's code sits at the front of the program and the player's follows it.
    # The order holds under the Makefile, Ninja and Visual Studio generators alike only when the
    # executable compiles nothing itself: the Makefile generator puts a target's own objects
    # ahead of every object library it names.
    add_library(snes_player_objects OBJECT tools/player/snes_player_main.cpp)
    snaggletooth_player_object_settings(snes_player_objects)
    add_executable(snes_player
      $<TARGET_OBJECTS:snaggletooth_core_objects>
      $<TARGET_OBJECTS:snaggletooth_player_run_objects>
      $<TARGET_OBJECTS:snes_player_objects>)
    set_target_properties(snes_player PROPERTIES LINKER_LANGUAGE CXX)
    # The pad library reaches the cartridge tools publicly, which reach the .spc tooling
    # and so the WAV writer; the player takes all of it through that one link. Naming any
    # of them again is a duplicate the Apple linker reports.
    target_link_libraries(snes_player PRIVATE
      snaggletooth_player_fit snaggletooth_player_pads snaggletooth_video snaggletooth_imgui_sdl SDL3::SDL3)
    # Outside a debug build the player drops the code nothing reaches and carries no local
    # symbols, as Snaggles does.
    if(APPLE)
      target_link_options(snes_player PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,-dead_strip -Wl,-x>)
    elseif(NOT MSVC)
      target_link_options(snes_player PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,--gc-sections -s>)
    endif()

    # The GPU PPU held to the machine's own frame over a whole run, headless: one row a
    # cartridge, which the sweep driver runs over the library.
    add_executable(snes_gpu_verify tools/player/snes_gpu_verify_main.cpp tools/player/sdl_gpu_device.cpp)
    target_link_libraries(snes_gpu_verify PRIVATE snaggletooth_player_pads SDL3::SDL3)
    target_compile_definitions(snes_gpu_verify PRIVATE SDL_MAIN_HANDLED)
    if(MSVC)
      target_compile_options(snes_gpu_verify PRIVATE /W4 /WX)
    else()
      target_compile_options(snes_gpu_verify PRIVATE -Wall -Wextra -Werror)
    endif()
  endif()

  # Snaggles, the emulator: the player's run under menus, settings and recent games. It is
  # linked from the core's objects, the run's and its own; the Mac's menu bar is AppKit's, in
  # Objective-C++.
  if(SNAGGLETOOTH_BUILD_SNAGGLES)
    set(SNAGGLES_SOURCES tools/snaggles/snaggles_main.cpp tools/snaggles/app.cpp tools/snaggles/settings.cpp
      tools/snaggles/settings_view.cpp tools/snaggles/mapping_view.cpp tools/snaggles/menu.cpp tools/snaggles/dialogs.cpp
      tools/snaggles/project.cpp tools/snaggles/history.cpp tools/snaggles/stats_view.cpp
      tools/snaggles/new_disassembly_view.cpp tools/snaggles/menu_drawn.cpp tools/snaggles/alert_view.cpp
      tools/snaggles/alert_drawn.cpp)
    # The menu bar is the platform's own: AppKit's on the Mac, a Win32 menu on Windows, and
    # one drawn with Dear ImGui on Linux (menu_drawn.cpp, which also draws the window's empty
    # state on Windows and Linux). So is what serves a running game from inside a loop of the
    # system's (held.h): a run-loop timer on the Mac, a thread timer under an alert on
    # Windows, and on Linux, where no system loop holds it but the system's alert would, the
    # alert drawn in a window of Snaggles's own (alert_drawn.cpp, compiled on every platform).
    if(APPLE)
      list(APPEND SNAGGLES_SOURCES tools/snaggles/menu_mac.mm tools/snaggles/dialogs_mac.mm
        tools/snaggles/held_mac.mm)
    elseif(WIN32)
      list(APPEND SNAGGLES_SOURCES tools/snaggles/menu_windows.cpp tools/snaggles/held_windows.cpp)
    else()
      list(APPEND SNAGGLES_SOURCES tools/snaggles/menu_linux.cpp tools/snaggles/held_linux.cpp)
    endif()
    if(APPLE)
      set_source_files_properties(tools/snaggles/menu_mac.mm tools/snaggles/dialogs_mac.mm
        tools/snaggles/held_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    endif()
    # Snaggles's own objects, and Snaggles linked from objects alone, the core's first, as the
    # player is.
    add_library(snaggles_objects OBJECT ${SNAGGLES_SOURCES})
    snaggletooth_player_object_settings(snaggles_objects)
    add_executable(snaggles
      $<TARGET_OBJECTS:snaggletooth_core_objects>
      $<TARGET_OBJECTS:snaggletooth_player_run_objects>
      $<TARGET_OBJECTS:snaggles_objects>)
    set_target_properties(snaggles PROPERTIES LINKER_LANGUAGE CXX)
    target_link_libraries(snaggles PRIVATE
      snaggletooth_player_fit snaggletooth_player_pads snaggletooth_video snaggletooth_imgui_sdl SDL3::SDL3)
    if(APPLE)
      target_link_libraries(snaggles PRIVATE "-framework AppKit")
    elseif(WIN32)
      # The window is subclassed to catch its menu's commands.
      target_link_libraries(snaggles PRIVATE comctl32)
    endif()
    # Outside a debug build Snaggles drops the code nothing reaches and carries no local
    # symbols. MSVC's release link already drops unreferenced code and keeps its symbols in a
    # separate file.
    if(APPLE)
      target_link_options(snaggles PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,-dead_strip -Wl,-x>)
    elseif(NOT MSVC)
      target_link_options(snaggles PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,--gc-sections -s>)
    endif()

    # On the Mac Snaggles is an application, Snaggles.app, opened from the Finder or the Dock
    # with no terminal. snes_render and snes_verify go into the bundle beside the executable,
    # where a disassembly runs them, and the bundle is signed last — the two commands first,
    # then the whole — with the hardened runtime, and verified. The identity is a Developer ID
    # Application certificate in the keychain, by name or hash; `-`, the default, signs ad hoc,
    # which runs on the machine that built it.
    if(APPLE)
      set(SNAGGLES_CODESIGN_IDENTITY "-" CACHE STRING
        "The identity Snaggles.app is signed with: a Developer ID Application certificate, or - for ad hoc")
      set_target_properties(snaggles PROPERTIES
        MACOSX_BUNDLE TRUE
        OUTPUT_NAME Snaggles
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/tools/snaggles/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME Snaggles
        MACOSX_BUNDLE_EXECUTABLE_NAME Snaggles
        MACOSX_BUNDLE_GUI_IDENTIFIER com.snaggletooth.snaggles
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
      add_dependencies(snaggles snes_render snes_verify)
      add_custom_command(TARGET snaggles POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:snes_render>" "$<TARGET_FILE:snes_verify>"
                "$<TARGET_FILE_DIR:snaggles>"
        COMMAND codesign --force --options runtime --sign "${SNAGGLES_CODESIGN_IDENTITY}"
                "$<TARGET_FILE_DIR:snaggles>/snes_render" "$<TARGET_FILE_DIR:snaggles>/snes_verify"
        COMMAND codesign --force --options runtime --sign "${SNAGGLES_CODESIGN_IDENTITY}"
                "$<TARGET_BUNDLE_DIR:snaggles>"
        COMMAND codesign --verify --strict "$<TARGET_BUNDLE_DIR:snaggles>"
        COMMENT "Signing Snaggles.app"
        VERBATIM)
    endif()
  endif()
endif()

if(SNAGGLETOOTH_BUILD_TESTS)
  enable_testing()

  include(FetchContent)
  FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  # Keep GoogleTest on the same CRT as the library on Windows.
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)

  # Path to the SingleStepTests SPC700 "v1" directory (per-opcode JSON vectors).
  # When empty, the SPC700 vector tests register but skip with a visible reason.
  # The vectors are large, machine-generated reference data — never vendored.
  set(SNAGGLETOOTH_SPC700_VECTORS "" CACHE PATH
      "Path to the SingleStepTests SPC700 'v1' vector directory")

  # Path to the SingleStepTests 65816 "v1" directory (per-opcode-per-mode JSON
  # vectors, native and emulated). When empty, the 65816 vector tests register but
  # skip with a visible reason. Large machine-generated reference data — never
  # vendored.
  set(SNAGGLETOOTH_65816_VECTORS "" CACHE PATH
      "Path to the SingleStepTests 65816 'v1' vector directory")

  # Path to a directory holding the four Blargg SPC test ROMs (spc_smp.sfc,
  # spc_timer.sfc, spc_mem_access_times.sfc, spc_dsp6.sfc), searched recursively.
  # When empty, the Blargg acceptance tests register but skip with a visible reason.
  # The ROMs are third-party test binaries — staged locally, never vendored.
  set(SNAGGLETOOTH_BLARGG_ROMS "" CACHE PATH
      "Path to the directory holding the Blargg SPC test ROMs")

  # Path to a directory holding the staged PPU test cartridges, searched
  # recursively. When empty, the picture-processor cartridge tests register but
  # skip with a visible reason. The images are third-party homebrew — staged
  # locally, never vendored, and only ever run.
  set(SNAGGLETOOTH_PPU_ROMS "" CACHE PATH
      "Path to the directory holding the PPU test cartridges")

  # Path to a 64-byte audio boot ROM. When set, the acceptance tests boot the
  # machine on that image instead of the built-in upload stub, which is what a
  # console's own boot code needs to be present for: one Blargg sub-test checksums
  # the boot-ROM window and only the console's own bytes satisfy it. When empty,
  # the tests run the stub and assert its outcome instead. The image is nobody's
  # to distribute — supply your own or leave this unset.
  set(SNAGGLETOOTH_BOOT_ROM "" CACHE FILEPATH
      "Path to a 64-byte audio boot ROM to boot the acceptance tests on")

  add_executable(snaggletooth_tests
    tests/version_test.cpp
    tests/spc700/vector_harness.cpp
    tests/spc700/harness_test.cpp
    tests/spc700/algorithm_test.cpp
    tests/spc700/cycle_engine_test.cpp
    tests/spc700/alu_cycles_test.cpp
    tests/spc700/word_bit_cycles_test.cpp
    tests/spc700/control_flow_cycles_test.cpp
    tests/spc700/vector_test.cpp
    tests/spc700/dummy_read_test.cpp
    tests/spc700/disasm_test.cpp
    tests/disasm/framework_test.cpp
    tests/assembler/assembler_test.cpp
    tests/spc700/asm_test.cpp
    tests/spc700/state_bytes_test.cpp
    tests/upd77c25/core_test.cpp
    tests/cpu65816/vector_harness.cpp
    tests/cpu65816/harness_test.cpp
    tests/cpu65816/algorithm_test.cpp
    tests/cpu65816/cycle_engine_test.cpp
    tests/cpu65816/direct_page_cycles_test.cpp
    tests/cpu65816/absolute_cycles_test.cpp
    tests/cpu65816/indirect_cycles_test.cpp
    tests/cpu65816/stack_cycles_test.cpp
    tests/cpu65816/control_flow_cycles_test.cpp
    tests/cpu65816/interrupt_cycles_test.cpp
    tests/cpu65816/block_move_cycles_test.cpp
    tests/cpu65816/vector_test.cpp
    tests/cpu65816/disasm_test.cpp
    tests/cpu65816/asm_test.cpp
    tests/cpu65816/state_bytes_test.cpp
    tests/snes/bus_test.cpp
    tests/snes/cartridge_map_test.cpp
    tests/snes/cartridge_header_test.cpp
    tests/rom/buffer_test.cpp
    tests/rom/buffered_run_test.cpp
    tests/rom/byte_origins_test.cpp
    tests/rom/cartridge_entries_test.cpp
    tests/rom/enumerate_test.cpp
    tests/rom/facts_test.cpp
    tests/rom/input_script_test.cpp
    tests/rom/observe_test.cpp
    tests/rom/progress_test.cpp
    tests/rom/record_test.cpp
    tests/rom/rom_disasm_test.cpp
    tests/rom/routines_test.cpp
    tests/rom/values_test.cpp
    tests/rom/verify_test.cpp
    tests/ir/lift_test.cpp
    tests/ir/ir_vector_test.cpp
    tests/ir/spc700_lift_test.cpp
    tests/ir/spc700_vector_test.cpp
    tests/ir/differential_test.cpp
    tests/ir/render_test.cpp
    tests/ir/text_test.cpp
    tests/ir/dataflow_test.cpp
    tests/ir/placement_test.cpp
    tests/ir/provenance_test.cpp
    tests/snes/machine_test.cpp
    tests/snes/host_memory_test.cpp
    tests/snes/access_watch_test.cpp
    tests/snes/instruction_watch_test.cpp
    tests/snes/instruction_observer_test.cpp
    tests/snes/guest_call_test.cpp
    tests/snes/host_surface_test.cpp
    tests/snes/apu_thread_test.cpp
    tests/snes/ppu_thread_test.cpp
    tests/snes/ppu_line_reuse_test.cpp
    tests/snes/ppu_timeline_test.cpp
    tests/snes/observer_test.cpp
    tests/snes/save_observer_test.cpp
    tests/snes/step_schedule_test.cpp
    tests/snes/timing_test.cpp
    tests/snes/controller_test.cpp
    tests/snes/math_test.cpp
    tests/snes/ppu_stub_test.cpp
    tests/snes/ppu_registers_test.cpp
    tests/snes/ppu_beam_test.cpp
    tests/snes/ppu_backgrounds_test.cpp
    tests/snes/ppu_sprites_test.cpp
    tests/snes/ppu_modes03_test.cpp
    tests/snes/ppu_mode7_test.cpp
    tests/snes/ppu_opt_mosaic_test.cpp
    tests/snes/ppu_hires_test.cpp
    tests/snes/ppu_windows_math_test.cpp
    tests/snes/dma_test.cpp
    tests/snes/ipl_stub_test.cpp
    tests/snes/boot_rom_test.cpp
    tests/snes/blargg_test.cpp
    tests/snes/state_bytes_test.cpp
    tests/snes/ppu_state_bytes_test.cpp
    tests/apu/machine_test.cpp
    tests/apu/host_memory_test.cpp
    tests/apu/access_watch_test.cpp
    tests/apu/instruction_watch_test.cpp
    tests/apu/guest_call_test.cpp
    tests/apu/host_surface_test.cpp
    tests/apu/port_test.cpp
    tests/apu/timer_test.cpp
    tests/apu/cycle_timing_test.cpp
    tests/apu/ipl_rom_test.cpp
    tests/apu/state_bytes_test.cpp
    tests/dsp/brr_test.cpp
    tests/dsp/dsp_state_test.cpp
    tests/dsp/pitch_gauss_test.cpp
    tests/dsp/envelope_test.cpp
    tests/dsp/voice_mix_test.cpp
    tests/dsp/noise_master_test.cpp
    tests/dsp/echo_test.cpp
    tests/dsp/sample_schedule_test.cpp
    tests/dsp/filter_history_test.cpp
    tests/dsp/state_bytes_test.cpp
    tests/spc/loader_test.cpp
    tests/spc/wav_test.cpp
    tests/spc/render_test.cpp
    tests/formats/png_test.cpp
    tests/formats/tiles_test.cpp
    tests/formats/palette_test.cpp
    tests/formats/tilemap_test.cpp
    tests/formats/oam_test.cpp
    tests/formats/hdma_test.cpp
    tests/formats/samples_test.cpp
    tests/formats/reader_test.cpp
    tests/tools/avi_test.cpp
    tests/tools/player_test.cpp
    tests/tools/player_interlace_test.cpp
    tests/tools/player_fit_test.cpp
    tests/tools/user_files_test.cpp
    tests/tools/state_file_test.cpp
    tests/tools/pause_test.cpp
    tests/tools/close_requests_test.cpp
    tests/tools/live_disasm_test.cpp
    tests/tools/run_options_test.cpp
    tests/tools/game_loop_test.cpp
    tests/tools/emulation_thread_test.cpp
    tests/tools/snaggles_settings_test.cpp
    tests/tools/snaggles_menu_test.cpp
    tests/tools/player_sha1_test.cpp
    tests/tools/snaggles_project_test.cpp
    tests/tools/snaggles_history_test.cpp
    tools/player/user_files.cpp
    tools/player/state_file.cpp
    tools/player/sha1.cpp
    tools/player/pause.cpp
    tools/player/close_requests.cpp
    tools/player/live_disasm.cpp
    tools/player/run_options.cpp
    tools/player/game_loop.cpp
    tools/player/emulation_thread.cpp
    tools/player/thread_schedule.cpp
    tools/snaggles/settings.cpp
    tools/snaggles/menu.cpp
    tools/snaggles/project.cpp
    tools/snaggles/history.cpp
  )
  # The differential links the representation and the cartridge tools publicly,
  # which link the library and both chip backends publicly and the codecs
  # privately, and the codecs link the .spc tooling privately, so the test
  # target reaches the library, the tools, the backends, the codecs and the .spc
  # tooling through them — no separate direct links, which the Apple linker
  # would report as duplicates.
  # The video writer is nothing else's dependency, so the test target links it
  # itself; everything else arrives through the differential.
  target_link_libraries(snaggletooth_tests PRIVATE
    snaggletooth_ir_differential
    snaggletooth_player_pads
    snaggletooth_video
    GTest::gtest_main
  )
  target_compile_definitions(snaggletooth_tests PRIVATE
    SNAGGLETOOTH_SPC700_VECTORS="${SNAGGLETOOTH_SPC700_VECTORS}"
    SNAGGLETOOTH_65816_VECTORS="${SNAGGLETOOTH_65816_VECTORS}"
    SNAGGLETOOTH_BLARGG_ROMS="${SNAGGLETOOTH_BLARGG_ROMS}"
    SNAGGLETOOTH_PPU_ROMS="${SNAGGLETOOTH_PPU_ROMS}"
    SNAGGLETOOTH_BOOT_ROM="${SNAGGLETOOTH_BOOT_ROM}"
    SNAGGLETOOTH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  # The IPL-stub test seeds the stub into an audio machine through the internal
  # seam in src/, so the test target reaches the private headers there; the PNG
  # face's test builds images through lodepng itself, so it reaches that header
  # too, as the codec library does.
  target_include_directories(snaggletooth_tests PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)
  target_include_directories(snaggletooth_tests SYSTEM PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/lodepng>)
  if(MSVC)
    target_compile_options(snaggletooth_tests PRIVATE /W4 /WX)
    # std::getenv is flagged C4996 ("unsafe") by MSVC; with /WX that stops the
    # build. It reads a well-known variable name here, so accept the standard CRT
    # function rather than the _s variant.
    target_compile_definitions(snaggletooth_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    # A SnesState is a quarter-megabyte value and a machine holds one; a test
    # naturally places several machines and snapshots on the stack at once. MSVC
    # reserves a 1 MB stack by default where the Unix toolchains reserve 8 MB, so
    # give the test binary the same room.
    target_link_options(snaggletooth_tests PRIVATE /STACK:8388608)
  else()
    target_compile_options(snaggletooth_tests PRIVATE -Wall -Wextra -Werror)
  endif()

  include(GoogleTest)
  # Listing the suite's cases for ctest runs the binary once after each link; a build at
  # low priority on a busy machine takes longer over five thousand cases than the default
  # five seconds allows.
  gtest_discover_tests(snaggletooth_tests DISCOVERY_TIMEOUT 60)

  # The GPU PPU's cases need a GPU device, which the player's SDL device opens, so they
  # are a second executable built wherever the player or Snaggles is; the fitted picture's
  # cases on a device are there with them. On a runner with no device every case skips,
  # visibly, and is counted.
  if((SNAGGLETOOTH_BUILD_PLAYER AND SNAGGLETOOTH_BUILD_TOOLS) OR SNAGGLETOOTH_BUILD_SNAGGLES)
    add_executable(snaggletooth_gpu_tests
      tests/gpu/gpu_ppu_test.cpp
      tests/gpu/fit_test.cpp
      tools/player/sdl_gpu_device.cpp
    )
    target_link_libraries(snaggletooth_gpu_tests PRIVATE
      snaggletooth_player_fit
      snaggletooth_player_pads
      SDL3::SDL3
      GTest::gtest_main
    )
    target_compile_definitions(snaggletooth_gpu_tests PRIVATE SDL_MAIN_HANDLED)
    if(MSVC)
      target_compile_options(snaggletooth_gpu_tests PRIVATE /W4 /WX)
      target_link_options(snaggletooth_gpu_tests PRIVATE /STACK:8388608)
    else()
      target_compile_options(snaggletooth_gpu_tests PRIVATE -Wall -Wextra -Werror)
    endif()
    gtest_discover_tests(snaggletooth_gpu_tests DISCOVERY_TIMEOUT 60)

    # The panel the player draws over a stopped game, and Snaggles's Settings window, New
    # Disassembly window, stats window, drawn menu bar, empty state and alert, read and clicked in a
    # Dear ImGui context with no backend: a third executable, because it needs Dear ImGui,
    # which only the window tools' block builds. It is registered under the GPU suite's
    # switches, which every CI platform builds, so its count is the same on each.
    add_executable(snaggletooth_player_tests
      tests/tools/panel_test.cpp
      tests/tools/snaggles_view_test.cpp
      tests/tools/snaggles_mapping_test.cpp
      tools/player/panel.cpp
      tools/player/pause.cpp
      tools/snaggles/settings.cpp
      tools/snaggles/settings_view.cpp
      tools/snaggles/mapping_view.cpp
      tools/snaggles/menu.cpp
      tools/snaggles/menu_drawn.cpp
      tools/snaggles/new_disassembly_view.cpp
      tools/snaggles/stats_view.cpp
      tools/snaggles/alert_view.cpp
    )
    target_link_libraries(snaggletooth_player_tests PRIVATE
      snaggletooth_player_pads
      snaggletooth_imgui
      GTest::gtest_main
    )
    if(MSVC)
      target_compile_options(snaggletooth_player_tests PRIVATE /W4 /WX)
    else()
      target_compile_options(snaggletooth_player_tests PRIVATE -Wall -Wextra -Werror)
    endif()
    gtest_discover_tests(snaggletooth_player_tests DISCOVERY_TIMEOUT 60)
  endif()

  # The C API's cases drive one cartridge through the C surface and through the C++ one side
  # by side and hold the two to the same bytes. The C program is the ABI check: the header
  # compiled as C by the platform's C compiler, linked against the shared library, and run. Both
  # register on every platform, and the shared library lands in the directory the two programs
  # are built in, where every platform's loader finds it.
  if(SNAGGLETOOTH_C_API)
    add_executable(snaggletooth_c_tests tests/c_api/console_test.cpp tests/c_api/host_face_test.cpp
      tests/c_api/cartridge_test.cpp tests/c_api/observers_test.cpp tests/c_api/watchers_test.cpp)
    target_link_libraries(snaggletooth_c_tests PRIVATE
      snaggletooth_c snaggletooth::snaggletooth GTest::gtest_main)
    if(MSVC)
      target_compile_options(snaggletooth_c_tests PRIVATE /W4 /WX)
      target_link_options(snaggletooth_c_tests PRIVATE /STACK:8388608)
    else()
      target_compile_options(snaggletooth_c_tests PRIVATE -Wall -Wextra -Werror)
    endif()
    gtest_discover_tests(snaggletooth_c_tests DISCOVERY_TIMEOUT 60)

    add_executable(snaggletooth_c_abi tests/c_api/abi_check.c)
    target_link_libraries(snaggletooth_c_abi PRIVATE snaggletooth_c)
    set_target_properties(snaggletooth_c_abi PROPERTIES
      C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    if(MSVC)
      target_compile_options(snaggletooth_c_abi PRIVATE /W4 /WX)
    else()
      target_compile_options(snaggletooth_c_abi PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME SnagAbi.ACProgramDrivesTheMachine COMMAND snaggletooth_c_abi)
  endif()
endif()
