/*
 * The console from C: a thin layer over the C++ library (`snaggletooth/snes/snes.h`), for a
 * program written in C and for any language that calls C. One handle is one machine. Every
 * value crosses as a fixed-width integer or a size_t; a function that can refuse a call answers
 * a snag_status. Nothing here keeps a pointer the caller hands it past the call, except a
 * callback and its `user`. A callback is called on the thread that called into the machine, or,
 * where the function that sets it says so, on the machine's audio thread.
 *
 * The header compiles as C11 and as C++ (inside `extern "C"`), and the library it declares,
 * snaggletooth_c, is a shared library that exports these functions and nothing else.
 */

#ifndef SNAGGLETOOTH_H
#define SNAGGLETOOTH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The version of this header's declarations: 1 for the first, one more each time a function or
 * a struct field is added. snag_api_version() answers the one the library was built with. */
#define SNAG_API_VERSION 3u

#if defined(_WIN32)
#  if defined(SNAG_BUILD)
#    define SNAG_API __declspec(dllexport)
#  else
#    define SNAG_API __declspec(dllimport)
#  endif
#else
#  define SNAG_API __attribute__((visibility("default")))
#endif

/* What a call that can be refused answers. A refused call changes nothing. */
typedef enum snag_status {
  SNAG_OK = 0,
  SNAG_NULL_ARGUMENT = 1,     /* a handle or a required pointer is NULL */
  SNAG_SHORT_STRUCT = 2,      /* a struct's `size` is less than the first version's */
  SNAG_BAD_ARGUMENT = 3,      /* a value outside its range: an enum past its last, a port past the second, a flag other than 0 or 1 */
  SNAG_OUT_OF_MEMORY = 4,     /* the machine, or the state a restore reads into, could not be allocated */
  SNAG_REFUSED_BYTES = 5,     /* state bytes snag_snes_state_bytes could not have written */
  SNAG_SAVE_SIZE_DIFFERS = 6, /* a state whose save is another size than the machine's */
  SNAG_NOT_FOUND = 7          /* nothing is at the place the arguments name */
} snag_status;

/* A sentence saying what a status means, in static storage; "unknown status" for a value past the
 * last. */
SNAG_API const char* snag_status_text(snag_status status);

/* The SNAG_API_VERSION the library was built with, for a program that checks it against the one
 * its own header declares. */
SNAG_API uint32_t snag_api_version(void);

/* The library's version as a "major.minor.patch" string, in static storage, valid for the life of
 * the process. */
SNAG_API const char* snag_version(void);

/* The console's clock rate. It sets the master clock and so the length of a frame; the speeds of
 * the memory regions, counted in master cycles, are the same in both. */
typedef enum snag_region { SNAG_REGION_NTSC = 0, SNAG_REGION_PAL = 1 } snag_region;

/* The cartridge's map. SNAG_MAP_FROM_HEADER reads it from the image's own header, which boots any
 * cartridge without the caller knowing its layout, and reads an image with no header as LoROM.
 * The other three name the map, to run an image whose header is wrong, absent or not a header at
 * all. */
typedef enum snag_map {
  SNAG_MAP_FROM_HEADER = 0,
  SNAG_MAP_LOROM = 1,
  SNAG_MAP_HIROM = 2,
  SNAG_MAP_EXHIROM = 3
} snag_map;

/* What a console of a region runs at: its master clock as the exact ratio it is, in hertz (the
 * 60 Hz console's is 236,250,000 / 11, not a whole number of cycles a second), and the master
 * cycles one of its frames takes. The frame is the one a picture that is not interlaced draws:
 * 262 lines of 1364 master cycles less the four that one line of every second frame drops, or
 * 312 of the same. An interlaced picture carries a line more on one field of every pair, so a
 * run that interlaces is not held to it. */
typedef struct snag_console_clock {
  uint64_t master_cycles_per_frame;
  uint64_t hertz_numerator;
  uint64_t hertz_denominator;
} snag_console_clock;

/* Writes what a console of `region` runs at into `out`. SNAG_BAD_ARGUMENT for a region past the
 * last; SNAG_NULL_ARGUMENT for a NULL `out`. */
SNAG_API snag_status snag_console_clock_of(snag_region region, snag_console_clock* out);

/* The nanosecond, counted from a run's start, at which frame `frames` of the run is owed at the
 * console's own rate, for a host holding a run to it. It reads no clock and does not wait: the
 * host asks when the next frame is due and waits however it waits. Every deadline is exact out
 * past 150 billion frames. 0 for a region past the last. */
SNAG_API uint64_t snag_frame_owed_at(snag_region region, uint64_t frames);

/* One frame's interval in whole nanoseconds, the fraction left over not counted;
 * snag_frame_owed_at counts it. 0 for a region past the last. */
SNAG_API uint64_t snag_frame_whole_nanos(snag_region region);

/* A standard controller's twelve buttons, in the order the pad shifts them out, which is the order
 * they sit in the word the auto-read registers hold and the order a recorded run names them in. */
typedef enum snag_button {
  SNAG_BUTTON_B = 0,
  SNAG_BUTTON_Y = 1,
  SNAG_BUTTON_SELECT = 2,
  SNAG_BUTTON_START = 3,
  SNAG_BUTTON_UP = 4,
  SNAG_BUTTON_DOWN = 5,
  SNAG_BUTTON_LEFT = 6,
  SNAG_BUTTON_RIGHT = 7,
  SNAG_BUTTON_A = 8,
  SNAG_BUTTON_X = 9,
  SNAG_BUTTON_L = 10,
  SNAG_BUTTON_R = 11
} snag_button;
#define SNAG_BUTTON_COUNT 12u

/* A standard controller as a value: one byte a button, in snag_button's order, 1 pressed and 0
 * not, which is the pad's own byte form in the machine's state. A pad with nothing pressed is a
 * controller in the port. Where a function takes a pad, NULL is an empty port, which a program
 * can tell apart from a pad with nothing pressed. */
typedef struct snag_joypad {
  uint8_t b, y, select, start, up, down, left, right, a, x, l, r;
} snag_joypad;

/* What a button is called: "b", "select", "l", in lowercase and static storage. NULL for a value
 * past the last. */
SNAG_API const char* snag_button_name(snag_button button);

/* The button a NUL-terminated name stands for, read in any case: writes it to `out` and answers 1,
 * or writes nothing and answers 0 for a word that names no button, a NULL name or a NULL `out`. */
SNAG_API int snag_button_from_name(const char* name, snag_button* out);

/* The sixteen bits the pad shifts out, in the layout the auto-read registers hold them: bit 15 is
 * B, the first bit on the wire, down to bit 4 for R; bits 3-0 are the standard pad's identity
 * code, all zero. The high byte is what $4219 reads and the low byte $4218. A button byte other
 * than 0 counts as pressed. 0 for NULL. */
SNAG_API uint16_t snag_joypad_bits(const snag_joypad* pad);

/* The two controller ports on the console's front. */
typedef enum snag_port { SNAG_PORT_ONE = 0, SNAG_PORT_TWO = 1 } snag_port;

/* How a machine is built.
 *
 * The caller sets `size` to sizeof(snag_snes_options) as its own header declares it, then calls
 * snag_snes_options_default, which fills every field that fits in that size with its default, and
 * then sets the fields it wants. A size less than the first version's is SNAG_SHORT_STRUCT from
 * both snag_snes_options_default and snag_snes_create; a size greater than the library's is read
 * as the library's. Fields are only ever added at the end, so a program built against an older
 * header runs on a newer library, which gives the fields it does not know their defaults.
 *
 * A flag field is 0 or 1; any other value is SNAG_BAD_ARGUMENT from snag_snes_create. */
typedef struct snag_snes_options {
  size_t size;              /* sizeof(snag_snes_options) as the caller's header declares it; always the first field */
  const uint8_t* rom;       /* the cartridge image under any map, copied in; NULL with rom_size 0 is an empty image. Default NULL */
  size_t rom_size;          /* the image's length in bytes. Default 0 */
  snag_region region;       /* the clock rate. Default SNAG_REGION_NTSC */
  snag_map map;             /* the cartridge's map. Default SNAG_MAP_FROM_HEADER */
  uint8_t ipl_stub;         /* 1 seeds the audio unit with its upload stub and runs its boot sequence; 0 skips the boot sequence entirely. Default 1 */
  uint8_t save_ram_set;     /* 1: save_ram_bytes is the save's size; 0: the size the cartridge header declares. Default 0 */
  uint32_t save_ram_bytes;  /* the save RAM to give the machine when save_ram_set is 1; 0 runs the cartridge without its save. A machine's save is never larger than 128 KB. Default 0 */
  const uint8_t* boot_rom;  /* 64 bytes of an audio boot ROM to run in place of the stub, copied in, or NULL for the stub; not read when ipl_stub is 0. Default NULL */
  uint8_t apu_thread;       /* 1 runs the audio unit's cycles on a thread the machine owns, during each call; the bytes are the same either way. Default 0 */
  uint8_t ppu_thread;       /* 1 draws the picture on a thread the machine owns, during each call; the pixels and the state are the same either way. The first thread to turn on for a host whose cores are each too slow. Default 0 */
  uint8_t ppu_verify;       /* 1 draws every picture line and checks it against the frame before, for proving the machine; never for running it. Default 0 */
  void (*thread_start)(void* context); /* called on each of the machine's own threads as it starts, before the thread runs anything, with thread_start_context: for a host that sets how the audio and picture threads are scheduled. Called once for each start, at the first call and at the first call after a move; never with neither thread on. It must not call into the machine. NULL runs the threads as they are created. Default NULL */
  void* thread_start_context;          /* handed to thread_start. Default NULL */
} snag_snes_options;

