#include "rom/rom_observe.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "ir/spc700_lift.h"
#include "rom/rom_observe_internal.h"
#include "snaggletooth/apu/dsp.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::disasm {
namespace {

using namespace detail;

// The scratch a routine's kept values wrote, as a note names it: the maximal
// runs of set indices in address order, `$BB:XXXX` for one byte and
// `$BB:XXXX-$BB:XXXX` for more, joined by `, `.
std::string scratchRanges(const std::vector<bool>& scratch) {
  std::string out;
  for (std::size_t i = 0; i < scratch.size();) {
    if (!scratch[i]) {
      ++i;
      continue;
    }
    std::size_t end = i;
    while (end < scratch.size() && scratch[end]) ++end;
    if (!out.empty()) out += ", ";
    out += text::address24(ir::Provenance::workRamAddress(i));
    if (end - i > 1u) out += "-" + text::address24(ir::Provenance::workRamAddress(end - 1u));
    i = end;
  }
  return out;
}

// The second run's end. The run is held to the first's counts, and nothing
// runs when they differ. Otherwise the planned routines' values run with the
// script's pads (`runValues`).
void enumerate(RunObservation& observation, const Enumerating& enumerating, std::span<const std::uint16_t> recordedClasses,
               const Lockstep& lockstep, std::span<const std::uint8_t> rom, const CartridgeBoard& board,
               const InputScript& input, std::vector<std::string>& notes, const ProgressSink& progress,
               std::uint64_t firstInstructions, std::uint64_t firstDivergences) {
  if (lockstep.instructions != firstInstructions || lockstep.diverged != firstDivergences) {
    notes.push_back("run: the second run executed " + std::to_string(lockstep.instructions) + " instructions and " +
                    std::to_string(lockstep.diverged) + " divergences where the first executed " +
                    std::to_string(firstInstructions) + " and " + std::to_string(firstDivergences) +
                    "; nothing enumerated");
    return;
  }
  ScriptPads pads{input};
  runValues(observation, enumerating.planned, nullptr, recordedClasses, rom, board, pads, notes, progress);
}

// `value` little-endian in `width` bytes.
void putLittle(std::vector<std::uint8_t>& out, std::uint64_t value, std::size_t width) {
  for (std::size_t i = 0; i < width; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8u * i)));
}

// Reads little-endian integers and runs of bytes from the front of `in`; once
// a read passes the end, `ok` is false and every read after answers 0 or an
// empty span.
struct LittleReader {
  std::span<const std::uint8_t> in;
  std::size_t at = 0;
  bool ok = true;

  std::uint64_t take(std::size_t width) {
    if (!ok || in.size() - at < width) {
      ok = false;
      return 0;
    }
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < width; ++i) value |= static_cast<std::uint64_t>(in[at + i]) << (8u * i);
    at += width;
    return value;
  }

  std::span<const std::uint8_t> run(std::uint64_t count) {
    if (!ok || in.size() - at < count) {
      ok = false;
      return {};
    }
    const std::span<const std::uint8_t> out = in.subspan(at, static_cast<std::size_t>(count));
    at += static_cast<std::size_t>(count);
    return out;
  }
};

// The whole of `file`, when it holds exactly `size` bytes.
std::optional<std::vector<std::uint8_t>> readExactly(const std::filesystem::path& file, std::uint64_t size) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return std::nullopt;
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (static_cast<std::uint64_t>(in.gcount()) != size) return std::nullopt;
  if (in.peek() != std::ifstream::traits_type::eof()) return std::nullopt;
  return bytes;
}

}  // namespace

