// The C API's observers (`snaggletooth/snaggletooth.h`): the bus callbacks, the instruction
// callback, the audio unit's callbacks and the counts of how the picture lines were drawn. Each case
// drives a Twin, the C side through the callbacks and the C++ side through the observers they
// forward to (`snes/snes.h`, `apu/apu.h`), and holds the two to the same reports, report for report,
// and the same state.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/apu/apu.h"
#include "snaggletooth/apu/spc700.h"
#include "snaggletooth/cpu/cpu65816.h"
#include "snaggletooth/snaggletooth.h"
#include "snaggletooth/snes/snes.h"
#include "twin.h"

namespace snaggletooth {
namespace {

using namespace c_api_test;

// A routine address every refused call names: the image's first byte, mapped on every cartridge
// here, so a refusal is the call's place and never the entry's.
constexpr std::uint32_t kAnyEntry = 0x008000u;

std::vector<BusTold> accessesOf(const std::vector<BusTold>& told) {
  std::vector<BusTold> out;
  for (const BusTold& one : told) {
    if (!one.internal) out.push_back(one);
  }
  return out;
}

TEST(SnagObservers, TheBusCallbacksAreToldEveryAccessTheObserverIs) {
  const std::vector<std::uint8_t> rom = transferCartridge();
  constexpr int kFrames = 2;

  {
    Twin twin(litOptions(rom));
    CTold told;
    CppBusTold cppTold;
    EXPECT_EQ(snag_snes_set_bus_callbacks(twin.c, tellAccess, tellInternal, &told), SNAG_OK);
    twin.cpp->setObserver(&cppTold);
    for (int n = 0; n < kFrames; ++n) {
      twin.frame();
      twin.same(n);
    }
    sameReports("bus", told.bus, cppTold.told);
    bool dma = false;
    bool hdmaTable = false;
    bool port = false;
    bool landed = false;
    bool internal = false;
    for (const BusTold& one : told.bus) {
      dma = dma || (!one.internal && one.source == AccessSource::Dma);
      hdmaTable = hdmaTable || (!one.internal && one.source == AccessSource::Hdma && one.table);
      port = port || (!one.internal && one.source == AccessSource::WramPort);
      landed = landed || one.landed.has_value();
      internal = internal || one.internal;
    }
    EXPECT_TRUE(dma) << "the handler's transfer is told";
    EXPECT_TRUE(hdmaTable) << "the HDMA table's reads are told";
    EXPECT_TRUE(port) << "the work-RAM port's own access is told";
    EXPECT_TRUE(landed) << "the transfer's writes to $2118 say where they landed";
    EXPECT_TRUE(internal) << "the CPU's internal cycles are told";
  }

  {
    SCOPED_TRACE("the internal callback NULL");
    Twin twin(litOptions(rom));
    CTold told;
    CppBusTold cppTold;
    EXPECT_EQ(snag_snes_set_bus_callbacks(twin.c, tellAccess, nullptr, &told), SNAG_OK);
    twin.cpp->setObserver(&cppTold);
    for (int n = 0; n < kFrames; ++n) {
      twin.frame();
      twin.same(n);
    }
    EXPECT_FALSE(told.bus.empty());
    sameReports("accesses alone", told.bus, accessesOf(cppTold.told));
  }

  {
    SCOPED_TRACE("both NULL clears");
    Twin twin(litOptions(rom));
    Twin plain(litOptions(rom));
    CTold told;
    EXPECT_EQ(snag_snes_set_bus_callbacks(twin.c, tellAccess, tellInternal, &told), SNAG_OK);
    twin.frame();
    plain.frame();
    const std::size_t toldBefore = told.bus.size();
    EXPECT_GT(toldBefore, 0u);
    EXPECT_EQ(snag_snes_set_bus_callbacks(twin.c, nullptr, nullptr, &told), SNAG_OK);
    twin.frame();
    plain.frame();
    EXPECT_EQ(told.bus.size(), toldBefore) << "nothing is told once both are NULL";
    EXPECT_EQ(bytesOf(twin.c), bytesOf(plain.c)) << "a machine that was watched is the machine that was not";
  }

  EXPECT_EQ(snag_snes_set_bus_callbacks(nullptr, tellAccess, tellInternal, nullptr), SNAG_NULL_ARGUMENT);
}

// What the instruction callback finds inside its call: the file the handle answers there, and what
// a call into the guest made from there answers.
struct InstructionProbe {
  snag_snes* snes = nullptr;
  CTold told;
  bool liveIsAfter = true;
  std::optional<int> called;
};

void probeInstruction(void* user, const std::uint8_t* before, const std::uint8_t* after,
                      std::uint32_t master_cycles) {
  auto* probe = static_cast<InstructionProbe*>(user);
  tellInstruction(&probe->told, before, after, master_cycles);
  CpuFile live{};
  const std::size_t written = snag_snes_cpu_state(probe->snes, live.data(), live.size());
  if (written != live.size() || std::memcmp(live.data(), after, live.size()) != 0) probe->liveIsAfter = false;
  if (!probe->called) probe->called = snag_snes_call_in_context(probe->snes, kAnyEntry, SNAG_STANDIN_NEAR, 100u);
}

struct CppInstructionProbe final : InstructionObserver {
  Snes* machine = nullptr;
  std::vector<InstructionTold> told;
  std::optional<bool> called;
  void instruction(const Cpu65816State& before, const Cpu65816State& after,
                   std::uint32_t masterCycles) override {
    told.push_back(InstructionTold{fileOf(before), fileOf(after), masterCycles});
    if (!called) called = machine->callInContext(kAnyEntry, Standin::Near, 100u);
  }
};

TEST(SnagObservers, TheInstructionCallbackIsToldEveryBoundary) {
  const std::vector<std::uint8_t> rom = transferCartridge();
  Twin twin(litOptions(rom));
  InstructionProbe probe;
  probe.snes = twin.c;
  CppInstructionProbe cppProbe;
  cppProbe.machine = twin.cpp.get();

  CpuFile asSet{};
  EXPECT_EQ(snag_snes_cpu_state(twin.c, asSet.data(), asSet.size()), asSet.size());
  EXPECT_EQ(snag_snes_set_instruction_callback(twin.c, probeInstruction, &probe), SNAG_OK);
  twin.cpp->setInstructionObserver(&cppProbe);
  for (int n = 0; n < 2; ++n) {
    twin.frame();
    twin.same(n);
  }
  EXPECT_FALSE(probe.told.instructions.empty());
  sameReports("instruction", probe.told.instructions, cppProbe.told);
  if (!probe.told.instructions.empty()) {
    EXPECT_EQ(probe.told.instructions.front().before, asSet) << "the file as the callback was set";
  }
  EXPECT_TRUE(probe.liveIsAfter) << "inside the call the handle's file is `after`";
  EXPECT_EQ(probe.called, std::optional<int>(0)) << "a call into the guest from inside it is refused";
  EXPECT_EQ(cppProbe.called, std::optional<bool>(false));

  const std::size_t toldBefore = probe.told.instructions.size();
  EXPECT_EQ(snag_snes_set_instruction_callback(twin.c, nullptr, &probe), SNAG_OK);
  twin.cpp->setInstructionObserver(nullptr);
  twin.frame();
  twin.same(2);
  EXPECT_EQ(probe.told.instructions.size(), toldBefore) << "clearing stops the reports";

  EXPECT_EQ(snag_snes_set_instruction_callback(nullptr, probeInstruction, &probe), SNAG_NULL_ARGUMENT);
}

// What the audio callbacks find: the thread the first report came on, and what a call into the
// guest made from inside the access callback answers.
struct ApuProbe {
  snag_snes* snes = nullptr;
  CTold told;
  std::optional<std::thread::id> thread;
  std::optional<int> called;
};

void probeApuAccess(void* user, std::uint16_t address, std::uint8_t value, std::uint8_t write) {
  auto* probe = static_cast<ApuProbe*>(user);
  if (!probe->thread) probe->thread = std::this_thread::get_id();
  tellApuAccess(&probe->told, address, value, write);
  if (!probe->called) probe->called = snag_snes_call_in_context(probe->snes, kAnyEntry, SNAG_STANDIN_NEAR, 100u);
}

void probeApuInstruction(void* user, const std::uint8_t* before, const std::uint8_t* after,
                         std::uint32_t cycles) {
  auto* probe = static_cast<ApuProbe*>(user);
  if (!probe->thread) probe->thread = std::this_thread::get_id();
  tellApuInstruction(&probe->told, before, after, cycles);
}

struct CppApuProbe final : ApuObserver {
  Snes* machine = nullptr;
  CppApuTold told;
  std::optional<bool> called;
  void access(std::uint16_t address, std::uint8_t value, bool write) override {
    told.access(address, value, write);
    if (!called) called = machine->callInContext(kAnyEntry, Standin::Near, 100u);
  }
  void instruction(const Spc700State& before, const Spc700State& after, std::uint32_t cycles) override {
    told.instruction(before, after, cycles);
  }
};

TEST(SnagObservers, TheAudioCallbacksArriveAsTheSoundCpuRuns) {
  const std::vector<std::uint8_t> rom = litCartridge();
  const std::uint8_t offOn[] = {0u, 1u};
  for (const std::uint8_t apuThread : offOn) {
    SCOPED_TRACE("apu_thread " + std::to_string(apuThread));
    snag_snes_options options = litOptions(rom);
    options.apu_thread = apuThread;

    {
      Twin twin(options);
      ApuProbe probe;
      probe.snes = twin.c;
      CppApuProbe cppProbe;
      cppProbe.machine = twin.cpp.get();
      EXPECT_EQ(snag_snes_set_apu_callbacks(twin.c, probeApuAccess, probeApuInstruction, &probe), SNAG_OK);
      twin.cpp->setApuObserver(&cppProbe);
      twin.frame();
      twin.same(0);
      EXPECT_FALSE(probe.told.apuAccesses.empty());
      EXPECT_FALSE(probe.told.apuInstructions.empty());
      sameReports("audio access", probe.told.apuAccesses, cppProbe.told.accesses);
      sameReports("audio instruction", probe.told.apuInstructions, cppProbe.told.instructions);
      EXPECT_TRUE(probe.thread.has_value());
      if (probe.thread) {
        EXPECT_EQ(*probe.thread == std::this_thread::get_id(), apuThread == 0u)
            << "the calling thread, or the machine's audio thread under apu_thread";
      }
      EXPECT_EQ(probe.called, std::optional<int>(0)) << "a call into the guest from inside it is refused";
      EXPECT_EQ(cppProbe.called, std::optional<bool>(false));
    }

    {
      SCOPED_TRACE("the instruction callback alone");
      Twin twin(options);
      CTold told;
      CppApuTold cppTold;
      EXPECT_EQ(snag_snes_set_apu_callbacks(twin.c, nullptr, tellApuInstruction, &told), SNAG_OK);
      twin.cpp->setApuObserver(&cppTold);
      twin.frame();
      twin.same(0);
      EXPECT_TRUE(told.apuAccesses.empty());
      EXPECT_FALSE(told.apuInstructions.empty());
      sameReports("audio instruction", told.apuInstructions, cppTold.instructions);
    }

    {
      SCOPED_TRACE("the access callback alone, then both NULL");
      Twin twin(options);
      CTold told;
      CppApuTold cppTold;
      EXPECT_EQ(snag_snes_set_apu_callbacks(twin.c, tellApuAccess, nullptr, &told), SNAG_OK);
      twin.cpp->setApuObserver(&cppTold);
      twin.frame();
      twin.same(0);
      EXPECT_TRUE(told.apuInstructions.empty());
      EXPECT_FALSE(told.apuAccesses.empty());
      sameReports("audio access", told.apuAccesses, cppTold.accesses);

      const std::size_t toldBefore = told.apuAccesses.size();
      EXPECT_EQ(snag_snes_set_apu_callbacks(twin.c, nullptr, nullptr, &told), SNAG_OK);
      twin.cpp->setApuObserver(nullptr);
      twin.frame();
      twin.same(1);
      EXPECT_EQ(told.apuAccesses.size(), toldBefore) << "nothing is told once both are NULL";
    }
  }

  EXPECT_EQ(snag_snes_set_apu_callbacks(nullptr, tellApuAccess, tellApuInstruction, nullptr),
            SNAG_NULL_ARGUMENT);
}

Snes::LineReuse cppCountsOf(const snag_line_reuse& counts) {
  Snes::LineReuse out;
  out.reused = counts.reused;
  out.drawn = counts.drawn;
  out.firstDrawn = counts.first_drawn;
  out.registers = counts.registers;
  out.scrollOnly = counts.scroll_only;
  out.sprites = counts.sprites;
  out.vram = counts.vram;
  out.cgram = counts.cgram;
  out.midLine = counts.mid_line;
  out.returned = counts.returned;
  out.mismatches = counts.mismatches;
  return out;
}

TEST(SnagObservers, TheLineReuseCountsAreTheMachines) {
  const std::vector<std::uint8_t> rom = litCartridge();
  const std::uint8_t offOn[] = {0u, 1u};
  for (const std::uint8_t ppuThread : offOn) {
    for (const std::uint8_t verify : offOn) {
      SCOPED_TRACE("ppu_thread " + std::to_string(ppuThread) + ", ppu_verify " + std::to_string(verify));
      snag_snes_options options = litOptions(rom);
      options.ppu_thread = ppuThread;
      options.ppu_verify = verify;
      Twin twin(options);
      twin.watch();
      for (int n = 0; n < 3; ++n) {
        twin.frame();
        twin.same(n);
      }
      snag_line_reuse counts{};
      EXPECT_EQ(snag_snes_line_reuse(twin.c, &counts), SNAG_OK);
      const Snes::LineReuse cppCounts = twin.cpp->lineReuse();
      EXPECT_TRUE(cppCountsOf(counts) == cppCounts);
      EXPECT_EQ(counts.reused, cppCounts.reused);
      EXPECT_EQ(counts.drawn, cppCounts.drawn);
      EXPECT_NE(counts.registers, 0u) << "the scroll moves a line a frame";
      EXPECT_EQ(counts.mismatches, 0u);
      EXPECT_EQ(cppCounts.mismatches, 0u);
    }
  }

  snag_line_reuse counts{};
  EXPECT_EQ(snag_snes_line_reuse(nullptr, &counts), SNAG_NULL_ARGUMENT);
  const snag_snes_options plain = litOptions(rom);
  snag_snes* snes = nullptr;
  ASSERT_EQ(snag_snes_create(&plain, &snes), SNAG_OK);
  EXPECT_EQ(snag_snes_line_reuse(snes, nullptr), SNAG_NULL_ARGUMENT);
  snag_snes_destroy(snes);
}

TEST(SnagObservers, EveryCallbackSetTheMachinesStayOne) {
  const std::vector<std::uint8_t> rom = transferCartridge();
  constexpr int kFrames = 60;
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
      twin.setEveryCallback();
      for (int n = 0; n < kFrames; ++n) {
        const snag_joypad one = padHolding({static_cast<snag_button>(n % 12)});
        const snag_joypad two = padHolding({});
        twin.pads(&one, n % 2 == 1 ? nullptr : &two);
        twin.frame();
        twin.same(n);
      }
      EXPECT_GT(twin.toldTotals.bus, 0u);
      EXPECT_GT(twin.toldTotals.instructions, 0u);
      EXPECT_GT(twin.toldTotals.apuAccesses, 0u);
      EXPECT_GT(twin.toldTotals.apuInstructions, 0u);
      EXPECT_GT(twin.toldTotals.watched, 0u);
      EXPECT_GT(twin.toldTotals.reached, 0u);
    }
  }
}

}  // namespace
}  // namespace snaggletooth