/* Fills every field of `options` that fits in `options->size` with its default, leaving `size` as
 * it is. SNAG_NULL_ARGUMENT for NULL; SNAG_SHORT_STRUCT, writing nothing, for a size less than the
 * first version's. */
SNAG_API snag_status snag_snes_options_default(snag_snes_options* options);

/* A machine. */
typedef struct snag_snes snag_snes;

/* Builds a machine from `options` and writes its handle to `out`. The machine starts at power-on:
 * work RAM cleared, the audio unit in its post-boot ready state, and the CPU in emulation mode with
 * its program counter at the cartridge's reset vector. The image and the boot ROM are copied in, so
 * neither need outlive the call.
 *
 * SNAG_NULL_ARGUMENT for a NULL `options` or `out`; SNAG_SHORT_STRUCT for a short `size`;
 * SNAG_BAD_ARGUMENT for a region or a map past its last, a flag other than 0 or 1, or a NULL `rom`
 * with a `rom_size` other than 0; SNAG_OUT_OF_MEMORY when the machine cannot be allocated. On any
 * status but SNAG_OK, `out` is left as it was. */
SNAG_API snag_status snag_snes_create(const snag_snes_options* options, snag_snes** out);

/* Stops the audio and picture threads, where the machine runs either, waits for them to end, and
 * frees the machine. Call it between calls, never from inside a callback. NULL is ignored. */
SNAG_API void snag_snes_destroy(snag_snes* snes);

/* Writes the clock rate the machine was built at, fixed for its life like the cartridge. */
SNAG_API snag_status snag_snes_region(const snag_snes* snes, snag_region* out);

/* The console's reset line, pulled and let go: what the button on the console does. The machine
 * starts again where snag_snes_create starts it in time: the CPU about to fetch the first opcode at
 * the reset vector, the beam at the top left with the frame parity clear, the master counter at
 * zero. Work RAM, the save and the pads in the ports keep what they hold, and so does everything
 * else a reset does not initialize; the picture the beam was part-way down is never delivered, and
 * a budget snag_snes_run was still owed is dropped. The callbacks stay set. Call it between calls,
 * never from inside a callback. */
SNAG_API snag_status snag_snes_reset(snag_snes* snes);

/* Runs exactly `master_cycles` master cycles and answers that count. A cycle is priced by its
 * memory region, so the machine may pass the budget part-way through a cycle; the overshoot is
 * carried into the next call, so a run of a then a run of b lands where a run of a + b does. A run
 * of 0 runs nothing. The callbacks are called from inside it, on the calling thread. 0 for NULL. */
SNAG_API uint64_t snag_snes_run(snag_snes* snes, uint64_t master_cycles);

/* Runs master cycles to the end of one CPU instruction and answers how many it took. After a
 * snag_snes_run that stopped inside an instruction, it finishes that instruction. A halted CPU runs
 * one idle cycle and answers its cost, so the audio unit keeps going while the CPU sits. 0 for
 * NULL. */
SNAG_API uint32_t snag_snes_step(snag_snes* snes);

/* Where the beam is: `hpos`, the master cycles into the current line; `vpos`, the line (0-261 on
 * NTSC, 0-311 on PAL, one more under interlace); `field`, the frame parity, 0 the first frame of an
 * interlaced pair and 1 the second, which turns over at the start of line 0. Any of the three may
 * be NULL. A host that does something once a frame at the top of the picture does it when `vpos`
 * comes back to 0. */
SNAG_API snag_status snag_snes_beam(const snag_snes* snes, uint16_t* hpos, uint16_t* vpos,
                                    uint8_t* field);

/* Puts a controller in a port, or with a NULL `pad` takes out whatever is there, which is how the
 * machine starts; either replaces a multitap. The program sees it as it sees a real one, through
 * the auto-read once a frame and through the serial ports whenever it clocks them, so a pad
 * presented before a frame's vertical blank is what that frame's auto-read returns. What a port
 * holds is part of the machine's state: the state's bytes carry it and a restore puts it back.
 * SNAG_BAD_ARGUMENT, changing nothing, for a port past the second or a button byte other than 0
 * or 1. */
SNAG_API snag_status snag_snes_set_joypad(snag_snes* snes, snag_port port, const snag_joypad* pad);

/* Writes the controller in a port: `present` 1 and the pad's twelve bytes, or `present` 0 and
 * twelve zeros for a port that is empty or holds a multitap. `out` and `present` may each be NULL.
 * SNAG_BAD_ARGUMENT for a port past the second. */
SNAG_API snag_status snag_snes_joypad(const snag_snes* snes, snag_port port, snag_joypad* out,
                                      uint8_t* present);

/* What sits in a controller port: nothing, a standard pad, or a multitap. */
typedef enum snag_port_kind {
  SNAG_PORT_EMPTY = 0,
  SNAG_PORT_PAD = 1,
  SNAG_PORT_MULTITAP = 2
} snag_port_kind;

/* A multitap: Nintendo's Multiplayer 5, four sockets A to D. `present[i]` is 1 with a pad in socket
 * i and 0 without; `pads[i]` is that pad, read only where `present[i]` is 1. In port 2 beside a pad
 * in port 1, the sockets are the ones the device's face labels players 2 to 5.
 *
 * A program finds a multitap by holding the strobe high and reading the port's second data line,
 * bit 1 of $4016 or $4017, as 1; it reads sockets A and B on the two lines while the port's I/O bit
 * ($4201 bit 6 for port 1, bit 7 for port 2) is 1 and C and D while it is 0, and the auto-read fills
 * $421C-$421F from the second lines. */
typedef struct snag_multitap {
  snag_joypad pads[4];
  uint8_t present[4];
} snag_multitap;

/* Puts a multitap in a port with its four sockets as `tap` gives them, replacing a pad; what is
 * put in is sampled at the next strobe, as a controller plugged in is. SNAG_NULL_ARGUMENT for a
 * NULL handle or `tap`; SNAG_BAD_ARGUMENT, changing nothing, for a port past the second or any byte
 * of `tap` other than 0 or 1, the buttons of a socket whose `present` is 0 included. */
SNAG_API snag_status snag_snes_set_multitap(snag_snes* snes, snag_port port,
                                            const snag_multitap* tap);

/* Writes what is in a port. SNAG_NULL_ARGUMENT for a NULL handle or `out`; SNAG_BAD_ARGUMENT for a
 * port past the second. */
SNAG_API snag_status snag_snes_port_kind(const snag_snes* snes, snag_port port,
                                         snag_port_kind* out);

/* Writes a port's multitap: each socket's `present` and pad, or four empty sockets, `present` 0 and
 * twelve zeros each, where the port holds no multitap. SNAG_NULL_ARGUMENT for a NULL handle or
 * `out`; SNAG_BAD_ARGUMENT for a port past the second. */
SNAG_API snag_status snag_snes_multitap(const snag_snes* snes, snag_port port, snag_multitap* out);

/* Drains the 32 kHz stereo frames the audio unit has produced since the last drain into `out`, at
 * most `max_frames` of them, each two int16_t, left then right, and answers how many it wrote.
 * Frames past `max_frames` stay queued for the next drain, and nothing is allocated. The machine
 * paces the audio unit, so frames accumulate as it runs, and a host drains often enough to bound
 * the queue: one NTSC frame produces about 532. 0 for a NULL handle or a NULL `out`. */
SNAG_API size_t snag_snes_take_audio(snag_snes* snes, int16_t* out, size_t max_frames);

/* The length of the machine's state as bytes: 268956 plus the save's size. 0 for NULL. */
SNAG_API size_t snag_snes_state_size(const snag_snes* snes);

/* Writes the whole machine as bytes into `out` and answers how many it wrote, which is
 * snag_snes_state_size; writes nothing and answers 0 when `size` is shorter, or for a NULL handle
 * or `out`. The bytes are the same on every platform and carry everything that runs: the CPU,
 * work RAM, the save, the audio unit, the picture processor and its three memories, the pads in
 * the ports. The image is configuration, not state, and is not in them. Taken between calls or
 * from inside a callback. */
