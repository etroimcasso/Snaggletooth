// The C API's reach into the machine (`snaggletooth/snaggletooth.h`): memory by bus address, a
// register's value, the byte an address reaches, the three video memories read in place and the
// four memories the bus cannot name written, the audio unit's port, RAM and DSP register, and the
// CPU's register file as bytes. Each case drives a Twin, the C side through the new functions and
// the C++ side through the calls they forward to (`snes/snes.h`), and holds the two to the same
// answers and the same state.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/cpu/cpu65816.h"
#include "snaggletooth/snaggletooth.h"
#include "snaggletooth/snes/snes.h"
#include "twin.h"

namespace snaggletooth {
namespace {

using namespace c_api_test;

constexpr std::uint8_t kUntouched = 0xA5u;

// What a C peek answers, as the C++ one's optional: the byte, or nothing for SNAG_NOT_FOUND.
// Any other status is reported and read as nothing.
template <class Peek>
std::optional<std::uint8_t> cAnswer(Peek peek) {
  std::uint8_t byte = kUntouched;
  const snag_status status = peek(&byte);
  if (status == SNAG_OK) return byte;
  EXPECT_EQ(status, SNAG_NOT_FOUND);
  EXPECT_EQ(byte, kUntouched);
  return std::nullopt;
}

snag_snes_options threadedLitOptions(const std::vector<std::uint8_t>& rom, std::uint8_t ppuThread,
                                     std::uint8_t apuThread) {
  snag_snes_options options = litOptions(rom);
  options.ppu_thread = ppuThread;
  options.apu_thread = apuThread;
  return options;
}

// ---- memory by bus address --------------------------------------------------------------------

TEST(SnagHostFace, PeekPokeAndAddressableAreTheMachines) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  for (int f = 0; f < 3; ++f) twin.frame();

  for (const std::uint32_t address : {0x7E0010u, 0x000010u, 0x008000u, 0x700000u}) {
    SCOPED_TRACE(address);
    std::uint8_t byte = kUntouched;
    EXPECT_EQ(snag_snes_peek(twin.c, address, &byte), SNAG_OK);
    EXPECT_EQ(std::optional<std::uint8_t>(byte), twin.cpp->peek(address));
  }
  for (const std::uint32_t address : {0x002100u, 0x002500u}) {
    SCOPED_TRACE(address);
    std::uint8_t byte = kUntouched;
    EXPECT_EQ(snag_snes_peek(twin.c, address, &byte), SNAG_NOT_FOUND);
    EXPECT_EQ(byte, kUntouched);
    EXPECT_EQ(twin.cpp->peek(address), std::nullopt);
  }

  EXPECT_EQ(snag_snes_poke(twin.c, 0x7E0010u, 0x42u), 1);
  EXPECT_TRUE(twin.cpp->poke(0x7E0010u, 0x42u));
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());

  const std::vector<std::uint8_t> before = bytesOf(twin.c);
  EXPECT_EQ(snag_snes_poke(twin.c, 0x002100u, 1u), 0);
  EXPECT_FALSE(twin.cpp->poke(0x002100u, 1u));
  EXPECT_EQ(bytesOf(twin.c), before);

  EXPECT_EQ(snag_snes_poke(twin.c, 0x008000u, 0x5Au), 1);
  EXPECT_TRUE(twin.cpp->poke(0x008000u, 0x5Au));
  std::uint8_t poked = kUntouched;
  EXPECT_EQ(snag_snes_peek(twin.c, 0x008000u, &poked), SNAG_OK);
  EXPECT_EQ(poked, 0x5Au);
  EXPECT_EQ(twin.cpp->peek(0x008000u), std::optional<std::uint8_t>(0x5Au));

  EXPECT_EQ(snag_snes_addressable(twin.c, 0x7E0000u, 2u), 1);
  EXPECT_EQ(snag_snes_addressable(twin.c, 0x002100u, 1u), 0);
  EXPECT_EQ(snag_snes_addressable(twin.c, 0x7E0000u, 0u), 1);
  EXPECT_EQ(snag_snes_addressable(twin.c, 0x7DFFFFu, 2u), twin.cpp->addressable(0x7DFFFFu, 2u) ? 1 : 0);

  std::uint8_t byte = kUntouched;
  EXPECT_EQ(snag_snes_peek(nullptr, 0x7E0010u, &byte), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_poke(nullptr, 0x7E0010u, 1u), 0);
  EXPECT_EQ(snag_snes_addressable(nullptr, 0x7E0010u, 1u), 0);

