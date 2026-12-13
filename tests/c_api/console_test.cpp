// The C API over the console (`snaggletooth/snaggletooth.h`). Each case builds a machine through
// the C surface and, beside it, the same machine through the C++ one (`snes/snes.h`), drives both
// the same way, and holds them to the same bytes: the state at every return, the audio, every
// picture and every save report. The rest hold each function to the C++ call it forwards to: the
// defaults and the size rule, the refusals and their statuses, the controllers, the button
// vocabulary, the clock and the copier header.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/snaggletooth.h"
#include "snaggletooth/snes/cartridge.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"
#include "snaggletooth/version.h"
#include "twin.h"

namespace snaggletooth {
namespace {

using namespace c_api_test;

// ---- the options -------------------------------------------------------------------------

TEST(SnagConsole, TheDefaultsAreTheConfigurations) {
  snag_snes_options options;
  std::memset(&options, 0xA5, sizeof options);
  options.size = sizeof options;
  ASSERT_EQ(snag_snes_options_default(&options), SNAG_OK);
  const SnesConfig defaults;
  EXPECT_EQ(options.size, sizeof options);
  EXPECT_EQ(options.rom, nullptr);
  EXPECT_EQ(options.rom_size, 0u);
  EXPECT_EQ(options.region, SNAG_REGION_NTSC);
  EXPECT_EQ(options.map, SNAG_MAP_FROM_HEADER);
  EXPECT_EQ(options.ipl_stub, 1u);
  EXPECT_EQ(options.ipl_stub == 1u, defaults.iplStub);
  EXPECT_EQ(options.save_ram_set, 0u);
  EXPECT_EQ(options.save_ram_bytes, 0u);
  EXPECT_EQ(options.boot_rom, nullptr);
  EXPECT_EQ(options.apu_thread, 0u);
  EXPECT_EQ(options.ppu_thread, 0u);
  EXPECT_EQ(options.ppu_verify, 0u);
  EXPECT_EQ(options.thread_start, nullptr);
  EXPECT_EQ(options.thread_start_context, nullptr);
  EXPECT_FALSE(static_cast<bool>(defaults.threadStart));

  // A size shorter than the first version's is refused, and nothing past `size` is written.
  snag_snes_options short_;
  std::memset(&short_, 0xA5, sizeof short_);
  short_.size = 8u;
  snag_snes_options before = short_;
  EXPECT_EQ(snag_snes_options_default(&short_), SNAG_SHORT_STRUCT);
  EXPECT_EQ(std::memcmp(&short_, &before, sizeof short_), 0);
  short_.size = kFirstOptionsBytes - 1u;
  EXPECT_EQ(snag_snes_options_default(&short_), SNAG_SHORT_STRUCT);
  std::vector<std::uint8_t> rom = litCartridge();
  short_.rom = rom.data();
  short_.rom_size = rom.size();
  snag_snes* none = nullptr;
  EXPECT_EQ(snag_snes_create(&short_, &none), SNAG_SHORT_STRUCT);
  EXPECT_EQ(none, nullptr);

  // Exactly the first version's size is enough.
  snag_snes_options exact;
  std::memset(&exact, 0xA5, sizeof exact);
  exact.size = kFirstOptionsBytes;
  EXPECT_EQ(snag_snes_options_default(&exact), SNAG_OK);
  EXPECT_EQ(exact.ppu_verify, 0u);
  // The fields after the first version's are a caller's of that size to keep: neither is
  // written, and a machine built from it makes no call through them.
  const auto* past = reinterpret_cast<const std::uint8_t*>(&exact) + kFirstOptionsBytes;
  for (std::size_t i = 0; i < sizeof exact - kFirstOptionsBytes; ++i) EXPECT_EQ(past[i], 0xA5u) << i;
  exact.rom = rom.data();
  exact.rom_size = rom.size();
  exact.apu_thread = 1u;
  snag_snes* firstVersion = nullptr;
  ASSERT_EQ(snag_snes_create(&exact, &firstVersion), SNAG_OK);
  EXPECT_GT(snag_snes_run(firstVersion, 1000u), 0u);
  snag_snes_destroy(firstVersion);

  // A size past the library's is read as the library's: the fields are filled and the bytes past
  // them are left alone.
  struct Longer {
    snag_snes_options options;
    std::array<std::uint8_t, 64> after;
  };
  Longer longer;
  std::memset(&longer, 0xA5, sizeof longer);
  longer.options.size = sizeof(snag_snes_options) + 64u;
  EXPECT_EQ(snag_snes_options_default(&longer.options), SNAG_OK);
  EXPECT_EQ(longer.options.size, sizeof(snag_snes_options) + 64u);
  EXPECT_EQ(longer.options.region, SNAG_REGION_NTSC);
  EXPECT_EQ(longer.options.ipl_stub, 1u);
  EXPECT_EQ(longer.options.ppu_verify, 0u);
  for (const std::uint8_t b : longer.after) EXPECT_EQ(b, 0xA5u);
  longer.options.rom = rom.data();
  longer.options.rom_size = rom.size();
  snag_snes* built = nullptr;
  EXPECT_EQ(snag_snes_create(&longer.options, &built), SNAG_OK);
  EXPECT_NE(built, nullptr);
  snag_snes_destroy(built);
}

TEST(SnagConsole, EachOfTheMachinesThreadsIsHandedToTheHostAsItStarts) {
  const std::vector<std::uint8_t> rom = litCartridge();
  struct Starts {
    std::mutex mutex;
    std::vector<std::thread::id> on;
  };
  const auto record = [](void* context) {
    Starts& starts = *static_cast<Starts*>(context);
    const std::lock_guard lock(starts.mutex);
    starts.on.push_back(std::this_thread::get_id());
  };
  const auto built = [&](std::uint8_t audio, std::uint8_t picture, Starts& starts) {
    snag_snes_options options = litOptions(rom);
    options.apu_thread = audio;
    options.ppu_thread = picture;
    options.thread_start = record;
    options.thread_start_context = &starts;
    snag_snes* snes = nullptr;
    EXPECT_EQ(snag_snes_create(&options, &snes), SNAG_OK);
    return snes;
  };

  // Both threads: one call on each, with the context, on two threads apart from the caller,
  // at the first call into the machine and not again at the next.
  Starts both;
  snag_snes* two = built(1u, 1u, both);
  EXPECT_TRUE(both.on.empty());
  EXPECT_GT(snag_snes_run(two, 89341u), 0u);
  EXPECT_GT(snag_snes_run(two, 89341u), 0u);
  {
    const std::lock_guard lock(both.mutex);
    ASSERT_EQ(both.on.size(), 2u);
    EXPECT_NE(both.on[0], both.on[1]);
    EXPECT_NE(both.on[0], std::this_thread::get_id());
    EXPECT_NE(both.on[1], std::this_thread::get_id());
  }
  snag_snes_destroy(two);

  // With neither thread on, it is never called.
  Starts none;
  snag_snes* inline_ = built(0u, 0u, none);
  EXPECT_GT(snag_snes_run(inline_, 89341u), 0u);
  EXPECT_TRUE(none.on.empty());
  snag_snes_destroy(inline_);
}

// ---- one machine, two surfaces --------------------------------------------------------------

TEST(SnagConsole, AMachineDrivenThroughCIsTheMachineDrivenThroughCpp) {
  const std::vector<std::uint8_t> rom = litCartridge();
  constexpr int kFrames = 120;
  const std::uint8_t offOn[] = {0u, 1u};
  for (const std::uint8_t apuThread : offOn) {
    for (const std::uint8_t ppuThread : offOn) {
      SCOPED_TRACE("apu_thread " + std::to_string(apuThread) + ", ppu_thread " +
                   std::to_string(ppuThread));
      snag_snes_options options = litOptions(rom);
      options.apu_thread = apuThread;
      options.ppu_thread = ppuThread;
      Twin twin(options);
      twin.watch();
      for (int n = 0; n < kFrames; ++n) {
        const snag_joypad one = padHolding({static_cast<snag_button>(n % 12)});
        const snag_joypad two = padHolding({});
        twin.pads(&one, n % 2 == 1 ? nullptr : &two);
        twin.frame();
        twin.same(n);
      }
      EXPECT_EQ(twin.cReports.frames.size(), std::size_t{kFrames});
      for (const Frame& frame : twin.cReports.frames) {
        EXPECT_EQ(frame.width, 256u);
        EXPECT_EQ(frame.height, 224u);
      }
      // The handler stores in every frame's NMI, which follows that frame's report, so every
      // report but the first carries the store before it.
      EXPECT_EQ(twin.cReports.saves.size(), std::size_t{kFrames - 1});
      for (const std::vector<std::uint8_t>& save : twin.cReports.saves) {
        EXPECT_EQ(save.size(), kLitSaveBytes);
      }
    }
  }

  // The headed cartridge, its map and its save read from its own header on both sides.
  const std::vector<std::uint8_t> headed = headedCartridge();
  snag_snes_options options = defaultOptions();
  options.rom = headed.data();
  options.rom_size = headed.size();
  Twin twin(options);
  for (int n = 0; n < 10; ++n) {
    twin.frame();
    twin.same(n);
  }
  EXPECT_EQ(snag_snes_state_size(twin.c), kStateBytesNoSave + kHeadedSaveBytes);
  EXPECT_EQ(cartridgeBoard(headed).map, CartridgeMap::HiRom);
}

TEST(SnagConsole, RunAndStepAnswerWhatTheMachineAnswers) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  const std::vector<std::uint8_t> atStart = bytesOf(twin.c);
  EXPECT_EQ(snag_snes_run(twin.c, 0u), 0u);
  EXPECT_EQ(bytesOf(twin.c), atStart);
  EXPECT_EQ(snag_snes_run(twin.c, kNtscFrame), kNtscFrame);
  EXPECT_EQ(twin.cpp->run(kNtscFrame), kNtscFrame);
  EXPECT_EQ(snag_snes_run(twin.c, 1000u), 1000u);
  EXPECT_EQ(twin.cpp->run(1000u), 1000u);
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
  for (int i = 0; i < 40; ++i) {
    SCOPED_TRACE("step " + std::to_string(i));
    const std::uint32_t fromC = snag_snes_step(twin.c);
    EXPECT_GT(fromC, 0u);
    EXPECT_EQ(fromC, twin.cpp->step());
    EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
    std::uint16_t hpos = 0xFFFFu;
    std::uint16_t vpos = 0xFFFFu;
    std::uint8_t field = 0xFFu;
    ASSERT_EQ(snag_snes_beam(twin.c, &hpos, &vpos, &field), SNAG_OK);
    EXPECT_EQ(hpos, twin.cpp->state().hpos);
    EXPECT_EQ(vpos, twin.cpp->state().vpos);
    EXPECT_EQ(field, twin.cpp->state().field);
  }
  // Any of the three may be left out.
  std::uint16_t vpos = 0xFFFFu;
  EXPECT_EQ(snag_snes_beam(twin.c, nullptr, &vpos, nullptr), SNAG_OK);
  EXPECT_EQ(vpos, twin.cpp->state().vpos);
  EXPECT_EQ(snag_snes_beam(twin.c, nullptr, nullptr, nullptr), SNAG_OK);
}

// ---- the state as bytes --------------------------------------------------------------------

TEST(SnagConsole, TheStateBytesRoundTripAndTheWrongOnesAreRefused) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  const std::size_t size = snag_snes_state_size(twin.c);
  EXPECT_EQ(size, twin.cpp->state().byteSize());
  EXPECT_EQ(size, kStateBytesNoSave + kLitSaveBytes);

