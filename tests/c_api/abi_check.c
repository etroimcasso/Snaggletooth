/*
 * The C API's header compiled as C by the platform's C compiler and the shared library driven
 * from C, which is what every binding does. It builds a machine over a small cartridge, runs it,
 * drains its audio, takes and restores its state, presents a pad, takes a picture, reaches into its
 * memory, registers and register file, counts what its callbacks are told, answers an access, watches
 * an instruction, calls a routine of its own, and reads the cartridge's board and where an address
 * lands, checking each answer. Each step prints its name; the program returns 0 when every step holds and
 * the failing step's number otherwise.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snaggletooth/snaggletooth.h"

#define IMAGE_BYTES 32768u
#define NTSC_FRAME 357366u
#define STATE_BYTES_NO_SAVE 268956u

/*
 * A one-bank LoROM image with no header, run in emulation mode.
 *
 *   $8000  LDA #$81     ; NMI on, the controllers read once a frame
 *          STA $4200
 *   loop:  WAI
 *          BRA loop
 *   $8010  LDA $4210    ; the NMI handler: acknowledge, count the frame
 *          INC $0012
 *   $8016  RTI          ; also the IRQ handler
 *   $8020  INC $0014    ; a routine the host calls
 *          RTS
 *
 * Vectors (emulation mode): NMI $FFFA -> $8010, reset $FFFC -> $8000, IRQ $FFFE -> $8016.
 */
static uint8_t image[IMAGE_BYTES];

static void build_image(void) {
  static const uint8_t reset_code[] = {0xA9, 0x81, 0x8D, 0x00, 0x42, 0xCB, 0x80, 0xFD};
  static const uint8_t nmi_code[] = {0xAD, 0x10, 0x42, 0xEE, 0x12, 0x00, 0x40};
  static const uint8_t routine_code[] = {0xEE, 0x14, 0x00, 0x60};
  memset(image, 0, sizeof image);
  memcpy(image + 0x0000u, reset_code, sizeof reset_code);
  memcpy(image + 0x0010u, nmi_code, sizeof nmi_code);
  memcpy(image + 0x0020u, routine_code, sizeof routine_code);
  image[0x7FFAu] = 0x10u;
  image[0x7FFBu] = 0x80u;
  image[0x7FFCu] = 0x00u;
  image[0x7FFDu] = 0x80u;
  image[0x7FFEu] = 0x16u;
  image[0x7FFFu] = 0x80u;
}

struct frame_count {
  unsigned frames;
  uint32_t width;
  uint32_t height;
};

static void count_frame(void* user, const snag_video_frame* frame) {
  struct frame_count* count = (struct frame_count*)user;
  count->frames += 1u;
  count->width = frame->width;
  count->height = frame->height;
}

static void count_access(void* user, const snag_bus_access* access) {
  (void)access;
  *(unsigned long*)user += 1u;
}

struct watch_count {
  unsigned long reads;
  unsigned long writes;
};

static snag_access_action count_read(void* user, uint32_t address, uint8_t value, snag_access_source source,
                                     snag_cycle_kind kind, uint8_t cycle, uint8_t* instead) {
  (void)address;
  (void)value;
  (void)source;
  (void)kind;
  (void)cycle;
  (void)instead;
  ((struct watch_count*)user)->reads += 1u;
  return SNAG_ACCESS_PROCEED;
}

static snag_access_action count_write(void* user, uint32_t address, uint8_t value, snag_access_source source,
                                      snag_cycle_kind kind, uint8_t cycle, uint8_t* instead) {
  (void)address;
  (void)value;
  (void)source;
  (void)kind;
  (void)cycle;
  (void)instead;
  ((struct watch_count*)user)->writes += 1u;
  return SNAG_ACCESS_PROCEED;
}

static void count_reached(void* user, uint32_t address) {
  (void)address;
  *(unsigned long*)user += 1u;
}

static int step_number;

static int check(int holds, const char* name) {
  step_number += 1;
  printf("%2d %s: %s\n", step_number, name, holds ? "ok" : "FAILED");
  return holds;
}