namespace detail {

std::vector<std::uint8_t> snapshotBytes(const Snapshot& snapshot) {
  const std::vector<std::uint8_t> state = snapshot.state.asBytes();
  const std::vector<std::uint8_t> shadow = snapshot.shadow.bytes();
  std::vector<std::uint8_t> out;
  out.reserve(22u + 16u + state.size() + shadow.size());
  putLittle(out, snapshot.returnTo, sizeof(snapshot.returnTo));
  putLittle(out, snapshot.enteredFrom, sizeof(snapshot.enteredFrom));
  putLittle(out, snapshot.entryS, sizeof(snapshot.entryS));
  putLittle(out, snapshot.frame, sizeof(snapshot.frame));
  putLittle(out, snapshot.spent, sizeof(snapshot.spent));
  putLittle(out, state.size(), 8u);
  out.insert(out.end(), state.begin(), state.end());
  putLittle(out, shadow.size(), 8u);
  out.insert(out.end(), shadow.begin(), shadow.end());
  return out;
}

std::optional<Snapshot> snapshotFromBytes(std::span<const std::uint8_t> bytes, const CartridgeBoard& board,
                                          std::span<const std::uint8_t> rom) {
  LittleReader in{.in = bytes, .at = 0, .ok = true};
  const auto returnTo = static_cast<Address>(in.take(sizeof(Address)));
  const auto enteredFrom = static_cast<Address>(in.take(sizeof(Address)));
  const auto entryS = static_cast<std::uint16_t>(in.take(sizeof(std::uint16_t)));
  const auto frame = static_cast<std::uint32_t>(in.take(sizeof(std::uint32_t)));
  const std::uint64_t spent = in.take(sizeof(std::uint64_t));
  const std::span<const std::uint8_t> stateBytes = in.run(in.take(8u));
  const std::span<const std::uint8_t> shadowBytes = in.run(in.take(8u));
  if (!in.ok || in.at != bytes.size()) return std::nullopt;
  std::optional<SnesState> state = SnesState::fromBytes(stateBytes);
  if (!state) return std::nullopt;
  ir::Provenance shadow{board, rom.size(), kOriginCap};
  if (!ir::Provenance::fromBytes(shadowBytes, shadow)) return std::nullopt;
  return Snapshot{.state = std::move(*state),
                  .shadow = std::move(shadow),
                  .returnTo = returnTo,
                  .enteredFrom = enteredFrom,
                  .entryS = entryS,
                  .frame = frame,
                  .spent = spent};
}

KeptSnapshot::KeptSnapshot(std::shared_ptr<const Snapshot> held) : held_(std::move(held)) {}

KeptSnapshot::KeptSnapshot(std::filesystem::path file, std::uint64_t bytes, const CartridgeBoard& board,
                           std::span<const std::uint8_t> rom)
    : file_(std::move(file)), bytes_(bytes), board_(board), rom_(rom) {}

std::shared_ptr<const Snapshot> KeptSnapshot::load(std::string& why) const {
  if (held_) return held_;
  const std::optional<std::vector<std::uint8_t>> bytes = readExactly(file_, bytes_);
  if (!bytes) {
    why = file_.string() + " cannot be read as the " + std::to_string(bytes_) + " bytes written to it";
    return nullptr;
  }
  std::optional<Snapshot> snapshot = snapshotFromBytes(*bytes, board_, rom_);
  if (!snapshot) {
    why = file_.string() + " does not read back as a snapshot";
    return nullptr;
  }
  return std::make_shared<const Snapshot>(std::move(*snapshot));
}

bool KeptSnapshot::inFile() const noexcept { return !held_; }

std::uint64_t KeptSnapshot::fileBytes() const noexcept { return held_ ? 0u : bytes_; }

SnapshotStore::SnapshotStore(std::filesystem::path directory, std::uint64_t ceilingBytes, const CartridgeBoard& board,
                             std::span<const std::uint8_t> rom)
    : directory_(std::move(directory)), board_(board), rom_(rom), ceiling_(ceilingBytes) {
  std::error_code error;
  std::filesystem::create_directories(directory_, error);
  if (error || !std::filesystem::is_directory(directory_)) {
    throw std::runtime_error("the run's snapshot directory " + directory_.string() + " cannot be created");
  }
  for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(directory_, error)) {
    if (entry.path().extension() == ".snagsnap") std::filesystem::remove(entry.path(), error);
  }
}