  twin.frame();
  twin.same(4);
}

TEST(SnagHostFace, TheRegisterValueIsTheReadsWithoutTheEffect) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  for (int f = 0; f < 3; ++f) twin.frame();

  const std::vector<std::uint8_t> before = bytesOf(twin.c);
  EXPECT_EQ(cAnswer([&](std::uint8_t* out) { return snag_snes_peek_register(twin.c, 0x004210u, out); }),
            twin.cpp->peekRegister(0x004210u));
  EXPECT_EQ(bytesOf(twin.c), before);
  for (const std::uint32_t address : {0x002140u, 0x002139u, 0x004218u}) {
    SCOPED_TRACE(address);
    EXPECT_EQ(cAnswer([&](std::uint8_t* out) { return snag_snes_peek_register(twin.c, address, out); }),
              twin.cpp->peekRegister(address));
  }
  for (const std::uint32_t address : {0x7E0000u, 0x002500u}) {
    SCOPED_TRACE(address);
    std::uint8_t byte = kUntouched;
    EXPECT_EQ(snag_snes_peek_register(twin.c, address, &byte), SNAG_NOT_FOUND);
  }

  // Every offset of the two register pages in a low and a high system bank.
  std::size_t disagreements = 0;
  std::uint32_t first = 0;
  for (const std::uint32_t bank : {0x000000u, 0x800000u}) {
    for (std::uint32_t offset = 0x2100u; offset < 0x4500u; ++offset) {
      if (offset == 0x2200u) offset = 0x4000u;
      const std::uint32_t address = bank | offset;
      const std::optional<std::uint8_t> c =
          cAnswer([&](std::uint8_t* out) { return snag_snes_peek_register(twin.c, address, out); });
      if (c != twin.cpp->peekRegister(address)) {
        if (disagreements++ == 0) first = address;
      }
    }
  }
  EXPECT_EQ(disagreements, 0u) << "the first address that disagrees is " << first;

  std::uint8_t byte = kUntouched;
  EXPECT_EQ(snag_snes_peek_register(nullptr, 0x004210u, &byte), SNAG_NULL_ARGUMENT);
}

TEST(SnagHostFace, PhysicalIsTheMachinesForEveryAddress) {
  const std::vector<std::uint8_t> lit = litCartridge();
  const std::vector<std::uint8_t> headed = headedCartridge();
  snag_snes_options headedOptions = defaultOptions();
  headedOptions.rom = headed.data();
  headedOptions.rom_size = headed.size();
  Twin litTwin(litOptions(lit));
  Twin headedTwin(headedOptions);

  for (Twin* twin : {&litTwin, &headedTwin}) {
    std::size_t disagreements = 0;
    std::uint32_t first = 0;
    for (std::uint32_t address = 0; address <= 0xFFFFFFu; ++address) {
      snag_physical c{};
      const snag_status status = snag_snes_physical(twin->c, address, &c);
      const Snes::Physical cpp = twin->cpp->physical(address);
      if (status != SNAG_OK || static_cast<int>(c.space) != static_cast<int>(cpp.space) ||
          c.index != cpp.index) {
        if (disagreements++ == 0) first = address;
      }
    }
    EXPECT_EQ(disagreements, 0u) << "the first address that disagrees is " << first;
  }

  snag_physical out{};
  EXPECT_EQ(snag_snes_physical(nullptr, 0u, &out), SNAG_NULL_ARGUMENT);
}

// ---- the memories the bus cannot name ---------------------------------------------------------