SNAG_API size_t snag_snes_state_bytes(const snag_snes* snes, uint8_t* out, size_t size);

/* Puts the machine in the state `bytes` holds and resumes exactly there, the cartridge and clock
 * rate kept. SNAG_REFUSED_BYTES for bytes snag_snes_state_bytes could not have written: another
 * layout version, a length that disagrees with the save's, a flag byte other than 0 or 1, an enum
 * byte past its last, an empty socket with a button pressed, or a port whose kind disagrees with
 * its sockets (an empty port holding a pad, a pad's port without one in its first socket or with
 * one in another). SNAG_SAVE_SIZE_DIFFERS for a state
 * whose save is another size than this machine's, which is not a state of this machine.
 * SNAG_OUT_OF_MEMORY when the state the bytes are read into cannot be allocated. Each refusal
 * leaves the machine as it was. A restore replaces the save window, so the save callback,
 * where one is set, is called with the restored window at the end of the next frame, as it is for
 * a frame that stored into it; it is not called inside the restore. Call it between calls, never
 * from inside a callback. */
SNAG_API snag_status snag_snes_restore_bytes(snag_snes* snes, const uint8_t* bytes, size_t size);

/* One finished picture. */
typedef struct snag_video_frame {
  const uint8_t* pixels;  /* row-major from the top line, four bytes a pixel: red, green, blue, 255; the machine's own buffer, valid for the call */
  uint32_t width;         /* 256, or 512 when any line of the frame was drawn in half-pixels */
  uint32_t height;        /* 224, or 239 when the program asks for the taller picture */
  uint8_t field;          /* the frame's parity, for a host that weaves the two fields of an interlaced picture */
} snag_video_frame;

/* Called with every frame the picture processor finishes, at the end of the cycle in which the
 * frame's vertical blank begins, from inside snag_snes_run or snag_snes_step, on the calling thread
 * whichever thread drew it. It comes before the frame's NMI handler runs and before its controller
 * auto-read begins, so a pad set inside it is what that frame's auto-read latches. `frame` and its
 * pixels are valid for the call: a host that keeps the picture copies it. The callback returns
 * normally: it never unwinds through the machine (no longjmp, no exception). */
typedef void (*snag_frame_callback)(void* user, const snag_video_frame* frame);

/* Sets the frame callback and the `user` it is handed, or clears it with a NULL `callback`, which
 * is how the machine starts. The machine draws pixels only while one is set; with none it keeps
 * its registers, its memories and its state exactly as a watched machine does and draws nothing.
 * The callback is not part of the state: the state's bytes do not carry it and a restore leaves it
 * in place. Set it between calls. */
SNAG_API snag_status snag_snes_set_frame_callback(snag_snes* snes, snag_frame_callback callback,
                                                  void* user);

/* Called when a frame changed the cartridge's save window, with the whole window as it now stands:
 * `size` bytes, the size the cartridge declares. Called once a frame however many stores landed in
 * it and not at all in a frame where none did, at the end of the cycle in which the frame's
 * vertical blank begins, on the calling thread. `save` is the machine's own storage, valid for the
 * call. Where the save is kept, and whether it is, is the host's; the machine keeps no file. The
 * callback returns normally: it never unwinds through the machine (no longjmp, no exception). */
typedef void (*snag_save_callback)(void* user, const uint8_t* save, size_t size);

/* Sets the save callback and the `user` it is handed, or clears it with a NULL `callback`, which is
 * how the machine starts. It is not part of the state: the state's bytes do not carry it and a
 * restore leaves it in place. Set it between calls. */
SNAG_API snag_status snag_snes_set_save_callback(snag_snes* snes, snag_save_callback callback,
                                                 void* user);

/* The length of the copier header a file carries ahead of its image: 512 when it carries one, else
 * 0. A copier wrote 512 bytes of its own ahead of a dump; the console never sees them, so a host
 * hands snag_snes_create the file from this offset on. A header is named by a copier's own bytes,
 * or, where none signed it, by the file's length being 512 past a multiple of 1 KB. 0 for a file
 * shorter than a header and for NULL. */
SNAG_API size_t snag_copier_header_bytes(const uint8_t* file, size_t size);

/* ---- Reaching into the machine ----
 *
 * A host reads and writes the machine's memory by 24-bit bus address without spending a cycle and
 * without a register's side effect, reads a register's value with nothing moved, reaches the
 * memories the bus cannot name, and reads and writes the CPU's register file. Each is called
 * between calls, or from inside a callback on the calling thread. */

/* Writes the byte a bus address holds into `out`: work RAM, the cartridge's image, or its save. On a
 * machine built with an empty image the image's addresses read 0. SNAG_NOT_FOUND, writing nothing,
 * for a register (snag_snes_peek_register reads those) or an address the cartridge leaves open;
 * SNAG_NULL_ARGUMENT for a NULL handle or `out`. */
SNAG_API snag_status snag_snes_peek(const snag_snes* snes, uint32_t address, uint8_t* out);

/* Writes the byte a bus address holds and answers 1: work RAM, the save, or the machine's own copy
 * of the image, the byte a read of the address finds. A poke to the image never reaches a file and
 * is not in the state's bytes, which do not carry the image; a poke to the save is the host's own
 * write and is not reported to the save callback. 0, writing nothing, for a register, an address
 * the cartridge leaves open, an image address of a machine built with an empty image, or NULL. */
SNAG_API int snag_snes_poke(snag_snes* snes, uint32_t address, uint8_t value);

/* 1 when each of the `bytes` bytes from `address` is a byte snag_snes_peek answers, so the two
 * never disagree about an address; 1 for 0 bytes; else 0, and 0 for NULL. */
SNAG_API int snag_snes_addressable(const snag_snes* snes, uint32_t address, size_t bytes);

/* Writes the byte a read of the register at `address` would return, computed as the read computes
 * it, with nothing moved: no flag cleared, no port clocked, no address stepped, no latch or
 * flip-flop touched, no counter latched, and the data bus left holding what it held. A read ticks
 * the beam before it answers and this does not, so a bit the beam decides ($4212's blank flags,
 * the field bit of $213F) is answered at the position the machine stands at. SNAG_NOT_FOUND,
 * writing nothing, for an address that is not a register: memory and open bus are snag_snes_peek's.
 * SNAG_NULL_ARGUMENT for a NULL handle or `out`. */
SNAG_API snag_status snag_snes_peek_register(const snag_snes* snes, uint32_t address, uint8_t* out);

/* The memory a bus address reaches. */
typedef enum snag_space {
  SNAG_SPACE_WORK_RAM = 0,
  SNAG_SPACE_REGISTER = 1,
  SNAG_SPACE_SAVE_RAM = 2,
  SNAG_SPACE_CARTRIDGE_ROM = 3,
  SNAG_SPACE_OPEN_BUS = 4      /* an address that reaches no byte */
} snag_space;

/* The byte a bus address reaches, as the machine reads it. */
typedef struct snag_physical {
  snag_space space;
  uint32_t index;  /* the byte's offset in the 128 KB of work RAM, the register's 16-bit offset, the offset into the save or into the image, or, for open bus, the address itself */
} snag_physical;

/* Writes the byte a bus address reaches. Two addresses that reach the same byte classify the same:
 * the low 8 KB of work RAM at $7E:0000-$1FFF and at $0000-$1FFF of every system bank, a register at
 * its offset in every system bank, the save reduced to its size across its window, the image at the
 * offset the map and its mirroring reach. Every address classifies; no cycle is spent and no
 * register is touched. SNAG_NULL_ARGUMENT for a NULL handle or `out`. */
SNAG_API snag_status snag_snes_physical(const snag_snes* snes, uint32_t address, snag_physical* out);

/* The picture processor's three memories. */
#define SNAG_VRAM_BYTES 65536u  /* 32K words of tiles and tilemaps */
#define SNAG_CGRAM_BYTES 512u   /* 256 palette words */
#define SNAG_OAM_BYTES 544u     /* 128 four-byte sprite entries, then 32 bytes of their high bits */

/* Each memory read in place: SNAG_VRAM_BYTES, SNAG_CGRAM_BYTES or SNAG_OAM_BYTES bytes of the
 * machine's own storage, the same pointer for the handle's life. The bytes move as the machine runs
 * and a restore replaces them in place; read them between calls or from inside a callback on the
 * calling thread. NULL for NULL. */
SNAG_API const uint8_t* snag_snes_vram(const snag_snes* snes);
SNAG_API const uint8_t* snag_snes_cgram(const snag_snes* snes);
SNAG_API const uint8_t* snag_snes_oam(const snag_snes* snes);