SnapshotStore::~SnapshotStore() {
  std::error_code ignored;
  for (const std::filesystem::path& file : written_) std::filesystem::remove(file, ignored);
  if (std::filesystem::is_empty(directory_, ignored)) std::filesystem::remove(directory_, ignored);
}

std::shared_ptr<const KeptSnapshot> SnapshotStore::keep(Snapshot&& snapshot) {
  const std::vector<std::uint8_t> bytes = snapshotBytes(snapshot);
  const auto size = static_cast<std::uint64_t>(bytes.size());
  const auto inMemory = [&] {
    inRam_.fetch_add(1u, std::memory_order_relaxed);
    return std::make_shared<const KeptSnapshot>(std::make_shared<const Snapshot>(std::move(snapshot)));
  };
  const std::uint64_t held = fileBytes_.load(std::memory_order_relaxed);
  if (held > ceiling_.load(std::memory_order_relaxed) || ceiling_.load(std::memory_order_relaxed) - held < size) {
    return inMemory();
  }
  const std::filesystem::path file = directory_ / (std::to_string(next_++) + ".snagsnap");
  bool kept = false;
  {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (out) {
      out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      out.close();
      kept = !out.fail();
    }
  }
  if (kept) {
    const std::optional<std::vector<std::uint8_t>> back = readExactly(file, size);
    kept = back && *back == bytes;
  }
  if (!kept) {
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    return inMemory();
  }
  written_.push_back(file);
  files_.fetch_add(1u, std::memory_order_relaxed);
  fileBytes_.fetch_add(size, std::memory_order_relaxed);
  return std::make_shared<const KeptSnapshot>(file, size, board_, rom_);
}

void SnapshotStore::setCeiling(std::uint64_t bytes) noexcept { ceiling_.store(bytes, std::memory_order_relaxed); }

std::uint64_t SnapshotStore::ceiling() const noexcept { return ceiling_.load(std::memory_order_relaxed); }

std::uint64_t SnapshotStore::fileBytes() const noexcept { return fileBytes_.load(std::memory_order_relaxed); }

std::uint64_t SnapshotStore::files() const noexcept { return files_.load(std::memory_order_relaxed); }

std::uint64_t SnapshotStore::inRam() const noexcept { return inRam_.load(std::memory_order_relaxed); }