  std::vector<std::uint8_t> exact(size);
  EXPECT_EQ(snag_snes_state_bytes(twin.c, exact.data(), exact.size()), size);
  EXPECT_EQ(exact, twin.cpp->state().asBytes());

  std::vector<std::uint8_t> shortBuffer(size - 1u, 0xA5u);
  EXPECT_EQ(snag_snes_state_bytes(twin.c, shortBuffer.data(), shortBuffer.size()), 0u);
  for (const std::uint8_t b : shortBuffer) {
    if (b != 0xA5u) {
      ADD_FAILURE() << "a short buffer was written";
      break;
    }
  }

  std::vector<std::uint8_t> atTen;
  std::vector<std::uint8_t> atThirty;
  for (int n = 1; n <= 30; ++n) {
    twin.frame();
    if (n == 10) atTen = bytesOf(twin.c);
  }
  atThirty = bytesOf(twin.c);
  EXPECT_NE(atTen, atThirty);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, atTen.data(), atTen.size()), SNAG_OK);
  EXPECT_EQ(bytesOf(twin.c), atTen);
  for (int n = 11; n <= 30; ++n) EXPECT_EQ(snag_snes_run(twin.c, kNtscFrame), kNtscFrame);
  EXPECT_EQ(bytesOf(twin.c), atThirty);

  // Another layout version is not bytes this library writes.
  std::vector<std::uint8_t> otherVersion = atTen;
  otherVersion[0] = static_cast<std::uint8_t>(otherVersion[0] + 1u);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, otherVersion.data(), otherVersion.size()),
            SNAG_REFUSED_BYTES);
  EXPECT_EQ(bytesOf(twin.c), atThirty);

  // A state of a machine whose save is another size.
  const std::vector<std::uint8_t> rom2 = litCartridge();
  snag_snes_options larger = litOptions(rom2);
  larger.save_ram_bytes = 8192u;
  snag_snes* other = nullptr;
  ASSERT_EQ(snag_snes_create(&larger, &other), SNAG_OK);
  const std::vector<std::uint8_t> otherBytes = bytesOf(other);
  snag_snes_destroy(other);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, otherBytes.data(), otherBytes.size()),
            SNAG_SAVE_SIZE_DIFFERS);
  EXPECT_EQ(bytesOf(twin.c), atThirty);
}