/* Each writes one byte of a memory the bus cannot name, the way the chip reads it: no port address
 * steps, no latch moves, nothing else changes. The picture reads the three video memories at every
 * dot, so a write shows at the next one. snag_snes_write_apu_ram writes the audio unit's 64 KB of
 * RAM. Each waits for the thread that draws the picture or runs the audio unit, on a machine that
 * runs one. Every 16-bit address is in VRAM and in the audio unit's RAM; SNAG_BAD_ARGUMENT, writing
 * nothing, for a CGRAM address past 511 or an OAM address past 543. SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_write_vram(snag_snes* snes, uint16_t address, uint8_t value);
SNAG_API snag_status snag_snes_write_cgram(snag_snes* snes, uint16_t address, uint8_t value);
SNAG_API snag_status snag_snes_write_oam(snag_snes* snes, uint16_t address, uint8_t value);
SNAG_API snag_status snag_snes_write_apu_ram(snag_snes* snes, uint16_t address, uint8_t value);

/* Sets comm port `index` from the console's side, exactly as the CPU's store to $2140 + index does:
 * the byte the sound CPU reads at $F4 + index. The byte the sound CPU wrote, which
 * snag_snes_peek_register reads at $2140 + index, stays as it stands, and nothing else moves.
 * `index` is taken modulo 4, as the bus mirrors the four ports across $2140-$217F.
 * SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_write_apu_port(snag_snes* snes, uint8_t index, uint8_t value);

/* Writes DSP register `index` (0x00-0x7F) from the host's side, exactly as the sound CPU's write
 * through DSPDATA does: the byte is stored, a write to ENDX (0x7C) acknowledges every end flag
 * instead, a write to KON (0x4C) arms the key-on the DSP's next poll takes, and a write to a
 * register the DSP itself writes carries the DSP's standing cycle, so the DSP's own write in the
 * two cycles after it loses to this one. It spends no cycle. SNAG_BAD_ARGUMENT, writing nothing,
 * for an index past 0x7F; SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_write_apu_dsp_register(snag_snes* snes, uint8_t index, uint8_t value);

/* Writes the audio unit's byte at `address` without a fetch: its RAM, or the boot ROM where one is
 * mapped, and at 0x00F0-0x00FF the RAM beneath the registers. It waits for the audio unit's thread
 * to reach the console's time, on a machine that runs one. SNAG_NULL_ARGUMENT for a NULL handle or
 * `out`. */
SNAG_API snag_status snag_snes_peek_apu(const snag_snes* snes, uint16_t address, uint8_t* out);

/* Writes the byte the sound CPU's read of the register at `address` (0x00F0-0x00FF) would return,
 * with nothing moved, waiting for the audio unit's thread as snag_snes_peek_apu does.
 * SNAG_NOT_FOUND, writing nothing, for any other address; SNAG_NULL_ARGUMENT for a NULL handle or
 * `out`. */
SNAG_API snag_status snag_snes_peek_apu_register(const snag_snes* snes, uint16_t address,
                                                 uint8_t* out);

/* The 65816's register file as bytes, the form the machine's state carries it in, each word
 * little-endian:
 *
 *    0  pc           the program counter, within the program bank (a word)
 *    2  s            the stack pointer (a word)
 *    4  a            the accumulator, A the low byte and B the high (a word)
 *    6  x            X (a word)
 *    8  y            Y (a word)
 *   10  d            the direct-page register (a word)
 *   12  p            the processor status
 *   13  dbr          the data bank
 *   14  pbr          the program bank
 *   15  e            emulation mode, 0 or 1
 *   16  ir           the instruction being executed
 *   17  tcu          the cycle within it, 0 when the next cycle fetches
 *   18  ea           the effective address being formed (four bytes)
 *   22  ptr          the indirect pointer being read (a word)
 *   24  tmp          a low data byte held while the high one is read (a word)
 *   26  page_cross   an index addition carried past a page, 0 or 1
 *   27  nmi_pending  an NMI edge latched, 0 or 1
 *   28  irq_line     the IRQ line's level, 0 or 1
 *   29  servicing    the hardware interrupt sequence in progress: 0 none, 1 IRQ, 2 NMI
 *   30  run          0 running, 1 waiting at WAI, 2 stopped at STP
 *
 * Bytes 16 to 29 are how far into an instruction or an interrupt sequence the CPU is, so a file
 * taken part-way through one resumes exactly there. */
#define SNAG_CPU_STATE_BYTES 31u

/* Writes the CPU's register file as it stands into `out` and answers SNAG_CPU_STATE_BYTES; writes
 * nothing and answers 0 when `size` is shorter, or for a NULL handle or `out`. */
SNAG_API size_t snag_snes_cpu_state(const snag_snes* snes, uint8_t* out, size_t size);

/* Loads the CPU's register file from SNAG_CPU_STATE_BYTES bytes, live for the next cycle. The
 * interrupt lines are taken again from the machine's own registers and nothing else moves.
 * SNAG_REFUSED_BYTES, changing nothing, for bytes snag_snes_cpu_state could not have written:
 * another length, a flag byte other than 0 or 1, or an enum byte past its last. SNAG_NULL_ARGUMENT
 * for a NULL handle or `bytes`. Call it between calls, or from inside an instruction-watcher
 * callback, where the file it loads is the one the watched instruction runs under. */
SNAG_API snag_status snag_snes_set_cpu_state(snag_snes* snes, const uint8_t* bytes, size_t size);

/* ---- The observers ----
 *
 * A host told what the machine does as it does it: every access the bus carries and every CPU
 * cycle that drives an address without one, every boundary between the CPU's instructions with the
 * register file on each side, and every access and instruction of the audio unit's sound CPU. Each
 * callback is told after the fact and has nothing to answer. A callback is set between calls and is
 * not part of the state: the state's bytes do not carry it, and a restore and a reset leave it in
 * place. It returns normally: it never unwinds through the machine (no longjmp, no exception). */

/* What a CPU cycle was for, as the core drives it on the chip's pins. A transfer engine's accesses
 * and the work-RAM port's are plain data reads and writes. */
typedef enum snag_cycle_kind {
  SNAG_CYCLE_OPCODE_FETCH = 0,
  SNAG_CYCLE_OPERAND_FETCH = 1,
  SNAG_CYCLE_DATA_READ = 2,
  SNAG_CYCLE_DATA_WRITE = 3,
  SNAG_CYCLE_RMW_READ = 4,          /* a read-modify-write's read */
  SNAG_CYCLE_RMW_WRITE = 5,         /* a read-modify-write's write of the new byte */
  SNAG_CYCLE_RMW_MODIFY = 6,        /* the cycle between the two, where the byte changes inside the chip: no address is valid and nothing crosses the bus */
  SNAG_CYCLE_RMW_MODIFY_WRITE = 7,  /* the same cycle in emulation mode, which writes the byte it read back to its address before writing the new one */
  SNAG_CYCLE_VECTOR_READ = 8        /* a read of an interrupt vector */
} snag_cycle_kind;

/* Who made a bus access. The CPU tells every cycle of its own; the two transfer engines make their
 * accesses while the CPU is held off the bus; the work-RAM port reaches work RAM on its own behalf
 * when a program or a transfer moves a byte through $2180. */
typedef enum snag_access_source {
  SNAG_SOURCE_CPU = 0,
  SNAG_SOURCE_DMA = 1,        /* a general-purpose transfer */
  SNAG_SOURCE_HDMA = 2,       /* a transfer run once a line as the picture is drawn */
  SNAG_SOURCE_WRAM_PORT = 3
} snag_access_source;

/* One access as the machine made it. */
typedef struct snag_bus_access {
  uint32_t address;            /* the 24-bit bus address */
  uint8_t value;               /* a read's byte as the bus answered it, a write's as the source drove it */
  uint8_t write;               /* 1 for a write, 0 for a read */
  snag_cycle_kind kind;        /* what the cycle was for */
  snag_access_source source;   /* who made it */
  uint8_t channel;             /* the channel a transfer engine's access served, 0-7; 0 for the CPU's and the port's */
  uint8_t table;               /* 1: the HDMA engine reading its table (a line count, a direct table's value, an indirect entry's pointer) rather than a byte an indirect entry points at */
  uint8_t past_table_end;      /* 1: a table read past the table's end, one of the one or two bytes an indirect channel whose count came up 0x00 reads where a pointer would be */
  uint8_t landed_set;          /* 1: `landed` is filled */
  uint16_t landed;             /* where a write to a video data port landed: the VRAM word for $2118 or $2119, after any address translation; the palette word for $2122; the OAM byte for $2104, within the 544. 0 on every other access */
} snag_bus_access;

/* Called with every access that crossed the bus, after its value settled. `access` is valid for the
 * call. */
typedef void (*snag_bus_access_callback)(void* user, const snag_bus_access* access);