void runValues(RunObservation& observation, std::span<const Planned> planned, const EnumerationPlan* inputs,
               std::span<const std::uint16_t> recordedClasses, std::span<const std::uint8_t> rom,
               const CartridgeBoard& board, PadsSource& pads, std::vector<std::string>& notes,
               const ProgressSink& progress) {
  Snes sandbox{SnesConfig{.rom = rom}};
  for (const Planned& entry : planned) {
    const PlannedRoutine* routine = &entry.routine;
    if (inputs != nullptr) {
      const auto named = std::find_if(inputs->routines.begin(), inputs->routines.end(),
                                      [&](const PlannedRoutine& r) { return r.address == entry.routine.address; });
      if (named == inputs->routines.end()) continue;
      routine = &*named;
    }
    if (!entry.snapshot) {
      if (!entry.rebuildFailed) notes.push_back("enumerate " + routine->label + ": the run did not enter it; nothing run");
      for (const EnumerationInput& in : routine->inputs) observation.variantsPlanned += in.values.size();
      continue;
    }
    std::string why;
    const std::shared_ptr<const Snapshot> loaded = entry.snapshot->load(why);
    if (!loaded) {
      notes.push_back("enumerate " + routine->label + ": its snapshot could not be read back: " + why + "; nothing run");
      for (const EnumerationInput& in : routine->inputs) observation.variantsPlanned += in.values.size();
      continue;
    }
    const Snapshot& snapshot = *loaded;
    std::vector<bool> scratch(0x20000u, false);
    std::uint64_t wroteScratch = 0;
    for (const EnumerationInput& in : routine->inputs) {
      for (std::size_t at = 0; at < in.values.size(); ++at) {
        const std::uint32_t value = in.values[at];
        ++observation.variantsPlanned;
        const VariantSetting setting{.reg = in.reg, .bits = in.bits, .memory = in.memory, .value = value};
        SnesState state = snapshot.state;
        ir::Provenance copy = snapshot.shadow;
        setInput(state, setting, copy);
        if (!sandbox.restore(state)) throw std::logic_error("a snapshot's save is not the cartridge's size");
        sandbox.setApuObserver(nullptr);
        Recorder rec{MachineView{sandbox}, copy};
        copy.carries = &rec;
        sandbox.setObserver(&rec);
        Lockstep step{board, rom.size(), state.cpu, copy};
        step.expectedReturns.insert(snapshot.returnTo);
        step.expectedNext = (static_cast<Address>(state.cpu.pbr) << 16) | state.cpu.pc;
        ++observation.variantsRun;
        bool wrote = false;
        bool inputWritten = false;
        std::optional<EnumeratedRun> run =
            runVariant(snapshot, entry, recordedClasses, scratch, wrote, inputWritten, setting, sandbox, step, rec, copy,
                       rom, board, pads, routine->label, notes, observation.enumerationCycles);
        sandbox.setObserver(nullptr);
        if (progress) progress(Progress{.stage = "enumerating", .spent = 0, .budget = 0});
        if (inputWritten) {
          // The load was of the routine's own store: every value would say the
          // same, so the input is refused once and its other values are planned
          // and not run.
          notes.push_back("enumerate " + routine->label + " " + inputName(in.reg, in.memory) +
                          ": written before it is read; not run");
          observation.variantsPlanned += in.values.size() - at - 1u;
          break;
        }
        if (!run) continue;
        ++observation.variantsReturned;
        ++observation.variantsConfined;
        if (wrote) ++wroteScratch;
        if (run->extents.empty()) continue;
        const auto same = std::find_if(observation.enumerated.begin(), observation.enumerated.end(),
                                       [&](const EnumeratedRun& outcome) {
                                         return outcome.routine == run->routine && outcome.reg == run->reg &&
                                                outcome.bits == run->bits && outcome.memory == run->memory &&
                                                outcome.enteredFrom == run->enteredFrom &&
                                                outcome.extents == run->extents;
                                       });
        if (same != observation.enumerated.end()) {
          same->values.push_back(value);
        } else {
          observation.enumerated.push_back(std::move(*run));
        }
      }
    }
    if (wroteScratch > 0) {
      notes.push_back("enumerate " + routine->label + ": " + std::to_string(wroteScratch) +
                      (wroteScratch == 1u ? " value" : " values") + " wrote " + scratchRanges(scratch) +
                      ", extents the run never carried; not lifted");
    }
  }
}

bool rebuildAt(Snes& sandbox, const SnesState& base, std::uint64_t baseMaster, std::uint64_t baseSequence,
               std::span<const PadEvent> pads, std::span<const ResetEvent> resets, std::uint64_t master,
               const Cpu65816State& after, std::span<const std::uint8_t> wram, std::string& why) {
  if (!sandbox.restore(base)) {
    why = "the keyframe's save is not the cartridge's size";
    return false;
  }
  std::size_t pad = 0;
  std::size_t reset = 0;
  while (pad < pads.size() && pads[pad].sequence <= baseSequence) ++pad;
  while (reset < resets.size() && resets[reset].sequence <= baseSequence) ++reset;
  std::uint64_t spent = baseMaster;
  // Every event the sandbox has reached, the pads and the resets in the order told.
  const auto give = [&] {
    for (;;) {
      const bool padDue = pad < pads.size() && pads[pad].master <= spent;
      const bool resetDue = reset < resets.size() && resets[reset].master <= spent;
      if (!padDue && !resetDue) return;
      if (padDue && (!resetDue || pads[pad].sequence < resets[reset].sequence)) {
        presentPort(sandbox, pads[pad].port, pads[pad].held);
        ++pad;
      } else {
        sandbox.reset();
        ++reset;
      }
    }
  };
  give();
  while (spent < master) {
    spent += sandbox.step();
    give();
  }
  if (spent != master) {
    why = "the step ending at master cycle " + std::to_string(spent) + " passed the entry's " + std::to_string(master);
    return false;
  }
  const SnesState& state = sandbox.state();
  if (!(state.cpu == after)) {
    why = "the register file differs from the entry's record";
    return false;
  }
  if (wram.size() != state.wram.size()) {
    why = "the kept work RAM is not the machine's size";
    return false;
  }
  for (std::size_t i = 0; i < wram.size(); ++i) {
    if (state.wram[i] != wram[i]) {
      why = "work RAM differs at " + text::address24(ir::Provenance::workRamAddress(i));
      return false;
    }
  }
  return true;
}

}  // namespace detail