// ---- the controllers -----------------------------------------------------------------------

TEST(SnagConsole, AControllerIsPresentedAndPulled) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  const std::array<std::uint8_t, kButtonCount> zeros{};
  for (const snag_port port : {SNAG_PORT_ONE, SNAG_PORT_TWO}) {
    snag_joypad out;
    std::memset(&out, 0xA5, sizeof out);
    std::uint8_t present = 0xA5u;
    ASSERT_EQ(snag_snes_joypad(twin.c, port, &out, &present), SNAG_OK);
    EXPECT_EQ(present, 0u);
    EXPECT_EQ(bytesOf(out), zeros);
  }

  const snag_joypad held = padHolding({SNAG_BUTTON_B, SNAG_BUTTON_START, SNAG_BUTTON_A});
  ASSERT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_TWO, &held), SNAG_OK);
  snag_joypad out{};
  std::uint8_t present = 0u;
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_TWO, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(bytesOf(out), bytesOf(held));
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_ONE, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 0u);

  // A NULL pad pulls it.
  ASSERT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_TWO, nullptr), SNAG_OK);
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_TWO, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(bytesOf(out), zeros);

  // A port past the second, and a button byte other than 0 or 1, are refused and change nothing.
  EXPECT_EQ(snag_snes_set_joypad(twin.c, outOfRange<snag_port>(2), &held), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_joypad(twin.c, outOfRange<snag_port>(2), &out, &present), SNAG_BAD_ARGUMENT);
  ASSERT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_ONE, &held), SNAG_OK);
  snag_joypad two = held;
  two.x = 2u;
  EXPECT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_ONE, &two), SNAG_BAD_ARGUMENT);
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_ONE, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(bytesOf(out), bytesOf(held));

  // The program reads what the C++ machine's program reads with the same pad.
  twin.pads(&held, nullptr);
  for (int n = 0; n < 3; ++n) twin.frame();
  const std::vector<std::uint8_t> bytes = bytesOf(twin.c);
  const std::optional<std::uint8_t> read = twin.cpp->peek(0x7E0010u);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(bytes[kWramInBytes + 0x0010u], *read);
  EXPECT_EQ(bytes, twin.cpp->state().asBytes());
}

