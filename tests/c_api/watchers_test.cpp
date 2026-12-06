// The C API's watchers and calls into the guest (`snaggletooth/snaggletooth.h`): the access watcher
// and its answers, the instruction watcher and what stands at a watched instruction, and the two
// calls that run one of the guest's routines. Each case drives a Twin over a program of its own, the
// C side through the new functions and the C++ side through the calls they forward to
// (`snes/snes.h`), and holds the two to the same reports, the same answers and the same state.

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/apu/apu.h"
#include "snaggletooth/cpu/cpu65816.h"
#include "snaggletooth/snaggletooth.h"
#include "snaggletooth/snes/snes.h"
#include "twin.h"

namespace snaggletooth {
namespace {

using namespace c_api_test;

constexpr std::uint8_t kLdaLong = 0xAFu;
constexpr std::uint8_t kJsrAbs = 0x20u;
constexpr std::uint8_t kJsl = 0x22u;
constexpr std::uint8_t kRts = 0x60u;
constexpr std::uint8_t kRtl = 0x6Bu;
constexpr std::uint8_t kNop = 0xEAu;
constexpr std::uint8_t kStp = 0xDBu;

constexpr std::uint32_t kRoutine = 0x008100u;      // INC $0030 / RTS
constexpr std::uint32_t kLongRoutine = 0x008110u;  // INC $0031 / RTL
constexpr std::uint32_t kRunaway = 0x008180u;      // BRA to itself, placed by poke

// A one-bank LoROM image with no header running `program` from $8000, the routine at $8100
// (INC $0030 / RTS) and the long one at $8110 (INC $0031 / RTL), reset $FFFC -> $8000.
std::vector<std::uint8_t> programImage(std::initializer_list<std::uint8_t> program) {
  std::vector<std::uint8_t> rom(program.begin(), program.end());
  rom.resize(0x8000u, 0x00u);
  const std::initializer_list<std::uint8_t> routine = {kIncAbs, 0x30u, 0x00u, kRts};
  const std::initializer_list<std::uint8_t> longRoutine = {kIncAbs, 0x31u, 0x00u, kRtl};
  std::copy(routine.begin(), routine.end(), rom.begin() + (kRoutine & 0x7FFFu));
  std::copy(longRoutine.begin(), longRoutine.end(), rom.begin() + (kLongRoutine & 0x7FFFu));
  rom[0x7FFCu] = 0x00u;
  rom[0x7FFDu] = 0x80u;
  return rom;
}

snag_snes_options programOptions(const std::vector<std::uint8_t>& rom) {
  snag_snes_options options = defaultOptions();
  options.rom = rom.data();
  options.rom_size = rom.size();
  return options;
}

// The byte a work-RAM address holds on each side, C first.
std::pair<std::uint8_t, std::uint8_t> wramByte(Twin& twin, std::uint32_t address) {
  std::uint8_t fromC = 0xA5u;
  EXPECT_EQ(snag_snes_peek(twin.c, address, &fromC), SNAG_OK);
  return {fromC, twin.cpp->peek(address).value_or(0x5Au)};
}

// The C watcher's answers, one a direction, and what it is told.
struct Answers {
  std::vector<WatchTold> told;
  snag_access_action onRead = SNAG_ACCESS_PROCEED;
  snag_access_action onWrite = SNAG_ACCESS_PROCEED;
  std::uint8_t insteadByte = 0;
};

snag_access_action answerRead(void* user, std::uint32_t address, std::uint8_t value,
                              snag_access_source source, snag_cycle_kind kind, std::uint8_t cycle,
                              std::uint8_t* instead) {
  auto* answers = static_cast<Answers*>(user);
  answers->told.push_back(WatchTold{address, value, cppSourceOf(source), cppKindOf(kind), cycle, false});
  if (answers->onRead == SNAG_ACCESS_INSTEAD) *instead = answers->insteadByte;
  return answers->onRead;
}

snag_access_action answerWrite(void* user, std::uint32_t address, std::uint8_t value,
                               snag_access_source source, snag_cycle_kind kind, std::uint8_t cycle,
                               std::uint8_t* instead) {
  auto* answers = static_cast<Answers*>(user);
  answers->told.push_back(WatchTold{address, value, cppSourceOf(source), cppKindOf(kind), cycle, true});
  if (answers->onWrite == SNAG_ACCESS_INSTEAD) *instead = answers->insteadByte;
  return answers->onWrite;
}

struct CppAnswers final : AccessWatcher {
  std::vector<WatchTold> told;
  AccessAnswer onRead = AccessAnswer::proceed();
  AccessAnswer onWrite = AccessAnswer::proceed();
  AccessAnswer read(std::uint32_t address, std::uint8_t value, AccessSource source, CycleKind kind,
                    std::uint8_t cycle) override {
    told.push_back(WatchTold{address, value, source, kind, cycle, false});
    return onRead;
  }
  AccessAnswer write(std::uint32_t address, std::uint8_t value, AccessSource source, CycleKind kind,
                     std::uint8_t cycle) override {
    told.push_back(WatchTold{address, value, source, kind, cycle, true});
    return onWrite;
  }
};

TEST(SnagWatchers, TheAccessWatcherAnswersAsTheCppOneDoes) {
  // $8000  LDA $0010 / STA $0011 / INC $0012 / BRA $8000
  const std::vector<std::uint8_t> rom = programImage({kLdaAbs, 0x10u, 0x00u, kStaAbs, 0x11u, 0x00u,
                                                      kIncAbs, 0x12u, 0x00u, kBra, 0xF5u});
  Twin twin(programOptions(rom));
  Answers answers;
  CppAnswers cppAnswers;
  EXPECT_EQ(snag_snes_set_access_watcher(twin.c, answerRead, answerWrite, &answers), SNAG_OK);
  twin.cpp->setAccessWatcher(&cppAnswers);
  EXPECT_EQ(snag_snes_watch_access(twin.c, 0x7E0010u, 3u, 1u, 1u), SNAG_OK);
  twin.cpp->watchAccess(0x7E0010u, 3u, true, true);
  int pass = 0;
  const auto runPass = [&] {
    twin.frame(kLine);
    twin.same(pass++);
  };

  runPass();
  EXPECT_FALSE(answers.told.empty());
  sameReports("proceed", answers.told, cppAnswers.told);

  answers.onRead = SNAG_ACCESS_INSTEAD;
  answers.insteadByte = 0xFFu;
  cppAnswers.onRead = AccessAnswer::instead(0xFFu);
  runPass();
  EXPECT_EQ(wramByte(twin, 0x7E0011u), std::make_pair(std::uint8_t{0xFFu}, std::uint8_t{0xFFu}))
      << "the load received the byte the read callback put in its place";
  sameReports("instead", answers.told, cppAnswers.told);

  answers.onRead = SNAG_ACCESS_PROCEED;
  answers.onWrite = SNAG_ACCESS_VETO;
  cppAnswers.onRead = AccessAnswer::proceed();
  cppAnswers.onWrite = AccessAnswer::veto();
  runPass();
  EXPECT_EQ(wramByte(twin, 0x7E0011u), std::make_pair(std::uint8_t{0xFFu}, std::uint8_t{0xFFu}))
      << "a vetoed store stores nothing";
  sameReports("veto", answers.told, cppAnswers.told);

  answers.onRead = outOfRange<snag_access_action>(7);
  answers.onWrite = outOfRange<snag_access_action>(7);
  cppAnswers.onWrite = AccessAnswer::proceed();
  runPass();
  EXPECT_EQ(wramByte(twin, 0x7E0011u), std::make_pair(std::uint8_t{0x00u}, std::uint8_t{0x00u}))
      << "an action past the last is read as proceed";
  sameReports("past the last", answers.told, cppAnswers.told);

  answers.onRead = SNAG_ACCESS_PROCEED;
  answers.onWrite = SNAG_ACCESS_PROCEED;
  EXPECT_EQ(snag_snes_unwatch_access(twin.c, 0x7E0010u, 3u, 1u, 1u), SNAG_OK);
  twin.cpp->unwatchAccess(0x7E0010u, 3u, true, true);
  EXPECT_EQ(snag_snes_watch_access(twin.c, 0x7E0010u, 3u, 1u, 0u), SNAG_OK);
  twin.cpp->watchAccess(0x7E0010u, 3u, true, false);
  answers.told.clear();
  cppAnswers.told.clear();
  runPass();
  EXPECT_FALSE(answers.told.empty());
  bool readsAlone = true;
  for (const WatchTold& one : answers.told) readsAlone = readsAlone && !one.write;
  EXPECT_TRUE(readsAlone) << "armed for reads alone, only reads are told";
  sameReports("reads alone", answers.told, cppAnswers.told);

  EXPECT_EQ(snag_snes_watch_access(twin.c, 0x7E0010u, 3u, 2u, 0u), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_watch_access(twin.c, 0x7E0010u, 3u, 0u, 2u), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_unwatch_access(twin.c, 0x7E0010u, 3u, 2u, 0u), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_set_access_watcher(twin.c, answerRead, nullptr, &answers), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_set_access_watcher(twin.c, nullptr, answerWrite, &answers), SNAG_BAD_ARGUMENT);

  std::size_t toldBefore = answers.told.size();
  runPass();
  EXPECT_GT(answers.told.size(), toldBefore) << "a refused setter left the watcher set";

  EXPECT_EQ(snag_snes_set_access_watcher(twin.c, nullptr, nullptr, &answers), SNAG_OK);
  twin.cpp->setAccessWatcher(nullptr);
  toldBefore = answers.told.size();
  runPass();
  EXPECT_EQ(answers.told.size(), toldBefore) << "both NULL clears the watcher";

  EXPECT_EQ(snag_snes_set_access_watcher(twin.c, answerRead, answerWrite, &answers), SNAG_OK);
  twin.cpp->setAccessWatcher(&cppAnswers);
  EXPECT_EQ(snag_snes_unwatch_access(twin.c, 0x7E0010u, 3u, 1u, 0u), SNAG_OK);
  twin.cpp->unwatchAccess(0x7E0010u, 3u, true, false);
  toldBefore = answers.told.size();
  runPass();
  EXPECT_EQ(answers.told.size(), toldBefore) << "a disarmed place is not told";

  EXPECT_EQ(snag_snes_set_access_watcher(nullptr, answerRead, answerWrite, &answers), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_watch_access(nullptr, 0x7E0010u, 1u, 1u, 1u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_unwatch_access(nullptr, 0x7E0010u, 1u, 1u, 1u), SNAG_NULL_ARGUMENT);
}

TEST(SnagWatchers, TheWatchIsOnTheByte) {
  // $8000  LDA $7E0010 / LDA #$10 / STA $2181 / STZ $2182 / STZ $2183 / LDA #$AB / STA $2180 /
  //        BRA $8000
  const std::vector<std::uint8_t> rom =
      programImage({kLdaLong, 0x10u, 0x00u, 0x7Eu, kLdaImm, 0x10u, kStaAbs, 0x81u, 0x21u, kStzAbs, 0x82u,
                    0x21u, kStzAbs, 0x83u, 0x21u, kLdaImm, 0xABu, kStaAbs, 0x80u, 0x21u, kBra, 0xEAu});
  Twin twin(programOptions(rom));
  Answers answers;
  CppAnswers cppAnswers;
  EXPECT_EQ(snag_snes_set_access_watcher(twin.c, answerRead, answerWrite, &answers), SNAG_OK);
  twin.cpp->setAccessWatcher(&cppAnswers);
  EXPECT_EQ(snag_snes_watch_access(twin.c, 0x000010u, 1u, 1u, 1u), SNAG_OK);
  twin.cpp->watchAccess(0x000010u, 1u, true, true);
  twin.frame(kLine);
  twin.same(0);
  sameReports("through every alias", answers.told, cppAnswers.told);
  bool throughBank7E = false;
  bool throughThePort = false;
  for (const WatchTold& one : answers.told) {
    throughBank7E = throughBank7E || (one.address == 0x7E0010u && !one.write);
    throughThePort = throughThePort || (one.source == AccessSource::WramPort && one.write);
  }
  EXPECT_TRUE(throughBank7E) << "armed through $00:0010, heard through $7E:0010";
  EXPECT_TRUE(throughThePort) << "and through the work-RAM port";

  EXPECT_EQ(snag_snes_unwatch_access(twin.c, 0x7E0010u, 1u, 1u, 1u), SNAG_OK);
  twin.cpp->unwatchAccess(0x7E0010u, 1u, true, true);
  const std::size_t toldBefore = answers.told.size();
  twin.frame(kLine);
  twin.same(1);
  EXPECT_EQ(answers.told.size(), toldBefore) << "disarmed through another alias";
  EXPECT_EQ(cppAnswers.told.size(), toldBefore);
}

// What the instruction watcher finds inside its call: the address, the file the handle answers
// there, and, where `accumulator` is set, the accumulator loaded into the file it runs under.
struct Reached {
  snag_snes* snes = nullptr;
  std::vector<std::uint32_t> told;
  std::vector<CpuFile> files;
  std::optional<std::uint8_t> accumulator;
};

void onReached(void* user, std::uint32_t address) {
  auto* reached = static_cast<Reached*>(user);
  reached->told.push_back(address);
  CpuFile file{};
  EXPECT_EQ(snag_snes_cpu_state(reached->snes, file.data(), file.size()), file.size());
  reached->files.push_back(file);
  if (reached->accumulator) {
    file[4] = *reached->accumulator;
    EXPECT_EQ(snag_snes_set_cpu_state(reached->snes, file.data(), file.size()), SNAG_OK);
  }
}

struct CppReached final : InstructionWatcher {
  Snes* machine = nullptr;
  std::vector<std::uint32_t> told;
  std::vector<CpuFile> files;
  std::optional<std::uint8_t> accumulator;
  void reached(std::uint32_t address) override {
    told.push_back(address);
    files.push_back(fileOf(machine->cpuState()));
    if (accumulator) {
      Cpu65816State file = machine->cpuState();
      file.a = static_cast<std::uint16_t>((file.a & 0xFF00u) | *accumulator);
      machine->setCpuState(file);
    }
  }
};

// A twin over `program` with the instruction watcher set on both sides and `address` armed with
// `standin`, run four lines.
struct StandinRun {
  explicit StandinRun(std::initializer_list<std::uint8_t> program)
      : rom(programImage(program)), twin(programOptions(rom)) {
    reached.snes = twin.c;
    cppReached.machine = twin.cpp.get();
    EXPECT_EQ(snag_snes_set_instruction_watcher(twin.c, onReached, &reached), SNAG_OK);
    twin.cpp->setInstructionWatcher(&cppReached);
  }
  void arm(std::uint32_t address, snag_standin standin, Standin cppStandin) {
    EXPECT_EQ(snag_snes_watch_instruction(twin.c, address, standin), SNAG_OK);
    twin.cpp->watchInstruction(address, cppStandin);
  }
  void run() {
    twin.frame(4u * kLine);
    twin.same(0);
    EXPECT_EQ(reached.told, cppReached.told);
    EXPECT_EQ(reached.files, cppReached.files) << "the file inside each side's call";
  }
  std::vector<std::uint8_t> rom;
  Twin twin;
  Reached reached;
  CppReached cppReached;
};

TEST(SnagWatchers, AStandInStandsAtTheWatchedInstruction) {
  // $8000  JSR $8100 / STP
  const std::initializer_list<std::uint8_t> nearGuest = {kJsrAbs, 0x00u, 0x81u, kStp};
  {
    SCOPED_TRACE("a near return stands in");
    StandinRun run(nearGuest);
    run.arm(kRoutine, SNAG_STANDIN_NEAR, Standin::Near);
    run.run();
    EXPECT_EQ(run.reached.told, std::vector<std::uint32_t>{kRoutine});
    EXPECT_EQ(wramByte(run.twin, 0x7E0030u), std::make_pair(std::uint8_t{0u}, std::uint8_t{0u}))
        << "the routine's body never ran";
  }
  {
    SCOPED_TRACE("the file loaded inside the call is the one the instruction runs under");
    StandinRun run(nearGuest);
    run.reached.accumulator = 1u;
    run.cppReached.accumulator = 1u;
    run.arm(kRoutine, SNAG_STANDIN_NEAR, Standin::Near);
    run.run();
    CpuFile after{};
    EXPECT_EQ(snag_snes_cpu_state(run.twin.c, after.data(), after.size()), after.size());
    EXPECT_EQ(after[4], 1u);
  }
  {
    SCOPED_TRACE("nothing stands in");
    StandinRun run(nearGuest);
    run.arm(kRoutine, SNAG_STANDIN_NONE, Standin::None);
    run.run();
    EXPECT_EQ(run.reached.told, std::vector<std::uint32_t>{kRoutine});
    EXPECT_EQ(wramByte(run.twin, 0x7E0030u), std::make_pair(std::uint8_t{1u}, std::uint8_t{1u}))
        << "the routine ran";
  }
  {
    SCOPED_TRACE("a long return stands in");
    // $8000  JSL $008110 / STP
    StandinRun run({kJsl, 0x10u, 0x81u, 0x00u, kStp});
    run.arm(kLongRoutine, SNAG_STANDIN_LONG, Standin::Long);
    run.run();
    EXPECT_EQ(run.reached.told, std::vector<std::uint32_t>{kLongRoutine});
    EXPECT_EQ(wramByte(run.twin, 0x7E0031u), std::make_pair(std::uint8_t{0u}, std::uint8_t{0u}));
  }
  {
    SCOPED_TRACE("disarmed, the routine runs");
    StandinRun run(nearGuest);
    run.arm(kRoutine, SNAG_STANDIN_NEAR, Standin::Near);
    EXPECT_EQ(snag_snes_watch_instruction(run.twin.c, kRoutine, outOfRange<snag_standin>(3)),
              SNAG_BAD_ARGUMENT);
    EXPECT_EQ(snag_snes_unwatch_instruction(run.twin.c, kRoutine), SNAG_OK);
    run.twin.cpp->unwatchInstruction(kRoutine);
    run.run();
    EXPECT_TRUE(run.reached.told.empty());
    EXPECT_EQ(wramByte(run.twin, 0x7E0030u), std::make_pair(std::uint8_t{1u}, std::uint8_t{1u}));
  }
  {
    SCOPED_TRACE("a NULL callback clears the watcher, and the stand-in still stands");
    StandinRun run(nearGuest);
    EXPECT_EQ(snag_snes_set_instruction_watcher(run.twin.c, nullptr, &run.reached), SNAG_OK);
    run.twin.cpp->setInstructionWatcher(nullptr);
    run.arm(kRoutine, SNAG_STANDIN_NEAR, Standin::Near);
    run.run();
    EXPECT_TRUE(run.reached.told.empty());
    EXPECT_EQ(wramByte(run.twin, 0x7E0030u), std::make_pair(std::uint8_t{0u}, std::uint8_t{0u}));
  }
  EXPECT_EQ(snag_snes_set_instruction_watcher(nullptr, onReached, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_watch_instruction(nullptr, kRoutine, SNAG_STANDIN_NEAR), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_unwatch_instruction(nullptr, kRoutine), SNAG_NULL_ARGUMENT);
}

// What a call into the guest made from inside an access-watcher callback answers.
struct CallFromWatch {
  snag_snes* snes = nullptr;
  std::optional<int> called;
};

snag_access_action callFromRead(void* user, std::uint32_t, std::uint8_t, snag_access_source,
                                snag_cycle_kind, std::uint8_t, std::uint8_t*) {
  auto* call = static_cast<CallFromWatch*>(user);
  if (!call->called) call->called = snag_snes_call_in_context(call->snes, kRoutine, SNAG_STANDIN_NEAR, 100u);
  return SNAG_ACCESS_PROCEED;
}

snag_access_action proceedWrite(void*, std::uint32_t, std::uint8_t, snag_access_source,
                                snag_cycle_kind, std::uint8_t, std::uint8_t*) {
  return SNAG_ACCESS_PROCEED;
}

struct CppCallFromWatch final : AccessWatcher {
  Snes* machine = nullptr;
  std::optional<bool> called;
  AccessAnswer read(std::uint32_t, std::uint8_t, AccessSource, CycleKind, std::uint8_t) override {
    if (!called) called = machine->callInContext(kRoutine, Standin::Near, 100u);
    return AccessAnswer::proceed();
  }
  AccessAnswer write(std::uint32_t, std::uint8_t, AccessSource, CycleKind, std::uint8_t) override {
    return AccessAnswer::proceed();
  }
};

TEST(SnagWatchers, ACallIntoTheGuestRunsTheRoutine) {
  // $8000  LDA #$11 / STA $0020 / STP, parked after the LDA
  const std::vector<std::uint8_t> rom = programImage({kLdaImm, 0x11u, kStaAbs, 0x20u, 0x00u, kStp});
  Twin twin(programOptions(rom));
  EXPECT_EQ(snag_snes_step(twin.c), twin.cpp->step());
  int check = 0;
  const auto call = [&](std::uint32_t entry, snag_standin returns, Standin cppReturns,
                        std::size_t guard) {
    const int fromC = snag_snes_call_in_context(twin.c, entry, returns, guard);
    const bool fromCpp = twin.cpp->callInContext(entry, cppReturns, guard);
    EXPECT_EQ(fromC == 1, fromCpp);
    twin.same(check++);
    return fromC;
  };

  EXPECT_EQ(call(kRoutine, SNAG_STANDIN_NEAR, Standin::Near, 10000u), 1);
  EXPECT_EQ(wramByte(twin, 0x7E0030u), std::make_pair(std::uint8_t{1u}, std::uint8_t{1u}));

  EXPECT_EQ(call(kRoutine, SNAG_STANDIN_NEAR, Standin::Near, 2u), 1) << "the INC and the RTS";
  EXPECT_EQ(call(kRoutine, SNAG_STANDIN_NEAR, Standin::Near, 1u), 0) << "the guard trips at the RTS";

  std::vector<std::uint8_t> before = bytesOf(twin.c);
  EXPECT_EQ(call(kRoutine, SNAG_STANDIN_NEAR, Standin::Near, 0u), 0);
  EXPECT_EQ(bytesOf(twin.c), before) << "a guard of 0 runs nothing";

  EXPECT_EQ(snag_snes_poke(twin.c, kRunaway, kBra), 1);
  EXPECT_EQ(snag_snes_poke(twin.c, kRunaway + 1u, 0xFEu), 1);
  EXPECT_TRUE(twin.cpp->poke(kRunaway, kBra));
  EXPECT_TRUE(twin.cpp->poke(kRunaway + 1u, 0xFEu));
  EXPECT_EQ(call(kRunaway, SNAG_STANDIN_NEAR, Standin::Near, 100u), 0) << "a routine that never returns";

  before = bytesOf(twin.c);
  EXPECT_EQ(call(kRoutine, SNAG_STANDIN_NONE, Standin::None, 10000u), 0);
  EXPECT_EQ(snag_snes_call_in_context(twin.c, kRoutine, outOfRange<snag_standin>(3), 10000u), 0);
  EXPECT_EQ(call(0x002100u, SNAG_STANDIN_NEAR, Standin::Near, 10000u), 0) << "an unmapped entry";
  EXPECT_EQ(bytesOf(twin.c), before) << "a refused call does nothing";
  EXPECT_EQ(snag_snes_call_in_context(nullptr, kRoutine, SNAG_STANDIN_NEAR, 10000u), 0);
  EXPECT_EQ(snag_snes_call_on_stack(nullptr, kRoutine, 0x01F0u, SNAG_STANDIN_NEAR, 10000u), 0);
  EXPECT_EQ(snag_snes_call_on_stack(twin.c, kRoutine, 0x01F0u, outOfRange<snag_standin>(3), 10000u), 0);
  EXPECT_EQ(bytesOf(twin.c), before);

  CpuFile file{};
  EXPECT_EQ(snag_snes_cpu_state(twin.c, file.data(), file.size()), file.size());
  file[4] = 5u;
  file[5] = 0u;
  EXPECT_EQ(snag_snes_set_cpu_state(twin.c, file.data(), file.size()), SNAG_OK);
  Cpu65816State cppFile = twin.cpp->cpuState();
  cppFile.a = 5u;
  twin.cpp->setCpuState(cppFile);
  EXPECT_EQ(snag_snes_call_on_stack(twin.c, kRoutine, 0x01F0u, SNAG_STANDIN_NEAR, 10000u), 1);
  EXPECT_TRUE(twin.cpp->callOnStack(kRoutine, 0x01F0u, Standin::Near, 10000u));
  EXPECT_EQ(snag_snes_cpu_state(twin.c, file.data(), file.size()), file.size());
  EXPECT_EQ(file, fileOf(twin.cpp->cpuState()));
  EXPECT_EQ(file[2] | (file[3] << 8), 0x01F0) << "the stack pointer is back where the frame began";
  EXPECT_EQ(file[4], 5u) << "the routine's file stands";
  twin.same(check++);

  // $8000  LDA #$77 / STA $0020 / NOP / BRA $8000, its opcode at $8000 watched
  const std::vector<std::uint8_t> loop = programImage({kLdaImm, 0x77u, kStaAbs, 0x20u, 0x00u, kNop, kBra, 0xF8u});
  Twin looping(programOptions(loop));
  CallFromWatch fromWatch;
  fromWatch.snes = looping.c;
  CppCallFromWatch cppFromWatch;
  cppFromWatch.machine = looping.cpp.get();
  EXPECT_EQ(snag_snes_set_access_watcher(looping.c, callFromRead, proceedWrite, &fromWatch), SNAG_OK);
  looping.cpp->setAccessWatcher(&cppFromWatch);
  EXPECT_EQ(snag_snes_watch_access(looping.c, 0x008000u, 1u, 1u, 0u), SNAG_OK);
  looping.cpp->watchAccess(0x008000u, 1u, true, false);
  looping.frame(kLine);
  EXPECT_EQ(fromWatch.called, std::optional<int>(0)) << "a call from inside an access callback is refused";
  EXPECT_EQ(cppFromWatch.called, std::optional<bool>(false));
  looping.same(0);
}

}  // namespace
}  // namespace snaggletooth