bool sameLanding(const Landing& a, const Landing& b) {
  return a.site == b.site && a.target == b.target &&
         contextOf(a.mode).bits == contextOf(b.mode).bits;
}

std::string_view movedKindName(MovedKind kind) {
  switch (kind) {
    case MovedKind::Dma: return "dma";
    case MovedKind::Table: return "table";
    case MovedKind::Indirect: return "indirect";
    case MovedKind::Stream: return "stream";
    case MovedKind::Staged: return "staged";
    case MovedKind::Proven: return "proven";
    case MovedKind::Enumerated: return "enumerated";
  }
  return "dma";
}

std::string_view inputRegisterName(InputRegister reg) {
  switch (reg) {
    case InputRegister::A: return "A";
    case InputRegister::X: return "X";
    case InputRegister::Y: return "Y";
  }
  return "A";
}

std::string inputName(InputRegister reg, std::optional<Address> memory) {
  if (memory) return text::address24(*memory);
  return std::string(inputRegisterName(reg));
}

std::string inputValuesText(unsigned bits, std::span<const std::uint32_t> values) {
  const int digits = bits == 8u ? 2 : 4;
  std::string out;
  for (std::size_t i = 0; i < values.size();) {
    if (!out.empty()) out += ",";
    out += "$" + text::hex(values[i], digits);
    // Three or more a step apart are a run of that step; two consecutive
    // values are a run of one.
    std::size_t last = i;
    if (i + 2u < values.size() && values[i + 1u] > values[i] &&
        values[i + 2u] - values[i + 1u] == values[i + 1u] - values[i]) {
      const std::uint32_t step = values[i + 1u] - values[i];
      last = i + 2u;
      while (last + 1u < values.size() && values[last + 1u] - values[last] == step) ++last;
      out += "-$" + text::hex(values[last], digits);
      if (step != 1u) out += "/" + std::to_string(step);
    } else if (i + 1u < values.size() && values[i + 1u] == values[i] + 1u) {
      last = i + 1u;
      out += "-$" + text::hex(values[last], digits);
    }
    i = last + 1u;
  }
  return out;
}

std::string_view movedStepName(MovedStep step) {
  switch (step) {
    case MovedStep::Increment: return "increment";
    case MovedStep::Decrement: return "decrement";
    case MovedStep::Fixed: return "fixed";
  }
  return "increment";
}

bool sameRange(const MovedRange& a, const MovedRange& b) { return keyOf(a) == keyOf(b); }

Address extentStart(const MovedRange& range) {
  if (range.step != MovedStep::Decrement) return range.memory;
  const Address bank = range.memory & 0xFF0000u;
  return bank | static_cast<std::uint16_t>((range.memory & 0xFFFFu) - (range.bytes - 1u));
}

bool sameExtent(const StagedRange& a, const StagedRange& b) {
  return a.memory == b.memory && a.bytes == b.bytes;
}