TEST(SnagConsole, AMultitapIsPresentedReadAndPulled) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  snag_port_kind kind = SNAG_PORT_MULTITAP;
  ASSERT_EQ(snag_snes_port_kind(twin.c, SNAG_PORT_TWO, &kind), SNAG_OK);
  EXPECT_EQ(kind, SNAG_PORT_EMPTY);

  // Sockets A, C and D hold pads; B is empty, its buttons set and disregarded.
  snag_multitap tap{};
  tap.pads[0] = padHolding({SNAG_BUTTON_B, SNAG_BUTTON_START});
  tap.pads[1] = padHolding({SNAG_BUTTON_X});
  tap.pads[2] = padHolding({SNAG_BUTTON_Y, SNAG_BUTTON_L});
  tap.pads[3] = padHolding({SNAG_BUTTON_A, SNAG_BUTTON_R});
  tap.present[0] = 1u;
  tap.present[2] = 1u;
  tap.present[3] = 1u;
  const snag_joypad one = padHolding({SNAG_BUTTON_SELECT});
  twin.pads(&one, nullptr);
  twin.multitap(SNAG_PORT_TWO, tap);

  ASSERT_EQ(snag_snes_port_kind(twin.c, SNAG_PORT_TWO, &kind), SNAG_OK);
  EXPECT_EQ(kind, SNAG_PORT_MULTITAP);
  EXPECT_EQ(twin.cpp->portKind(JoypadPort::Two), PortKind::Multitap);
  ASSERT_EQ(snag_snes_port_kind(twin.c, SNAG_PORT_ONE, &kind), SNAG_OK);
  EXPECT_EQ(kind, SNAG_PORT_PAD);
  snag_multitap out;
  std::memset(&out, 0xA5, sizeof out);
  ASSERT_EQ(snag_snes_multitap(twin.c, SNAG_PORT_TWO, &out), SNAG_OK);
  const Multitap machine = twin.cpp->multitap(JoypadPort::Two);
  const std::array<std::uint8_t, kButtonCount> zeros{};
  for (std::size_t s = 0; s < 4; ++s) {
    EXPECT_EQ(out.present[s], machine.pads[s].has_value() ? 1u : 0u) << s;
    EXPECT_EQ(out.present[s], tap.present[s]) << s;
    EXPECT_EQ(bytesOf(out.pads[s]), tap.present[s] == 1u ? bytesOf(tap.pads[s]) : zeros) << s;
  }
  // A port holding a multitap holds no pad.
  snag_joypad pad;
  std::memset(&pad, 0xA5, sizeof pad);
  std::uint8_t present = 0xA5u;
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_TWO, &pad, &present), SNAG_OK);
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(bytesOf(pad), zeros);
  // A port holding a pad answers four empty sockets.
  std::memset(&out, 0xA5, sizeof out);
  ASSERT_EQ(snag_snes_multitap(twin.c, SNAG_PORT_ONE, &out), SNAG_OK);
  for (std::size_t s = 0; s < 4; ++s) {
    EXPECT_EQ(out.present[s], 0u) << s;
    EXPECT_EQ(bytesOf(out.pads[s]), zeros) << s;
  }

  // The two machines run as one for sixty frames, the sockets changing as they go.
  for (int n = 0; n < 60; ++n) {
    tap.pads[0] = padHolding({static_cast<snag_button>(n % 12)});
    tap.present[1] = static_cast<std::uint8_t>(n % 2);
    twin.multitap(SNAG_PORT_TWO, tap);
    twin.frame();
    twin.same(n);
  }

  // A byte other than 0 or 1 is refused and changes nothing: a presence byte, and a button of a
  // socket whose presence is 0.
  const std::vector<std::uint8_t> before = bytesOf(twin.c);
  snag_multitap bad = tap;
  bad.present[2] = 2u;
  EXPECT_EQ(snag_snes_set_multitap(twin.c, SNAG_PORT_TWO, &bad), SNAG_BAD_ARGUMENT);
  bad = tap;
  bad.present[1] = 0u;
  bad.pads[1].l = 2u;
  EXPECT_EQ(snag_snes_set_multitap(twin.c, SNAG_PORT_TWO, &bad), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_set_multitap(twin.c, outOfRange<snag_port>(2), &tap), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_port_kind(twin.c, outOfRange<snag_port>(2), &kind), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_multitap(twin.c, outOfRange<snag_port>(2), &out), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(bytesOf(twin.c), before);

  // snag_snes_set_joypad replaces it, with a pad or with nothing.
  const snag_joypad held = padHolding({SNAG_BUTTON_UP});
  twin.pads(&one, &held);
  ASSERT_EQ(snag_snes_port_kind(twin.c, SNAG_PORT_TWO, &kind), SNAG_OK);
  EXPECT_EQ(kind, SNAG_PORT_PAD);
  ASSERT_EQ(snag_snes_multitap(twin.c, SNAG_PORT_TWO, &out), SNAG_OK);
  for (std::size_t s = 0; s < 4; ++s) EXPECT_EQ(out.present[s], 0u) << s;
  twin.multitap(SNAG_PORT_TWO, tap);
  twin.pads(&one, nullptr);
  ASSERT_EQ(snag_snes_port_kind(twin.c, SNAG_PORT_TWO, &kind), SNAG_OK);
  EXPECT_EQ(kind, SNAG_PORT_EMPTY);
  twin.frame();
  twin.same(60);
}

