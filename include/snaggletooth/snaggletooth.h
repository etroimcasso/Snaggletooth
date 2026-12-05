/*
 * The console from C: a thin layer over the C++ library (`snaggletooth/snes/snes.h`), for a
 * program written in C and for any language that calls C. One handle is one machine. Every
 * value crosses as a fixed-width integer or a size_t; a function that can refuse a call answers
 * a snag_status. Nothing here keeps a pointer the caller hands it past the call, except a
 * callback and its `user`.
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
#define SNAG_API_VERSION 1u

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
  SNAG_SAVE_SIZE_DIFFERS = 6  /* a state whose save is another size than the machine's */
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

/* Puts a controller in a port, or with a NULL `pad` takes it out, which is how the machine starts.
 * The program sees it as it sees a real one, through the auto-read once a frame and through the
 * serial ports whenever it clocks them, so a pad presented before a frame's vertical blank is what
 * that frame's auto-read returns. The pad is part of the machine's state: the state's bytes carry
 * it and a restore puts it back. SNAG_BAD_ARGUMENT, changing nothing, for a port past the second or
 * a button byte other than 0 or 1. */
SNAG_API snag_status snag_snes_set_joypad(snag_snes* snes, snag_port port, const snag_joypad* pad);

/* Writes the controller in a port: `present` 1 and the pad's twelve bytes, or `present` 0 and
 * twelve zeros for an empty port. `out` and `present` may each be NULL. SNAG_BAD_ARGUMENT for a
 * port past the second. */
SNAG_API snag_status snag_snes_joypad(const snag_snes* snes, snag_port port, snag_joypad* out,
                                      uint8_t* present);

/* Drains the 32 kHz stereo frames the audio unit has produced since the last drain into `out`, at
 * most `max_frames` of them, each two int16_t, left then right, and answers how many it wrote.
 * Frames past `max_frames` stay queued for the next drain, and nothing is allocated. The machine
 * paces the audio unit, so frames accumulate as it runs, and a host drains often enough to bound
 * the queue: one NTSC frame produces about 532. 0 for a NULL handle or a NULL `out`. */
SNAG_API size_t snag_snes_take_audio(snag_snes* snes, int16_t* out, size_t max_frames);

/* The length of the machine's state as bytes: 268858 plus the save's size. 0 for NULL. */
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
 * byte past its last, or an empty port with a button pressed. SNAG_SAVE_SIZE_DIFFERS for a state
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

#ifdef __cplusplus
}
#endif

#endif /* SNAGGLETOOTH_H */