TEST(SnagHostFace, TheVideoMemoriesAreReadInPlace) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  twin.frame();

  const std::uint8_t* vram = snag_snes_vram(twin.c);
  const std::uint8_t* cgram = snag_snes_cgram(twin.c);
  const std::uint8_t* oam = snag_snes_oam(twin.c);
  EXPECT_EQ(SNAG_VRAM_BYTES, twin.cpp->vram().size());
  EXPECT_EQ(SNAG_CGRAM_BYTES, twin.cpp->cgram().size());
  EXPECT_EQ(SNAG_OAM_BYTES, twin.cpp->oam().size());
  EXPECT_EQ(std::vector<std::uint8_t>(vram, vram + SNAG_VRAM_BYTES),
            std::vector<std::uint8_t>(twin.cpp->vram().begin(), twin.cpp->vram().end()));
  EXPECT_EQ(std::vector<std::uint8_t>(cgram, cgram + SNAG_CGRAM_BYTES),
            std::vector<std::uint8_t>(twin.cpp->cgram().begin(), twin.cpp->cgram().end()));
  EXPECT_EQ(std::vector<std::uint8_t>(oam, oam + SNAG_OAM_BYTES),
            std::vector<std::uint8_t>(twin.cpp->oam().begin(), twin.cpp->oam().end()));

  // The lit cartridge's palette starts with $001F and its tile, at word $1000, with $55.
  EXPECT_EQ(cgram[0], 0x1Fu);
  EXPECT_EQ(cgram[1], 0x00u);
  EXPECT_EQ(vram[0x2000u], 0x55u);

  EXPECT_EQ(snag_snes_vram(twin.c), vram);
  twin.frame();
  EXPECT_EQ(snag_snes_vram(twin.c), vram);
  EXPECT_EQ(snag_snes_cgram(twin.c), cgram);
  EXPECT_EQ(snag_snes_oam(twin.c), oam);
  EXPECT_EQ(std::vector<std::uint8_t>(vram, vram + SNAG_VRAM_BYTES),
            std::vector<std::uint8_t>(twin.cpp->vram().begin(), twin.cpp->vram().end()));

  EXPECT_EQ(snag_snes_vram(nullptr), nullptr);
  EXPECT_EQ(snag_snes_cgram(nullptr), nullptr);
  EXPECT_EQ(snag_snes_oam(nullptr), nullptr);
}