TEST(SnagConsole, TheButtonVocabularyIsTheCores) {
  for (std::size_t i = 0; i < kButtonCount; ++i) {
    const char* name = snag_button_name(static_cast<snag_button>(i));
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(std::string(name), std::string(buttonName(buttons()[i])));
  }
  EXPECT_EQ(snag_button_name(outOfRange<snag_button>(12)), nullptr);
  EXPECT_EQ(snag_button_name(outOfRange<snag_button>(-1)), nullptr);

  for (const char* spelling : {"Select", "SELECT", "select"}) {
    snag_button button = SNAG_BUTTON_B;
    EXPECT_EQ(snag_button_from_name(spelling, &button), 1) << spelling;
    EXPECT_EQ(button, SNAG_BUTTON_SELECT) << spelling;
  }
  snag_button untouched = SNAG_BUTTON_X;
  EXPECT_EQ(snag_button_from_name("turbo", &untouched), 0);
  EXPECT_EQ(snag_button_from_name("", &untouched), 0);
  EXPECT_EQ(snag_button_from_name(nullptr, &untouched), 0);
  EXPECT_EQ(snag_button_from_name("r", nullptr), 0);
  EXPECT_EQ(untouched, SNAG_BUTTON_X);

  const snag_joypad pad = padHolding({SNAG_BUTTON_B, SNAG_BUTTON_UP, SNAG_BUTTON_R});
  EXPECT_EQ(snag_joypad_bits(&pad), cppPad(pad).bits());
  EXPECT_EQ(snag_joypad_bits(&pad), 0x8810u);
  EXPECT_EQ(snag_joypad_bits(nullptr), 0u);
}

// ---- the clock -----------------------------------------------------------------------------

TEST(SnagConsole, TheClockIsTheConsoles) {
  for (const auto& [region, cppRegion] :
       {std::pair{SNAG_REGION_NTSC, Region::Ntsc}, std::pair{SNAG_REGION_PAL, Region::Pal}}) {
    snag_console_clock clock{};
    ASSERT_EQ(snag_console_clock_of(region, &clock), SNAG_OK);
    const ConsoleClock expected = consoleClock(cppRegion);
    EXPECT_EQ(clock.master_cycles_per_frame, expected.masterCyclesPerFrame);
    EXPECT_EQ(clock.hertz_numerator, expected.hertzNumerator);
    EXPECT_EQ(clock.hertz_denominator, expected.hertzDenominator);
    EXPECT_EQ(snag_frame_whole_nanos(region), FrameDeadline(cppRegion).wholeNanos());
  }
  snag_console_clock ntsc{};
  ASSERT_EQ(snag_console_clock_of(SNAG_REGION_NTSC, &ntsc), SNAG_OK);
  EXPECT_EQ(ntsc.master_cycles_per_frame, 357366u);
  EXPECT_EQ(ntsc.hertz_numerator, 236250000u);
  EXPECT_EQ(ntsc.hertz_denominator, 11u);
  snag_console_clock pal{};
  ASSERT_EQ(snag_console_clock_of(SNAG_REGION_PAL, &pal), SNAG_OK);
  EXPECT_EQ(pal.master_cycles_per_frame, 425568u);
  EXPECT_EQ(pal.hertz_numerator, 21281370u);
  EXPECT_EQ(pal.hertz_denominator, 1u);

  snag_console_clock untouched{1u, 2u, 3u};
  EXPECT_EQ(snag_console_clock_of(outOfRange<snag_region>(2), &untouched), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(untouched.master_cycles_per_frame, 1u);
  EXPECT_EQ(snag_console_clock_of(SNAG_REGION_NTSC, nullptr), SNAG_NULL_ARGUMENT);

  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_NTSC, 1u), 16639263u);
  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_NTSC, 4693u), 78088063568u);
  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_PAL, 1u), 19997208u);
  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_PAL, 4693u), 93846901021u);
  EXPECT_EQ(snag_frame_owed_at(outOfRange<snag_region>(2), 1u), 0u);
  EXPECT_EQ(snag_frame_whole_nanos(outOfRange<snag_region>(2)), 0u);
}