bool sameStream(const StreamedRange& a, const StreamedRange& b) {
  return a.site == b.site && a.registerAddress == b.registerAddress && a.memory == b.memory &&
         a.romOffset == b.romOffset && a.bytes == b.bytes && a.landing.has_value() == b.landing.has_value() &&
         (!a.landing || (a.landing->memory == b.landing->memory && a.landing->lowest == b.landing->lowest &&
                         a.landing->highest == b.landing->highest && a.landing->shown == b.landing->shown &&
                         a.landing->areas == b.landing->areas && a.landing->depths == b.landing->depths));
}

bool sameContent(const CarriedContent& a, const CarriedContent& b) {
  return a.bytes == b.bytes && a.cls == b.cls && a.kind == b.kind && a.unit == b.unit && a.indirect == b.indirect;
}

std::size_t contentHash(const CarriedContent& content) noexcept {
  std::size_t h = std::hash<std::string_view>{}(
      std::string_view(reinterpret_cast<const char*>(content.bytes.data()), content.bytes.size()));
  const auto mix = [&](std::size_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); };
  mix(static_cast<std::size_t>(content.cls));
  mix(static_cast<std::size_t>(content.kind));
  mix(content.unit);
  mix(content.indirect ? 1u : 0u);
  return h;
}

bool sameStaged(const std::vector<StagedRange>& a, const OriginTable& ta, const std::vector<StagedRange>& b,
                const OriginTable& tb) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const StagedRange& x = a[i];
    const StagedRange& y = b[i];
    if (x.memory != y.memory || x.bytes != y.bytes || x.origin != y.origin || x.writers != y.writers ||
        x.contents.size() != y.contents.size()) {
      return false;
    }
    for (std::size_t c = 0; c < x.contents.size(); ++c) {
      const CarriedContent& p = *x.contents[c];
      const CarriedContent& q = *y.contents[c];
      if (!sameContent(p, q) || p.origin != q.origin || p.landing != q.landing || p.order != q.order ||
          !same(p.byteOrigins, ta, q.byteOrigins, tb)) {
        return false;
      }
    }
  }
  return true;
}

bool operator==(const RunObservation& a, const RunObservation& b) {
  return a.reached == b.reached && a.moved == b.moved && a.landed == b.landed && a.walked == b.walked &&
         a.palettes == b.palettes && a.ran == b.ran && a.seen == b.seen &&
         sameStaged(a.staged, a.origins, b.staged, b.origins) && a.streamed == b.streamed &&
         a.samples == b.samples && a.instructions == b.instructions && a.interrupts == b.interrupts &&
         a.nodes == b.nodes && a.divergences == b.divergences && a.spc700Instructions == b.spc700Instructions &&
         a.spc700Nodes == b.spc700Nodes && a.spc700Divergences == b.spc700Divergences &&
         a.originSets == b.originSets && a.originCap == b.originCap && a.enumerated == b.enumerated &&
         a.variantsPlanned == b.variantsPlanned && a.variantsRun == b.variantsRun &&
         a.variantsReturned == b.variantsReturned && a.variantsConfined == b.variantsConfined &&
         a.enumerationCycles == b.enumerationCycles;
}

bool sameSample(const KeyedSample& a, const KeyedSample& b) { return a.start == b.start && a.bytes == b.bytes; }

unsigned hdmaUnitOf(std::uint8_t pattern) {
  static constexpr unsigned kUnits[8] = {1, 2, 2, 4, 4, 4, 2, 4};
  return kUnits[pattern & 7u];
}

bool walkedBefore(const WalkedRange& a, const WalkedRange& b) {
  if (a.site != b.site) return a.site < b.site;
  if (a.channel != b.channel) return a.channel < b.channel;
  if (a.memory != b.memory) return a.memory < b.memory;
  if (a.kind != b.kind) return static_cast<int>(a.kind) < static_cast<int>(b.kind);
  if (a.bytes != b.bytes) return a.bytes > b.bytes;
  if (a.unit != b.unit) return a.unit < b.unit;
  return !a.indirect && b.indirect;
}

std::optional<unsigned> landingDepth(const PortLanding& landing) {
  switch (landing.depths) {
    case kDepth2: return 2u;
    case kDepth4: return 4u;
    case kDepth8: return 8u;
    default: return std::nullopt;
  }
}