TEST(SnagHostFace, TheMemoriesAreWrittenAsTheChipReadsThem) {
  const std::vector<std::uint8_t> rom = litCartridge();
  for (const std::uint8_t ppuThread : {std::uint8_t{0}, std::uint8_t{1}}) {
    for (const std::uint8_t apuThread : {std::uint8_t{0}, std::uint8_t{1}}) {
      SCOPED_TRACE("ppu_thread " + std::to_string(ppuThread) + ", apu_thread " + std::to_string(apuThread));
      Twin twin(threadedLitOptions(rom, ppuThread, apuThread));
      twin.watch();
      twin.frame();

      EXPECT_EQ(snag_snes_write_vram(twin.c, 0x2000u, 0xABu), SNAG_OK);
      twin.cpp->writeVram(0x2000u, 0xABu);
      EXPECT_EQ(snag_snes_write_cgram(twin.c, 0u, 0x1Fu), SNAG_OK);
      twin.cpp->writeCgram(0u, 0x1Fu);
      EXPECT_EQ(snag_snes_write_oam(twin.c, 0u, 0x80u), SNAG_OK);
      twin.cpp->writeOam(0u, 0x80u);
      EXPECT_EQ(snag_snes_write_apu_ram(twin.c, 0x0200u, 0x5Cu), SNAG_OK);
      twin.cpp->writeApuRam(0x0200u, 0x5Cu);

      EXPECT_EQ(snag_snes_vram(twin.c)[0x2000u], 0xABu);
      EXPECT_EQ(snag_snes_cgram(twin.c)[0u], twin.cpp->cgram()[0u]);
      EXPECT_EQ(snag_snes_oam(twin.c)[0u], 0x80u);
      std::uint8_t apu = 0u;
      EXPECT_EQ(snag_snes_peek_apu(twin.c, 0x0200u, &apu), SNAG_OK);
      EXPECT_EQ(apu, 0x5Cu);
      EXPECT_EQ(apu, twin.cpp->peekApu(0x0200u));
      EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());

      const std::vector<std::uint8_t> before = bytesOf(twin.c);
      EXPECT_EQ(snag_snes_write_cgram(twin.c, 512u, 1u), SNAG_BAD_ARGUMENT);
      EXPECT_EQ(snag_snes_write_oam(twin.c, 544u, 1u), SNAG_BAD_ARGUMENT);
      EXPECT_EQ(bytesOf(twin.c), before);

      EXPECT_EQ(snag_snes_write_vram(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
      EXPECT_EQ(snag_snes_write_cgram(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
      EXPECT_EQ(snag_snes_write_oam(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
      EXPECT_EQ(snag_snes_write_apu_ram(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);

      twin.frame();
      twin.same(2);
    }
  }
}

TEST(SnagHostFace, TheAudioPortAndTheDspRegisterAreWrittenFromTheHost) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  twin.watch();
  twin.frame();

  EXPECT_EQ(snag_snes_write_apu_port(twin.c, 0u, 0xCCu), SNAG_OK);
  twin.cpp->writeApuPort(0u, 0xCCu);
  std::uint8_t port = kUntouched;
  EXPECT_EQ(snag_snes_peek_apu_register(twin.c, 0x00F4u, &port), SNAG_OK);
  EXPECT_EQ(port, 0xCCu);
  EXPECT_EQ(std::optional<std::uint8_t>(port), twin.cpp->peekApuRegister(0x00F4u));

  // Port 4 is port 0: the machine takes the index modulo 4.
  EXPECT_EQ(snag_snes_write_apu_port(twin.c, 4u, 0xDDu), SNAG_OK);
  twin.cpp->writeApuPort(4u, 0xDDu);
  EXPECT_EQ(snag_snes_peek_apu_register(twin.c, 0x00F4u, &port), SNAG_OK);
  EXPECT_EQ(port, 0xDDu);
  EXPECT_EQ(std::optional<std::uint8_t>(port), twin.cpp->peekApuRegister(0x00F4u));

  // Every index lands on the port it names modulo 4, and each of the four ports reads as the C++
  // machine's does after it.
  for (std::uint8_t index = 0; index < 8u; ++index) {
    SCOPED_TRACE("index " + std::to_string(index));
    const auto value = static_cast<std::uint8_t>(0x10u + index);
    EXPECT_EQ(snag_snes_write_apu_port(twin.c, index, value), SNAG_OK);
    twin.cpp->writeApuPort(index, value);
    std::uint8_t landed = kUntouched;
    EXPECT_EQ(snag_snes_peek_apu_register(twin.c, static_cast<std::uint16_t>(0x00F4u + index % 4u), &landed),
              SNAG_OK);
    EXPECT_EQ(landed, value);
    std::size_t differing = 0;
    for (std::uint16_t reg = 0x00F4u; reg <= 0x00F7u; ++reg) {
      std::uint8_t c = kUntouched;
      EXPECT_EQ(snag_snes_peek_apu_register(twin.c, reg, &c), SNAG_OK);
      if (std::optional<std::uint8_t>(c) != twin.cpp->peekApuRegister(reg)) ++differing;
    }
    EXPECT_EQ(differing, 0u);
  }

  std::uint8_t none = kUntouched;
  EXPECT_EQ(snag_snes_peek_apu_register(twin.c, 0x0100u, &none), SNAG_NOT_FOUND);
  EXPECT_EQ(none, kUntouched);

  EXPECT_EQ(snag_snes_write_apu_dsp_register(twin.c, 0x4Cu, 0x01u), SNAG_OK);
  twin.cpp->writeApuDspRegister(0x4Cu, 0x01u);
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
  EXPECT_EQ(twin.cpp->state().apu.dsp[0x4Cu], 0x01u);

  const std::vector<std::uint8_t> before = bytesOf(twin.c);
  EXPECT_EQ(snag_snes_write_apu_dsp_register(twin.c, 0x80u, 1u), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(bytesOf(twin.c), before);

  std::uint8_t beneath = kUntouched;
  EXPECT_EQ(snag_snes_peek_apu(twin.c, 0x00F4u, &beneath), SNAG_OK);
  EXPECT_EQ(beneath, twin.cpp->peekApu(0x00F4u));

  EXPECT_EQ(snag_snes_write_apu_port(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_write_apu_dsp_register(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_peek_apu(nullptr, 0u, &beneath), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_peek_apu(twin.c, 0u, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_peek_apu_register(nullptr, 0x00F4u, &beneath), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_peek_apu_register(twin.c, 0x00F4u, nullptr), SNAG_NULL_ARGUMENT);

  twin.frame();
  twin.same(2);
}

// ---- the CPU's register file ------------------------------------------------------------------

TEST(SnagHostFace, TheCpuRegisterFileCrossesAsBytes) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  EXPECT_GT(snag_snes_step(twin.c), 0u);
  EXPECT_GT(twin.cpp->step(), 0u);

  EXPECT_EQ(SNAG_CPU_STATE_BYTES, Cpu65816State::byteSize());
  std::vector<std::uint8_t> file(SNAG_CPU_STATE_BYTES, kUntouched);
  EXPECT_EQ(snag_snes_cpu_state(twin.c, file.data(), file.size()), SNAG_CPU_STATE_BYTES);
  EXPECT_EQ(file, twin.cpp->cpuState().asBytes());

  std::vector<std::uint8_t> shortBuffer(SNAG_CPU_STATE_BYTES - 1u, kUntouched);
  EXPECT_EQ(snag_snes_cpu_state(twin.c, shortBuffer.data(), shortBuffer.size()), 0u);
  EXPECT_EQ(shortBuffer, std::vector<std::uint8_t>(SNAG_CPU_STATE_BYTES - 1u, kUntouched));

  // The program counter is the first word.
  file[0] = 0x00u;
  file[1] = 0x81u;
  Cpu65816State moved = twin.cpp->cpuState();
  moved.pc = 0x8100u;
  EXPECT_EQ(file, moved.asBytes());
  EXPECT_EQ(snag_snes_set_cpu_state(twin.c, file.data(), file.size()), SNAG_OK);
  twin.cpp->setCpuState(moved);
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
  EXPECT_GT(snag_snes_step(twin.c), 0u);
  EXPECT_GT(twin.cpp->step(), 0u);
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());

  const std::vector<std::uint8_t> before = bytesOf(twin.c);
  std::vector<std::uint8_t> refused = twin.cpp->cpuState().asBytes();
  refused[15] = 2u;  // `e`, a flag
  EXPECT_EQ(snag_snes_set_cpu_state(twin.c, refused.data(), refused.size()), SNAG_REFUSED_BYTES);
  EXPECT_EQ(snag_snes_set_cpu_state(twin.c, file.data(), file.size() - 1u), SNAG_REFUSED_BYTES);
  EXPECT_EQ(bytesOf(twin.c), before);

  EXPECT_EQ(snag_snes_cpu_state(nullptr, file.data(), file.size()), 0u);
  EXPECT_EQ(snag_snes_cpu_state(twin.c, nullptr, file.size()), 0u);
  EXPECT_EQ(snag_snes_set_cpu_state(nullptr, file.data(), file.size()), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_set_cpu_state(twin.c, nullptr, file.size()), SNAG_NULL_ARGUMENT);
}

TEST(SnagHostFace, TheHostFaceRefusesNulls) {
  std::uint8_t byte = kUntouched;
  snag_physical place{};
  std::array<std::uint8_t, SNAG_CPU_STATE_BYTES> file{};
  EXPECT_EQ(snag_snes_peek(nullptr, 0u, &byte), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_poke(nullptr, 0u, 0u), 0);
  EXPECT_EQ(snag_snes_addressable(nullptr, 0u, 0u), 0);
  EXPECT_EQ(snag_snes_peek_register(nullptr, 0x2140u, &byte), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_physical(nullptr, 0u, &place), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_vram(nullptr), nullptr);
  EXPECT_EQ(snag_snes_cgram(nullptr), nullptr);
  EXPECT_EQ(snag_snes_oam(nullptr), nullptr);
  EXPECT_EQ(snag_snes_write_vram(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_write_cgram(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_write_oam(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_write_apu_ram(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_write_apu_port(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_write_apu_dsp_register(nullptr, 0u, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_peek_apu(nullptr, 0u, &byte), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_peek_apu_register(nullptr, 0x00F4u, &byte), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_cpu_state(nullptr, file.data(), file.size()), 0u);
  EXPECT_EQ(snag_snes_set_cpu_state(nullptr, file.data(), file.size()), SNAG_NULL_ARGUMENT);

  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  EXPECT_EQ(snag_snes_peek(twin.c, 0x7E0000u, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_peek_register(twin.c, 0x2140u, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_physical(twin.c, 0u, nullptr), SNAG_NULL_ARGUMENT);

  const std::string notFound = snag_status_text(SNAG_NOT_FOUND);
  EXPECT_FALSE(notFound.empty());
  for (int earlier = SNAG_OK; earlier < SNAG_NOT_FOUND; ++earlier) {
    EXPECT_NE(notFound, std::string(snag_status_text(outOfRange<snag_status>(earlier))));
  }
  EXPECT_EQ(std::string(snag_status_text(outOfRange<snag_status>(8))), "unknown status");
}

}  // namespace
}  // namespace snaggletooth