int main(void) {
  snag_snes_options options;
  snag_snes* snes = NULL;
  snag_region region = SNAG_REGION_PAL;
  snag_joypad pad;
  snag_joypad read_back;
  uint8_t present = 0u;
  int16_t audio[2u * 1024u];
  size_t state_size = 0u;
  uint8_t* state = NULL;
  uint16_t hpos = 0xFFFFu, vpos = 0xFFFFu;
  uint8_t field = 0xFFu;
  snag_button button = SNAG_BUTTON_B;
  snag_console_clock clock;
  struct frame_count count = {0u, 0u, 0u};
  int result = 0;

  build_image();

  memset(&options, 0, sizeof options);
  options.size = sizeof options;
  if (!check(snag_snes_options_default(&options) == SNAG_OK && options.region == SNAG_REGION_NTSC &&
                 options.ipl_stub == 1u,
             "options sized and defaulted")) {
    return step_number;
  }
  options.rom = image;
  options.rom_size = sizeof image;

  if (!check(snag_snes_create(&options, &snes) == SNAG_OK && snes != NULL, "create")) {
    return step_number;
  }

  if (!check(snag_snes_region(snes, &region) == SNAG_OK && region == SNAG_REGION_NTSC, "region")) {
    result = step_number;
    goto done;
  }

  memset(&pad, 0, sizeof pad);
  pad.start = 1u;
  memset(&read_back, 0, sizeof read_back);
  if (!check(snag_snes_set_joypad(snes, SNAG_PORT_ONE, &pad) == SNAG_OK &&
                 snag_snes_joypad(snes, SNAG_PORT_ONE, &read_back, &present) == SNAG_OK &&
                 present == 1u && memcmp(&pad, &read_back, sizeof pad) == 0,
             "a pad presented and read back")) {
    result = step_number;
    goto done;
  }

  {
    snag_multitap tap;
    snag_multitap tap_back;
    snag_port_kind kind = SNAG_PORT_EMPTY;
    memset(&tap, 0, sizeof tap);
    memset(&tap_back, 0xA5, sizeof tap_back);
    tap.pads[3].a = 1u;
    tap.present[0] = 1u;
    tap.present[3] = 1u;
    if (!check(snag_snes_set_multitap(snes, SNAG_PORT_TWO, &tap) == SNAG_OK &&
                   snag_snes_port_kind(snes, SNAG_PORT_TWO, &kind) == SNAG_OK && kind == SNAG_PORT_MULTITAP &&
                   snag_snes_multitap(snes, SNAG_PORT_TWO, &tap_back) == SNAG_OK &&
                   memcmp(&tap, &tap_back, sizeof tap) == 0,
               "a multitap presented and read back")) {
      result = step_number;
      goto done;
    }
  }

  if (!check(snag_snes_run(snes, NTSC_FRAME) == NTSC_FRAME, "one frame run")) {
    result = step_number;
    goto done;
  }

  {
    const size_t drained = snag_snes_take_audio(snes, audio, 1024u);
    if (!check(drained > 500u && drained < 600u, "a frame's audio drained")) {
      result = step_number;
      goto done;
    }
  }

  state_size = snag_snes_state_size(snes);
  if (!check(state_size == STATE_BYTES_NO_SAVE, "the state's size")) {
    result = step_number;
    goto done;
  }

  state = (uint8_t*)malloc(state_size);
  if (!check(state != NULL && snag_snes_state_bytes(snes, state, state_size) == state_size,
             "the state taken as bytes")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_snes_restore_bytes(snes, state, state_size) == SNAG_OK, "the state restored")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_snes_step(snes) > 0u, "one instruction stepped")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_snes_beam(snes, &hpos, &vpos, &field) == SNAG_OK && hpos != 0xFFFFu &&
                 vpos != 0xFFFFu && field <= 1u,
             "the beam read")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_button_name(SNAG_BUTTON_B) != NULL && strcmp(snag_button_name(SNAG_BUTTON_B), "b") == 0,
             "a button's name")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_button_from_name("R", &button) == 1 && button == SNAG_BUTTON_R, "a name's button")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_console_clock_of(SNAG_REGION_NTSC, &clock) == SNAG_OK &&
                 clock.master_cycles_per_frame == NTSC_FRAME,
             "the console clock")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_copier_header_bytes(image, sizeof image) == 0u, "no copier header")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_api_version() == SNAG_API_VERSION, "the API version")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_version() != NULL, "the library version")) {
    result = step_number;
    goto done;
  }

  if (!check(snag_snes_set_frame_callback(snes, count_frame, &count) == SNAG_OK &&
                 snag_snes_run(snes, NTSC_FRAME) == NTSC_FRAME && count.frames == 1u &&
                 count.width == 256u && count.height == 224u,
             "a picture handed over")) {
    result = step_number;
    goto done;
  }

  {
    uint8_t byte = 0u;
    if (!check(snag_snes_peek(snes, 0x7E0012u, &byte) == SNAG_OK && byte > 0u,
               "the frame count peeked")) {
      result = step_number;
      goto done;
    }
    if (!check(snag_snes_poke(snes, 0x7E0012u, 0u) == 1 && snag_snes_peek(snes, 0x7E0012u, &byte) == SNAG_OK &&
                   byte == 0u,
               "the frame count poked")) {
      result = step_number;
      goto done;
    }
    if (!check(snag_snes_peek_register(snes, 0x004210u, &byte) == SNAG_OK, "a register's value")) {
      result = step_number;
      goto done;
    }
  }

  {
    snag_physical place;
    memset(&place, 0, sizeof place);
    if (!check(snag_snes_physical(snes, 0x000012u, &place) == SNAG_OK &&
                   place.space == SNAG_SPACE_WORK_RAM && place.index == 0x12u,
               "the byte an address reaches")) {
      result = step_number;
      goto done;
    }
  }

  if (!check(snag_snes_vram(snes) != NULL, "VRAM read in place")) {
    result = step_number;
    goto done;
  }

  {
    uint8_t file[SNAG_CPU_STATE_BYTES];
    if (!check(snag_snes_cpu_state(snes, file, sizeof file) == SNAG_CPU_STATE_BYTES,
               "the CPU's register file")) {
      result = step_number;
      goto done;
    }
  }

  {
    unsigned long accesses = 0u;
    if (!check(snag_snes_set_bus_callbacks(snes, count_access, NULL, &accesses) == SNAG_OK &&
                   snag_snes_run(snes, NTSC_FRAME) == NTSC_FRAME && accesses > 0u &&
                   snag_snes_set_bus_callbacks(snes, NULL, NULL, NULL) == SNAG_OK,
               "a frame's bus accesses told")) {
      result = step_number;
      goto done;
    }
  }

  {
    struct watch_count watched = {0u, 0u};
    if (!check(snag_snes_set_access_watcher(snes, count_read, count_write, &watched) == SNAG_OK &&
                   snag_snes_watch_access(snes, 0x7E0012u, 1u, 0u, 1u) == SNAG_OK &&
                   snag_snes_run(snes, NTSC_FRAME) == NTSC_FRAME && watched.writes > 0u && watched.reads == 0u &&
                   snag_snes_unwatch_access(snes, 0x7E0012u, 1u, 0u, 1u) == SNAG_OK &&
                   snag_snes_set_access_watcher(snes, NULL, NULL, NULL) == SNAG_OK,
               "the frame count's store watched")) {
      result = step_number;
      goto done;
    }
  }

  {
    unsigned long reached = 0u;
    if (!check(snag_snes_set_instruction_watcher(snes, count_reached, &reached) == SNAG_OK &&
                   snag_snes_watch_instruction(snes, 0x008010u, SNAG_STANDIN_NONE) == SNAG_OK &&
                   snag_snes_run(snes, NTSC_FRAME) == NTSC_FRAME && reached > 0u &&
                   snag_snes_unwatch_instruction(snes, 0x008010u) == SNAG_OK &&
                   snag_snes_set_instruction_watcher(snes, NULL, NULL) == SNAG_OK,
               "the handler's first instruction watched")) {
      result = step_number;
      goto done;
    }
  }

  {
    uint8_t byte = 0u;
    if (!check(snag_snes_call_in_context(snes, 0x008020u, SNAG_STANDIN_NEAR, 100u) == 1 &&
                   snag_snes_peek(snes, 0x7E0014u, &byte) == SNAG_OK && byte == 1u,
               "a routine called")) {
      result = step_number;
      goto done;
    }
  }

  {
    snag_cartridge_board board;
    snag_cartridge_region where = SNAG_CARTRIDGE_SYSTEM;
    size_t offset = 1u;
    snag_copier_header copier;
    memset(&board, 0, sizeof board);
    if (!check(snag_cartridge_board_of(image, IMAGE_BYTES, &board) == SNAG_OK && board.map == SNAG_MAP_LOROM &&
                   board.save_ram_bytes == 0u,
               "the cartridge's board")) {
      result = step_number;
      goto done;
    }
    if (!check(snag_cartridge_region_of(&board, 0x008000u, &where) == SNAG_OK && where == SNAG_CARTRIDGE_ROM,
               "where an address lands")) {
      result = step_number;
      goto done;
    }
    if (!check(snag_rom_offset(&board, 0x008000u, IMAGE_BYTES, &offset) == SNAG_OK && offset == 0u,
               "the image byte an address reads")) {
      result = step_number;
      goto done;
    }
    if (!check(snag_copier_header_of(image, IMAGE_BYTES, &copier) == SNAG_NOT_FOUND, "no copier header read")) {
      result = step_number;
      goto done;
    }
  }

done:
  free(state);
  snag_snes_destroy(snes);
  if (result == 0) printf("every step holds\n");
  return result;
}