// ---- the callbacks -------------------------------------------------------------------------

TEST(SnagConsole, TheFrameCallbackArrivesWithThePicture) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  twin.watch();
  twin.frame();
  ASSERT_EQ(twin.cReports.frames.size(), 1u);
  ASSERT_EQ(twin.cReports.frameUsers.size(), 1u);
  EXPECT_EQ(twin.cReports.frameUsers[0], static_cast<void*>(&twin.cReports));
  const Frame& first = twin.cReports.frames[0];
  EXPECT_EQ(first.width, 256u);
  EXPECT_EQ(first.height, 224u);
  EXPECT_EQ(first.field, 1u);
  ASSERT_EQ(twin.cppReports.frames.size(), 1u);
  EXPECT_EQ(first, twin.cppReports.frames[0]);
  ASSERT_FALSE(first.pixels.empty());
  bool varied = false;
  for (std::size_t i = 4; i < first.pixels.size(); i += 4) {
    if (std::memcmp(&first.pixels[i], &first.pixels[0], 4u) != 0) {
      varied = true;
      break;
    }
  }
  EXPECT_TRUE(varied);

  // Cleared, it is called no more, and the machine is the one whose observer is cleared too.
  ASSERT_EQ(snag_snes_set_frame_callback(twin.c, nullptr, nullptr), SNAG_OK);
  twin.cpp->setFrameObserver(nullptr);
  twin.frame();
  EXPECT_EQ(twin.cReports.frames.size(), 1u);
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());

  // A machine with no callback and one with run to the same state.
  snag_snes* watched = nullptr;
  snag_snes* unwatched = nullptr;
  const snag_snes_options options = litOptions(rom);
  ASSERT_EQ(snag_snes_create(&options, &watched), SNAG_OK);
  ASSERT_EQ(snag_snes_create(&options, &unwatched), SNAG_OK);
  CReports reports;
  ASSERT_EQ(snag_snes_set_frame_callback(watched, keepFrame, &reports), SNAG_OK);
  for (int n = 0; n < 10; ++n) {
    EXPECT_EQ(snag_snes_run(watched, kNtscFrame), kNtscFrame);
    EXPECT_EQ(snag_snes_run(unwatched, kNtscFrame), kNtscFrame);
  }
  EXPECT_EQ(reports.frames.size(), 10u);
  EXPECT_EQ(bytesOf(watched), bytesOf(unwatched));
  snag_snes_destroy(watched);
  snag_snes_destroy(unwatched);
}

TEST(SnagConsole, TheSaveCallbackArrivesOncePerChangedFrame) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  twin.watch();
  // R held, so the handler's running sum moves by the controller's low byte each frame.
  const snag_joypad r = padHolding({SNAG_BUTTON_R});
  twin.pads(&r, nullptr);
  for (int n = 0; n < 10; ++n) twin.frame();
  EXPECT_EQ(twin.cReports.saves.size(), 9u);
  for (const std::vector<std::uint8_t>& save : twin.cReports.saves) EXPECT_EQ(save.size(), kLitSaveBytes);
  EXPECT_EQ(twin.cReports.saves, twin.cppReports.saves);
  ASSERT_FALSE(twin.cReports.saves.empty());
  EXPECT_NE(twin.cReports.saves.front()[0], twin.cReports.saves.back()[0]);

  // The headed cartridge never stores to its save, so a report there is the restore's: the
  // restore replaces the window, the callback is not called inside it, and the frame after it
  // reports the restored window once.
  const std::vector<std::uint8_t> headed = headedCartridge();
  snag_snes_options headedOptions = defaultOptions();
  headedOptions.rom = headed.data();
  headedOptions.rom_size = headed.size();
  Twin quiet(headedOptions);
  quiet.watch();
  for (int n = 0; n < 3; ++n) quiet.frame();
  EXPECT_TRUE(quiet.cReports.saves.empty());
  std::vector<std::uint8_t> bytes = bytesOf(quiet.c);
  bytes[bytes.size() - kHeadedSaveBytes] = 0x5Au;
  bytes.back() = 0xA5u;
  ASSERT_EQ(snag_snes_restore_bytes(quiet.c, bytes.data(), bytes.size()), SNAG_OK);
  ASSERT_TRUE(quiet.cpp->restore(*SnesState::fromBytes(bytes)));
  EXPECT_TRUE(quiet.cReports.saves.empty());
  quiet.frame();
  quiet.frame();
  ASSERT_EQ(quiet.cReports.saves.size(), 1u);
  EXPECT_EQ(quiet.cReports.saves[0],
            std::vector<std::uint8_t>(bytes.end() - kHeadedSaveBytes, bytes.end()));
  quiet.same(4);

  // The lit cartridge has no header, so with the header's size it has no save, and the callback
  // is never called.
  snag_snes_options options = litOptions(rom);
  options.save_ram_set = 0u;
  snag_snes* noSave = nullptr;
  ASSERT_EQ(snag_snes_create(&options, &noSave), SNAG_OK);
  CReports reports;
  ASSERT_EQ(snag_snes_set_save_callback(noSave, keepSave, &reports), SNAG_OK);
  for (int n = 0; n < 10; ++n) EXPECT_EQ(snag_snes_run(noSave, kNtscFrame), kNtscFrame);
  EXPECT_TRUE(reports.saves.empty());
  EXPECT_EQ(snag_snes_state_size(noSave), kStateBytesNoSave);
  snag_snes_destroy(noSave);
}