/* Called with every CPU cycle that drove `address` without a valid access. `has_kind` is 1 when the
 * pins say what the cycle was for, a read-modify-write's modify cycle, and `kind` names it; 0, with
 * `kind` SNAG_CYCLE_OPCODE_FETCH, for a plain internal cycle. */
typedef void (*snag_bus_internal_callback)(void* user, uint32_t address, uint8_t has_kind,
                                           snag_cycle_kind kind);

/* Sets the two bus callbacks and the `user` both are handed; either may be NULL, and both NULL
 * clears them, which is how the machine starts. Between them they tell the machine's whole
 * observable behavior: which addresses were read and written in what order, and how many cycles the
 * CPU spent between two instruction boundaries, every CPU access plus every internal cycle. A halted
 * cycle drives nothing and is not told, and neither are a transfer engine's overhead cycles; the
 * transfer's bytes are. Both are called on the calling thread, from inside snag_snes_run,
 * snag_snes_step and the calls into the guest. With neither set an access costs one test.
 * SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_set_bus_callbacks(snag_snes* snes, snag_bus_access_callback access,
                                                 snag_bus_internal_callback internal, void* user);

/* Called at every boundary snag_snes_step returns at, and from snag_snes_run and the calls into the
 * guest alike, so a machine run a budget at a time is told the boundaries a stepped one returns at.
 * A boundary is the end of a CPU instruction; one idle cycle of a halted core; or a cycle a transfer
 * engine held the bus for while the CPU stood between instructions, an HDMA event, told with the
 * program counter where it was. A memory refresh is not one, and its cycles count toward the
 * boundary after it.
 *
 * `before` and `after` are the register file as SNAG_CPU_STATE_BYTES bytes in the layout above,
 * valid for the call: `before` at the boundary before, or as it stood when the callback was set or
 * after the last restore, reset or snag_snes_set_cpu_state, and `after` at this boundary.
 * `master_cycles` is the master cycles from the one to the other, which is what snag_snes_step
 * answers for the instruction it runs. The call comes on the calling thread once the cycle has
 * closed, after any frame or save callback that cycle owed. Inside it snag_snes_cpu_state reads
 * `after`; nothing that moves the machine is called from it (no run, step, restore, reset or
 * snag_snes_set_cpu_state), and a call into the guest made from it is refused. */
typedef void (*snag_instruction_callback)(void* user, const uint8_t* before, const uint8_t* after,
                                          uint32_t master_cycles);

/* Sets the instruction callback and its `user`, or clears it with a NULL `callback`, which is how
 * the machine starts. The register file the machine holds as it is set is the first call's
 * `before`. With none set, snag_snes_step and snag_snes_run each pay one test a call, never one a
 * cycle. SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_set_instruction_callback(snag_snes* snes,
                                                        snag_instruction_callback callback,
                                                        void* user);

/* The sound CPU's register file as bytes, the form the machine's state carries it in, each word
 * little-endian:
 *
 *    0  pc     the program counter (a word)
 *    2  a      the accumulator
 *    3  x      X
 *    4  y      Y
 *    5  sp     the stack pointer, within page 0x01
 *    6  psw    the program status word
 *    7  run    0 running, 1 sleeping at SLEEP, 2 stopped at STOP
 *    8  ir     the instruction being executed
 *    9  tcu    the cycle within it, 0 when the next cycle fetches
 *   10  ea     the effective address being formed (a word)
 *   12  ptr    a pointer or a second address (a word)
 *   14  tmp    a byte in flight, an operand or a value (a word)
 *   16  taken  a branch condition, settled before the cycles it prices, 0 or 1
 *
 * Bytes 8 to 16 are how far into an instruction the CPU is. */
#define SNAG_SPC700_STATE_BYTES 17u

/* Called with every access the sound CPU made through the audio unit's bus, after its value settled:
 * a read carries what the bus answered (a register's value at 0x00F0-0x00FF, the boot ROM where it
 * is mapped) and a write what the CPU drove. The instruction's own fetches are told like any other
 * read. `write` is 1 for a write, 0 for a read. */
typedef void (*snag_apu_access_callback)(void* user, uint16_t address, uint8_t value, uint8_t write);

/* Called at every instruction boundary the sound CPU crosses, with its register file at the boundary
 * before and at this one as SNAG_SPC700_STATE_BYTES bytes each, valid for the call, and the cycles
 * between: the whole cost of the instruction that ran, however many calls into the machine it
 * spanned. A halted core crosses a boundary every cycle, told with no access between and the same
 * file on both sides. */
typedef void (*snag_apu_instruction_callback)(void* user, const uint8_t* before,
                                              const uint8_t* after, uint32_t cycles);

/* Sets the two audio callbacks and the `user` both are handed; either may be NULL, and both NULL
 * clears them, which is how the machine starts. They are called from inside snag_snes_run,
 * snag_snes_step and the calls into the guest, in the order the sound CPU made its accesses and
 * crossed its boundaries, on the thread the audio unit's cycles run on: the calling thread, or, on a
 * machine built with `apu_thread` 1, the machine's audio thread while the calling thread runs on
 * beside it. There a callback must be safe to call on that thread, and the only functions it calls
 * on the handle are snag_snes_peek_apu and snag_snes_peek_apu_register, which answer the audio unit
 * as it stands. A call into the guest made from either callback is refused on either thread. It
 * waits for the audio unit's thread, on a machine that runs one. SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_set_apu_callbacks(snag_snes* snes, snag_apu_access_callback access,
                                                 snag_apu_instruction_callback instruction,
                                                 void* user);

/* How the picture lines of the last finished frame were drawn. A line is taken from the frame before
 * when the registers the picture reads, the sprites gathered for it, every video-memory page and
 * palette group its reads touch and the field, where the picture reads it, are the ones it drew from
 * then, and no access to the chip landed inside its picture dots; otherwise it is drawn dot by dot,
 * and the counts after `drawn` say why. The reasons sum to `drawn`. */
typedef struct snag_line_reuse {
  uint32_t reused;       /* taken from the frame before, nothing drawn */
  uint32_t drawn;        /* drawn dot by dot */
  uint32_t first_drawn;  /* nothing to take: the first frame, a restore or a reset since, or a line last drawn by a machine nobody watched */
  uint32_t registers;    /* a register the picture reads changed */
  uint32_t scroll_only;  /* of `registers`: the ten scroll words alone changed */
  uint32_t sprites;      /* the sprites gathered for the line changed */
  uint32_t vram;         /* a VRAM page the line reads was written */
  uint32_t cgram;        /* a palette group the line reads was written */
  uint32_t mid_line;     /* a write the line's dots read landed inside its picture dots, so it was drawn to its end and not kept */
  uint32_t returned;     /* the frame before could stand in, but a call returned inside the line, so it was drawn up to the beam there and on to its end */
  uint32_t mismatches;   /* with `ppu_verify` 1: lines drawn that disagree with what the frame before recorded */
} snag_line_reuse;

/* Writes the counts of the last finished frame, read between calls or from inside a frame callback.
 * It waits for the picture thread, on a machine that runs one. SNAG_NULL_ARGUMENT for a NULL handle
 * or `out`. */
SNAG_API snag_status snag_snes_line_reuse(snag_snes* snes, snag_line_reuse* out);

/* ---- Answering an access, standing in for a routine, calling into the guest ----
 *
 * A host told before a watched access or a watched instruction takes effect, and answering it; and
 * a host running one of the guest's routines as the machine runs it. A watch is on the byte an
 * address reaches (snag_snes_physical): arming one of a byte's addresses arms every access to it
 * through any of them, disarming through another alias disarms it, and a callback is told the
 * 24-bit address the access drove, whichever alias it was. The two watchers are set, and places
 * armed and disarmed, between calls. A watcher is not part of the state: the state's bytes do not
 * carry it and a restore leaves it in place. Every callback here is called on the calling thread and
 * returns normally. */

/* What a host answers a watched access with. A read cannot be prevented, since nothing stops a CPU
 * receiving a byte, so a vetoed read delivers the byte the access would have answered; only
 * SNAG_ACCESS_INSTEAD changes what a read delivers. A value other than these three is read as
 * SNAG_ACCESS_PROCEED. */
typedef enum snag_access_action {
  SNAG_ACCESS_PROCEED = 0,  /* the access happens as it would: a read delivers its own byte, a write stores the value the source drove */
  SNAG_ACCESS_VETO = 1,     /* a write stores nothing; a read still delivers its own byte */
  SNAG_ACCESS_INSTEAD = 2   /* the byte the callback left in `*instead` takes the access's place: a read delivers it, a write stores it */
} snag_access_action;