std::string depthText(const PortLanding& landing) {
  const std::optional<unsigned> depth = landingDepth(landing);
  return depth ? std::to_string(*depth) : std::string("none");
}

bool rangeBefore(const MovedRange& a, const MovedRange& b) {
  if (a.site != b.site) return a.site < b.site;
  if (a.channel != b.channel) return a.channel < b.channel;
  if (a.memory != b.memory) return a.memory < b.memory;
  if (a.kind != b.kind) return static_cast<int>(a.kind) < static_cast<int>(b.kind);
  return a.bytes > b.bytes;  // the whole walk, then what the run's end cut
}

bool landedBefore(const LandedRange& a, const LandedRange& b) {
  if (a.site != b.site) return a.site < b.site;
  if (a.channel != b.channel) return a.channel < b.channel;
  if (a.memory != b.memory) return a.memory < b.memory;
  if (a.kind != b.kind) return static_cast<int>(a.kind) < static_cast<int>(b.kind);
  if (a.bytes != b.bytes) return a.bytes > b.bytes;
  if (a.landing.memory != b.landing.memory) return static_cast<int>(a.landing.memory) < static_cast<int>(b.landing.memory);
  if (a.landing.lowest != b.landing.lowest) return a.landing.lowest < b.landing.lowest;
  if (a.landing.highest != b.landing.highest) return a.landing.highest < b.landing.highest;
  if (a.landing.shown != b.landing.shown) return a.landing.shown;
  if (a.landing.areas != b.landing.areas) return a.landing.areas < b.landing.areas;
  return a.landing.depths < b.landing.depths;
}

std::string areaText(const PortLanding& landing) {
  if (!landing.shown) return "unshown";
  static constexpr std::pair<std::uint16_t, const char*> kNames[] = {
      {kAreaTilemap1, "tilemap1"}, {kAreaTilemap2, "tilemap2"}, {kAreaTilemap3, "tilemap3"},
      {kAreaTilemap4, "tilemap4"}, {kAreaTiles1, "tiles1"},     {kAreaTiles2, "tiles2"},
      {kAreaTiles3, "tiles3"},     {kAreaTiles4, "tiles4"},     {kAreaSprites, "sprites"},
      {kAreaMode7, "mode7"},       {kAreaPalette, "palette"},   {kAreaOam, "oam"}};
  std::string out;
  for (const auto& [bit, name] : kNames) {
    if ((landing.areas & bit) == 0u) continue;
    if (!out.empty()) out += '+';
    out += name;
  }
  return out.empty() ? "none" : out;
}

std::string portAddressText(PortMemory memory, std::uint16_t address) {
  char text[8];
  switch (memory) {
    case PortMemory::Vram: std::snprintf(text, sizeof text, "$%04X", address); break;
    case PortMemory::Cgram: std::snprintf(text, sizeof text, "$%02X", address); break;
    case PortMemory::Oam: std::snprintf(text, sizeof text, "$%03X", address); break;
  }
  return text;
}

bool sameSighting(const ReachedTarget& a, const ReachedTarget& b) {
  return a.site == b.site && a.target == b.target &&
         contextOf(a.mode).bits == contextOf(b.mode).bits;
}

RunObservation observeRun(std::span<const std::uint8_t> rom, std::uint64_t masterCycles,
                          const InputScript& input, std::vector<std::string>& notes,
                          const ProgressSink& progress) {
  return observeRun(rom, masterCycles, input, notes, progress, EnumerationPlan{}, 0, 0);
}

ObservedRun::ObservedRun(Snes& machine, std::span<const std::uint8_t> rom) {
  if (machine.state().master != 0) {
    throw std::logic_error("a run binds to a machine at power-on, and this one has run");
  }
  if (machine.observer() != nullptr || machine.apuObserver() != nullptr || machine.instructionObserver() != nullptr) {
    throw std::logic_error("a run sets the machine's bus, audio and instruction observers, and one is already set");
  }
  if (!parseCartridgeHeader(rom)) {
    throw std::logic_error("the image is too small to hold a cartridge header at any site");
  }
  impl_ = std::make_unique<Impl>(machine, rom);
}