// ---- reset, the region, the copier header --------------------------------------------------

TEST(SnagConsole, ResetIsTheResetLine) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  for (int n = 0; n < 20; ++n) twin.frame();
  const std::vector<std::uint8_t> beforeReset = bytesOf(twin.c);
  ASSERT_EQ(snag_snes_reset(twin.c), SNAG_OK);
  twin.cpp->reset();
  EXPECT_NE(bytesOf(twin.c), beforeReset);
  twin.same(20);
  for (int n = 21; n < 26; ++n) {
    twin.frame();
    twin.same(n);
  }
  EXPECT_EQ(snag_snes_reset(nullptr), SNAG_NULL_ARGUMENT);
}

TEST(SnagConsole, TheRegionIsTheOneBuilt) {
  const std::vector<std::uint8_t> rom = litCartridge();
  snag_snes_options ntscOptions = litOptions(rom);
  Twin ntsc(ntscOptions);
  snag_region region = SNAG_REGION_PAL;
  ASSERT_EQ(snag_snes_region(ntsc.c, &region), SNAG_OK);
  EXPECT_EQ(region, SNAG_REGION_NTSC);

  snag_snes_options palOptions = litOptions(rom);
  palOptions.region = SNAG_REGION_PAL;
  Twin pal(palOptions);
  ASSERT_EQ(snag_snes_region(pal.c, &region), SNAG_OK);
  EXPECT_EQ(region, SNAG_REGION_PAL);
  EXPECT_EQ(pal.cpp->region(), Region::Pal);
  pal.watch();
  pal.frame(kPalFrame);
  EXPECT_EQ(pal.cReports.frames.size(), 1u);
  pal.same(0);
}

TEST(SnagConsole, ACopierHeaderIsMeasured) {
  const std::vector<std::uint8_t> rom = litCartridge();
  EXPECT_EQ(snag_copier_header_bytes(rom.data(), rom.size()), 0u);

  std::vector<std::uint8_t> unnamed(kCopierHeaderBytes, 0x00u);
  unnamed.insert(unnamed.end(), rom.begin(), rom.end());
  ASSERT_EQ(unnamed.size(), 33280u);
  EXPECT_EQ(snag_copier_header_bytes(unnamed.data(), unnamed.size()), 512u);

  std::vector<std::uint8_t> wildCard(1024u, 0x00u);
  wildCard[8] = 0xAAu;  // the Super Wild Card's file ID at bytes 8-9
  wildCard[9] = 0xBBu;
  EXPECT_EQ(snag_copier_header_bytes(wildCard.data(), wildCard.size()), 512u);
  wildCard[9] = 0x00u;
  EXPECT_EQ(snag_copier_header_bytes(wildCard.data(), wildCard.size()), 0u);

  const std::vector<std::uint8_t> tiny(100u, 0x00u);
  EXPECT_EQ(snag_copier_header_bytes(tiny.data(), tiny.size()), 0u);
  EXPECT_EQ(snag_copier_header_bytes(nullptr, 0u), 0u);
}

// ---- refusals and the versions -------------------------------------------------------------