/* Called before a watched read takes effect: the program is about to read `address`, where the
 * machine would answer `value`. `source` is which part of the machine made the access and `kind`
 * what the cycle was for, so an opcode fetch and a data read of one address are told apart, and the
 * read half of a read-modify-write from a load. `cycle` is which cycle of the instruction the access
 * is, counted as the chip spends them, 0 the opcode fetch and every cycle counted whether or not it
 * reaches the bus; for a transfer engine it is the byte's position in the channel's transfer
 * pattern, and for a table read 0 for a line count or a pointer's low byte and 1 for its high byte;
 * the work-RAM port's own access carries the cycle of the access to $2180 that drove it. Width is
 * not told, since the chip does not know it at the bus, so a host answering one byte of a two-byte
 * access answers that byte alone. `*instead` holds `value` on entry and is read for
 * SNAG_ACCESS_INSTEAD. A register with a read side effect has had it when its read is told: a read
 * of $4210 has cleared the NMI flag, a read of $2140-$2143 has taken the port's byte, and no answer
 * undoes it. */
typedef snag_access_action (*snag_access_read_callback)(void* user, uint32_t address,
                                                        uint8_t value, snag_access_source source,
                                                        snag_cycle_kind kind, uint8_t cycle,
                                                        uint8_t* instead);

/* Called before a watched write takes effect: the program is about to write `value` to `address`.
 * The other arguments are the read callback's. */
typedef snag_access_action (*snag_access_write_callback)(void* user, uint32_t address,
                                                         uint8_t value, snag_access_source source,
                                                         snag_cycle_kind kind, uint8_t cycle,
                                                         uint8_t* instead);

/* Sets the access watcher's two callbacks and the `user` both are handed, or clears them with both
 * NULL, which is how the machine starts. The watcher is told every armed access, the CPU's, either
 * transfer engine's and the work-RAM port's; the bus callbacks still tell every settled access
 * after it. With none set, or nothing armed, an access pays one test. SNAG_BAD_ARGUMENT, changing
 * nothing, when one callback is NULL and the other is not; SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_set_access_watcher(snag_snes* snes, snag_access_read_callback read,
                                                  snag_access_write_callback write, void* user);

/* Arms a watch on `bytes` bytes from `address`, for reads where `on_read` is 1 and for writes where
 * `on_write` is 1. The two directions are independent, so a host that wants writes does not make the
 * machine pay for reads. Arming a place already armed does nothing, and a `bytes` of 0 or two flags
 * of 0 arms nothing. A machine that has never armed a place holds no table at all.
 * SNAG_BAD_ARGUMENT, arming nothing, for a flag other than 0 or 1; SNAG_OUT_OF_MEMORY when the table
 * cannot be allocated; SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_watch_access(snag_snes* snes, uint32_t address, size_t bytes,
                                            uint8_t on_read, uint8_t on_write);

/* Disarms the watch on `bytes` bytes from `address` in the directions whose flag is 1. Disarming a
 * place not armed does nothing, and disarming the last armed place frees the table.
 * SNAG_BAD_ARGUMENT, disarming nothing, for a flag other than 0 or 1; SNAG_NULL_ARGUMENT for
 * NULL. */
SNAG_API snag_status snag_snes_unwatch_access(snag_snes* snes, uint32_t address, size_t bytes,
                                              uint8_t on_read, uint8_t on_write);

/* What stands at a watched instruction while it is armed: nothing, so the instruction runs once the
 * host has been told; or a return, so the routine there never runs. A return answers the fetch that
 * begins the instruction with the return's opcode in place of the byte the cartridge holds, and the
 * one instruction that runs is the return. */
typedef enum snag_standin {
  SNAG_STANDIN_NONE = 0,  /* the instruction runs after the host is told */
  SNAG_STANDIN_NEAR = 1,  /* a return within the bank (RTS), for a routine a JSR entered */
  SNAG_STANDIN_LONG = 2   /* a return across banks (RTL), for one a JSL entered */
} snag_standin;

/* Called before the instruction at a watched address runs, with the 24-bit address the fetch drives.
 * Told once for each instruction the CPU begins (a block move begins each byte it moves as an
 * instruction of its own), at a boundary the CPU takes as one: not while a transfer engine holds the
 * bus, not while the core is halted, and not at a boundary a hardware interrupt takes, where the
 * interrupted instruction is told when the handler returns to it. The machine's clock has not moved
 * for the call, and the instruction, or the return standing in for it, spends what it spends with no
 * host at all. Inside it snag_snes_cpu_state reads the register file live at the instruction,
 * snag_snes_set_cpu_state loads the file the instruction runs under, and the two calls into the
 * guest run. */
typedef void (*snag_reached_callback)(void* user, uint32_t address);

/* Sets the instruction watcher's callback and its `user`, or clears it with a NULL `callback`, which
 * is how the machine starts. With none set, or nothing armed, a cycle pays one test.
 * SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_set_instruction_watcher(snag_snes* snes,
                                                       snag_reached_callback callback, void* user);

/* Arms a watch on the instruction at `address`, with `standin` standing there while it is armed.
 * SNAG_STANDIN_NONE tells the callback and lets the instruction run; SNAG_STANDIN_NEAR and
 * SNAG_STANDIN_LONG tell it and answer the fetch with a return, so the routine's body never runs and
 * the caller resumes as it would after the routine returned, the return spending exactly what a real
 * one spends. A stand-in stands whether or not a callback is set. Arming an armed place replaces
 * what stands there. The cartridge is never written: snag_snes_peek and a data read of the byte
 * answer the cartridge. A machine that has never armed an instruction holds no table at all.
 * SNAG_BAD_ARGUMENT, arming nothing, for a stand-in past the last; SNAG_OUT_OF_MEMORY when the table
 * cannot be allocated; SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_watch_instruction(snag_snes* snes, uint32_t address,
                                                 snag_standin standin);

/* Disarms the watch on the instruction at `address`, which has nothing to put back. Disarming a
 * place not armed does nothing, and disarming the last armed instruction frees the table.
 * SNAG_NULL_ARGUMENT for NULL. */
SNAG_API snag_status snag_snes_unwatch_instruction(snag_snes* snes, uint32_t address);

/* Runs the routine at `entry` and answers 1 when it returned, 0 when the guard tripped or the call
 * was refused. The routine is the machine running: its cycles are real and priced by region, the
 * beam moves, the audio unit is paced, a transfer the routine arms runs and a hardware interrupt due
 * is taken, and the cycles are spent from the budget the host runs, so the next snag_snes_run runs
 * that much less. The audio unit stands at the console's time when the call returns.
 *
 * snag_snes_call_in_context runs the routine in the guest's own context: the registers and the stack
 * pointer as they stand, the landing pushed where the guest's own call would push it, and the whole
 * register file put back afterwards, so the interrupted program carries on unaware. What the routine
 * changed in memory stands. A host that wants the routine's registers reads them live inside an
 * instruction watch on the routine's return (SNAG_STANDIN_NONE), before the file goes back.
 *
 * snag_snes_call_on_stack runs it in a frame of the host's own: the register file is whatever the
 * host loaded with snag_snes_set_cpu_state, the stack pointer starts at `stack_top`, and nothing is
 * put back, so snag_snes_cpu_state afterwards reads the file the routine left, or the one where it
 * was abandoned.
 *
 * `returns` names the return the routine ends with: SNAG_STANDIN_NEAR pushes two bytes for a routine
 * an RTS leaves, SNAG_STANDIN_LONG three for one an RTL leaves. The landing is the program counter
 * as it stands, in the entry's bank for SNAG_STANDIN_NEAR and the current bank for
 * SNAG_STANDIN_LONG; nothing there runs. The call ends at the first instruction boundary where the
 * stack pointer is back at its value before the push and the program counter is at the landing,
 * both, so a routine that branches through the landing without returning does not end it, and an
 * interrupt taken inside the routine returns into it. The landing's bytes are pushed as
 * snag_snes_poke writes, spending no cycle. `guard` bounds a routine that never returns, in
 * instructions the routine may run, an idle cycle of a halted core counting as one; on overrun the
 * routine is abandoned at its boundary and the call answers 0. A guard of 0 runs nothing.
 *
 * A machine a snag_snes_run stopped inside an instruction, a refresh, a transfer or an interrupt
 * sequence is first run to the next instruction boundary, as snag_snes_step runs it; those cycles
 * are the guest's own, and snag_snes_call_in_context's file is the one at that boundary.
 *
 * The call is refused, answering 0 with nothing done, for `returns` SNAG_STANDIN_NONE or past the
 * last, for an entry its own bank does not map (snag_snes_addressable(snes, entry, 1) is 0), for a
 * call made from inside a bus callback, an access-watcher callback, an audio callback or the
 * instruction callback, and for NULL. From inside an instruction-watcher callback, a frame callback
 * or a save callback it runs, and a frame the routine finishes is told inside the call. A call is
 * refused after the finishing cycles, with them spent and nothing pushed, when the stack the landing
 * would land on is not memory snag_snes_poke reaches. */
SNAG_API int snag_snes_call_in_context(snag_snes* snes, uint32_t entry, snag_standin returns,
                                       size_t guard);