ObservedRun::~ObservedRun() {
  if (impl_->host->instructionObserver() != impl_.get()) return;
  impl_->host->setObserver(nullptr);
  impl_->host->setApuObserver(nullptr);
  impl_->host->setInstructionObserver(nullptr);
}

void ObservedRun::reset() { impl_->reset(); }

std::uint32_t ObservedRun::frame() const noexcept { return impl_->frame; }

RunObservation ObservedRun::observation(std::vector<std::string>& notes) const {
  RunObservation observation;
  impl_->assemble(observation);
  impl_->notesInto(notes);
  return observation;
}

RunObservation ObservedRun::finish(std::vector<std::string>& notes) {
  RunObservation observation;
  impl_->finish(observation);
  impl_->notesInto(notes);
  return observation;
}

RunObservation observeRun(std::span<const std::uint8_t> rom, std::uint64_t masterCycles, const InputScript& input,
                          std::vector<std::string>& notes, const ProgressSink& progress, const EnumerationPlan& plan,
                          std::uint64_t firstInstructions, std::uint64_t firstDivergences) {
  RunObservation observation;
  // A second run's own findings are the first run's again, so its notes are
  // not repeated; only what it enumerates is said.
  const bool second = !plan.routines.empty();
  std::vector<std::string> repeated;
  std::vector<std::string>& runNotes = second ? repeated : notes;
  const std::string_view kStage = second ? "running the cartridge again" : "running the cartridge";
  const auto report = [&](std::uint64_t at) {
    if (progress) progress(Progress{.stage = kStage, .spent = at, .budget = masterCycles});
  };
  if (!parseCartridgeHeader(rom)) {
    runNotes.push_back("no run: the image is too small to hold a cartridge header at any site");
    return observation;
  }

  Snes machine{SnesConfig{.rom = rom}};
  ObservedRun::Impl run{machine, rom};
  if (second) {
    run.enumerating.emplace(plan);
    run.lockstep.enumerating = &*run.enumerating;
  }

  // The pads for a frame are presented as it begins, ahead of the vertical
  // blank in which the auto-read latches them: after the step that wrapped the
  // beam to line 0.
  std::uint32_t frame = 0;
  presentPads(machine, input, frame);

  std::uint64_t spent = 0;
  std::uint64_t reported = 0;  // the tick the last report was made at
  report(0);
  while (spent < masterCycles) {
    if (spent / kProgressTick != reported) {
      reported = spent / kProgressTick;
      report(spent);
    }
    spent += machine.step();
    if (run.frame != frame) {
      frame = run.frame;
      presentPads(machine, input, frame);
    }

    // The machine and the shadow at the first instruction of each planned
    // routine's first invocation.
    if (run.enumerating && run.lockstep.snapshotDue) {
      const SnesState& after = machine.state();
      Planned& due = run.enumerating->planned[*run.lockstep.snapshotDue];
      Snapshot snapshot{.state = after,
                        .shadow = run.shadow,
                        .returnTo = run.enumerating->dueReturn,
                        .enteredFrom = run.enumerating->dueSite,
                        .entryS = after.cpu.s,
                        .frame = frame,
                        .spent = spent};
      snapshot.shadow.carries = nullptr;
      due.snapshot = run.enumerating->keep(std::move(snapshot));
      run.lockstep.snapshotDue.reset();
    }
  }

  if (run.enumerating) {
    report(spent);
    enumerate(observation, *run.enumerating, plan.recordedClasses, run.lockstep, rom, run.board, input, notes,
              progress, firstInstructions, firstDivergences);
  }
  run.finish(observation);
  run.notesInto(runNotes);
  if (!run.enumerating) report(spent);
  return observation;
}

}  // namespace snaggletooth::disasm