TEST(SnagConsole, NullsAndShortStructsAreRefused) {
  const std::vector<std::uint8_t> rom = litCartridge();
  snag_snes_options options = litOptions(rom);
  snag_snes* out = nullptr;
  EXPECT_EQ(snag_snes_create(nullptr, &out), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_create(&options, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_options_default(nullptr), SNAG_NULL_ARGUMENT);

  for (const auto& [label, change] :
       std::initializer_list<std::pair<const char*, void (*)(snag_snes_options&)>>{
           {"region 7", [](snag_snes_options& o) { o.region = outOfRange<snag_region>(7); }},
           {"map 4", [](snag_snes_options& o) { o.map = outOfRange<snag_map>(4); }},
           {"a NULL rom with a size", [](snag_snes_options& o) { o.rom = nullptr; o.rom_size = 1u; }},
           {"ipl_stub 2", [](snag_snes_options& o) { o.ipl_stub = 2u; }},
           {"save_ram_set 2", [](snag_snes_options& o) { o.save_ram_set = 2u; }},
           {"apu_thread 2", [](snag_snes_options& o) { o.apu_thread = 2u; }},
           {"ppu_thread 2", [](snag_snes_options& o) { o.ppu_thread = 2u; }},
           {"ppu_verify 2", [](snag_snes_options& o) { o.ppu_verify = 2u; }},
       }) {
    snag_snes_options bad = options;
    change(bad);
    out = nullptr;
    EXPECT_EQ(snag_snes_create(&bad, &out), SNAG_BAD_ARGUMENT) << label;
    EXPECT_EQ(out, nullptr) << label;
  }

  snag_region region = SNAG_REGION_NTSC;
  snag_joypad pad{};
  std::uint8_t present = 0u;
  std::uint16_t hpos = 0u;
  const std::uint8_t byte = 0u;
  EXPECT_EQ(snag_snes_region(nullptr, &region), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_reset(nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_beam(nullptr, &hpos, nullptr, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_set_joypad(nullptr, SNAG_PORT_ONE, &pad), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_joypad(nullptr, SNAG_PORT_ONE, &pad, &present), SNAG_NULL_ARGUMENT);
  snag_multitap tap{};
  snag_port_kind kind = SNAG_PORT_EMPTY;
  EXPECT_EQ(snag_snes_set_multitap(nullptr, SNAG_PORT_ONE, &tap), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_port_kind(nullptr, SNAG_PORT_ONE, &kind), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_multitap(nullptr, SNAG_PORT_ONE, &tap), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_restore_bytes(nullptr, &byte, 1u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_set_frame_callback(nullptr, keepFrame, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_set_save_callback(nullptr, keepSave, nullptr), SNAG_NULL_ARGUMENT);

  std::array<std::int16_t, 8> audio{};
  std::array<std::uint8_t, 8> bytes{};
  EXPECT_EQ(snag_snes_run(nullptr, kNtscFrame), 0u);
  EXPECT_EQ(snag_snes_step(nullptr), 0u);
  EXPECT_EQ(snag_snes_take_audio(nullptr, audio.data(), 4u), 0u);
  EXPECT_EQ(snag_snes_state_size(nullptr), 0u);
  EXPECT_EQ(snag_snes_state_bytes(nullptr, bytes.data(), bytes.size()), 0u);
  snag_snes_destroy(nullptr);

  // A live handle with a NULL buffer.
  Twin twin(options);
  EXPECT_EQ(snag_snes_region(twin.c, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, nullptr, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_take_audio(twin.c, nullptr, 4u), 0u);
  EXPECT_EQ(snag_snes_state_bytes(twin.c, nullptr, 1u << 20), 0u);
  EXPECT_EQ(snag_snes_set_multitap(twin.c, SNAG_PORT_ONE, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_port_kind(twin.c, SNAG_PORT_ONE, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_multitap(twin.c, SNAG_PORT_ONE, nullptr), SNAG_NULL_ARGUMENT);
  tap.present[0] = 2u;
  EXPECT_EQ(snag_snes_set_multitap(twin.c, SNAG_PORT_ONE, &tap), SNAG_BAD_ARGUMENT) << "a byte of 2";
  ASSERT_EQ(snag_snes_port_kind(twin.c, SNAG_PORT_ONE, &kind), SNAG_OK);
  EXPECT_EQ(kind, SNAG_PORT_EMPTY) << "and nothing changed";

  std::vector<std::string> texts;
  for (int status = 0; status <= 6; ++status) {
    const char* text = snag_status_text(static_cast<snag_status>(status));
    ASSERT_NE(text, nullptr);
    EXPECT_FALSE(std::string(text).empty()) << status;
    EXPECT_NE(std::string(text), "unknown status") << status;
    for (const std::string& earlier : texts) EXPECT_NE(earlier, text) << status;
    texts.emplace_back(text);
  }
  EXPECT_EQ(std::string(snag_status_text(outOfRange<snag_status>(99))), "unknown status");
}

TEST(SnagConsole, TheVersionsAreTheLibrarys) {
  ASSERT_NE(snag_version(), nullptr);
  EXPECT_EQ(std::string(snag_version()), std::string(version()));
  EXPECT_EQ(snag_api_version(), SNAG_API_VERSION);
  EXPECT_EQ(snag_api_version(), 3u);
}

TEST(SnagConsole, AnEmptyImageAndABootRomAreTaken) {
  // No image at all.
  snag_snes_options empty = defaultOptions();
  {
    Twin twin(empty);
    EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
  }

  const std::vector<std::uint8_t> rom = litCartridge();

  // The boot sequence skipped.
  snag_snes_options noStub = litOptions(rom);
  noStub.ipl_stub = 0u;
  std::vector<std::uint8_t> withoutStub;
  {
    Twin twin(noStub);
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
    withoutStub = bytesOf(twin.c);
  }

  // A boot ROM of the caller's in place of the stub.
  const std::array<std::uint8_t, kIplWindowBytes> bootRom = [] {
    std::array<std::uint8_t, kIplWindowBytes> image{};
    image.fill(0xFFu);
    return image;
  }();
  snag_snes_options booted = litOptions(rom);
  booted.boot_rom = bootRom.data();
  std::vector<std::uint8_t> withBootRom;
  {
    Twin twin(booted);
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
    withBootRom = bytesOf(twin.c);
  }

  snag_snes_options stub = litOptions(rom);
  std::vector<std::uint8_t> withStub;
  {
    Twin twin(stub);
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
    withStub = bytesOf(twin.c);
  }
  EXPECT_NE(withBootRom, withStub);
  EXPECT_NE(withoutStub, withStub);
}

}  // namespace
}  // namespace snaggletooth