SNAG_API int snag_snes_call_on_stack(snag_snes* snes, uint32_t entry, uint16_t stack_top,
                                     snag_standin returns, size_t guard);

/* ---- The cartridge ----
 *
 * A cartridge image read as a value: its header, the map it uses, the board it is on, and where
 * each bus address lands, both ways; and the header a copier wrote ahead of a dump. Each function
 * reads only the bytes it is handed and needs no machine, so a tool reads an image before building
 * one. An image is `rom` and `size`; NULL with a size of 0 is the empty image. */

/* The coprocessor a cartridge's chipset byte names. A low nibble below 0x3 names none; otherwise the
 * high nibble picks one of the seven from SNAG_COPROCESSOR_DSP to SNAG_COPROCESSOR_OTHER, and 0xF
 * names a custom chip that the sub-type byte at $FFBF tells apart. */
typedef enum snag_coprocessor {
  SNAG_COPROCESSOR_NONE = 0,
  SNAG_COPROCESSOR_DSP = 1,      /* DSP-1 to DSP-4 */
  SNAG_COPROCESSOR_GSU = 2,      /* the SuperFX family */
  SNAG_COPROCESSOR_OBC1 = 3,
  SNAG_COPROCESSOR_SA1 = 4,
  SNAG_COPROCESSOR_SDD1 = 5,
  SNAG_COPROCESSOR_SRTC = 6,
  SNAG_COPROCESSOR_OTHER = 7,    /* the Super Game Boy and the Satellaview BIOS */
  SNAG_COPROCESSOR_SPC7110 = 8,  /* custom, sub-type 0x00 */
  SNAG_COPROCESSOR_ST010 = 9,    /* custom, sub-type 0x01: the ST010 and the ST011 */
  SNAG_COPROCESSOR_ST018 = 10,   /* custom, sub-type 0x02 */
  SNAG_COPROCESSOR_CX4 = 11,     /* custom, sub-type 0x10 */
  SNAG_COPROCESSOR_UNKNOWN = 12  /* a code the header's layout does not list */
} snag_coprocessor;

/* The video standard a cartridge's country byte implies. */
typedef enum snag_video_standard {
  SNAG_VIDEO_NTSC = 0,
  SNAG_VIDEO_PAL = 1,
  SNAG_VIDEO_UNKNOWN = 2
} snag_video_standard;

/* The sixteen bytes ahead of the header, at $FFB0-$FFBE, which a cartridge carries when its
 * developer byte is 0x33. */
typedef struct snag_extended_header {
  char maker_code[3];                  /* the two characters at $FFB0 and a NUL */
  char game_code[5];                   /* the four characters at $FFB2, trailing spaces and zero bytes removed, and a NUL */
  uint8_t expansion_flash_size_code;   /* $FFBC as written */
  uint8_t expansion_ram_size_code;     /* $FFBD as written */
  size_t expansion_ram_bytes;          /* the bytes that code declares, by the save's rule */
  uint8_t special_version;             /* $FFBE as written */
} snag_extended_header;

/* The interrupt vectors the CPU reads in native mode, from $00:FFE4-$00:FFEF, each the 16-bit
 * address of a handler in bank $00. */
typedef struct snag_native_vectors {
  uint16_t cop, brk, abort, nmi, irq;
} snag_native_vectors;

/* The interrupt vectors the CPU reads in emulation mode, from $00:FFF4-$00:FFFF. The CPU powers on
 * in emulation mode, so `reset` is where every cartridge starts; `irq` is shared with BRK. */
typedef struct snag_emulation_vectors {
  uint16_t cop, abort, nmi, reset, irq;
} snag_emulation_vectors;

/* What a cartridge header says, read from the site its map puts it at. A text field is NUL-
 * terminated; a zero byte inside the text ends it there. */
typedef struct snag_cartridge_header {
  size_t offset;                     /* where in the image the header sits */
  snag_map map;                      /* the map of the site it was found at: SNAG_MAP_LOROM, SNAG_MAP_HIROM or SNAG_MAP_EXHIROM */
  char title[22];                    /* the 21-byte title, trailing spaces and zero bytes removed, and a NUL */
  uint8_t map_mode;                  /* the map-mode byte as written */
  uint8_t fast_rom;                  /* 1: bit 4 of the map-mode byte, the cartridge runs at the fast rate in banks $80-$FF */
  uint8_t chipset;                   /* the chipset byte as written */
  snag_coprocessor coprocessor;      /* what the chipset byte names */
  uint8_t has_ram;                   /* 1: the chipset byte says the cartridge carries RAM */
  uint8_t has_battery;               /* 1: and a battery */
  uint8_t has_clock;                 /* 1: and a real-time clock beside its coprocessor */
  uint8_t chipset_subtype;           /* the byte at $FFBF as written */
  uint8_t rom_size_code;             /* the ROM size code as written */
  size_t rom_size_bytes;             /* the bytes that code declares */
  uint8_t save_size_code;            /* the save-RAM size code as written */
  size_t save_ram_bytes;             /* the bytes of save RAM that code declares */
  uint8_t country;                   /* the country byte as written */
  snag_video_standard video;         /* what that country runs at */
  uint8_t developer;                 /* the developer byte as written; 0x33 says an extended header follows */
  uint8_t version;                   /* the version byte as written */
  uint16_t complement;               /* the checksum's complement */
  uint16_t checksum;                 /* the checksum */
  uint8_t checksum_agrees;           /* 1: the two are each other's complement */
  uint8_t extended_set;              /* 1: the developer byte is 0x33 and `extended` is filled; 0 with `extended` zeroed */
  snag_extended_header extended;
  snag_native_vectors native;
  snag_emulation_vectors emulation;
} snag_cartridge_header;

/* Writes the header the image carries, read from the site that reads best as one. Each map puts
 * the header at its own site (LoROM at $7FC0, HiROM at $FFC0, ExHiROM at $40FFC0) and the sites
 * are scored against each other: a header whose checksum agrees with its complement, whose map-mode
 * byte names the site it sits in, and whose title reads as text is the real one. When two sites
 * read equally well, the one addressing more of the image wins, and between LoROM and HiROM,
 * LoROM. The bytes at the winning site are reported as they are, so `checksum_agrees` and `title`
 * say how much to trust them.
 *
 * The chipset byte's low nibble says what sits beside the ROM (0x0 nothing, 0x1 RAM, 0x2 RAM and a
 * battery, 0x3 a coprocessor, 0x4 with RAM, 0x5 with RAM and a battery, 0x6 with a battery, 0x9
 * with RAM, a battery and a clock, 0xA as 0x5) and the high nibble which coprocessor; a low nibble
 * of 0x2 under a nonzero high nibble reads as 0x5, and a nibble the layout does not list is
 * SNAG_COPROCESSOR_UNKNOWN with no RAM, battery or clock. The two size codes are 1 KB shifted left
 * by the code: a code past 0x0F is not a size and reads as 0, and a ROM size past 8 MB is clamped
 * to it.
 *
 * SNAG_NOT_FOUND, writing nothing, for an image too small to hold a header at any site, the empty
 * image among them; SNAG_NULL_ARGUMENT for a NULL `out`, or a NULL `rom` with a size other than 0;
 * SNAG_OUT_OF_MEMORY when the header's text cannot be allocated. */
SNAG_API snag_status snag_cartridge_header_of(const uint8_t* rom, size_t size,
                                              snag_cartridge_header* out);

/* Writes the map the image uses, read from its header: SNAG_MAP_LOROM, SNAG_MAP_HIROM or
 * SNAG_MAP_EXHIROM, never SNAG_MAP_FROM_HEADER. An image with no header, the empty image among
 * them, is LoROM, the denser layout. SNAG_NULL_ARGUMENT for a NULL `out`, or a NULL `rom` with a
 * size other than 0. */
SNAG_API snag_status snag_cartridge_map(const uint8_t* rom, size_t size, snag_map* out);

/* The bytes of save RAM the image's header declares: 0 for a cartridge with none, otherwise 1 KB
 * shifted by the size code, clamped to 128 KB. 0 for an image with no header, and for a NULL `rom`
 * with a size other than 0. */
SNAG_API size_t snag_declared_save_ram_bytes(const uint8_t* rom, size_t size);

/* The copier that wrote a dump's own file header, 512 bytes ahead of the image that the console
 * never sees. SNAG_COPIER_UNNAMED is a header no copier signed, known only by the file's length. */
typedef enum snag_copier {
  SNAG_COPIER_SUPER_WILD_CARD = 0,
  SNAG_COPIER_PRO_FIGHTER = 1,
  SNAG_COPIER_GAME_DOCTOR = 2,
  SNAG_COPIER_SUPER_UFO = 3,
  SNAG_COPIER_UNNAMED = 4
} snag_copier;

/* Every copier's header is this long, and the image starts right after it. */
#define SNAG_COPIER_HEADER_BYTES 512u

/* What a copier's header says. Which fields a copier writes depends on the copier: the Super Wild
 * Card and the Pro Fighter declare the ROM size and the mapping; the Game Doctor and the Super UFO
 * carry an ID and nothing read here. A field the copier does not write is 0, and a field it may
 * leave unwritten comes with a flag, 1 when the field is written. */
typedef struct snag_copier_header {
  snag_copier copier;
  size_t declared_rom_bytes;      /* bytes 0-1 in 8 KB units: the Super Wild Card, the Pro Fighter, and an unnamed header */
  uint8_t program_mapping_set;    /* 1: `program_mapping` is written */
  snag_map program_mapping;       /* SNAG_MAP_LOROM or SNAG_MAP_HIROM: the Super Wild Card's mode bit 4, the Pro Fighter's byte 3 */
  uint8_t save_mapping_set;       /* 1: `save_mapping` is written */
  snag_map save_mapping;          /* the Super Wild Card's mode bit 5 */
  uint8_t save_ram_set;           /* 1: `save_ram_bytes` is written */
  size_t save_ram_bytes;          /* the Super Wild Card's mode bits 3-2: 32 KB, 8 KB, 2 KB or 0 */
  uint8_t jump_entry;             /* 1: the Super Wild Card's mode bit 7, start at $8000 rather than at the reset vector */
  uint8_t multi_file;             /* 1: further files follow; the Super Wild Card's mode bit 6, the Pro Fighter's byte 2 */
  uint8_t file_type;              /* the Super Wild Card's byte 10 as written: 0x04 a program, 0x05 a battery save, 0x08 a real-time save */
  uint16_t mode_word;             /* the Pro Fighter's bytes 4-5 as written: 0x8377 ROM, 0x8347 ROM and a DSP-1, 0x82FD ROM, a DSP-1 and save RAM */
  uint8_t dsp1;                   /* 1: the Pro Fighter's mode word names a DSP-1 */
  uint8_t has_save_ram;           /* 1: the Pro Fighter's mode word names save RAM */
} snag_copier_header;

/* Writes the copier header a file carries ahead of its image. A copier is named by its own bytes:
 * the Super Wild Card by its file ID at bytes 8-9, the Game Doctor by the sixteen-byte ID it opens
 * with, the Super UFO by the ID at bytes 8-15, the Pro Fighter by one of its three mode words at
 * bytes 4-5 under a ROM-mode byte at 3 of 0x00 or 0x80. A file none of them signed carries an
 * unnamed header when its length is 512 past a multiple of 1 KB. SNAG_NOT_FOUND, writing nothing,
 * for a file that begins with its image, a file shorter than a header among them;
 * SNAG_NULL_ARGUMENT for a NULL `out`, or a NULL `file` with a size other than 0. */
SNAG_API snag_status snag_copier_header_of(const uint8_t* file, size_t size,
                                           snag_copier_header* out);

/* One line saying what the header is and declares, for a tool's report: the copier, the ROM size
 * it declares, the mappings and save it names, and, when the image of `image_bytes` that follows is
 * not the size declared, the difference. The line goes into `out`, cut to `size` - 1 characters
 * and ended with a NUL, and its whole length without the NUL into `length` where `length` is not
 * NULL, so a NULL `out` with a `size` of 0 measures it.
 *
 * SNAG_NULL_ARGUMENT for a NULL `header`, or a NULL `out` with a size other than 0;
 * SNAG_BAD_ARGUMENT, writing nothing, for a copier past the last, a flag other than 0 or 1, a
 * mapping whose flag is 1 that is not SNAG_MAP_LOROM, SNAG_MAP_HIROM or SNAG_MAP_EXHIROM, or a
 * Super Wild Card header with a save size other than 0 whose save mapping is not written;
 * SNAG_OUT_OF_MEMORY when the line cannot be allocated. */
SNAG_API snag_status snag_copier_header_text(const snag_copier_header* header, size_t image_bytes,
                                             char* out, size_t size, size_t* length);

/* The board a cartridge is on: the map the image lays across the bus under, the chip beside the ROM,
 * and the save. What a bus address reaches depends on all three: a LoROM board with no save reads
 * the image through its save window, and a coprocessor's board gives lower halves of its cartridge
 * banks to the chip. */
typedef struct snag_cartridge_board {
  snag_map map;                  /* SNAG_MAP_LOROM, SNAG_MAP_HIROM or SNAG_MAP_EXHIROM */
  snag_coprocessor coprocessor;
  size_t save_ram_bytes;         /* 0 for a cartridge with no save */
} snag_cartridge_board;

/* Writes the board the image's header declares: the map as snag_cartridge_map reads it, the
 * coprocessor from the chipset byte as snag_cartridge_header_of reads it, and the save as
 * snag_declared_save_ram_bytes reads it. An image with no header is a plain LoROM board with no
 * save. SNAG_NULL_ARGUMENT for a NULL `out`, or a NULL `rom` with a size other than 0. */
SNAG_API snag_status snag_cartridge_board_of(const uint8_t* rom, size_t size,
                                             snag_cartridge_board* out);

/* What a bus address reaches on a board. */
typedef enum snag_cartridge_region {
  SNAG_CARTRIDGE_SYSTEM = 0,      /* the lower half of a system bank: the work-RAM mirror, the registers, the expansion area */
  SNAG_CARTRIDGE_WORK_RAM = 1,    /* banks $7E-$7F */
  SNAG_CARTRIDGE_ROM = 2,         /* the cartridge's image */
  SNAG_CARTRIDGE_SAVE_RAM = 3,    /* the cartridge's save, in the map's window */
  SNAG_CARTRIDGE_COPROCESSOR = 4  /* the lower half of a LoROM cartridge bank a coprocessor's board gives to the chip */
} snag_cartridge_region;

/* The four functions below take a board as snag_cartridge_board_of writes one, or, for
 * snag_rom_address, a map. Each answers SNAG_NULL_ARGUMENT for a NULL board or `out`, and
 * SNAG_BAD_ARGUMENT, writing nothing, for a map that is not SNAG_MAP_LOROM, SNAG_MAP_HIROM or
 * SNAG_MAP_EXHIROM or a coprocessor past the last. */

/* Writes the region a 24-bit bus address lands in on `board`. Under LoROM the lower half of a
 * cartridge bank ($40-$7D and $C0-$FF below $8000) is the image on a plain board, reaching the bytes
 * the bank's upper half reaches; on a coprocessor's board every such half outside the save window
 * is the chip's. The save window is SNAG_CARTRIDGE_SAVE_RAM only on a board with a save. With none,
 * LoROM's window is the image on a plain board and the chip's on a coprocessor's, and HiROM's and
 * ExHiROM's are SNAG_CARTRIDGE_SYSTEM, which reads open bus. A coprocessor on a HiROM or ExHiROM
 * board changes nothing here. */
SNAG_API snag_status snag_cartridge_region_of(const snag_cartridge_board* board, uint32_t address,
                                              snag_cartridge_region* out);

/* Writes the image offset a ROM address reads on `board`, for an image of `image_bytes`. Through a
 * LoROM save window with no save it is the upper half's byte. An address past the image repeats it
 * the way the board does: a cartridge carries one chip per power of two in its size, wired one
 * after another, and an address past a chip reads that chip again. SNAG_NOT_FOUND, writing nothing,
 * when the address is not the image on the board (a save window with a save behind it, a chip's
 * half) or the image is empty. */
SNAG_API snag_status snag_rom_offset(const snag_cartridge_board* board, uint32_t address,
                                     size_t image_bytes, size_t* out);

/* Writes the bus address that reads image offset `offset` whole under `map`, in the banks that carry
 * the image without a gap: $00-$7D and $FE-$FF under LoROM, $C0-$FF under HiROM, and under ExHiROM
 * $C0-$FF for the first 4 MB then $40-$7D. SNAG_NOT_FOUND, writing nothing, when no address reads
 * the offset: one beyond what the map can address, or one that lands where the console keeps its
 * work RAM. */
SNAG_API snag_status snag_rom_address(snag_map map, size_t offset, uint32_t* out);

/* Writes the offset into the save an address reaches on `board`, before it is reduced to the
 * save's size. LoROM keeps the save in the lower halves of banks $70-$7D and $F0-$FF, HiROM in
 * $20-$3F and $A0-$BF at $6000-$7FFF, ExHiROM in $80-$BF at $6000-$7FFF. SNAG_NOT_FOUND, writing
 * nothing, for an address outside the save window or a board with no save. */
SNAG_API snag_status snag_save_ram_offset(const snag_cartridge_board* board, uint32_t address,
                                          size_t* out);

#ifdef __cplusplus
}
#endif

#endif /* SNAGGLETOOTH_H */
