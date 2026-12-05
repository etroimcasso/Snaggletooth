#include "rom/rom_disasm.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "cpu65816/cpu65816_asm.h"
#include "formats/brr.h"
#include "formats/hdma.h"
#include "formats/oam.h"
#include "formats/palette.h"
#include "formats/png.h"
#include "formats/tilemap.h"
#include "formats/tiles.h"
#include "ir/cpu65816_lift.h"
#include "ir/ir_render.h"
#include "ir/ir_text.h"
#include "ir/spc700_lift.h"
#include "rom/cartridge_entries.h"
#include "rom/rom_enumerate.h"
#include "rom/rom_text.h"
#include "snaggletooth/snes/snes.h"
#include "spc700/spc700_disasm.h"

namespace snaggletooth::disasm {

using text::address16;
using text::address24;
using text::classesText;
using text::hex;
using text::coprocessorName;
using text::mapName;

namespace {

// The upload stub's window in audio memory. The audio CPU runs there until the
// program it was sent starts, so leaving the window is the start of that program.
constexpr std::uint16_t kStubBase = 0xFFC0u;

// The audio CPU's register page. The memory beneath it is left as the machine
// seeds it, so a boot over filled memory changes nothing the registers read.
constexpr std::uint16_t kRegisterPage = 0x00F0u;
constexpr std::uint16_t kRegisterPageEnd = 0x0100u;

// About a millisecond of the master clock: the step the boot is watched at.
constexpr std::uint64_t kWatchStep = 21'477u;

// A mode as the manifest writes it: the backend's own words for a context.
std::string modeText(const Cpu65816Mode& mode) {
  return cpu65816Backend().describe(contextOf(mode));
}

// The address every byte of the image is placed at: the one `romAddress` reports
// for its offset. An address that reaches the image through a mirror is placed
// at the same bytes' one home.
std::optional<Address> canonical(const CartridgeBoard& board, std::size_t imageBytes, Address address) {
  const std::optional<std::size_t> offset = romOffset(board, address, imageBytes);
  if (!offset) return std::nullopt;
  const std::optional<std::uint32_t> home = romAddress(board.map, *offset);
  if (!home) return std::nullopt;
  return *home;
}

// Whether `address` names the image through a LoROM cartridge bank's lower half,
// which repeats the bank's upper half — the save window's lower halves among
// them on a board with no save. The trace goes there when a run took the CPU
// there or a person's entry names it, and not on the word of the bytes alone: a
// jump or a derived pointer into a repeated half is left as a stop, which an
// entry lifts.
bool repeatedHalf(const CartridgeBoard& board, Address address) {
  // Below $8000 under LoROM only a cartridge bank is the image: a system bank's lower
  // half is the console's, a save its own, and a coprocessor's half the chip's.
  return board.map == CartridgeMap::LoRom && (address & 0xFFFFu) < 0x8000u &&
         cartridgeRegion(board, address) == CartridgeRegion::Rom;
}

bool within(const SourceRegion& region, Address address) {
  return address >= region.first && address <= region.last;
}

// Whether a region reads consecutive image bytes from `first` to `last`, which is
// what lets its file be one span of source under one `ORG`.
bool contiguous(const CartridgeBoard& board, std::size_t imageBytes, const SourceRegion& region) {
  if (region.last < region.first) return false;
  const std::optional<std::size_t> start = romOffset(board, region.first, imageBytes);
  if (!start) return false;
  const std::size_t length = static_cast<std::size_t>(region.last - region.first) + 1u;
  if (*start + length > imageBytes) return false;
  for (std::size_t i = 0; i < length; ++i) {
    const std::optional<std::size_t> offset =
        romOffset(board, region.first + static_cast<Address>(i), imageBytes);
    if (!offset || *offset != *start + i) return false;
  }
  return true;
}

// `ranges` sorted, with every run of ranges that touch end to end joined into
// one, so a cut along them keeps an instruction that spans two of them.
std::vector<Range> joined(std::vector<Range> ranges) {
  std::sort(ranges.begin(), ranges.end(),
            [](const Range& a, const Range& b) { return a.first < b.first; });
  std::vector<Range> out;
  for (const Range& range : ranges) {
    if (!out.empty() && out.back().last + 1u == range.first) {
      out.back().last = range.last;
    } else {
      out.push_back(range);
    }
  }
  return out;
}

// The stop an instruction leaves behind when its successors are not in the
// bytes, or none when they are.
std::optional<std::string> stopReason(const Instruction& instruction, const CartridgeBoard& board,
                                      std::size_t imageBytes, const SourceRegion& region) {
  const bool leaves = instruction.flow == Flow::Jump || instruction.flow == Flow::Call;
  if (!leaves) return std::nullopt;
  // BRK and COP continue at their vectors' handlers, which are entries already.
  if (instruction.opcode == 0x00u || instruction.opcode == 0x02u) return std::nullopt;
  if (!instruction.target) {
    return "`" + instruction.text + "`: the target is computed at run time; add an entry for each destination";
  }
  const Address target = *instruction.target;
  if (within(region, target)) return std::nullopt;
  if (repeatedHalf(board, target)) {
    return "`" + instruction.text + "`: the target " + address24(target) +
           " is a LoROM bank's lower half, which repeats " + address24(target | 0x8000u) +
           "; add an entry for it if the program runs there";
  }
  if (canonical(board, imageBytes, target)) return std::nullopt;
  std::string where;
  switch (cartridgeRegion(board, target)) {
    case CartridgeRegion::WorkRam: where = "work RAM"; break;
    case CartridgeRegion::System:
      // A system bank's lower half is the work-RAM mirror and the registers up
      // to $5FFF, then the expansion area — HiROM's and ExHiROM's save window
      // on a board with a save, and no image byte on any board.
      where = (target & 0xFFFFu) >= 0x6000u ? "the expansion area"
                                           : "a system register or a work-RAM mirror";
      break;
    case CartridgeRegion::SaveRam: where = "save RAM"; break;
    case CartridgeRegion::Coprocessor: where = "the coprocessor's"; break;
    case CartridgeRegion::Rom: where = "the cartridge, beyond the image"; break;
  }
  return "`" + instruction.text + "`: the target " + address24(target) + " is " + where +
         ", not in the image";
}

// The first place in `rom` holding exactly `bytes`, when there is exactly one.
std::optional<std::size_t> uniqueOffset(std::span<const std::uint8_t> rom,
                                        std::span<const std::uint8_t> bytes) {
  if (bytes.empty() || bytes.size() > rom.size()) return std::nullopt;
  const auto first = std::search(rom.begin(), rom.end(), bytes.begin(), bytes.end());
  if (first == rom.end()) return std::nullopt;
  const auto second = std::search(first + 1, rom.end(), bytes.begin(), bytes.end());
  if (second != rom.end()) return std::nullopt;
  return static_cast<std::size_t>(first - rom.begin());
}

// The shortest run worth matching to the image on its own. Below this a run of
// bytes is found by chance too often to say where it was read from.
constexpr std::size_t kShortestPiece = 16;

// `bytes` split into the pieces the image holds: the longest prefix found in it
// at exactly one place, then the rest the same way. Whole when it is found whole;
// unplaced from the first point on where no piece of at least `kShortestPiece`
// bytes is found at one place.
std::vector<UploadBlock> placeInImage(std::span<const std::uint8_t> rom, std::uint16_t apuAddress,
                                      std::span<const std::uint8_t> bytes) {
  std::vector<UploadBlock> pieces;
  std::size_t at = 0;
  while (at < bytes.size()) {
    const std::span<const std::uint8_t> rest = bytes.subspan(at);
    std::optional<std::size_t> offset = uniqueOffset(rom, rest);
    std::size_t length = rest.size();
    auto found = [&](std::size_t n) {
      return std::search(rom.begin(), rom.end(), rest.begin(),
                         rest.begin() + static_cast<std::ptrdiff_t>(n)) != rom.end();
    };
    if (!offset && rest.size() > kShortestPiece && found(kShortestPiece)) {
      // The longest prefix the image holds anywhere: a prefix that occurs has
      // every shorter prefix occurring too, so the boundary is found by halving.
      // The piece is cut there whether or not that prefix is at one place.
      std::size_t low = kShortestPiece;  // found
      std::size_t high = rest.size();    // not found
      while (high - low > 1) {
        const std::size_t mid = low + (high - low) / 2;
        if (found(mid)) {
          low = mid;
        } else {
          high = mid;
        }
      }
      length = low;
      offset = uniqueOffset(rom, rest.first(low));
    }
    pieces.push_back(UploadBlock{
        .apuAddress = static_cast<std::uint16_t>(apuAddress + at),
        .bytes = std::vector<std::uint8_t>(rest.begin(),
                                           rest.begin() + static_cast<std::ptrdiff_t>(length)),
        .romOffset = offset});
    at += length;
  }
  return pieces;
}

// Boots the cartridge over audio memory filled with `fill` and runs until the
// audio CPU leaves the stub. True when it did, with the memory and the program
// counter at that moment in `state`.
bool bootUntilProgramStarts(std::span<const std::uint8_t> rom, std::uint8_t fill,
                            std::uint64_t masterCycles, SnesState& state,
                            const ProgressSink& progress) {
  constexpr std::string_view kStage = "booting the sound program";
  const auto report = [&](std::uint64_t at) {
    if (progress) progress(Progress{.stage = kStage, .spent = at, .budget = masterCycles});
  };
  Snes machine{SnesConfig{.rom = rom}};
  {
    SnesState seeded = machine.state();
    for (std::uint32_t a = 0; a < kStubBase; ++a) {
      if (a >= kRegisterPage && a < kRegisterPageEnd) continue;
      seeded.apu.ram[a] = fill;
    }
    machine.restore(seeded);
  }
  auto left = [&]() { return machine.state().apu.cpu.pc < kStubBase; };
  std::uint64_t spent = 0;
  std::uint64_t reported = 0;  // the tick the last report was made at
  report(0);
  while (spent < masterCycles) {
    if (spent / kProgressTick != reported) {
      reported = spent / kProgressTick;
      report(spent);
    }
    const SnesState before = machine.state();
    spent += machine.run(kWatchStep);
    if (!left()) continue;
    // Back to the step's start and forward a cycle at a time, to the first cycle
    // the program counter is out of the window: the jump has just landed and the
    // counter is the program's entry.
    machine.restore(before);
    for (std::uint64_t i = 0; i < kWatchStep * 4u && !left(); ++i) machine.run(1);
    state = machine.state();
    report(spent);
    return true;
  }
  report(spent);
  return false;
}

// The label an entry's name gives its handler. A name the 65816 dialect
// reserves — `cop` and `brk` are vectors and mnemonics both — cannot be a
// label, so it carries `_handler`; any other name is the label as it is.
std::string handlerLabel(std::string_view name) {
  static const assembler::Cpu65816Dialect dialect;
  const std::string label(name);
  return dialect.reserved(assembler::upper(label)) ? label + "_handler" : label;
}

// The vectors as trace entries, each in the mode the CPU takes it in. The
// emulation-mode set — reset among them — is taken only with the emulation flag
// set, which fixes both widths at eight; the native set is taken in native mode,
// with the widths whatever the interrupted code had, which the image cannot say.
std::vector<TraceEntry> vectorTraceEntries(const CartridgeHeader& header) {
  std::vector<TraceEntry> entries;
  for (const VectorEntry& vector : vectorEntries(header)) {
    const bool native = vector.name.ends_with("_native");
    entries.push_back(TraceEntry{
        .address = vector.address,
        .mode = native ? Cpu65816Mode::nativeUnknown() : Cpu65816Mode::reset(),
        .name = handlerLabel(vector.name)});
  }
  return entries;
}

}  // namespace

std::vector<SourceRegion> bankRegions(CartridgeMap map, std::size_t imageBytes) {
  std::vector<SourceRegion> regions;
  std::size_t offset = 0;
  while (offset < imageBytes) {
    const std::optional<std::uint32_t> start = romAddress(map, offset);
    if (!start) {
      ++offset;
      continue;
    }
    std::size_t length = 1;
    while (offset + length < imageBytes) {
      const std::optional<std::uint32_t> next = romAddress(map, offset + length);
      if (!next || *next != *start + length || (*next >> 16) != (*start >> 16)) break;
      ++length;
    }
    regions.push_back(SourceRegion{.file = "bank_" + hex(*start >> 16, 2) + ".asm",
                                   .first = *start,
                                   .last = *start + static_cast<Address>(length) - 1u});
    offset += length;
  }
  return regions;
}

std::map<Address, std::string> routineByLine(const CartridgeDisassembly& disassembly) {
  std::map<Address, std::string> out;
  for (const Routine& routine : disassembly.routines) {
    for (const Address line : routine.lines) out[line] = routine.label;
  }
  return out;
}

namespace {

// ---- the assets -------------------------------------------------------------------

// The directory a lifted file lives under: the memory its bytes went to. A
// general-purpose transfer to any other register — a copy into work RAM, a
// register fill — carries bytes that could be anything, and is not an asset. A
// stream the CPU carried is placed as a transfer to the same register is; a
// staged source is placed by the use its range went as, which the caller
// names in `kind`.
std::optional<std::string_view> assetDirectory(RegisterClass cls, MovedKind kind) {
  if (kind == MovedKind::Table || kind == MovedKind::Indirect) return "hdma";
  switch (cls) {
    case RegisterClass::Vram: return "vram";
    case RegisterClass::Cgram: return "cgram";
    case RegisterClass::Oam: return "oam";
    case RegisterClass::Apu: return "apu";
    default: return std::nullopt;
  }
}

// One piece of a moved range that reads consecutive image offsets, in image
// order, with what the range was to the engine. For a staged source, `kind`
// is `Staged` and `use` is what the range built from it went as, which is
// what places the file; for a stream, both are `Stream`. `landings` is where
// the range — or the range built from the source, or the stream — landed on
// the other side of the port, every landing the run saw; empty for a transfer
// the code proves, a file kept from the manifest, and a range to no data port.
// A piece of what the toolkit ran names the outcome and the extent it lifts,
// as indices into `CartridgeDisassembly::enumerated`; every other piece, and
// one kept from the manifest, names `kNoLift` for both.
// How a table piece was walked, once per distinct unit and form.
struct Walk {
  unsigned unit = 1;
  bool indirect = false;
  bool operator==(const Walk&) const = default;
};

constexpr std::size_t kNoLift = SIZE_MAX;

struct Piece {
  std::size_t offset = 0;
  std::size_t length = 0;
  RegisterClass cls = RegisterClass::Display;
  MovedKind kind = MovedKind::Dma;
  MovedKind use = MovedKind::Dma;
  Address registerAddress = 0;
  Address site = 0;
  std::vector<PortLanding> landings;
  std::vector<Walk> walks;   // a table's, from the run's `walked` lines; empty for anything else
  bool wholeCarried = true;  // false for a stream whose file is wider than the bytes it carried
  std::size_t run = kNoLift;
  std::size_t extent = kNoLift;
};

// The walks of one `moved` range, by the fields that identify it.
std::vector<Walk> walksOf(const CartridgeDisassembly& out, const MovedRange& range) {
  std::vector<Walk> walks;
  for (const WalkedRange& walked : out.walked) {
    if (walked.site == range.site && walked.channel == range.channel && walked.memory == range.memory &&
        walked.bytes == range.bytes && walked.kind == range.kind) {
      const Walk walk{.unit = walked.unit, .indirect = walked.indirect};
      if (std::find(walks.begin(), walks.end(), walk) == walks.end()) walks.push_back(walk);
    }
  }
  return walks;
}

// The landings of one `moved` range, by the fields that identify it.
std::vector<PortLanding> landingsOf(const CartridgeDisassembly& out, const MovedRange& range) {
  std::vector<PortLanding> landings;
  for (const LandedRange& landed : out.landed) {
    if (landed.site == range.site && landed.channel == range.channel && landed.memory == range.memory &&
        landed.bytes == range.bytes && landed.kind == range.kind) {
      landings.push_back(landed.landing);
    }
  }
  return landings;
}

// The directory a VRAM file takes from where its bytes were drawn: `maps` when
// every landing the runs saw drawn lies in a layer's screen, `tiles` when every
// one lies in a name base or the sprite tiles, and `vram` when a drawn landing
// lies in no area, lies under Mode 7, or mixes the two, or when no landing was
// drawn. A landing never drawn says nothing of what the memory was used as, and
// is passed over.
std::string_view vramDirectory(const std::vector<Piece>& group) {
  bool any = false;
  bool maps = true;
  bool tiles = true;
  for (const Piece& piece : group) {
    for (const PortLanding& landing : piece.landings) {
      if (landing.memory != PortMemory::Vram || !landing.shown) continue;
      any = true;
      if (landing.areas == 0u) return "vram";  // drawn, and in no area
      if ((landing.areas & ~kAreaTilemaps) != 0u) maps = false;
      if ((landing.areas & ~kAreaTiles) != 0u) tiles = false;
    }
  }
  if (!any) return "vram";
  if (maps) return "maps";
  if (tiles) return "tiles";
  return "vram";
}

std::string movedText(const MovedRange& range) {
  return "moved " + address24(range.site) + " channel " + std::to_string(range.channel) + " memory " +
         address24(range.memory) + " bytes " + std::to_string(range.bytes);
}

// One way an extent of work RAM was carried out: the register it reached, as
// a transfer or a table walk (`Dma`, `Table`, `Indirect`) or as the CPU's own
// stores (`Stream`), the instruction that sent it, and where the bytes landed
// on the other side of the port, every time the extent went this way.
struct ExtentUse {
  RegisterClass cls = RegisterClass::Display;
  MovedKind kind = MovedKind::Dma;
  Address registerAddress = 0;
  Address site = 0;
  std::vector<PortLanding> landings;
};

// Every distinct way an extent went, as the `moved` and `streamed` lines say —
// only those a file can be named for.
std::vector<ExtentUse> extentUses(const CartridgeDisassembly& out, const StagedRange& range) {
  std::vector<ExtentUse> uses;
  const auto add = [&](ExtentUse use) {
    const auto known = std::find_if(uses.begin(), uses.end(), [&](const ExtentUse& u) {
      return u.cls == use.cls && u.kind == use.kind && u.registerAddress == use.registerAddress;
    });
    if (known == uses.end()) {
      uses.push_back(std::move(use));
    } else {
      known->landings.insert(known->landings.end(), use.landings.begin(), use.landings.end());
    }
  };
  for (const MovedRange& moved : out.moved) {
    if (!moved.toRegister || moved.step == MovedStep::Fixed || !moved.registerClass) continue;
    if (extentStart(moved) != range.memory || moved.bytes != range.bytes) continue;
    if (!assetDirectory(*moved.registerClass, moved.kind)) continue;
    add(ExtentUse{.cls = *moved.registerClass,
                  .kind = moved.kind,
                  .registerAddress = moved.registerAddress,
                  .site = moved.site,
                  .landings = landingsOf(out, moved)});
  }
  for (const StreamedRange& stream : out.streamed) {
    if (!stream.memory || *stream.memory != range.memory || stream.bytes != range.bytes) continue;
    if (!stream.registerClass || !assetDirectory(*stream.registerClass, MovedKind::Stream)) continue;
    add(ExtentUse{.cls = *stream.registerClass,
                  .kind = MovedKind::Stream,
                  .registerAddress = stream.registerAddress,
                  .site = stream.site,
                  .landings = stream.landing ? std::vector<PortLanding>{*stream.landing} : std::vector<PortLanding>{}});
  }
  return uses;
}

}  // namespace

std::vector<std::uint16_t> stagedClassBits(const CartridgeDisassembly& disassembly) {
  std::vector<std::uint16_t> bits(0x20000u, 0u);
  for (const StagedRange& range : disassembly.staged) {
    const std::optional<std::size_t> first = ir::Provenance::workRamIndex(range.memory);
    if (!first) continue;
    std::uint16_t classes = 0;
    for (const ExtentUse& use : extentUses(disassembly, range)) {
      classes |= static_cast<std::uint16_t>(1u << static_cast<unsigned>(use.cls));
    }
    if (classes == 0u) continue;
    for (std::size_t k = 0; k < range.bytes && *first + k < bits.size(); ++k) bits[*first + k] |= classes;
  }
  return bits;
}

namespace {

// ---- where a staged range came from ------------------------------------------------

// The label a writer's site carries: the routine it lies in, or the site
// itself where no routine holds it — which is a signal, not a name. An engine
// is `none`; bytes nothing wrote since power-on are `unwritten`.
std::string writerLabel(const StagedWriter& writer, const std::map<Address, std::string>& routineOf) {
  if (writer.unwritten) return "unwritten";
  if (writer.writer.engine) return "none";
  const auto found = routineOf.find(writer.writer.site);
  return found == routineOf.end() ? address24(writer.writer.site) : found->second;
}

// One source of a staged extent: the bytes one routine wrote — or the engines
// did — with their origin together and the runs of image bytes that origin
// was drawn from, which are what is lifted.
struct StagedSource {
  std::string label;
  std::uint64_t bytes = 0;
  ir::OriginSet origin;
  std::vector<ir::OriginInterval> sources;
};

// The mark an origin carries: `exact`, or `approximate` when the run widened
// it to its hull.
std::string_view originMark(const ir::OriginSet& origin) {
  return origin.approximate ? "approximate" : "exact";
}

// How many of an origin's image bytes lie within a run.
std::size_t usedWithin(const ir::OriginSet& origin, const ir::OriginInterval& run) {
  std::size_t used = 0;
  for (const ir::OriginInterval& interval : origin.image) {
    const std::size_t first = std::max(interval.first, run.first);
    const std::size_t last = std::min(interval.last, run.last);
    if (first <= last) used += last - first + 1u;
  }
  return used;
}

// The extent's writers grouped by the label they carry, most bytes first.
std::vector<StagedSource> stagedSources(const StagedRange& range,
                                        const std::map<Address, std::string>& routineOf) {
  std::vector<StagedSource> out;
  for (const StagedWriter& writer : range.writers) {
    const std::string label = writerLabel(writer, routineOf);
    auto same = std::find_if(out.begin(), out.end(),
                             [&](const StagedSource& s) { return s.label == label; });
    if (same == out.end()) {
      out.push_back(StagedSource{.label = label, .bytes = 0, .origin = {}, .sources = {}});
      same = out.end() - 1;
    }
    same->bytes += writer.bytes;
    ir::Origins::merge(same->origin, writer.origin);
    ir::OriginSet held;
    held.image = std::move(same->sources);
    ir::OriginSet more;
    more.image = writer.sources;
    ir::Origins::merge(held, more);
    same->sources = std::move(held.image);
  }
  std::stable_sort(out.begin(), out.end(), [](const StagedSource& a, const StagedSource& b) {
    return a.bytes > b.bytes;
  });
  return out;
}

std::string stagedText(const StagedRange& range, const StagedSource& source) {
  return "staged " + address24(range.memory) + " bytes " + std::to_string(range.bytes) + " by " +
         source.label;
}

// ---- what the toolkit ran -----------------------------------------------------------

// The label of the routine a run ran, or its address where no routine begins
// there.
std::string enumeratedLabel(const CartridgeDisassembly& out, Address routine) {
  for (const Routine& r : out.routines) {
    if (r.address == routine) return r.label;
  }
  return address24(routine);
}

// The register and the values of an outcome, as a manifest line and a note
// write them: `X=$0000-$000E/2` (`inputValuesText`).
std::string enumeratedValue(const EnumeratedRun& run) {
  return std::string(inputRegisterName(run.reg)) + "=" + inputValuesText(run.bits, run.values);
}

std::string enumeratedText(const CartridgeDisassembly& out, const EnumeratedRun& run, const EnumeratedExtent& extent) {
  return "enumerated " + enumeratedLabel(out, run.routine) + " " + enumeratedValue(run) + " at " +
         address24(extent.memory) + " bytes " + std::to_string(extent.bytes);
}

std::string streamText(const StreamedRange& stream) {
  return "streamed " + address24(stream.site) + " " +
         (stream.registerName.empty() ? address24(stream.registerAddress)
                                      : std::string(stream.registerName)) +
         " bytes " + std::to_string(stream.bytes);
}

// ---- the forms --------------------------------------------------------------------

// The editable form a lifted file is written in, named by its path's extension.
enum class Form : std::uint8_t { Bin, Tiles, Palette, Tilemap, Oam, Hdma };

std::string_view formExtension(Form form) {
  switch (form) {
    case Form::Bin: return "bin";
    case Form::Tiles: return "png";
    case Form::Palette: return "pal";
    case Form::Tilemap: return "map";
    case Form::Oam: return "oam";
    case Form::Hdma: return "hdma";
  }
  return "bin";
}

// The directory a path's first segment names.
std::string_view directoryOf(const std::string& file) {
  const std::size_t slash = file.find('/');
  return slash == std::string::npos ? std::string_view() : std::string_view(file).substr(0, slash);
}

// A path's extension, lower-cased, without the dot; empty when it has none.
std::string extensionOf(const std::string& file) {
  const std::size_t dot = file.find_last_of('.');
  const std::size_t slash = file.find_last_of('/');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
  std::string ext = file.substr(dot + 1);
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return ext;
}


// The path without its extension.
std::string stemOf(const std::string& file) {
  const std::size_t dot = file.find_last_of('.');
  const std::size_t slash = file.find_last_of('/');
  return (dot == std::string::npos || (slash != std::string::npos && dot < slash)) ? file : file.substr(0, dot);
}

// The path with its extension replaced.
std::string withExtension(const std::string& file, std::string_view extension) {
  return stemOf(file) + "." + std::string(extension);
}

// Palette RAM words as RGBA quadruples, `count` entries from `first`: five
// bits a channel spread to eight, the top bit of the word ignored as the PPU
// ignores it.
std::vector<std::uint8_t> rgbaOf(std::span<const std::uint8_t> cgram, std::size_t first, std::size_t count) {
  std::vector<std::uint8_t> out;
  for (std::size_t i = first; i < first + count; ++i) {
    const std::uint16_t word = static_cast<std::uint16_t>(cgram[2u * i] | (cgram[2u * i + 1u] << 8));
    const auto to8 = [](unsigned five) { return static_cast<std::uint8_t>((five << 3) | (five >> 2)); };
    out.push_back(to8(word & 31u));
    out.push_back(to8((word >> 5) & 31u));
    out.push_back(to8((word >> 10) & 31u));
    out.push_back(255u);
  }
  return out;
}

// A ramp from black to white over `count` entries, for a sheet no palette
// of the run's colors.
std::vector<std::uint8_t> ramp(std::size_t count) {
  std::vector<std::uint8_t> out;
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint8_t level = count == 1 ? 255u : static_cast<std::uint8_t>(i * 255u / (count - 1u));
    out.insert(out.end(), {level, level, level, 255u});
  }
  return out;
}

// The palette a tile sheet at `depth` carries from palette RAM `cgram`:
// entries 128–143 for a sheet the sprites alone use, every entry for eight
// bits a pixel, and the first `2^depth` — palette 0 of that depth — otherwise.
std::vector<std::uint8_t> sheetPalette(std::span<const std::uint8_t> cgram, unsigned depth, bool spritesOnly) {
  if (depth == 8u) return rgbaOf(cgram, 0, 256);
  if (spritesOnly) return rgbaOf(cgram, 128, 16);
  return rgbaOf(cgram, 0, std::size_t{1} << depth);
}

// What a group of pieces says about the form their file can take: the depths
// every VRAM landing was read at together, whether the tile areas the drawn
// landings met are the sprite tiles alone, the palette the first read landing
// names, whether every drawn VRAM landing lies under Mode 7, the distinct walks
// of the table pieces, and whether every stream piece is exactly the bytes it
// carried. A landing never drawn says nothing of the areas, the palette or Mode
// 7, and is passed over for them.
struct FormFacts {
  std::uint8_t depths = 0;
  bool anyVram = false;
  bool spritesOnly = true;
  bool mode7Only = true;
  bool anyShownVram = false;
  std::optional<std::size_t> palette;
  std::vector<Walk> walks;
  bool wholeCarried = true;
  friend bool operator==(const FormFacts&, const FormFacts&) = default;
};

FormFacts factsOf(std::vector<Piece>::const_iterator first, std::vector<Piece>::const_iterator last) {
  FormFacts facts;
  for (auto piece = first; piece != last; ++piece) {
    for (const PortLanding& landing : piece->landings) {
      if (landing.memory != PortMemory::Vram) continue;
      facts.anyVram = true;
      facts.depths |= landing.depths;
      if (!landing.shown) continue;
      facts.anyShownVram = true;
      if ((landing.areas & kAreaTiles) != kAreaSprites || (landing.areas & ~kAreaTiles) != 0u) facts.spritesOnly = false;
      if (landing.areas != kAreaMode7) facts.mode7Only = false;
      if (!facts.palette && landing.palette) facts.palette = landing.palette;
    }
    for (const Walk& walk : piece->walks) {
      if (std::find(facts.walks.begin(), facts.walks.end(), walk) == facts.walks.end()) facts.walks.push_back(walk);
    }
    if (!piece->wholeCarried) facts.wholeCarried = false;
  }
  return facts;
}

}  // namespace

bool landingsKeepTheFile(std::span<const PortLanding> recorded, std::span<const PortLanding> added) {
  const auto piece = [](std::span<const PortLanding> landings) {
    return Piece{.offset = 0,
                 .length = 1,
                 .cls = RegisterClass::Vram,
                 .kind = MovedKind::Dma,
                 .use = MovedKind::Dma,
                 .registerAddress = 0,
                 .site = 0,
                 .landings = std::vector<PortLanding>(landings.begin(), landings.end()),
                 .walks = {},
                 .wholeCarried = true,
                 .run = kNoLift,
                 .extent = kNoLift};
  };
  const std::vector<Piece> without{piece(recorded)};
  const std::vector<Piece> with{piece(recorded), piece(added)};
  return vramDirectory(without) == vramDirectory(with) &&
         factsOf(without.begin(), without.end()) == factsOf(with.begin(), with.end());
}

namespace {

// The smallest file a form has a picture of: one tile at the depth, one word,
// one entry, one sprite, one HDMA entry with its data.
std::size_t unitOf(Form form, unsigned depth, unsigned unit, bool indirect) {
  switch (form) {
    case Form::Tiles: return 8u * depth;
    case Form::Palette: return 2;
    case Form::Tilemap: return 2;
    case Form::Oam: return 4;
    case Form::Hdma: return 1u + (indirect ? 2u : unit);
    case Form::Bin: return 1;
  }
  return 1;
}

// The form's encoding of `bytes`, or nothing with `reason` set when the form
// does not give the bytes back exactly.
std::optional<std::vector<std::uint8_t>> encodeForm(Form form, const AssetFile& asset, std::string& reason) {
  const std::span<const std::uint8_t> bytes = asset.bytes;
  const auto text = [](const formats::Text& t) { return std::vector<std::uint8_t>(t.text.begin(), t.text.end()); };
  std::vector<std::uint8_t> encoded;
  formats::Bytes decoded;
  switch (form) {
    case Form::Bin: return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
    case Form::Tiles: {
      const formats::Bytes png = formats::encodeTiles(bytes, asset.depth, asset.palette);
      if (!png.ok()) { reason = png.error; return std::nullopt; }
      encoded = png.bytes;
      decoded = formats::decodeTiles(encoded);
      break;
    }
    case Form::Palette: {
      const formats::Text t = formats::encodePalette(bytes);
      if (!t.ok()) { reason = t.error; return std::nullopt; }
      encoded = text(t);
      decoded = formats::decodePalette(t.text);
      break;
    }
    case Form::Tilemap: {
      const formats::Text t = formats::encodeTilemap(bytes);
      if (!t.ok()) { reason = t.error; return std::nullopt; }
      encoded = text(t);
      decoded = formats::decodeTilemap(t.text);
      break;
    }
    case Form::Oam: {
      const formats::Text t = formats::encodeOam(bytes);
      if (!t.ok()) { reason = t.error; return std::nullopt; }
      encoded = text(t);
      decoded = formats::decodeOam(t.text);
      break;
    }
    case Form::Hdma: {
      const formats::Text t = formats::encodeHdma(bytes, asset.unit, asset.indirect);
      if (!t.ok()) { reason = t.error; return std::nullopt; }
      encoded = text(t);
      decoded = formats::decodeHdma(t.text);
      break;
    }
  }
  if (!decoded.ok()) { reason = decoded.error; return std::nullopt; }
  // A tile sheet decodes to whole tiles; the bank file's `INCBIN` carries the
  // length, so the padding past the file is never assembled.
  const bool exact = form == Form::Tiles ? decoded.bytes.size() >= bytes.size() &&
                                               std::equal(bytes.begin(), bytes.end(), decoded.bytes.begin())
                                         : decoded.bytes.size() == bytes.size() &&
                                               std::equal(bytes.begin(), bytes.end(), decoded.bytes.begin());
  if (!exact) { reason = "decoding the form does not give the bytes back"; return std::nullopt; }
  return encoded;
}

// The form a file takes and the facts it needs, from the run where there was
// one and from the file on disk where there was not; `expected` says a form
// was looked for, so falling back to bytes is said in a note.
struct FormChoice {
  Form form = Form::Bin;
  bool expected = false;
  std::string reason;  // why the form does not hold, when `expected` and `form` is `Bin`
};

// The form a path's extension names: `.bin` for bytes, and nothing for an
// extension that names no form.
std::optional<Form> formOfExtension(const std::string& extension) {
  if (extension == "bin") return Form::Bin;
  if (extension == "png") return Form::Tiles;
  if (extension == "pal") return Form::Palette;
  if (extension == "map") return Form::Tilemap;
  if (extension == "oam") return Form::Oam;
  if (extension == "hdma") return Form::Hdma;
  return std::nullopt;
}

// Whether the disassembly has a run of its own: one it makes, or one a host
// handed it.
bool ownRun(const CartridgeRequest& r) { return r.observeRun || r.observed != nullptr; }

// Whether the disassembly is made from any run: its own, or one a record the
// tree holds kept.
bool hasRun(const CartridgeRequest& r) { return ownRun(r) || (r.records && !r.records->heads.empty()); }

// The depth and the palette of a tile sheet, read from the file on disk, or
// the reason it cannot be: false with `reason` set.
bool sheetFromDisk(AssetFile& asset, const CartridgeRequest& request, std::string& reason) {
  const std::optional<std::string> file = request.readFile ? request.readFile(asset.file) : std::nullopt;
  if (!file) {
    reason = "the tree holds no such file to take the depth and the palette from";
    return false;
  }
  const formats::PngImage image = formats::decodePng(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(file->data()), file->size()));
  if (!image.ok() || (image.image.bitDepth != 2u && image.image.bitDepth != 4u && image.image.bitDepth != 8u)) {
    reason = image.ok() ? "the file on disk is a " + std::to_string(image.image.bitDepth) + "-bit sheet, not 2, 4 or 8"
                        : "the file on disk does not read as a tile sheet: " + image.error;
    return false;
  }
  asset.depth = image.image.bitDepth;
  asset.palette = image.image.palette;
  if (asset.palette.size() < (std::size_t{4} << asset.depth)) {
    std::vector<std::uint8_t> filled = ramp(std::size_t{1} << asset.depth);
    std::copy(asset.palette.begin(), asset.palette.end(), filled.begin());
    asset.palette = std::move(filled);
  }
  return true;
}

// The unit and the form of a table, read from the first line of its file on
// disk, or the reason they cannot be: false with `reason` set.
bool tableFromDisk(AssetFile& asset, const CartridgeRequest& request, std::string& reason) {
  const std::optional<std::string> file = request.readFile ? request.readFile(asset.file) : std::nullopt;
  if (!file) {
    reason = "the tree holds no such file to take the unit from";
    return false;
  }
  // The first line: `unit <1|2|4> direct|indirect`.
  const std::string firstLine = file->substr(0, file->find('\n'));
  const std::vector<std::string> words = text::tokens(firstLine);
  const bool wellFormed = words.size() == 3 && words[0] == "unit" &&
                          (words[1] == "1" || words[1] == "2" || words[1] == "4") &&
                          (words[2] == "direct" || words[2] == "indirect");
  if (!wellFormed) {
    reason = "the file on disk does not open with `unit <1|2|4> direct|indirect`";
    return false;
  }
  asset.unit = static_cast<unsigned>(words[1][0] - '0');
  asset.indirect = words[2] == "indirect";
  return true;
}

// With a run, the form follows from the directory the landings named and the
// facts the runs kept. Without one, the manifest's path names the form — the
// run that wrote it chose it — and the facts a tile sheet and a table need
// are read from the file on disk. A sheet no landing describes and a table no
// walk describes, with a run or without, take those facts from the file on
// disk.
FormChoice chooseForm(AssetFile& asset, const FormFacts& facts, const CartridgeDisassembly& out,
                      const CartridgeRequest& request) {
  FormChoice choice;
  const std::string_view directory = directoryOf(asset.file);
  const bool source = asset.kind == MovedKind::Staged || asset.kind == MovedKind::Enumerated ||
                      (hasRun(request) && !facts.wholeCarried);
  if (source) return choice;  // the bytes are what a routine read, not what it built
  const std::string kept = extensionOf(asset.file);
  if (!hasRun(request)) {
    choice.form = formOfExtension(kept).value_or(Form::Bin);
    choice.expected = choice.form != Form::Bin;
  } else if (directory == "maps") {
    choice.form = Form::Tilemap;
  } else if (directory == "cgram") {
    choice.form = Form::Palette;
  } else if (directory == "oam") {
    choice.form = Form::Oam;
  } else if (directory == "tiles") {
    choice.form = Form::Tiles;
    choice.expected = true;
  } else if (directory == "hdma" && asset.kind == MovedKind::Table) {
    choice.form = Form::Hdma;
    choice.expected = true;
  } else {
    return choice;  // `vram/`, `apu/`, `staged/`, a block an entry points at: bytes as they are
  }
  if (choice.form == Form::Tiles) {
    if (!hasRun(request)) {
      // Without a run the sheet on disk says its depth and its palette.
      if (!sheetFromDisk(asset, request, choice.reason)) {
        choice.form = Form::Bin;
        return choice;
      }
    } else if (facts.depths == 0u) {
      // No landing describes the sheet: the file on disk does, where the tree
      // holds one that reads.
      std::string unread;
      if (!sheetFromDisk(asset, request, unread)) {
        choice.form = Form::Bin;
        choice.reason = "no landing names its depth";
        return choice;
      }
    } else {
      const std::optional<unsigned> depth = landingDepth(PortLanding{.memory = PortMemory::Vram,
                                                                     .lowest = 0,
                                                                     .highest = 0,
                                                                     .shown = true,
                                                                     .areas = 0,
                                                                     .depths = facts.depths,
                                                                     .palette = std::nullopt});
      if (!depth) {
        choice.form = Form::Bin;
        choice.reason = "its landings were read at two depths";
        return choice;
      }
      asset.depth = *depth;
      asset.palette = facts.palette ? sheetPalette(out.palettes[*facts.palette], *depth, facts.spritesOnly)
                                    : ramp(std::size_t{1} << *depth);
    }
  } else if (choice.form == Form::Hdma) {
    if (!hasRun(request)) {
      if (!tableFromDisk(asset, request, choice.reason)) {
        choice.form = Form::Bin;
        return choice;
      }
    } else if (facts.walks.empty()) {
      // No walk describes the table: the file on disk does, where the tree
      // holds one that reads.
      std::string unread;
      if (!tableFromDisk(asset, request, unread)) {
        choice.form = Form::Bin;
        choice.reason = "no walk names its unit";
        return choice;
      }
    } else {
      if (facts.walks.size() != 1u) {
        choice.form = Form::Bin;
        choice.reason = "the engine walked it under two units";
        return choice;
      }
      asset.unit = facts.walks.front().unit;
      asset.indirect = facts.walks.front().indirect;
    }
  }
  if (asset.bytes.size() < unitOf(choice.form, asset.depth, asset.unit, asset.indirect)) {
    choice.form = Form::Bin;  // shorter than one unit of the form: no picture to show, nothing to say
    choice.expected = false;
  }
  return choice;
}

// Writes the file in its form: chooses it, encodes with the check that the
// form gives the bytes back, sets the path's extension, and says in a note
// where a form was looked for and does not hold.
void applyForm(CartridgeDisassembly& out, AssetFile& asset, const FormFacts& facts, const CartridgeRequest& request,
               bool named) {
  const std::string kept = asset.file;
  FormChoice choice = chooseForm(asset, facts, out, request);
  std::string reason;
  std::optional<std::vector<std::uint8_t>> written = encodeForm(choice.form, asset, reason);
  if (!written) {
    choice.form = Form::Bin;
    choice.reason = reason;
    written = asset.bytes;
  }
  if (choice.form != Form::Tiles) {
    asset.depth = 0;
    asset.palette.clear();
  }
  if (choice.form != Form::Hdma) {
    asset.unit = 1;
    asset.indirect = false;
  }
  asset.written = std::move(*written);
  asset.file = withExtension(kept, formExtension(choice.form));
  if (choice.form == Form::Bin && choice.expected) {
    out.notes.push_back(asset.file + ": " + choice.reason + "; written as bytes");
  } else if (named && asset.file != kept) {
    // The manifest's path named another form; the file keeps its name and
    // takes the form's extension.
    out.notes.push_back("asset " + kept + " is written as " + asset.file + ": the extension is the form's");
  }
}

// One content an extent was carried out with, in the form its class and
// landing name: the form's word, and for tiles the content's depth and the
// palette its landing gives a sheet, for a text form the content encoded —
// each content is its own text, and a source's preview joins them.
struct ContentForm {
  std::string form;
  unsigned depth = 0;
  std::vector<std::uint8_t> palette;
  std::string text;
};

// The form of one content, or nothing where its class and landing name none.
std::optional<ContentForm> formOfContent(const CartridgeDisassembly& out, const CarriedContent& content) {
  const std::span<const std::uint8_t> bytes = content.bytes;
  const auto text = [&](const formats::Text& t, const char* form) -> std::optional<ContentForm> {
    if (!t.ok()) return std::nullopt;
    return ContentForm{.form = form, .depth = 0, .palette = {}, .text = t.text};
  };
  if (content.kind == MovedKind::Table) {
    if (bytes.size() < unitOf(Form::Hdma, 0, content.unit, content.indirect)) return std::nullopt;
    return text(formats::encodeHdma(bytes, content.unit, content.indirect), "hdma");
  }
  if (content.kind == MovedKind::Indirect) return std::nullopt;
  switch (content.cls) {
    case RegisterClass::Cgram:
      if (bytes.size() < 2) return std::nullopt;
      return text(formats::encodePalette(bytes), "palette");
    case RegisterClass::Oam:
      if (bytes.size() < 4) return std::nullopt;
      return text(formats::encodeOam(bytes), "oam");
    case RegisterClass::Vram: {
      if (!content.landing || !content.landing->shown || content.landing->areas == 0u) return std::nullopt;
      const PortLanding& landing = *content.landing;
      if ((landing.areas & ~kAreaTilemaps) == 0u) {
        if (bytes.size() < 2) return std::nullopt;
        return text(formats::encodeTilemap(bytes), "map");
      }
      if ((landing.areas & ~kAreaTiles) != 0u) return std::nullopt;  // mixed with a screen, or Mode 7
      const std::optional<unsigned> depth = landingDepth(landing);
      if (!depth || bytes.size() < 8u * *depth) return std::nullopt;
      const bool spritesOnly = (landing.areas & kAreaTiles) == kAreaSprites;
      return ContentForm{.form = "tiles",
                         .depth = *depth,
                         .palette = landing.palette ? sheetPalette(out.palettes[*landing.palette], *depth, spritesOnly)
                                                    : ramp(std::size_t{1} << *depth),
                         .text = {}};
    }
    default: return std::nullopt;
  }
}

// The extension a preview's form is written with.
std::string_view previewExtension(const std::string& form) {
  if (form == "tiles" || form == "mode7-tiles") return "png";
  if (form == "palette") return "pal";
  if (form == "map" || form == "mode7-map") return "map";
  if (form == "oam") return "oam";
  return "hdma";
}

// A staged file's place in the image, and which asset it is.
struct StagedSpan {
  std::size_t begin = 0;
  std::size_t end = 0;  // one past the last byte
  std::size_t asset = 0;
};

// The staged files in address order.
std::vector<StagedSpan> stagedSpans(const CartridgeDisassembly& out) {
  std::vector<StagedSpan> spans;
  for (std::size_t i = 0; i < out.assets.size(); ++i) {
    const AssetFile& asset = out.assets[i];
    if (asset.kind != MovedKind::Staged || asset.bytes.empty()) continue;
    spans.push_back(StagedSpan{.begin = asset.romOffset, .end = asset.romOffset + asset.bytes.size(), .asset = i});
  }
  std::stable_sort(spans.begin(), spans.end(),
                   [](const StagedSpan& a, const StagedSpan& b) { return a.begin < b.begin; });
  return spans;
}

// The staged files, and the file each origin asked about so far came from: an
// origin's answer is read from the files alone, so it is the answer however
// many bytes of however many contents carry that origin.
struct Suppliers {
  std::vector<StagedSpan> spans;
  std::map<ir::OriginSet, std::optional<std::size_t>> known;
};

// The staged file one byte of a content came from: the one holding the most
// of the byte's origin — the image bytes the byte was computed from — and the
// first in address order among equals; nothing when no staged file holds any
// of it, which is a byte the routine made itself.
std::optional<std::size_t> supplierOf(const ir::OriginSet& origin, Suppliers& suppliers) {
  if (const auto known = suppliers.known.find(origin); known != suppliers.known.end()) return known->second;
  const std::vector<StagedSpan>& spans = suppliers.spans;
  std::optional<std::size_t> best;
  std::size_t most = 0;
  for (std::size_t s = 0; s < spans.size(); ++s) {
    std::size_t held = 0;
    for (const ir::OriginInterval& run : origin.image) {
      const std::size_t low = std::max(run.first, spans[s].begin);
      const std::size_t high = std::min(run.last + 1u, spans[s].end);
      if (high > low) held += high - low;
    }
    if (held > most) {
      best = s;
      most = held;
    }
  }
  suppliers.known.emplace(origin, best);
  return best;
}

// The staged file a content belongs to: the one that supplied the most of the
// content's bytes, each byte counted for the file its own origin names, and
// the first in address order among equals — and only when that file supplied
// more of the bytes than no file did. A content the routine made more of than
// any source did is the routine's, and belongs to no file. The content's byte
// origins are read over `origins`, the table that holds their sets.
std::optional<std::size_t> sourceOf(const CarriedContent& content, const OriginTable& origins, Suppliers& suppliers) {
  const std::vector<StagedSpan>& spans = suppliers.spans;
  std::map<std::size_t, std::uint32_t> supplied;  // by span, so ascending is address order
  std::uint32_t own = 0;
  content.byteOrigins.each(origins, [&](std::uint32_t bytes, const ir::OriginSet& set) {
    if (const std::optional<std::size_t> supplier = supplierOf(set, suppliers)) {
      supplied[*supplier] += bytes;
    } else {
      own += bytes;
    }
  });
  std::optional<std::size_t> best;
  std::uint32_t most = 0;
  for (const auto& [span, bytes] : supplied) {
    if (bytes > most) {
      best = span;
      most = bytes;
    }
  }
  if (!best || most <= own) return std::nullopt;
  return spans[*best].asset;
}

// One content of a source, with the source's index and the content's form.
struct SourceContent {
  std::size_t source = 0;
  const CarriedContent* content = nullptr;
  ContentForm form;
};

// Several tile contents as one sheet: each padded to whole tiles at its own
// depth, then laid end to end at the deepest depth among them — a color
// number at a lower depth is the same number at a higher, with the planes
// above it zero — with the palette of the first content at that depth.
formats::Bytes combinedSheet(const std::vector<const SourceContent*>& tiles) {
  unsigned depth = 0;
  for (const SourceContent* item : tiles) depth = std::max(depth, item->form.depth);
  const std::size_t bytesPerTile = 8u * depth;
  std::vector<std::uint8_t> planar;
  const std::vector<std::uint8_t>* palette = nullptr;
  for (const SourceContent* item : tiles) {
    if (!palette && item->form.depth == depth) palette = &item->form.palette;
    const std::size_t own = 8u * item->form.depth;
    const std::vector<std::uint8_t>& bytes = item->content->bytes;
    const std::size_t count = (bytes.size() + own - 1u) / own;
    for (std::size_t t = 0; t < count; ++t) {
      std::vector<std::uint8_t> tile(bytesPerTile, 0);
      for (std::size_t b = 0; b < own && t * own + b < bytes.size(); ++b) tile[b] = bytes[t * own + b];
      planar.insert(planar.end(), tile.begin(), tile.end());
    }
  }
  return formats::encodeTiles(planar, depth, *palette);
}

// Several text contents as one file, a blank line between them.
std::string combinedText(const std::vector<const SourceContent*>& items) {
  std::string joined;
  for (const SourceContent* item : items) {
    if (!joined.empty()) {
      if (joined.back() != '\n') joined += '\n';
      joined += '\n';
    }
    joined += item->form.text;
  }
  return joined;
}

// Tells the request's sink that `stage` begins, and answers whether the
// request's `stop` ends the disassembly there.
bool told(const CartridgeRequest& request, std::string_view stage) {
  if (request.progress) request.progress(Progress{.stage = stage, .spent = 0, .budget = 0});
  return request.stop && request.stop();
}

// Writes the previews: beside a source a routine built its data from, one per
// form, every distinct content the run attributed to the source and of that
// form combined in the order the run first carried each; beside a Mode 7
// file, its tiles and its map; and after all of those, beside every file
// holding a source of what the toolkit's run of a routine built, one per form
// of what its kept values built.
void writePreviews(CartridgeDisassembly& out, const std::vector<FormFacts>& facts, const CartridgeRequest& request) {
  // The stage, told again as the work goes and the request's `stop` asked each
  // time: true leaves the previews as they stand, with `out.stopped` set.
  const auto tell = [&] {
    if (request.progress) request.progress(Progress{.stage = "drawing the previews", .spent = 0, .budget = 0});
    if (request.stop && request.stop()) out.stopped = true;
    return out.stopped;
  };
  out.previews.clear();
  if (tell()) return;
  // Every content with a form, under its one source, in the order carried.
  Suppliers suppliers{.spans = stagedSpans(out), .known = {}};
  std::vector<SourceContent> contents;
  for (const StagedRange& range : out.staged) {
    if (tell()) return;
    for (const std::shared_ptr<const CarriedContent>& content : range.contents) {
      const std::optional<std::size_t> source = sourceOf(*content, out.origins, suppliers);
      if (!source) continue;
      std::optional<ContentForm> form = formOfContent(out, *content);
      if (!form) continue;
      contents.push_back(SourceContent{.source = *source, .content = content.get(), .form = std::move(*form)});
    }
  }
  std::stable_sort(contents.begin(), contents.end(), [](const SourceContent& a, const SourceContent& b) {
    return a.content->order < b.content->order;
  });
  // The contents of each source, in that order.
  std::vector<std::vector<const SourceContent*>> ofSource(out.assets.size());
  for (const SourceContent& item : contents) ofSource[item.source].push_back(&item);
  for (std::size_t i = 0; i < out.assets.size(); ++i) {
    if (tell()) return;
    const AssetFile& asset = out.assets[i];
    const std::string stem = stemOf(asset.file);
    if (asset.kind == MovedKind::Staged) {
      // The forms in the order their first content was carried, each with
      // every content of the source in that form.
      std::vector<std::string> forms;
      std::map<std::string, std::vector<const SourceContent*>> byForm;
      for (const SourceContent* const item : ofSource[i]) {
        if (byForm.find(item->form.form) == byForm.end()) forms.push_back(item->form.form);
        byForm[item->form.form].push_back(item);
      }
      for (const std::string& form : forms) {
        const std::vector<const SourceContent*>& items = byForm[form];
        PreviewFile preview{.file = stem + "-" + form + "." + std::string(previewExtension(form)),
                            .of = asset.file,
                            .form = form,
                            .contents = static_cast<std::uint32_t>(items.size()),
                            .written = {}};
        if (form == "tiles") {
          const formats::Bytes png = combinedSheet(items);
          if (!png.ok()) continue;
          preview.written = png.bytes;
        } else {
          const std::string text = combinedText(items);
          preview.written.assign(text.begin(), text.end());
        }
        out.previews.push_back(std::move(preview));
      }
      continue;
    }
    if (directoryOf(asset.file) == "vram" && facts[i].mode7Only && facts[i].anyShownVram && asset.bytes.size() >= 2) {
      // The even bytes are the map and the odd the tiles, a byte a pixel.
      std::vector<std::uint8_t> map;
      std::vector<std::uint8_t> tiles;
      for (std::size_t k = 0; k < asset.bytes.size(); ++k) (k % 2u == 0u ? map : tiles).push_back(asset.bytes[k]);
      const std::vector<std::uint8_t> palette =
          facts[i].palette ? rgbaOf(out.palettes[*facts[i].palette], 0, 256) : ramp(256);
      const formats::Bytes png = formats::encodeMode7Tiles(tiles, palette);
      if (png.ok()) {
        out.previews.push_back(PreviewFile{.file = stem + "-tiles.png",
                                           .of = asset.file,
                                           .form = "mode7-tiles",
                                           .contents = 0,
                                           .written = png.bytes});
      }
      const formats::Text text = formats::encodeMode7Map(map);
      out.previews.push_back(PreviewFile{.file = stem + "-map.map",
                                         .of = asset.file,
                                         .form = "mode7-map",
                                         .contents = 0,
                                         .written = std::vector<std::uint8_t>(text.text.begin(), text.text.end())});
    }
  }

  // Beside every file an outcome of the toolkit's runs was lifted into, a
  // preview of its own of what each outcome built: the extent's bytes in the
  // form of the first content with a form of the first recorded staged extent,
  // in address order, that holds a byte of it; the contents once each, in the
  // order of the lifts, combined per form as a source's preview is. An extent
  // no recorded extent holds — one only its own transfers carried — or whose
  // recorded extents have no content in a form gives none.
  for (const AssetFile& asset : out.assets) {
    std::vector<CarriedContent> built;
    for (const CartridgeDisassembly::EnumeratedLift& lift : out.enumeratedLifts) {
      if (lift.file != asset.file) continue;
      const EnumeratedExtent& extent = out.enumerated[lift.run].extents[lift.extent];
      const std::optional<std::size_t> from = ir::Provenance::workRamIndex(extent.memory);
      const CarriedContent* shaped = nullptr;
      for (const StagedRange& range : out.staged) {
        const std::optional<std::size_t> at = ir::Provenance::workRamIndex(range.memory);
        if (!from || !at || *at >= *from + extent.bytes || *from >= *at + range.bytes) continue;
        const auto found = std::find_if(
            range.contents.begin(), range.contents.end(),
            [&](const std::shared_ptr<const CarriedContent>& c) { return formOfContent(out, *c).has_value(); });
        if (found != range.contents.end()) {
          shaped = found->get();
          break;
        }
      }
      if (shaped == nullptr) continue;
      CarriedContent content{.bytes = extent.values,
                             .origin = extent.origin,
                             .cls = shaped->cls,
                             .kind = shaped->kind,
                             .landing = shaped->landing,
                             .unit = shaped->unit,
                             .indirect = shaped->indirect,
                             .byteOrigins = {},
                             .order = 0};
      const bool known = std::any_of(built.begin(), built.end(),
                                     [&](const CarriedContent& c) { return sameContent(c, content); });
      if (!known) built.push_back(std::move(content));
    }
    std::vector<SourceContent> items;
    for (const CarriedContent& content : built) {
      std::optional<ContentForm> form = formOfContent(out, content);
      if (!form) continue;
      items.push_back(SourceContent{.source = 0, .content = &content, .form = std::move(*form)});
    }
    std::vector<std::string> forms;
    std::map<std::string, std::vector<const SourceContent*>> byForm;
    for (const SourceContent& item : items) {
      if (byForm.find(item.form.form) == byForm.end()) forms.push_back(item.form.form);
      byForm[item.form.form].push_back(&item);
    }
    for (const std::string& form : forms) {
      const std::vector<const SourceContent*>& group = byForm[form];
      PreviewFile preview{.file = stemOf(asset.file) + "-enumerated-" + form + "." + std::string(previewExtension(form)),
                          .of = asset.file,
                          .form = form,
                          .contents = static_cast<std::uint32_t>(group.size()),
                          .written = {}};
      if (form == "tiles") {
        const formats::Bytes png = combinedSheet(group);
        if (!png.ok()) continue;
        preview.written = png.bytes;
      } else {
        const std::string text = combinedText(group);
        preview.written.assign(text.begin(), text.end());
      }
      out.previews.push_back(std::move(preview));
    }
  }
}

// Lifts every `moved` range the rules admit into `out.assets`. The rules are the
// page's (`docs/snes-disassembler.md` §The assets): a range is lifted when it goes
// to a register, steps up or down, its bytes are in the image, and it is a
// general-purpose transfer to VRAM, CGRAM, OAM or the audio port or an HDMA
// table or block to any register. A fill from one byte, a read back into memory,
// bytes outside the image and a transfer to any other register are left where
// they are, without a word; a range over an instruction the trace decoded, over
// a sound-program block, or sent two places is refused with a note. Ranges that
// share a byte are one file.
//
// A range in work RAM the run knows the source of is lifted as that source: for
// each routine that wrote it, every run of image bytes its bytes were drawn
// from, under the rules of the register the range went to — whether an engine
// carried it or the CPU did, a store at a time. A stream the CPU carried from
// the image is lifted as the run its carrier read, the same way. A source
// whose bytes went to two classes is one file under `staged/`, named for both.
// What a routine the toolkit ran for an entry the run did not select built is
// lifted the same way, as the image bytes its values read, under the classes
// its extent's bytes took; the run's own files are grouped first, and those
// pieces join one only where they leave its directory and form as they are.
// A recorded file an outcome of another class joins keeps its directory, kind
// and classes, and its line names the other class after `also`.
void liftAssets(CartridgeDisassembly& out, const CartridgeRequest& request) {
  const CartridgeBoard& board = out.board;
  const std::size_t imageBytes = out.imageBytes;

  // Every instruction's bytes and every placed block's, as image offsets.
  std::vector<std::pair<std::size_t, std::size_t>> code;
  for (const RegionListing& region : out.regions) {
    for (const Line& line : region.listing.lines) {
      if (!line.isCode) continue;
      if (const std::optional<std::size_t> at = romOffset(board, line.address, imageBytes)) {
        code.emplace_back(*at, line.instruction.length);
      }
    }
  }
  std::sort(code.begin(), code.end());
  auto overlapsCode = [&](std::size_t offset, std::size_t length) {
    auto it = std::lower_bound(code.begin(), code.end(), std::make_pair(offset + length, std::size_t{0}));
    // Every instruction that starts before the piece ends, walked back to the
    // first that could still reach into it: an instruction is four bytes at most.
    while (it != code.begin()) {
      --it;
      if (it->first + it->second > offset) return true;
      if (it->first + 4u < offset) break;
    }
    return false;
  };
  std::vector<std::pair<std::size_t, std::size_t>> blocks;
  if (out.sound) {
    for (const UploadBlock& block : out.sound->capture.blocks) {
      if (block.romOffset) blocks.emplace_back(*block.romOffset, block.bytes.size());
    }
  }
  auto overlapsBlock = [&](std::size_t offset, std::size_t length) {
    for (const auto& [at, size] : blocks) {
      if (at < offset + length && offset < at + size) return true;
    }
    return false;
  };

  // The pieces: each range's bytes in transfer order, split where the next byte
  // is not the next image offset.
  std::vector<Piece> pieces;
  for (const MovedRange& range : out.moved) {
    if (!range.toRegister || range.step == MovedStep::Fixed || !range.registerClass) continue;
    if (!assetDirectory(*range.registerClass, range.kind)) continue;
    const bool up = range.step == MovedStep::Increment;
    const Address bank = range.memory & 0xFF0000u;
    const std::vector<PortLanding> landings = landingsOf(out, range);
    const std::vector<Walk> walks = walksOf(out, range);
    std::vector<Piece> mine;
    std::optional<std::size_t> previous;
    std::uint32_t outside = 0;
    for (std::uint32_t i = 0; i < range.bytes; ++i) {
      const std::uint16_t offset16 = static_cast<std::uint16_t>(up ? range.memory + i : range.memory - i);
      const std::optional<std::size_t> at = romOffset(board, bank | offset16, imageBytes);
      if (!at) {
        ++outside;
        previous.reset();
        continue;
      }
      if (previous && (up ? *at == *previous + 1u : *at + 1u == *previous)) {
        ++mine.back().length;
        if (!up) --mine.back().offset;
      } else {
        mine.push_back(Piece{.offset = *at,
                             .length = 1,
                             .cls = *range.registerClass,
                             .kind = range.kind,
                             .use = range.kind,
                             .registerAddress = range.registerAddress,
                             .site = range.site,
                             .landings = landings,
                             .walks = walks,
                             .wholeCarried = true,
                             .run = kNoLift,
                             .extent = kNoLift});
      }
      previous = at;
    }
    if (outside != 0 && !mine.empty()) {
      out.notes.push_back(movedText(range) + ": " + std::to_string(outside) +
                          " of its bytes are not the image and are not lifted");
    }
    for (const Piece& piece : mine) {
      const Address home = romAddress(board.map, piece.offset).value_or(0);
      const Address last = home + static_cast<Address>(piece.length) - 1u;
      if (overlapsCode(piece.offset, piece.length)) {
        out.notes.push_back(movedText(range) + ": " + address24(home) + "-" + address24(last) +
                            " overlaps an instruction the trace decoded; not lifted");
        continue;
      }
      if (overlapsBlock(piece.offset, piece.length)) {
        out.notes.push_back(movedText(range) + ": " + address24(home) + "-" + address24(last) +
                            " overlaps a block of the sound program; not lifted");
        continue;
      }
      pieces.push_back(piece);
    }
  }
  // A piece the run's shadow named — a staged range's source, a stream's
  // bytes — or the toolkit's run of a routine named, under the same two
  // refusals. A refusal is said once: a stream seen landing in several places
  // is several ranges of the same bytes, and one note names them. The
  // toolkit's pieces are kept apart from the run's, in `toolkit`, until the
  // run's files are grouped.
  std::vector<Piece> toolkit;
  const auto refuse = [&](const std::string& note) {
    if (std::find(out.notes.begin(), out.notes.end(), note) == out.notes.end()) out.notes.push_back(note);
  };
  auto admit = [&](Piece piece, const std::string& what) {
    const Address home = romAddress(board.map, piece.offset).value_or(0);
    const Address last = home + static_cast<Address>(piece.length) - 1u;
    if (overlapsCode(piece.offset, piece.length)) {
      refuse(what + ": " + address24(home) + "-" + address24(last) +
             " overlaps an instruction the trace decoded; not lifted");
      return;
    }
    if (overlapsBlock(piece.offset, piece.length)) {
      refuse(what + ": " + address24(home) + "-" + address24(last) +
             " overlaps a block of the sound program; not lifted");
      return;
    }
    (piece.kind == MovedKind::Enumerated ? toolkit : pieces).push_back(std::move(piece));
  };

  // The transfers the code proves whole: to a register a file can be named
  // for, stepping through the image, with a source, a count and a
  // general-purpose start every path settles. Where the run started the same
  // transfer — a range from the same start on the same channel — the run's
  // word stands: a range that agrees confirms the proof and the file is the
  // run's; one that differs is noted beside it and the proof lifts nothing.
  const auto dmaText = [](const DmaTransfer& dma) {
    return "dma " + address24(dma.site) + " channel " + std::to_string(dma.channel);
  };
  for (const DmaTransfer& dma : out.dmas) {
    const bool started = dma.startMask.has_value() && dma.startSite.has_value() && !dma.hdma;
    if (!started || !dma.source || !dma.bytes || !dma.step) continue;
    if (dma.direction != DmaDirection::ToBBus || *dma.step == MovedStep::Fixed || !dma.destinationClass) continue;
    if (!assetDirectory(*dma.destinationClass, MovedKind::Dma)) continue;
    // The start's site, which a `moved` range of the same transfer carries.
    const Address start = dma.startSite.value_or(dma.site);
    bool confirmed = false;
    const MovedRange* differing = nullptr;
    for (const MovedRange& range : out.moved) {
      if (range.channel != dma.channel) continue;
      if (canonical(board, imageBytes, range.site) != std::optional<Address>{start}) continue;
      if (range.toRegister && range.memory == *dma.source && range.step == *dma.step && range.bytes == *dma.bytes) {
        confirmed = true;
      } else if (differing == nullptr) {
        differing = &range;
      }
    }
    if (confirmed) continue;
    if (differing != nullptr) {
      out.notes.push_back(dmaText(dma) + ": the code proves " + address24(*dma.source) + " " +
                          std::string(movedStepName(*dma.step)) + " bytes " + std::to_string(*dma.bytes) +
                          "; the run moved " + address24(differing->memory) + " " +
                          std::string(movedStepName(differing->step)) + " bytes " +
                          std::to_string(differing->bytes));
      continue;
    }
    const bool up = *dma.step == MovedStep::Increment;
    const Address bank = *dma.source & 0xFF0000u;
    std::vector<Piece> mine;
    std::optional<std::size_t> previous;
    std::uint32_t outside = 0;
    for (std::uint32_t i = 0; i < *dma.bytes; ++i) {
      const std::uint16_t offset16 = static_cast<std::uint16_t>(up ? *dma.source + i : *dma.source - i);
      const std::optional<std::size_t> at = romOffset(board, bank | offset16, imageBytes);
      if (!at) {
        ++outside;
        previous.reset();
        continue;
      }
      if (previous && (up ? *at == *previous + 1u : *at + 1u == *previous)) {
        ++mine.back().length;
        if (!up) --mine.back().offset;
      } else {
        mine.push_back(Piece{.offset = *at,
                             .length = 1,
                             .cls = *dma.destinationClass,
                             .kind = MovedKind::Proven,
                             .use = MovedKind::Dma,
                             .registerAddress = dma.destination.value_or(0),
                             .site = dma.site,
                             .landings = {},
                             .walks = {},
                             .wholeCarried = true,
                             .run = kNoLift,
                             .extent = kNoLift});
      }
      previous = at;
    }
    if (outside != 0 && !mine.empty()) {
      out.notes.push_back(dmaText(dma) + " source " + address24(*dma.source) + " bytes " +
                          std::to_string(*dma.bytes) + ": " + std::to_string(outside) +
                          " of its bytes are not the image and are not lifted");
    }
    for (const Piece& piece : mine) {
      admit(piece, dmaText(dma) + " source " + address24(*dma.source) + " bytes " + std::to_string(*dma.bytes));
    }
  }

  // The staged ranges: for every extent in work RAM the run carried to a
  // register a file can be named for, each source's runs, once per use.
  const std::map<Address, std::string> routineOf = routineByLine(out);
  for (const StagedRange& range : out.staged) {
    const std::vector<ExtentUse> uses = extentUses(out, range);
    if (uses.empty()) continue;
    for (const StagedSource& source : stagedSources(range, routineOf)) {
      for (const ir::OriginInterval& run : source.sources) {
        if (run.last >= imageBytes) continue;
        for (const ExtentUse& use : uses) {
          admit(Piece{.offset = run.first,
                      .length = run.last - run.first + 1u,
                      .cls = use.cls,
                      .kind = MovedKind::Staged,
                      .use = use.kind == MovedKind::Stream ? MovedKind::Dma : use.kind,
                      .registerAddress = use.registerAddress,
                      .site = use.site,
                      .landings = use.landings,
                      .walks = {},
                      .wholeCarried = true,
                      .run = kNoLift,
                      .extent = kNoLift},
                stagedText(range, source));
        }
      }
    }
  }

  // The streams from the image: the run the carrier read. A stream from work
  // RAM is its buffer's, lifted above as the buffer's source.
  for (const StreamedRange& stream : out.streamed) {
    if (stream.memory) continue;
    if (!stream.registerClass || !assetDirectory(*stream.registerClass, MovedKind::Stream)) continue;
    if (stream.source.last >= imageBytes) continue;
    admit(Piece{.offset = stream.source.first,
                .length = stream.source.last - stream.source.first + 1u,
                .cls = *stream.registerClass,
                .kind = MovedKind::Stream,
                .use = MovedKind::Stream,
                .registerAddress = stream.registerAddress,
                .site = stream.site,
                .landings = stream.landing ? std::vector<PortLanding>{*stream.landing} : std::vector<PortLanding>{},
                .walks = {},
                .wholeCarried = stream.source.first == stream.romOffset &&
                                stream.source.last - stream.source.first + 1u == stream.bytes,
                .run = kNoLift,
                .extent = kNoLift},
          streamText(stream));
  }

  // What the toolkit ran: every extent of every outcome lifted as the image
  // bytes its values built it from, once for each use a class of the extent
  // has — each way a recorded staged extent holding its bytes went under that
  // class, and each of the outcome's own transfers of that class to a register
  // a file can be named for. An extent whose classes have no such use is noted
  // and lifts nothing.
  for (std::size_t r = 0; r < out.enumerated.size(); ++r) {
    const EnumeratedRun& run = out.enumerated[r];
    for (std::size_t e = 0; e < run.extents.size(); ++e) {
      const EnumeratedExtent& extent = run.extents[e];
      const std::optional<std::size_t> from = ir::Provenance::workRamIndex(extent.memory);
      std::vector<const StagedRange*> recorded;
      for (const StagedRange& range : out.staged) {
        const std::optional<std::size_t> at = ir::Provenance::workRamIndex(range.memory);
        if (from && at && *at < *from + extent.bytes && *from < *at + range.bytes) recorded.push_back(&range);
      }
      std::vector<ExtentUse> uses;
      for (const RegisterClass cls : extent.classes) {
        for (const StagedRange* range : recorded) {
          for (ExtentUse& use : extentUses(out, *range)) {
            if (use.cls == cls) uses.push_back(std::move(use));
          }
        }
        for (const OwnCarry& carry : extent.carried) {
          if (carry.cls != cls || !assetDirectory(carry.cls, carry.kind)) continue;
          uses.push_back(ExtentUse{.cls = carry.cls,
                                   .kind = carry.kind,
                                   .registerAddress = carry.registerAddress,
                                   .site = carry.site,
                                   .landings = {}});
        }
      }
      if (uses.empty()) {
        const Address reached = extent.carried.empty() ? 0 : extent.carried.front().registerAddress;
        const std::string_view name = cpu65816RegisterName(reached);
        refuse("enumerate " + enumeratedLabel(out, run.routine) + " " + enumeratedValue(run) + ": wrote " +
               address24(extent.memory) + " bytes " + std::to_string(extent.bytes) + ", carried to " +
               (name.empty() ? address24(reached) : std::string(name)) + ", which no file is named for; not lifted");
        continue;
      }
      for (const ir::OriginInterval& source : extent.sources) {
        if (source.last >= imageBytes) continue;
        for (const ExtentUse& use : uses) {
          admit(Piece{.offset = source.first,
                      .length = source.last - source.first + 1u,
                      .cls = use.cls,
                      .kind = MovedKind::Enumerated,
                      .use = use.kind == MovedKind::Stream ? MovedKind::Dma : use.kind,
                      .registerAddress = use.registerAddress,
                      .site = use.site,
                      .landings = use.landings,
                      .walks = {},
                      .wholeCarried = true,
                      .run = r,
                      .extent = e},
                enumeratedText(out, run, extent));
        }
      }
    }
  }

  // A file the shadow named in an earlier run is lifted again as its line
  // records it. Where a piece this pass lifts shares a byte with it, the two
  // are one file holding the bytes of both. A `staged` or `stream` line's
  // `also` classes are kept with it, by the file's first byte.
  std::map<std::size_t, std::vector<RegisterClass>> keptAlso;
  for (const ManifestAsset& kept : request.assets) {
    if (kept.kind != MovedKind::Staged && kept.kind != MovedKind::Stream && kept.kind != MovedKind::Enumerated) continue;
    const std::optional<std::size_t> offset = romOffset(board, kept.first, imageBytes);
    if (!offset || *offset + kept.bytes > imageBytes) continue;
    if ((kept.kind == MovedKind::Staged || kept.kind == MovedKind::Stream) && !kept.also.empty()) {
      keptAlso[*offset] = kept.also;
    }
    // The line does not say what the range went as; a class only HDMA reaches
    // is placed as a table, the rest as a transfer. The path is the line's
    // own either way. A file named for two classes is one piece per class,
    // which group back into the one file.
    for (const RegisterClass cls : kept.classes) {
      const bool hdmaOnly = !assetDirectory(cls, MovedKind::Dma).has_value();
      admit(Piece{.offset = *offset,
                  .length = kept.bytes,
                  .cls = cls,
                  .kind = kept.kind,
                  .use = kept.kind == MovedKind::Stream ? MovedKind::Stream
                         : hdmaOnly                    ? MovedKind::Table
                                                       : MovedKind::Dma,
                  .registerAddress = 0,
                  .site = 0,
                  .landings = {},
                  .walks = {},
                  .wholeCarried = true,
                  .run = kNoLift,
                  .extent = kNoLift},
            "asset " + kept.file);
    }
  }

  // A total order over every field, so the pieces stand in one order whatever
  // the library's sort does with equals: two pieces of the same bytes sent two
  // places in register order, and two that differ only in their landings with
  // the one that has fewer first — an outcome's own transfer, which has none,
  // before the recorded extent it shares, so the own piece joins and widens a
  // file before the other is checked against it.
  const auto landingBefore = [](const PortLanding& a, const PortLanding& b) {
    return std::tie(a.memory, a.lowest, a.highest, a.shown, a.areas, a.depths, a.palette) <
           std::tie(b.memory, b.lowest, b.highest, b.shown, b.areas, b.depths, b.palette);
  };
  const auto walkBefore = [](const Walk& a, const Walk& b) {
    return std::tie(a.unit, a.indirect) < std::tie(b.unit, b.indirect);
  };
  const auto pieceBefore = [&](const Piece& a, const Piece& b) {
    if (a.offset != b.offset) return a.offset < b.offset;
    if (a.length != b.length) return a.length > b.length;
    if (a.registerAddress != b.registerAddress) return a.registerAddress < b.registerAddress;
    if (a.kind != b.kind) return static_cast<int>(a.kind) < static_cast<int>(b.kind);
    if (a.cls != b.cls) return static_cast<int>(a.cls) < static_cast<int>(b.cls);
    if (a.site != b.site) return a.site < b.site;
    if (a.use != b.use) return static_cast<int>(a.use) < static_cast<int>(b.use);
    if (a.landings.size() != b.landings.size()) return a.landings.size() < b.landings.size();
    if (std::lexicographical_compare(a.landings.begin(), a.landings.end(), b.landings.begin(), b.landings.end(),
                                     landingBefore)) {
      return true;
    }
    if (std::lexicographical_compare(b.landings.begin(), b.landings.end(), a.landings.begin(), a.landings.end(),
                                     landingBefore)) {
      return false;
    }
    if (a.walks.size() != b.walks.size()) return a.walks.size() < b.walks.size();
    if (a.walks != b.walks) {
      return std::lexicographical_compare(a.walks.begin(), a.walks.end(), b.walks.begin(), b.walks.end(),
                                          walkBefore);
    }
    if (a.wholeCarried != b.wholeCarried) return a.wholeCarried && !b.wholeCarried;
    if (a.run != b.run) return a.run < b.run;
    return a.extent < b.extent;
  };
  std::sort(pieces.begin(), pieces.end(), pieceBefore);

  // The groups: pieces that share a byte are one file, if they agree on what
  // the bytes were for. A piece the shadow named agrees with any piece of its
  // class — the same bytes sent directly and sent after staging are one file —
  // and a group with an engine's piece in it is of that piece's kind; a piece
  // the code proves agrees with an engine's piece to the same register and
  // yields the kind to it, and a group of proven pieces alone is `proven`. A
  // group the shadow named whose pieces went to two classes is one file too,
  // under `staged/`, named for every class; only the engines' own pieces, and
  // the code's, sent two places, or two ways, are refused.
  out.assets.clear();
  out.enumeratedLifts.clear();
  std::vector<FormFacts> facts;            // beside `out.assets`, one per file
  std::vector<std::vector<Piece>> groups;  // beside `out.assets`, each file's pieces
  for (std::size_t i = 0; i < pieces.size();) {
    std::size_t end = pieces[i].offset + pieces[i].length;
    std::size_t j = i + 1;
    while (j < pieces.size() && pieces[j].offset < end) {
      end = std::max(end, pieces[j].offset + pieces[j].length);
      ++j;
    }
    const Piece& first = pieces[i];
    const auto shadowed = [](const Piece& piece) {
      return piece.kind == MovedKind::Staged || piece.kind == MovedKind::Stream;
    };
    const auto moved = [](const Piece& piece) {
      return piece.kind == MovedKind::Dma || piece.kind == MovedKind::Table || piece.kind == MovedKind::Indirect;
    };
    const Piece* engine = nullptr;    // the first piece an engine moved
    const Piece* declared = nullptr;  // else the first the code proves
    bool staged = false;
    for (std::size_t k = i; k < j; ++k) {
      if (moved(pieces[k])) {
        if (engine == nullptr) engine = &pieces[k];
      } else if (pieces[k].kind == MovedKind::Proven) {
        if (declared == nullptr) declared = &pieces[k];
      } else if (pieces[k].kind == MovedKind::Staged) {
        staged = true;
      }
    }
    const Piece* named = engine != nullptr ? engine : declared;
    std::vector<RegisterClass> classes;
    bool agree = true;
    for (std::size_t k = i; k < j; ++k) {
      const Piece& other = pieces[k];
      if (std::find(classes.begin(), classes.end(), other.cls) == classes.end()) classes.push_back(other.cls);
      if (named != nullptr && !shadowed(other)) {
        if (other.registerAddress != named->registerAddress) agree = false;
        if (engine != nullptr && moved(other) && other.kind != engine->kind) agree = false;
      }
    }
    std::sort(classes.begin(), classes.end());
    const bool mixed = classes.size() > 1;
    if (mixed && named != nullptr && !staged) {
      // The engines sent the bytes two places, and nothing was built from
      // them that a stream's run would explain: refused.
      bool anyStream = false;
      for (std::size_t k = i; k < j; ++k) anyStream = anyStream || pieces[k].kind == MovedKind::Stream;
      if (!anyStream) agree = false;
    }
    const std::optional<Address> home = romAddress(board.map, first.offset);
    if (!agree) {
      std::string places;
      for (std::size_t k = i; k < j; ++k) {
        const std::string_view name = cpu65816RegisterName(pieces[k].registerAddress);
        const std::string place = name.empty() ? address24(pieces[k].registerAddress) : std::string(name);
        if (places.find(place) == std::string::npos) places += (places.empty() ? "" : " and ") + place;
      }
      out.notes.push_back("the bytes at " + address24(home.value_or(0)) + " were sent to " + places +
                          "; not lifted");
      i = j;
      continue;
    }
    if (home) {
      const Piece& lead = named != nullptr ? *named : first;
      std::string_view directory = mixed ? std::string_view("staged") : *assetDirectory(lead.cls, lead.use);
      // A VRAM file goes where the run saw its bytes drawn: a map, tiles, or
      // neither the run can say.
      if (directory == "vram") {
        directory = vramDirectory(std::vector<Piece>(pieces.begin() + static_cast<std::ptrdiff_t>(i),
                                                     pieces.begin() + static_cast<std::ptrdiff_t>(j)));
      }
      AssetFile asset{.file = std::string(directory) + "/" + hex(*home >> 16, 2) + "_" +
                              hex(*home & 0xFFFFu, 4) + ".bin",
                      .classes = classes,
                      .also = keptAlso.count(first.offset) != 0 ? keptAlso.at(first.offset)
                                                                : std::vector<RegisterClass>{},
                      .kind = mixed && named == nullptr ? (staged ? MovedKind::Staged : MovedKind::Stream)
                                                        : lead.kind,
                      .registerAddress = lead.registerAddress,
                      .first = *home,
                      .romOffset = first.offset,
                      .bytes = {},
                      .depth = 0,
                      .palette = {},
                      .unit = 1,
                      .indirect = false,
                      .written = {}};
      asset.bytes.assign(request.rom.begin() + static_cast<std::ptrdiff_t>(first.offset),
                         request.rom.begin() + static_cast<std::ptrdiff_t>(end));
      out.assets.push_back(std::move(asset));
      facts.push_back(factsOf(pieces.begin() + static_cast<std::ptrdiff_t>(i),
                              pieces.begin() + static_cast<std::ptrdiff_t>(j)));
      groups.emplace_back(pieces.begin() + static_cast<std::ptrdiff_t>(i),
                          pieces.begin() + static_cast<std::ptrdiff_t>(j));
    }
    i = j;
  }

  // The toolkit's pieces, once the run's files are grouped. A piece that
  // overlaps one of those files joins it when its landings leave the file's
  // directory and the facts its form is chosen by as they are; the file then
  // widens to hold it, under the same directory, its path named for its new
  // first byte. A class of the piece the run's transfers never reached is
  // written after `also` on the file's line. A piece that overlaps two files,
  // or would move or reform the one it overlaps, is refused with a note naming
  // the file as the tree finally writes it, said once every file has its path:
  // a later piece can widen and rename the file a refusal names, a person's
  // path can replace its name and its form sets its extension, and two
  // refusals that then read alike are one note. Pieces that overlap no such
  // file are grouped among themselves into files of their own kind,
  // `enumerated`. Every piece of an
  // outcome that is lifted records its file once per extent and class, in the
  // order the pieces are taken.
  std::sort(toolkit.begin(), toolkit.end(), pieceBefore);
  struct PendingLift {
    std::size_t asset = 0;
    std::size_t run = 0;
    std::size_t extent = 0;
    RegisterClass cls = RegisterClass::Display;
  };
  std::vector<PendingLift> lifts;
  const auto liftInto = [&](std::size_t asset, const Piece& piece) {
    if (piece.run == kNoLift) return;
    const bool known = std::any_of(lifts.begin(), lifts.end(), [&](const PendingLift& lift) {
      return lift.asset == asset && lift.run == piece.run && lift.extent == piece.extent && lift.cls == piece.cls;
    });
    if (!known) lifts.push_back(PendingLift{.asset = asset, .run = piece.run, .extent = piece.extent, .cls = piece.cls});
  };
  // What a refused piece's note begins with: the outcome it lifts, or the
  // manifest line it was kept from.
  const auto pieceHead = [&](const Piece& piece) -> std::string {
    if (piece.run != kNoLift) {
      const EnumeratedRun& run = out.enumerated[piece.run];
      return "enumerate " + enumeratedLabel(out, run.routine) + " " + enumeratedValue(run);
    }
    for (const ManifestAsset& kept : request.assets) {
      if (romOffset(board, kept.first, imageBytes) == std::optional<std::size_t>{piece.offset}) return "asset " + kept.file;
    }
    return "asset " + address24(romAddress(board.map, piece.offset).value_or(0));
  };
  // A refusal waiting for the files' final names: the text before the files,
  // the files it names, and the text after, each `{}` in it the place of the
  // next file.
  struct Refusal {
    std::string head;
    std::vector<std::size_t> assets;
    std::string tail;
  };
  std::vector<Refusal> refusals;
  std::vector<Piece> rest;
  for (const Piece& piece : toolkit) {
    const std::size_t pieceEnd = piece.offset + piece.length;
    std::vector<std::size_t> overlapping;
    for (std::size_t g = 0; g < out.assets.size(); ++g) {
      const AssetFile& asset = out.assets[g];
      if (asset.romOffset < pieceEnd && piece.offset < asset.romOffset + asset.bytes.size()) overlapping.push_back(g);
    }
    if (overlapping.empty()) {
      rest.push_back(piece);
      continue;
    }
    const std::string head = pieceHead(piece) + ": its source at " +
                             address24(romAddress(board.map, piece.offset).value_or(0)) + " ";
    if (overlapping.size() > 1) {
      refusals.push_back(Refusal{.head = head,
                                 .assets = {overlapping[0], overlapping[1]},
                                 .tail = "lies across {} and {}; not lifted"});
      continue;
    }
    const std::size_t g = overlapping.front();
    AssetFile& asset = out.assets[g];
    std::vector<PortLanding> recordedLandings;
    for (const Piece& member : groups[g]) {
      recordedLandings.insert(recordedLandings.end(), member.landings.begin(), member.landings.end());
    }
    if (!landingsKeepTheFile(recordedLandings, piece.landings)) {
      std::vector<Piece> with = groups[g];
      with.push_back(piece);
      const std::string_view moved = vramDirectory(with);
      if (vramDirectory(groups[g]) != moved) {
        refusals.push_back(Refusal{
            .head = head, .assets = {g}, .tail = "would move {} to " + std::string(moved) + "/; not lifted"});
      } else {
        refusals.push_back(Refusal{.head = head, .assets = {g}, .tail = "would change the form of {}; not lifted"});
      }
      continue;
    }
    groups[g].push_back(piece);
    if (std::find(asset.classes.begin(), asset.classes.end(), piece.cls) == asset.classes.end()) {
      const auto at = std::lower_bound(asset.also.begin(), asset.also.end(), piece.cls);
      if (at == asset.also.end() || *at != piece.cls) asset.also.insert(at, piece.cls);
    }
    const std::size_t first = std::min(asset.romOffset, piece.offset);
    const std::size_t end = std::max(asset.romOffset + asset.bytes.size(), pieceEnd);
    if (first != asset.romOffset || end != asset.romOffset + asset.bytes.size()) {
      const Address home = romAddress(board.map, first).value_or(asset.first);
      asset.file = std::string(directoryOf(asset.file)) + "/" + hex(home >> 16, 2) + "_" + hex(home & 0xFFFFu, 4) + ".bin";
      asset.first = home;
      asset.romOffset = first;
      asset.bytes.assign(request.rom.begin() + static_cast<std::ptrdiff_t>(first),
                         request.rom.begin() + static_cast<std::ptrdiff_t>(end));
    }
    liftInto(g, piece);
  }
  for (std::size_t i = 0; i < rest.size();) {
    std::size_t end = rest[i].offset + rest[i].length;
    std::size_t j = i + 1;
    while (j < rest.size() && rest[j].offset < end) {
      end = std::max(end, rest[j].offset + rest[j].length);
      ++j;
    }
    const Piece& first = rest[i];
    const std::optional<Address> home = romAddress(board.map, first.offset);
    if (home) {
      const std::vector<Piece> group(rest.begin() + static_cast<std::ptrdiff_t>(i),
                                     rest.begin() + static_cast<std::ptrdiff_t>(j));
      std::vector<RegisterClass> classes;
      for (const Piece& piece : group) {
        if (std::find(classes.begin(), classes.end(), piece.cls) == classes.end()) classes.push_back(piece.cls);
      }
      std::sort(classes.begin(), classes.end());
      std::string_view directory =
          classes.size() > 1 ? std::string_view("staged") : *assetDirectory(first.cls, first.use);
      if (directory == "vram") directory = vramDirectory(group);
      AssetFile asset{.file = std::string(directory) + "/" + hex(*home >> 16, 2) + "_" +
                              hex(*home & 0xFFFFu, 4) + ".bin",
                      .classes = classes,
                      .also = {},
                      .kind = MovedKind::Enumerated,
                      .registerAddress = first.registerAddress,
                      .first = *home,
                      .romOffset = first.offset,
                      .bytes = {},
                      .depth = 0,
                      .palette = {},
                      .unit = 1,
                      .indirect = false,
                      .written = {}};
      asset.bytes.assign(request.rom.begin() + static_cast<std::ptrdiff_t>(first.offset),
                         request.rom.begin() + static_cast<std::ptrdiff_t>(end));
      out.assets.push_back(std::move(asset));
      facts.push_back(factsOf(group.begin(), group.end()));
      for (const Piece& piece : group) liftInto(out.assets.size() - 1u, piece);
      groups.push_back(group);
    }
    i = j;
  }

  // The files in address order, the facts beside them, and each lift's file
  // where it now stands.
  std::vector<std::size_t> order(out.assets.size());
  for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
    return out.assets[a].romOffset < out.assets[b].romOffset;
  });
  {
    std::vector<AssetFile> sortedAssets;
    std::vector<FormFacts> sortedFacts;
    std::vector<std::size_t> placeOf(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
      sortedAssets.push_back(std::move(out.assets[order[i]]));
      sortedFacts.push_back(std::move(facts[order[i]]));
      placeOf[order[i]] = i;
    }
    out.assets = std::move(sortedAssets);
    facts = std::move(sortedFacts);
    for (PendingLift& lift : lifts) lift.asset = placeOf[lift.asset];
    for (Refusal& refusal : refusals) {
      for (std::size_t& asset : refusal.assets) asset = placeOf[asset];
    }
  }

  // A person's path for a file lifted again. A file the shadow named that is
  // not lifted again as its line records it was joined above to a wider file
  // this pass lifted, whose name is its own, or was refused with a note.
  std::vector<bool> namedByAPerson(out.assets.size(), false);
  for (const ManifestAsset& named : request.assets) {
    const auto found = std::find_if(out.assets.begin(), out.assets.end(), [&](const AssetFile& a) {
      return a.first == named.first && a.bytes.size() == named.bytes;
    });
    if (found == out.assets.end()) {
      if (named.kind == MovedKind::Staged || named.kind == MovedKind::Stream || named.kind == MovedKind::Enumerated) {
        continue;
      }
      out.notes.push_back("asset " + named.file + " at " + address24(named.first) +
                          " names no range this run lifted; dropped");
      continue;
    }
    found->file = named.file;
    namedByAPerson[static_cast<std::size_t>(found - out.assets.begin())] = true;
  }

  // The form each file is written in, from the run's facts, and what is
  // written beside a file the run could not turn into a source.
  for (std::size_t i = 0; i < out.assets.size(); ++i) {
    applyForm(out, out.assets[i], facts[i], request, namedByAPerson[i]);
  }
  // The toolkit's refused pieces, each naming its files by the paths the tree
  // writes them under.
  for (const Refusal& refusal : refusals) {
    std::string text = refusal.head;
    std::size_t next = 0;
    for (std::size_t at = 0; at < refusal.tail.size(); ++at) {
      if (refusal.tail.compare(at, 2, "{}") == 0 && next < refusal.assets.size()) {
        text += out.assets[refusal.assets[next++]].file;
        ++at;
      } else {
        text += refusal.tail[at];
      }
    }
    refuse(text);
  }
  for (const PendingLift& lift : lifts) {
    out.enumeratedLifts.push_back(CartridgeDisassembly::EnumeratedLift{
        .file = out.assets[lift.asset].file, .run = lift.run, .extent = lift.extent, .cls = lift.cls});
  }
  writePreviews(out, facts, request);
}

// The file of the tree that holds `length` image bytes from `offset` whole: a
// lifted file, a placed block of the sound program, or the bank file whose
// region the first byte's address lies in; nothing when no file does.
std::optional<std::string> fileHolding(const CartridgeDisassembly& out, std::size_t offset, std::size_t length) {
  for (const AssetFile& asset : out.assets) {
    if (offset >= asset.romOffset && offset + length <= asset.romOffset + asset.bytes.size()) return asset.file;
  }
  if (out.sound) {
    for (const UploadBlock& block : out.sound->capture.blocks) {
      if (block.romOffset && offset >= *block.romOffset && offset + length <= *block.romOffset + block.bytes.size()) {
        return out.sound->file;
      }
    }
  }
  const std::optional<std::uint32_t> address = romAddress(out.header.map, offset);
  if (!address) return std::nullopt;
  for (const RegionListing& region : out.regions) {
    if (*address >= region.region.first && *address <= region.region.last) return region.region.file;
  }
  return std::nullopt;
}

// A file's name without its directory and its extension.
std::string basenameOf(const std::string& file) {
  const std::string stem = stemOf(file);
  const std::size_t slash = stem.find_last_of('/');
  return slash == std::string::npos ? stem : stem.substr(slash + 1);
}

// Writes the samples the run's key-ons named: each matched whole to the image
// as a sound-program block is, its WAV beside the file that holds its bytes —
// under `apu/samples/` when the image holds them nowhere whole — and a second
// sample at the same address taking `-2` before its extension, a third `-3`.
void writeSamples(CartridgeDisassembly& out, std::span<const std::uint8_t> rom,
                  const std::vector<KeyedSample>& keyed) {
  out.samples.clear();
  std::set<std::string> taken;
  for (const KeyedSample& sample : keyed) {
    SampleFile file{.file = {},
                    .start = sample.start,
                    .loop = sample.loop,
                    .bytes = sample.bytes,
                    .in = {},
                    .romOffset = std::nullopt,
                    .times = sample.times,
                    .written = {}};
    const formats::Bytes wav = formats::encodeBrrWav(sample.bytes);
    if (!wav.ok()) {
      out.notes.push_back("sample at " + address16(sample.start) + ": " + wav.error + "; not written");
      continue;
    }
    file.written = wav.bytes;
    file.romOffset = uniqueOffset(rom, sample.bytes);
    std::string stem = "apu/samples/" + hex(sample.start, 4);
    if (file.romOffset) {
      const std::optional<std::string> holder = fileHolding(out, *file.romOffset, sample.bytes.size());
      if (holder) {
        file.in = *holder;
        stem = "apu/" + basenameOf(*holder) + "-" + hex(sample.start, 4);
      } else {
        file.romOffset.reset();
      }
    }
    std::string path = stem + ".wav";
    for (unsigned n = 2; !taken.insert(path).second; ++n) path = stem + "-" + std::to_string(n) + ".wav";
    file.file = std::move(path);
    out.samples.push_back(std::move(file));
  }
}

}  // namespace

std::optional<UploadCapture> captureUpload(std::span<const std::uint8_t> rom,
                                           std::uint64_t masterCycles, std::string& reason,
                                           const ProgressSink& progress) {
  SnesState cleared;
  SnesState filled;
  if (!bootUntilProgramStarts(rom, 0x00u, masterCycles, cleared, progress) ||
      !bootUntilProgramStarts(rom, 0xFFu, masterCycles, filled, progress)) {
    reason = "the audio CPU did not leave the upload stub within " + std::to_string(masterCycles) +
             " master cycles";
    return std::nullopt;
  }
  if (cleared.apu.cpu.pc != filled.apu.cpu.pc) {
    reason = "two boots started the sound program at different addresses, " +
             address16(cleared.apu.cpu.pc) + " and " + address16(filled.apu.cpu.pc);
    return std::nullopt;
  }

  UploadCapture capture;
  capture.entry = cleared.apu.cpu.pc;
  // A byte the upload wrote reads the same after both boots; one it never touched
  // reads as each boot's fill. The stub's own three direct-page bytes read the
  // same too, and are not the program's.
  std::vector<bool> written(kStubBase, false);
  for (std::uint32_t a = 0; a < kStubBase; ++a) {
    if (a >= kRegisterPage && a < kRegisterPageEnd) continue;
    if (a == 0x00u || a == 0x01u || a == 0x03u) continue;
    written[a] = cleared.apu.ram[a] == filled.apu.ram[a];
  }
  for (std::uint32_t a = 0; a < kStubBase;) {
    if (!written[a]) {
      ++a;
      continue;
    }
    const std::uint16_t start = static_cast<std::uint16_t>(a);
    std::vector<std::uint8_t> bytes;
    while (a < kStubBase && written[a]) bytes.push_back(cleared.apu.ram[a++]);
    for (UploadBlock& piece : placeInImage(rom, start, bytes)) {
      capture.blocks.push_back(std::move(piece));
    }
  }
  return capture;
}

namespace {

// The one lift: every region with its image bytes — both readings of an address
// two paths read two ways, the listing's first — into one program in address
// order, with the interrupt sequences. Run again whenever the regions change.
void liftProgram(CartridgeDisassembly& out, std::span<const std::uint8_t> rom) {
  const CartridgeBoard& board = out.board;
  ir::Program program;
  for (const RegionListing& region : out.regions) {
    const std::optional<std::size_t> start = romOffset(board, region.region.first, rom.size());
    if (!start) continue;
    const std::size_t length = static_cast<std::size_t>(region.region.last - region.region.first) + 1u;
    ir::Program lifted = ir::lift65816(region.listing, rom.subspan(*start, length), region.region.first);
    program.nodes.insert(program.nodes.end(), std::make_move_iterator(lifted.nodes.begin()),
                         std::make_move_iterator(lifted.nodes.end()));
    program.nmi = std::move(lifted.nmi);
    program.irq = std::move(lifted.irq);
  }
  std::stable_sort(program.nodes.begin(), program.nodes.end(), [](const ir::Node& a, const ir::Node& b) {
    return a.instruction.address < b.instruction.address;
  });
  out.program = std::move(program);
}

}  // namespace

CartridgeDisassembly disassembleCartridge(const CartridgeRequest& request) {
  CartridgeDisassembly out;
  out.imageBytes = request.rom.size();
  const std::optional<CartridgeHeader> header = parseCartridgeHeader(request.rom);
  if (!header) {
    out.notes.push_back("the image is too small to hold a cartridge header at any site");
    return out;
  }
  out.header = *header;
  out.board = cartridgeBoard(request.rom);
  const CartridgeBoard& board = out.board;
  const std::size_t imageBytes = request.rom.size();

  // The regions, each checked to read consecutive image bytes.
  std::vector<SourceRegion> regions =
      request.regions.empty() ? bankRegions(board.map, imageBytes) : request.regions;
  for (auto it = regions.begin(); it != regions.end();) {
    if (contiguous(board, imageBytes, *it)) {
      ++it;
      continue;
    }
    out.notes.push_back("region " + it->file + " " + address24(it->first) + "-" +
                        address24(it->last) + " does not read consecutive image bytes; left out");
    it = regions.erase(it);
  }

  // Per region: the entries gathered so far, each in the class of the evidence
  // that found it, and whether a trace is owed. The list a trace starts from is
  // built from the classes in a fixed order (`entryList`), so the first arrival
  // at an address is decided by what reached it and not by when.
  struct Pending {
    using Key = std::pair<Address, std::uint32_t>;  // the placed address and the context's bits
    std::vector<Key> fixed;        // the vectors, then a person's entries, in their order
    std::set<Key> reached;         // what the runs saw the indirect jumps take
    std::set<Key> ran;             // where the runs landed without an instruction naming it
    std::set<Key> derived;         // what the bytes prove, read back and derived
    std::set<Key> own;             // what this trace carried in from another region
    std::set<Key> seen;            // every key above
    std::array<std::map<Key, bool>, 5> calls;  // per class: whether an arrival of that class at the key calls it
    std::map<Address, bool> called;  // whether anything that reaches the address calls it
    std::map<Address, std::string> given;  // a vector's or a person's name, the first given
    bool owed = false;
  };
  enum class EntryClass { Fixed, Reached, Ran, Derived, Own };
  std::vector<Pending> pending(regions.size());
  auto regionOf = [&](Address address) -> std::optional<std::size_t> {
    for (std::size_t i = 0; i < regions.size(); ++i) {
      if (within(regions[i], address)) return i;
    }
    return std::nullopt;
  };
  // Adds an entry, in its class, to the region that holds it: nothing when no
  // region does, false when the region already had that address under that
  // context in any class, true when it is new and the region is owed a trace
  // for it. `call` says whether the evidence calls the address; `givenName` is
  // a vector's or a person's name, kept for the fixed class alone.
  auto add = [&](EntryClass kind, Address home, Context context, bool call,
                 const std::string& givenName) -> std::optional<bool> {
    const std::optional<std::size_t> index = regionOf(home);
    if (!index) return std::nullopt;
    Pending& p = pending[*index];
    const Pending::Key key{home, context.bits};
    switch (kind) {
      case EntryClass::Fixed:
        if (!givenName.empty()) p.given.emplace(home, givenName);
        if (std::find(p.fixed.begin(), p.fixed.end(), key) == p.fixed.end()) p.fixed.push_back(key);
        break;
      case EntryClass::Reached:
        p.reached.insert(key);
        break;
      case EntryClass::Ran:
        p.ran.insert(key);
        break;
      case EntryClass::Derived:
        p.derived.insert(key);
        break;
      case EntryClass::Own:
        p.own.insert(key);
        break;
    }
    bool& classCalls = p.calls[static_cast<std::size_t>(kind)][key];
    classCalls = classCalls || call;
    bool& anyCalls = p.called[home];
    anyCalls = anyCalls || call;
    if (!p.seen.insert(key).second) return false;
    p.owed = true;
    return true;
  };
  // The entries a region's trace starts from: the vectors and a person's
  // entries as given, then what the runs reached, where they landed, what the
  // bytes derive and what the trace carried in from other regions, each of the
  // last four by placed address then context. A key already listed is not
  // listed again.
  const auto entryList = [](const Pending& p) {
    std::vector<Pending::Key> list;
    std::set<Pending::Key> listed;
    const auto take = [&](const Pending::Key& key) {
      if (listed.insert(key).second) list.push_back(key);
    };
    for (const Pending::Key& key : p.fixed) take(key);
    for (const std::set<Pending::Key>* kind : {&p.reached, &p.ran, &p.derived, &p.own}) {
      for (const Pending::Key& key : *kind) take(key);
    }
    return list;
  };
  // The name an address carries: a vector's or a person's; else `sub_` when
  // anything that reaches it calls it, and `loc_` otherwise.
  const auto resolveName = [](const Pending& p, Address home) -> std::string {
    if (const auto found = p.given.find(home); found != p.given.end()) return found->second;
    const auto flag = p.called.find(home);
    return (flag != p.called.end() && flag->second ? "sub_" : "loc_") + hex(home, 6);
  };

  std::vector<TraceEntry> entries = vectorTraceEntries(*header);
  const std::size_t vectors = entries.size();
  for (TraceEntry entry : request.entries) {
    // A person's name that the dialect reserves is renamed the same way, and
    // the rename is said, since it was theirs.
    const std::string label = handlerLabel(entry.name);
    if (label != entry.name) {
      out.notes.push_back("entry " + entry.name + " at " + address24(entry.address) +
                          " is labelled " + label + ": `" + entry.name + "` cannot be a label");
      entry.name = label;
    }
    entries.push_back(std::move(entry));
  }
  // What a run saw the indirect jumps take: this run's, when asked for one, and
  // every earlier run's from the manifest. Each is an entry the trace starts
  // from, after the vectors and the person's entries; a name a person gave a
  // target is the one it keeps.
  std::vector<ReachedTarget> reached = request.reached;
  // Where a run landed without an instruction naming it: this run's, when
  // asked for one, and every earlier run's from the manifest, each an entry the
  // trace starts from after the reached targets.
  std::vector<Landing> ran = request.ran;
  // What a run saw the engines move: every earlier run's from the manifest, and
  // this run's over them — a range this run saw again carries this run's count,
  // one it did not see is kept as it was.
  out.moved = request.moved;
  // The samples the runs' key-ons named, written once the files that could
  // hold their bytes are known.
  std::vector<KeyedSample> keyed;
  // The first run's counts, which the second run is held to.
  std::uint64_t firstInstructions = 0;
  std::uint64_t firstDivergences = 0;
  // This disassembly's own run, as the run gave it: the first run's
  // observation, the host's read in place where it handed one over, and later
  // the second run's outcomes and counts where the run is kept as a record.
  // Empty without a run of its own. Its notes and the enumeration's are kept
  // beside it.
  std::shared_ptr<RunObservation> own;
  std::vector<std::string> ownNotes;
  std::vector<std::string> ownEnumerationNotes;
  // The notes every run over the tree made, the records' as the fold holds
  // them and then this run's: each run's as it made them, without a note an
  // earlier run made.
  const FoldedRecords* const records =
      request.records && !request.records->heads.empty() ? request.records.get() : nullptr;
  const auto sayRunNotes = [&](std::vector<std::string> RunRecord::*kind, const std::vector<std::string>* last) {
    std::set<std::string> earlier;
    const auto say = [&](const std::vector<std::string>& notes) {
      for (const std::string& note : notes) {
        if (earlier.count(note) == 0) out.notes.push_back(note);
      }
      earlier.insert(notes.begin(), notes.end());
    };
    if (records != nullptr) say(records->folded.*kind);
    if (last != nullptr) say(*last);
  };
  if (hasRun(request)) {
    // A host's run is taken as it was handed over, its notes where this
    // disassembly's own run would put them.
    if (ownRun(request)) {
      if (request.observed != nullptr) {
        own = request.observed;
        ownNotes.assign(request.observedNotes.begin(), request.observedNotes.end());
      } else {
        own = std::make_shared<RunObservation>(
            observeRun(request.rom, request.runMasterCycles, request.input, ownNotes, request.progress));
      }
      firstInstructions = own->instructions;
      firstDivergences = own->divergences;
    }
    sayRunNotes(&RunRecord::notes, own ? &ownNotes : nullptr);
    // What the tree is made from: an observation over the records' fold, its
    // contents the fold's own, and this run joined to it — unless it is a run
    // a record already holds, which is not counted twice (`foldRecords`): a
    // distinct record whose counts equal the run's is read again and compared
    // whole, and a match joins the run's outcomes and its enumeration's counts
    // alone.
    RunObservation observation;
    if (records == nullptr) {
      // The tree's lists are taken from its own copy, the contents shared by
      // handle, so the run stands whole for the record.
      observation = *own;
    } else if (!own) {
      observation = observationOver(request.records);
    } else {
      observation = observationOver(request.records);
      const RunCounts counts = countsOf(*own);
      bool held = false;
      for (const RecordHead& head : records->heads) {
        if (!head.distinct || head.counts != counts) continue;
        std::string error;
        const std::optional<RunRecord> record = readRecord(head.file, request.rom, error);
        if (!record) throw std::runtime_error(error);
        if (sameRun(record->observation, *own)) {
          held = true;
          break;
        }
      }
      if (held) {
        RunObservation outcomes;
        outcomes.enumerated = own->enumerated;
        outcomes.variantsPlanned = own->variantsPlanned;
        outcomes.variantsRun = own->variantsRun;
        outcomes.variantsReturned = own->variantsReturned;
        outcomes.variantsConfined = own->variantsConfined;
        outcomes.enumerationCycles = own->enumerationCycles;
        joinObservation(observation, outcomes);
      } else {
        joinObservation(observation, *own);
      }
    }
    keyed = std::move(observation.samples);
    for (const ReachedTarget& seen : observation.reached) {
      const bool known = std::any_of(reached.begin(), reached.end(), [&](const ReachedTarget& r) {
        return sameSighting(r, seen);
      });
      if (!known) reached.push_back(seen);
    }
    for (const Landing& landing : observation.ran) {
      const bool known = std::any_of(ran.begin(), ran.end(), [&](const Landing& l) {
        return sameLanding(l, landing);
      });
      if (!known) ran.push_back(landing);
    }
    out.seen = std::move(observation.seen);
    out.staged = std::move(observation.staged);
    out.origins = std::move(observation.origins);
    out.streamed = std::move(observation.streamed);
    out.landed = std::move(observation.landed);
    out.walked = std::move(observation.walked);
    out.palettes = std::move(observation.palettes);
    out.enumerated = std::move(observation.enumerated);
    for (const MovedRange& range : observation.moved) {
      const auto known = std::find_if(out.moved.begin(), out.moved.end(),
                                      [&](const MovedRange& m) { return sameRange(m, range); });
      if (known == out.moved.end()) {
        out.moved.push_back(range);
      } else {
        known->times = range.times;
      }
    }
  }
  std::sort(reached.begin(), reached.end(), [](const ReachedTarget& a, const ReachedTarget& b) {
    if (a.site != b.site) return a.site < b.site;
    if (a.target != b.target) return a.target < b.target;
    return contextOf(a.mode).bits < contextOf(b.mode).bits;
  });
  std::sort(ran.begin(), ran.end(), [](const Landing& a, const Landing& b) {
    if (a.site != b.site) return a.site < b.site;
    if (a.target != b.target) return a.target < b.target;
    return contextOf(a.mode).bits < contextOf(b.mode).bits;
  });
  std::sort(out.moved.begin(), out.moved.end(), rangeBefore);

  // A vector's entry is written where the tree places its handler; a person's
  // is written as they gave it, in the bank they say the CPU enters in, and the
  // tree places it to trace it.
  for (std::size_t n = 0; n < entries.size(); ++n) {
    const TraceEntry& entry = entries[n];
    const std::optional<Address> home = canonical(board, imageBytes, entry.address);
    if (!home) {
      out.notes.push_back("entry " + entry.name + " at " + address24(entry.address) +
                          " is not in the image; not traced");
      continue;
    }
    const std::optional<bool> added = add(EntryClass::Fixed, *home, contextOf(entry.mode), false, entry.name);
    if (!added) {
      out.notes.push_back("entry " + entry.name + " at " + address24(entry.address) +
                          " lies in no region; not traced");
      continue;
    }
    if (!*added) continue;  // the same address under the same mode, already an entry
    out.entries.push_back(
        TraceEntry{.address = n < vectors ? *home : entry.address, .mode = entry.mode, .name = entry.name});
  }
  // A target a run reached, a place it landed and a destination the bytes derive
  // are each kept as the CPU arrives there, in the bank it runs in; the tree
  // places each to trace it. Each is named once the last trace is done.
  for (const ReachedTarget& seen : reached) {
    const std::optional<Address> home = canonical(board, imageBytes, seen.target);
    if (!home) {
      out.notes.push_back("reached " + address24(seen.target) + " from " + address24(seen.site) +
                          " is not in the image; not traced");
      continue;
    }
    const std::optional<bool> added = add(EntryClass::Reached, *home, contextOf(seen.mode), seen.call, {});
    if (!added) {
      out.notes.push_back("reached " + address24(seen.target) + " from " + address24(seen.site) +
                          " lies in no region; not traced");
      continue;
    }
    out.reached.push_back(ReachedTarget{
        .target = seen.target, .mode = seen.mode, .site = seen.site, .call = seen.call, .name = {}});
  }
  for (const Landing& landing : ran) {
    const std::optional<Address> home = canonical(board, imageBytes, landing.target);
    if (!home) {
      out.notes.push_back("ran " + address24(landing.target) + " from " + address24(landing.site) +
                          " is not in the image; not traced");
      continue;
    }
    // The CPU arrived: no call, whatever instruction took it there.
    const std::optional<bool> added = add(EntryClass::Ran, *home, contextOf(landing.mode), false, {});
    if (!added) {
      out.notes.push_back("ran " + address24(landing.target) + " from " + address24(landing.site) +
                          " lies in no region; not traced");
      continue;
    }
    out.ran.push_back(
        Landing{.target = landing.target, .mode = landing.mode, .site = landing.site, .name = {}});
  }

  // Trace every region that is owed one, and carry each call or jump that leaves
  // a region into the trace's own class of the region it lands in, under the
  // mode it was made in — until no region has a new entry. A call or jump whose
  // target lies in no region is a stop, said once.
  const Cpu65816Backend& backend = cpu65816Backend();
  std::vector<Listing> listings(regions.size());
  std::set<std::pair<Address, std::string>> traceStops;
  auto traceOwed = [&]() {
    bool owed = true;
    while (owed) {
      owed = false;
      for (std::size_t i = 0; i < regions.size(); ++i) {
        if (!pending[i].owed) continue;
        pending[i].owed = false;
        const SourceRegion& region = regions[i];
        const std::size_t start = *romOffset(board, region.first, imageBytes);
        const std::size_t length = static_cast<std::size_t>(region.last - region.first) + 1u;
        Request traceRequest;
        traceRequest.image = request.rom.subspan(start, length);
        traceRequest.base = region.first;
        for (const auto& [place, bits] : entryList(pending[i])) {
          traceRequest.entries.push_back(place);
          traceRequest.entryContexts.push_back(Context{.bits = bits});
          traceRequest.symbols[place] = resolveName(pending[i], place);
        }
        listings[i] = trace(backend, traceRequest);
        for (const Line& line : listings[i].lines) {
          if (!line.isCode) continue;
          const Instruction& instruction = line.instruction;
          const bool leaves = instruction.flow == Flow::Jump || instruction.flow == Flow::Call;
          if (!leaves || !instruction.target || within(region, *instruction.target)) continue;
          if (repeatedHalf(board, *instruction.target)) continue;  // a stop, not an entry
          const std::optional<Address> home = canonical(board, imageBytes, *instruction.target);
          if (!home) continue;
          const std::optional<Decoded> again =
              backend.decode(traceRequest.image, region.first, line.address, line.context);
          const Context after = again ? again->next : line.context;
          const std::optional<bool> added =
              add(EntryClass::Own, *home, after, instruction.flow == Flow::Call, {});
          if (added) {
            if (*added) owed = true;
          } else {
            traceStops.emplace(line.address, "`" + instruction.text + "`: the target " +
                                                 address24(*instruction.target) + " lies in no region");
          }
        }
      }
    }
  };

  // The regions as they stand: every listing traced so far, and a region
  // nothing reached as all data — one run of every byte it holds.
  auto gatherRegions = [&]() {
    out.regions.clear();
    for (std::size_t i = 0; i < regions.size(); ++i) {
      Listing listing = listings[i];
      if (pending[i].seen.empty()) {
        const std::size_t start = *romOffset(board, regions[i].first, imageBytes);
        const std::size_t length = static_cast<std::size_t>(regions[i].last - regions[i].first) + 1u;
        Line line;
        line.isCode = false;
        line.address = regions[i].first;
        line.data.assign(request.rom.begin() + static_cast<std::ptrdiff_t>(start),
                         request.rom.begin() + static_cast<std::ptrdiff_t>(start + length));
        listing.addressBits = backend.addressBits();
        listing.lines.push_back(std::move(line));
      }
      out.regions.push_back(RegionListing{.region = regions[i], .listing = std::move(listing)});
    }
  };

  // What the bytes prove the indirect jumps take: every earlier run's, read back
  // from the manifest, and then this run's, derived over the traced program —
  // each an entry in the derived class, which the trace starts from after the
  // vectors, the person's entries and the run's sightings. Deriving can reach
  // code that derives more, so the trace and the analysis take turns until
  // neither adds anything. Each turn derives every destination again. One the
  // tree cannot trace is said once, after the last turn, in the order of the
  // derived lines: a destination a read-back line names, and one the last
  // turn's proof derives. An earlier turn's proof can derive a destination from
  // a reading a later turn replaces; no line keeps a refusal for a later pass to
  // read back, so one only an earlier turn derived is not said.
  using Refusals = std::set<std::tuple<Address, Address, std::string>>;
  Refusals readBackRefused;  // what the read-back lines name that the tree cannot trace
  Refusals provenRefused;    // what the latest turn's proof derives that the tree cannot trace
  Refusals* refusing = &readBackRefused;
  const auto refuseDerived = [&](Address site, Address target, std::string note) {
    refusing->emplace(site, target, std::move(note));
  };
  // The trace's own class follows from the derivations: when they grow it is
  // emptied in every region, with every listing, and the closure that follows
  // finds it again from the other four classes alone.
  const auto restartOwn = [&]() {
    for (std::size_t i = 0; i < regions.size(); ++i) {
      Pending& p = pending[i];
      p.own.clear();
      p.calls[static_cast<std::size_t>(EntryClass::Own)].clear();
      p.seen.clear();
      p.seen.insert(p.fixed.begin(), p.fixed.end());
      for (const std::set<Pending::Key>* kind : {&p.reached, &p.ran, &p.derived}) {
        p.seen.insert(kind->begin(), kind->end());
      }
      p.called.clear();
      for (std::size_t kind = 0; kind < static_cast<std::size_t>(EntryClass::Own); ++kind) {
        for (const auto& [key, call] : p.calls[kind]) {
          bool& anyCalls = p.called[key.first];
          anyCalls = anyCalls || call;
        }
      }
      listings[i] = Listing{};
      p.owed = !p.seen.empty();
    }
  };
  auto addDerived = [&](const std::vector<DerivedTarget>& found) {
    bool any = false;
    for (const DerivedTarget& derived : found) {
      const bool known = std::any_of(out.derived.begin(), out.derived.end(), [&](const DerivedTarget& d) {
        return sameDerivation(d, derived);
      });
      if (known) continue;
      if (repeatedHalf(board, derived.target)) {
        refuseDerived(derived.site, derived.target,
                      "derived " + address24(derived.target) + " from " + address24(derived.site) +
                          " is a LoROM bank's lower half; not traced");
        continue;
      }
      const std::optional<Address> home = canonical(board, imageBytes, derived.target);
      if (!home) {
        refuseDerived(derived.site, derived.target,
                      "derived " + address24(derived.target) + " from " + address24(derived.site) +
                          " is not in the image; not traced");
        continue;
      }
      const std::optional<bool> added =
          add(EntryClass::Derived, *home, contextOf(derived.mode), derived.call, {});
      if (!added) {
        refuseDerived(derived.site, derived.target,
                      "derived " + address24(derived.target) + " from " + address24(derived.site) +
                          " lies in no region; not traced");
        continue;
      }
      any = any || *added;
      out.derived.push_back(DerivedTarget{.target = derived.target,
                                          .mode = derived.mode,
                                          .site = derived.site,
                                          .pointer = derived.pointer,
                                          .call = derived.call,
                                          .name = {}});
    }
    return any;
  };
  // The full key every derived line is ordered by.
  const auto derivedBefore = [](const DerivedTarget& a, const DerivedTarget& b) {
    return std::tuple(a.site, a.target, a.pointer, contextOf(a.mode).bits) <
           std::tuple(b.site, b.target, b.pointer, contextOf(b.mode).bits);
  };

  if (told(request, "tracing")) {
    out.stopped = true;
    return out;
  }
  traceOwed();
  gatherRegions();
  std::vector<DerivedTarget> readBack = request.derived;
  std::sort(readBack.begin(), readBack.end(), derivedBefore);
  if (addDerived(readBack)) {
    restartOwn();
    traceOwed();
    gatherRegions();
  }
  std::optional<ProvenProgram> proven;
  for (;;) {
    // Told at every turn, so a caller that follows the stages hears from each.
    if (told(request, "proving what every path reaches")) {
      out.stopped = true;
      return out;
    }
    liftProgram(out, request.rom);
    proven = proveProgram(out, request.rom);
    refusing = &provenRefused;
    provenRefused.clear();
    if (!addDerived(derivedTargets(out, *proven))) break;
    restartOwn();
    traceOwed();
    gatherRegions();
  }
  std::sort(out.derived.begin(), out.derived.end(), derivedBefore);

  // Every name, resolved once the last closure is done from everything that
  // reached each address: the reached, ran and derived lines', and the label of
  // every entry that heads an instruction. A call a listing decoded into its own
  // region counts as a call of its target, as one from another region does.
  for (std::size_t i = 0; i < regions.size(); ++i) {
    for (const Line& line : listings[i].lines) {
      const Instruction& instruction = line.instruction;
      if (!line.isCode || instruction.flow != Flow::Call || !instruction.target) continue;
      if (within(regions[i], *instruction.target)) pending[i].called[*instruction.target] = true;
    }
  }
  const auto nameOf = [&](Address target) -> std::string {
    const std::optional<Address> home = canonical(board, imageBytes, target);
    if (!home) return {};
    const std::optional<std::size_t> index = regionOf(*home);
    return index ? resolveName(pending[*index], *home) : std::string();
  };
  for (ReachedTarget& seen : out.reached) seen.name = nameOf(seen.target);
  for (Landing& landing : out.ran) landing.name = nameOf(landing.target);
  for (DerivedTarget& derived : out.derived) derived.name = nameOf(derived.target);
  for (std::size_t i = 0; i < regions.size(); ++i) {
    std::set<Address> code;
    for (const Line& line : listings[i].lines) {
      if (line.isCode) code.insert(line.address);
    }
    for (const Pending::Key& key : pending[i].seen) {
      if (code.count(key.first) != 0) listings[i].labels[key.first] = resolveName(pending[i], key.first);
    }
  }
  gatherRegions();
  Refusals refusals = readBackRefused;
  refusals.insert(provenRefused.begin(), provenRefused.end());
  for (const auto& refused : refusals) out.notes.push_back(std::get<2>(refused));

  // The stops: every jump or call whose successors the bytes do not name —
  // except one every destination of which the analysis derived, which is
  // answered.
  std::set<Address> derivedSites;
  for (const DerivedTarget& derived : out.derived) derivedSites.insert(derived.site);
  for (const RegionListing& region : out.regions) {
    for (const Line& line : region.listing.lines) {
      if (!line.isCode || derivedSites.count(line.address)) continue;
      if (const std::optional<std::string> reason =
              stopReason(line.instruction, board, imageBytes, region.region)) {
        out.stops.push_back(TraceStop{.address = line.address, .reason = *reason});
      }
    }
  }
  for (const auto& [address, reason] : traceStops) out.stops.push_back(TraceStop{.address = address, .reason = reason});
  std::sort(out.stops.begin(), out.stops.end(), [](const TraceStop& a, const TraceStop& b) {
    return std::tie(a.address, a.reason) < std::tie(b.address, b.reason);
  });

  if (request.captureSound) {
    std::string reason;
    std::optional<UploadCapture> capture =
        captureUpload(request.rom, request.bootMasterCycles, reason, request.progress);
    if (request.stop && request.stop()) {
      out.stopped = true;
      return out;
    }
    if (!capture) {
      out.notes.push_back("no sound program: " + reason);
    } else {
      SoundProgram sound;
      sound.file = "apu/driver.asm";
      sound.capture = std::move(*capture);
      std::vector<std::uint8_t> memory(65536u, 0u);
      std::vector<Range> blocks;
      for (const UploadBlock& block : sound.capture.blocks) {
        std::copy(block.bytes.begin(), block.bytes.end(), memory.begin() + block.apuAddress);
        blocks.push_back(Range{.first = block.apuAddress,
                               .last = block.apuAddress + static_cast<Address>(block.bytes.size()) - 1u});
      }
      Request traceRequest;
      traceRequest.image = memory;
      traceRequest.base = 0;
      traceRequest.entries = {sound.capture.entry};
      traceRequest.symbols[sound.capture.entry] = "entry";
      // Two blocks that landed end to end are one run of the program: an
      // instruction across their edge is kept whole.
      sound.listing = keepRanges(trace(spc700Backend(), traceRequest), joined(blocks));
      // The sound program lifted once, as every region's code was: one node
      // per code line, in the audio unit's address order.
      out.program.spc700 = ir::liftSpc700(sound.listing);
      out.sound = std::move(sound);
    }
  }

  // What the traced code reaches, the routines that reach it, and what every
  // path proves. Read off the finished listings and the program proven over
  // them, so a byte the trace never entered contributes nothing.
  out.accesses = hardwareAccesses(out, &*proven);
  out.dmas = dmaTransfers(out.accesses);
  out.routines = routines(out);
  out.states = stateFacts(out, *proven);

  // The routines that built what the run carried, run again by the toolkit
  // once for every value every path bounds their index to, from the machine
  // as the run entered them; and what the code proves about a transfer from
  // work RAM the run never started. The plan is made whenever there is a run
  // or a record, and its notes said. With a run of its own the cartridge runs
  // again, the second run's other findings being the first run's, which stand;
  // over a host's run the values are the host's `enumerate`, where it gives
  // one; otherwise nothing is run. The values' outcomes join those the records
  // hold, and their notes stand after the plan's, after the records' notes of
  // the same kind.
  if (hasRun(request)) {
    std::vector<std::string> enumerationNotes;
    out.plan = enumerationPlan(out, *proven, out.notes);
    const EnumerationPlan& plan = out.plan;
    std::optional<RunObservation> second;
    if (request.observed == nullptr && own && !plan.routines.empty()) {
      second = observeRun(request.rom, request.runMasterCycles, request.input, enumerationNotes, request.progress, plan,
                          firstInstructions, firstDivergences);
    } else if (request.observed != nullptr && request.enumerate && !plan.routines.empty()) {
      second = request.enumerate(plan, enumerationNotes, request.progress);
    }
    if (second) {
      out.enumeration = EnumerationCount{.planned = second->variantsPlanned,
                                         .run = second->variantsRun,
                                         .returned = second->variantsReturned,
                                         .confined = second->variantsConfined,
                                         .cycles = second->enumerationCycles};
      if (out.enumerated.empty()) {
        out.enumerated = second->enumerated;
      } else {
        RunObservation joined;
        joined.enumerated = std::move(out.enumerated);
        RunObservation more;
        more.enumerated = second->enumerated;
        joinObservation(joined, more);
        out.enumerated = std::move(joined.enumerated);
      }
      if (own && request.recordRun) {
        own->enumerated = std::move(second->enumerated);
        own->variantsPlanned = second->variantsPlanned;
        own->variantsRun = second->variantsRun;
        own->variantsReturned = second->variantsReturned;
        own->variantsConfined = second->variantsConfined;
        own->enumerationCycles = second->enumerationCycles;
      }
    }
    sayRunNotes(&RunRecord::enumerationNotes, own ? &enumerationNotes : nullptr);
    if (own) ownEnumerationNotes = std::move(enumerationNotes);
    noteProvenFromWorkRam(out);
  }

  // The files lifted out of the banks: what the run saw the engines carry from
  // the image, and the sources of what they carried out of work RAM, now that
  // the listings say where the instructions are, the sound program says where
  // its blocks are, and the routines say who wrote what.
  if (told(request, "lifting the files")) {
    out.stopped = true;
    return out;
  }
  liftAssets(out, request);
  if (out.stopped) return out;
  writeSamples(out, request.rom, keyed);
  if (own && request.recordRun) {
    out.record = RunRecord{.observation = std::move(*own),
                           .notes = std::move(ownNotes),
                           .enumerationNotes = std::move(ownEnumerationNotes)};
  }
  return out;
}

Placement placeBytes(const CartridgeDisassembly& disassembly) {
  Placement placement;
  placement.image.assign(disassembly.imageBytes, 0u);
  std::vector<std::uint8_t> count(disassembly.imageBytes, 0u);
  const CartridgeBoard& board = disassembly.board;
  auto place = [&](std::size_t offset, std::uint8_t byte) {
    if (offset >= placement.image.size()) return;
    placement.image[offset] = byte;
    if (count[offset] < 2) ++count[offset];
  };
  const RenderInput input = renderInputOf(disassembly);
  for (const RenderRegion& region : input.regions) {
    const Listing lines = regionLines(region, input);
    for (const Line& line : lines.lines) {
      const std::optional<std::size_t> start = romOffset(board, line.address, disassembly.imageBytes);
      if (!start) continue;
      const std::vector<std::uint8_t>& bytes = line.isCode ? line.instruction.bytes : line.data;
      for (std::size_t i = 0; i < bytes.size(); ++i) place(*start + i, bytes[i]);
    }
  }
  if (disassembly.sound) {
    for (const UploadBlock& block : disassembly.sound->capture.blocks) {
      if (!block.romOffset) continue;
      for (std::size_t i = 0; i < block.bytes.size(); ++i) place(*block.romOffset + i, block.bytes[i]);
    }
  }
  for (const AssetFile& asset : disassembly.assets) {
    for (std::size_t i = 0; i < asset.bytes.size(); ++i) place(asset.romOffset + i, asset.bytes[i]);
  }
  for (const std::uint8_t c : count) {
    if (c == 0) ++placement.unplaced;
    if (c > 1) ++placement.placedTwice;
  }
  return placement;
}

std::string renderManifest(const CartridgeDisassembly& disassembly) {
  std::string out;
  out += "; A Snaggletooth cartridge project. The next run reads the `entry`, `reached`,\n"
         "; `ran`, `derived`, `moved`, `asset` and `file` lines; snes_verify reads `map`,\n"
         "; `save`, `chip`, `file`, `sound` and `block`, and the paths `asset`, `preview`\n"
         "; and `sample` name; everything else is worked out from the trace and from\n"
         "; what the runs over the tree found, which the records under runs/ keep.\n";
  out += "image    " + std::to_string(disassembly.imageBytes) + "\n";
  out += "map      " + mapName(disassembly.board.map) + "\n";
  out += "save     " + std::to_string(disassembly.board.saveRamBytes) + "\n";
  out += "chip     " + std::string(coprocessorName(disassembly.board.coprocessor)) + "\n";
  std::string title;
  for (const char c : disassembly.header.title) {
    if (c >= 0x20 && c < 0x7F && c != '"') title.push_back(c);
  }
  out += "title    \"" + title + "\"\n";
  out += "checksum $" + hex(disassembly.header.checksum, 4) + " $" +
         hex(disassembly.header.complement, 4) + "\n";

  out += "\n";
  for (const RegionListing& region : disassembly.regions) {
    out += "file     " + region.region.file + " 65816 " + address24(region.region.first) + " " +
           address24(region.region.last) + "\n";
  }
  if (disassembly.sound) {
    const SoundProgram& sound = *disassembly.sound;
    out += "sound    " + sound.file + " SPC700 entry " + address16(sound.capture.entry) + "\n";
    for (const UploadBlock& block : sound.capture.blocks) {
      out += "block    " + sound.file + " " + address16(block.apuAddress) + " " +
             std::to_string(block.bytes.size()) + " ";
      out += block.romOffset ? "at $" + hex(static_cast<std::uint32_t>(*block.romOffset), 6)
                             : std::string("unplaced");
      out += "\n";
    }
  }

  out += "\n";
  for (const TraceEntry& entry : disassembly.entries) {
    out += "entry    " + address24(entry.address) + " " + entry.name + " " + modeText(entry.mode) +
           "\n";
  }
  if (!disassembly.reached.empty()) out += "\n";
  for (const ReachedTarget& seen : disassembly.reached) {
    out += "reached  " + address24(seen.target) + " " + seen.name + " " + modeText(seen.mode) +
           " from " + address24(seen.site) + "\n";
  }
  if (!disassembly.ran.empty()) out += "\n";
  for (const Landing& landing : disassembly.ran) {
    out += "ran      " + address24(landing.target) + " " + landing.name + " " +
           modeText(landing.mode) + " from " + address24(landing.site) + "\n";
  }
  if (!disassembly.derived.empty()) out += "\n";
  for (const DerivedTarget& derived : disassembly.derived) {
    out += "derived  " + address24(derived.target) + " " + derived.name + " " + modeText(derived.mode) +
           " from " + address24(derived.site) + " via " + address24(derived.pointer) + "\n";
  }

  if (!disassembly.stops.empty()) out += "\n";
  for (const TraceStop& stop : disassembly.stops) {
    out += "stop     " + address24(stop.address) + " " + stop.reason + "\n";
  }
  bool anyWarning = false;
  for (const RegionListing& region : disassembly.regions) {
    for (const std::string& warning : region.listing.warnings) {
      if (!anyWarning) out += "\n";
      anyWarning = true;
      out += "warning  " + region.region.file + " " + warning + "\n";
    }
  }
  if (disassembly.sound) {
    for (const std::string& warning : disassembly.sound->listing.warnings) {
      if (!anyWarning) out += "\n";
      anyWarning = true;
      out += "warning  " + disassembly.sound->file + " " + warning + "\n";
    }
  }
  if (!disassembly.notes.empty()) out += "\n";
  for (const std::string& note : disassembly.notes) out += "note     " + note + "\n";

  // What the code reaches. Every field is present on every line; `none` is a
  // field the bytes did not say, which is a fact about the cartridge and not a
  // gap in the format.
  if (!disassembly.accesses.empty()) out += "\n";
  for (const HardwareAccess& access : disassembly.accesses) {
    out += "access   " + address24(access.site) + " " + std::string(access.name) + " " +
           std::string(cpu65816RegisterClassName(access.cls)) + " " +
           std::string(accessKindName(access.kind)) + " " +
           (access.value ? "$" + hex(*access.value, 2) : std::string("none")) + "\n";
  }
  if (!disassembly.dmas.empty()) out += "\n";
  for (const DmaTransfer& dma : disassembly.dmas) {
    out += "dma      " + address24(dma.site) + " channel " + std::to_string(dma.channel) + " " +
           std::string(dmaDirectionName(dma.direction)) + " " +
           (dma.destination ? address24(*dma.destination) : std::string("none")) + " " +
           (dma.destinationName.empty() ? std::string("none") : std::string(dma.destinationName)) +
           " " +
           (dma.destinationClass ? std::string(cpu65816RegisterClassName(*dma.destinationClass))
                                 : std::string("none")) +
           " source " + (dma.source ? address24(*dma.source) : std::string("none")) + " " +
           (dma.step ? std::string(movedStepName(*dma.step)) : std::string("none")) + " bytes " +
           (dma.bytes ? std::to_string(*dma.bytes) : std::string("none")) + " " +
           (dma.startMask ? (dma.hdma ? "start-hdma" : "start") : "start") + " " +
           (dma.startMask ? "$" + hex(*dma.startMask, 2) : std::string("none")) + " from " +
           (dma.startSite ? address24(*dma.startSite) : std::string("none")) + "\n";
  }

  // What a run saw move. Every field is present; a B-bus address no register
  // has writes `none` for the name and the class, as a `dma` line does.
  if (!disassembly.moved.empty()) out += "\n";
  for (const MovedRange& range : disassembly.moved) {
    out += "moved    " + address24(range.site) + " channel " + std::to_string(range.channel) + " " +
           (range.toRegister ? "to-register" : "from-register") + " " +
           address24(range.registerAddress) + " " +
           (range.registerName.empty() ? std::string("none") : std::string(range.registerName)) +
           " " +
           (range.registerClass ? std::string(cpu65816RegisterClassName(*range.registerClass))
                                : std::string("none")) +
           " memory " + address24(range.memory) + " " + std::string(movedStepName(range.step)) +
           " bytes " + std::to_string(range.bytes) + " as " + std::string(movedKindName(range.kind)) +
           " times " + std::to_string(range.times) + "\n";
  }

  // Where the ranges the run moved landed on the other side of the port, and
  // what the PPU used the memory as at the first frame drawn after.
  if (!disassembly.landed.empty()) out += "\n";
  for (const LandedRange& landed : disassembly.landed) {
    out += "landed   " + address24(landed.site) + " channel " + std::to_string(landed.channel) + " memory " +
           address24(landed.memory) + " bytes " + std::to_string(landed.bytes) + " as " +
           std::string(movedKindName(landed.kind)) + " at " +
           portAddressText(landed.landing.memory, landed.landing.lowest) + "-" +
           portAddressText(landed.landing.memory, landed.landing.highest) + " in " + areaText(landed.landing) +
           " times " + std::to_string(landed.times) + " depth " + depthText(landed.landing) + "\n";
  }

  // How each table was walked: the unit and the form, which its text form
  // states.
  if (!disassembly.walked.empty()) out += "\n";
  for (const WalkedRange& walk : disassembly.walked) {
    out += "walked   " + address24(walk.site) + " channel " + std::to_string(walk.channel) + " memory " +
           address24(walk.memory) + " bytes " + std::to_string(walk.bytes) + " as " +
           std::string(movedKindName(walk.kind)) + " unit " + std::to_string(walk.unit) +
           (walk.indirect ? " indirect" : " direct") + " times " + std::to_string(walk.times) + "\n";
  }

  // Where every range carried out of work RAM came from: one line per source
  // and image hull, one per register whose value entered, one for the save,
  // and one saying `computed` for a source built from constants alone.
  const std::map<Address, std::string> routineOf = routineByLine(disassembly);
  const CartridgeBoard& board = disassembly.board;
  std::string origins;
  for (const StagedRange& range : disassembly.staged) {
    const std::string head = "origin   " + address24(range.memory) + " bytes " +
                             std::to_string(range.bytes) + " ";
    for (const StagedSource& source : stagedSources(range, routineOf)) {
      const std::string by = " by " + source.label;
      if (source.label == "unwritten") {
        origins += head + "unwritten\n";
        continue;
      }
      if (source.origin.empty()) {
        origins += head + "computed" + by + "\n";
        continue;
      }
      for (const ir::OriginInterval& run : source.sources) {
        origins += head + "from " + address24(romAddress(board.map, run.first).value_or(0)) + " bytes " +
                   std::to_string(run.last - run.first + 1u) + " using " +
                   std::to_string(usedWithin(source.origin, run)) + by + " " +
                   std::string(originMark(source.origin)) + "\n";
      }
      for (const std::uint32_t reg : source.origin.registers) {
        const std::string_view name = cpu65816RegisterName(reg);
        origins += head + "from register " + address24(reg) + " " +
                   (name.empty() ? std::string("none") : std::string(name)) + by + "\n";
      }
      if (source.origin.save) origins += head + "from save" + by + "\n";
    }
  }
  if (!origins.empty()) out += "\n" + origins;

  // The files lifted out of the banks, each with the classes the toolkit's
  // runs built it into that the run's transfers never reached. The `moved`
  // lines are their uses.
  if (!disassembly.assets.empty()) out += "\n";
  for (const AssetFile& asset : disassembly.assets) {
    out += "asset    " + asset.file + " " + classesText(asset.classes, "+") + " as " +
           std::string(movedKindName(asset.kind)) + " from " + address24(asset.first) + " bytes " +
           std::to_string(asset.bytes.size());
    if (!asset.also.empty()) out += " also " + classesText(asset.also, "+");
    out += "\n";
  }

  // What was written beside a file to show what its bytes became, and how
  // many contents a source's preview gathers.
  if (!disassembly.previews.empty()) out += "\n";
  for (const PreviewFile& preview : disassembly.previews) {
    out += "preview  " + preview.file + " of " + preview.of + " as " + preview.form;
    if (preview.contents != 0u) out += " contents " + std::to_string(preview.contents);
    out += "\n";
  }

  // The samples the key-ons named, each with the WAV written of it and where
  // the image holds its bytes.
  if (!disassembly.samples.empty()) out += "\n";
  for (const SampleFile& sample : disassembly.samples) {
    out += "sample   " + sample.file + " of " + address16(sample.start) + " bytes " +
           std::to_string(sample.bytes.size()) + " loop " + address16(sample.loop);
    out += sample.romOffset ? " in " + sample.in + " at $" + hex(static_cast<std::uint32_t>(*sample.romOffset), 6)
                            : std::string(" unplaced");
    out += " times " + std::to_string(sample.times) + "\n";
  }

  // What the run built from each file: one line per file, staged extent whose
  // source lies in it, class the extent went to, and writer.
  std::vector<std::string> stagedLines;
  for (const StagedRange& range : disassembly.staged) {
    std::vector<RegisterClass> classes;
    for (const ExtentUse& use : extentUses(disassembly, range)) {
      if (std::find(classes.begin(), classes.end(), use.cls) == classes.end()) classes.push_back(use.cls);
    }
    std::sort(classes.begin(), classes.end());
    for (const StagedSource& source : stagedSources(range, routineOf)) {
      for (const ir::OriginInterval& run : source.sources) {
        for (const AssetFile& asset : disassembly.assets) {
          if (run.first < asset.romOffset || run.last >= asset.romOffset + asset.bytes.size()) continue;
          for (const RegisterClass cls : classes) {
            const std::string line = "staged   " + asset.file + " at " + address24(range.memory) + " bytes " +
                                     std::to_string(range.bytes) + " to " +
                                     std::string(cpu65816RegisterClassName(cls)) + " by " + source.label + " " +
                                     std::string(originMark(source.origin)) + "\n";
            if (std::find(stagedLines.begin(), stagedLines.end(), line) == stagedLines.end()) {
              stagedLines.push_back(line);
            }
          }
        }
      }
    }
  }
  if (!stagedLines.empty()) out += "\n";
  for (const std::string& line : stagedLines) out += line;

  // What the toolkit ran: one line per lift — the file an outcome's extent
  // was lifted into, the extent, the class and the outcome's values — in the
  // order the lift recorded them.
  if (!disassembly.enumeratedLifts.empty()) out += "\n";
  for (const CartridgeDisassembly::EnumeratedLift& lift : disassembly.enumeratedLifts) {
    const EnumeratedRun& run = disassembly.enumerated[lift.run];
    const EnumeratedExtent& extent = run.extents[lift.extent];
    out += "enumerated " + lift.file + " at " + address24(extent.memory) + " bytes " + std::to_string(extent.bytes) +
           " to " + std::string(cpu65816RegisterClassName(lift.cls)) + " by " +
           enumeratedLabel(disassembly, run.routine) + " " + enumeratedValue(run) + " entered from " +
           address24(run.enteredFrom) + " " + std::string(originMark(extent.origin)) + "\n";
  }

  // What the CPU streamed a byte at a time: from the image, or from a buffer
  // in work RAM.
  if (!disassembly.streamed.empty()) out += "\n";
  for (const StreamedRange& stream : disassembly.streamed) {
    out += "streamed " + address24(stream.site) + " " + address24(stream.registerAddress) + " " +
           (stream.registerName.empty() ? std::string("none") : std::string(stream.registerName)) +
           " " +
           (stream.registerClass ? std::string(cpu65816RegisterClassName(*stream.registerClass))
                                 : std::string("none")) +
           " from " +
           address24(stream.memory ? *stream.memory : romAddress(board.map, stream.romOffset).value_or(0)) +
           " bytes " + std::to_string(stream.bytes) + " times " + std::to_string(stream.times) + " at " +
           (stream.landing ? portAddressText(stream.landing->memory, stream.landing->lowest) + "-" +
                                 portAddressText(stream.landing->memory, stream.landing->highest)
                           : std::string("none")) +
           " in " + (stream.landing ? areaText(*stream.landing) : std::string("none")) + " depth " +
           (stream.landing ? depthText(*stream.landing) : std::string("none")) + "\n";
  }

  // The routines. A list is one field, its names joined by commas; an empty
  // list is `none`, which again is a fact about the routine.
  std::map<Address, std::string> routineLabels;
  for (const Routine& routine : disassembly.routines) {
    routineLabels[routine.address] = routine.label;
  }
  const auto classList = [](const std::vector<RegisterClass>& classes) {
    if (classes.empty()) return std::string("none");
    std::string text;
    for (const RegisterClass cls : classes) {
      if (!text.empty()) text += ",";
      text += std::string(cpu65816RegisterClassName(cls));
    }
    return text;
  };
  if (!disassembly.routines.empty()) out += "\n";
  for (const Routine& routine : disassembly.routines) {
    std::string calls;
    for (const Address callee : routine.calls) {
      if (!calls.empty()) calls += ",";
      calls += routineLabels.at(callee);
    }
    out += "routine  " + address24(routine.address) + " " + routine.label + " lines " +
           std::to_string(routine.lines.size()) + " bytes " + std::to_string(routine.bytes) +
           " calls " + (calls.empty() ? std::string("none") : calls) + " reaches " +
           classList(routine.reaches) + " through " + classList(routine.through) + "\n";
  }

  // What every path proves at each label. A field is the value, `?` where it is
  // not known, and the values joined by `|` where the paths disagree; a
  // disagreement of more values than a reader can hold at once is not known
  // either.
  constexpr std::size_t kMostShown = 8;
  const auto valueList = [](const std::vector<std::uint32_t>& values, int digits) {
    if (values.empty() || values.size() > kMostShown) return std::string("?");
    std::string text;
    for (const std::uint32_t value : values) {
      if (!text.empty()) text += "|";
      text += "$" + hex(value, digits);
    }
    return text;
  };
  if (!disassembly.states.empty()) out += "\n";
  for (const StateFact& state : disassembly.states) {
    out += "state    " + address24(state.address) + " D=" + valueList(state.d, 4) +
           " DBR=" + valueList(state.dbr, 2) + " S=" + valueList(state.s, 4) + "\n";
  }

  // What the run saw at each site: every value, joined by `|`, since the run
  // saw each of them and a person reading the line is owed all of it.
  const auto seenList = [](const auto& values, int digits) {
    std::string text;
    for (const auto value : values) {
      if (!text.empty()) text += "|";
      text += "$" + hex(value, digits);
    }
    return text;
  };
  if (!disassembly.seen.empty()) out += "\n";
  for (const SeenState& seen : disassembly.seen) {
    out += "seen     " + address24(seen.address) + " D=" + seenList(seen.d, 4) +
           " DBR=" + seenList(seen.dbr, 2) + "\n";
  }
  return out;
}

namespace {

// What the program file carries beside the program: the image line, and each
// region with its file, its range, its warnings, its labels and its data runs.
ir::ProgramFile programFileOf(const CartridgeDisassembly& disassembly) {
  ir::ProgramFile file;
  file.imageBytes = disassembly.imageBytes;
  file.map = mapName(disassembly.header.map);
  for (const RegionListing& region : disassembly.regions) {
    ir::ProgramRegion out;
    out.file = region.region.file;
    out.first = region.region.first;
    out.last = region.region.last;
    out.warnings = region.listing.warnings;
    for (const auto& [address, name] : region.listing.labels) out.labels.push_back({address, name});
    for (const Line& line : region.listing.lines) {
      if (!line.isCode && !line.data.empty()) out.data.push_back({line.address, line.data});
    }
    file.regions.push_back(std::move(out));
  }
  return file;
}

// What the sound program's file carries beside its nodes: the image line, and
// one region per run of uploaded addresses — two blocks that landed end to end
// are one run — with the listing's warnings on the first, and the labels and
// the data runs that lie within each.
ir::ProgramFile soundFileOf(const CartridgeDisassembly& disassembly) {
  if (!disassembly.sound) throw std::logic_error("no sound program was captured");
  const SoundProgram& sound = *disassembly.sound;
  ir::ProgramFile file;
  file.processor = ir::Processor::Spc700;
  file.imageBytes = disassembly.imageBytes;
  file.map = mapName(disassembly.header.map);
  std::vector<Range> ranges;
  for (const UploadBlock& block : sound.capture.blocks) {
    ranges.push_back(Range{.first = block.apuAddress,
                           .last = block.apuAddress + static_cast<Address>(block.bytes.size()) - 1u});
  }
  for (const Range& range : joined(ranges)) {
    ir::ProgramRegion out;
    out.file = sound.file;
    out.first = range.first;
    out.last = range.last;
    if (file.regions.empty()) out.warnings = sound.listing.warnings;
    for (const auto& [address, name] : sound.listing.labels) {
      if (address >= range.first && address <= range.last) out.labels.push_back({address, name});
    }
    for (const Line& line : sound.listing.lines) {
      if (line.isCode || line.data.empty()) continue;
      if (line.address >= range.first && line.address <= range.last) out.data.push_back({line.address, line.data});
    }
    file.regions.push_back(std::move(out));
  }
  return file;
}

bool writeFile(const std::filesystem::path& path, std::string_view text, std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary);
  if (!out) {
    error = "cannot write " + path.string();
    return false;
  }
  out << text;
  if (!out) {
    error = "cannot write " + path.string();
    return false;
  }
  return true;
}

// A file's bytes, or nothing when it cannot be read.
std::optional<std::string> readText(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

RenderInput renderInputOf(const CartridgeDisassembly& disassembly) {
  RenderInput input;
  input.board = disassembly.board;
  input.imageBytes = disassembly.imageBytes;
  for (const RegionListing& region : disassembly.regions) {
    input.regions.push_back(RenderRegion{.file = region.region.file,
                                         .first = region.region.first,
                                         .last = region.region.last,
                                         .listing = region.listing});
  }
  for (const HardwareAccess& access : disassembly.accesses) {
    input.accesses.push_back(
        RenderAccess{.site = access.site, .registerAddress = access.registerAddress, .name = access.name});
  }
  for (const SeenState& seen : disassembly.seen) {
    input.seen.push_back(RenderSeen{.address = seen.address, .d = seen.d});
  }
  for (const Routine& routine : disassembly.routines) {
    input.routines.push_back(RenderRoutine{.address = routine.address,
                                           .label = routine.label,
                                           .lines = routine.lines.size(),
                                           .bytes = routine.bytes,
                                           .calls = routine.calls,
                                           .reaches = routine.reaches,
                                           .through = routine.through});
  }
  for (const AssetFile& asset : disassembly.assets) {
    input.assets.push_back(RenderAsset{.file = asset.file,
                                       .classes = asset.classes,
                                       .also = asset.also,
                                       .kind = asset.kind,
                                       .registerAddress = asset.registerAddress,
                                       .first = asset.first,
                                       .bytes = asset.bytes.size()});
  }
  if (disassembly.sound) {
    RenderSound sound;
    sound.file = disassembly.sound->file;
    sound.entry = disassembly.sound->capture.entry;
    for (const UploadBlock& block : disassembly.sound->capture.blocks) {
      sound.blocks.push_back(
          RenderBlock{.apuAddress = block.apuAddress, .bytes = block.bytes.size(), .romOffset = block.romOffset});
    }
    sound.regions = soundFileOf(disassembly).regions;
    input.sound = std::move(sound);
  }
  return input;
}

std::string renderRegion(const RegionListing& region, const CartridgeDisassembly& disassembly) {
  const RenderInput input = renderInputOf(disassembly);
  for (const RenderRegion& candidate : input.regions) {
    if (candidate.file == region.region.file) return renderRegion(candidate, input, disassembly.program);
  }
  throw std::logic_error("the disassembly has no region " + region.region.file);
}

std::string renderSoundFile(const CartridgeDisassembly& disassembly) {
  if (!disassembly.sound) throw std::logic_error("no sound program was captured");
  return renderSoundFile(renderInputOf(disassembly), disassembly.program);
}

std::string renderProgramFile(const CartridgeDisassembly& disassembly) {
  return ir::renderProgram(disassembly.program, programFileOf(disassembly));
}

std::string renderSoundProgramFile(const CartridgeDisassembly& disassembly) {
  return ir::renderProgram(disassembly.program, soundFileOf(disassembly));
}

bool writeProject(const CartridgeDisassembly& disassembly, const std::filesystem::path& directory,
                  std::string& error, const ProgressSink& progress) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    error = "cannot create " + directory.string() + ": " + ec.message();
    return false;
  }
  // The program files are the first things under the directory; everything
  // after them is what the disassembly found beside the programs.
  if (!writeFile(directory / "program.snagir", renderProgramFile(disassembly), error)) return false;
  if (disassembly.sound && !writeFile(directory / "apu.snagir", renderSoundProgramFile(disassembly), error)) {
    return false;
  }
  if (!writeFile(directory / "project.snagifest", renderManifest(disassembly), error)) return false;
  if (disassembly.record) {
    if (progress) progress(Progress{.stage = "compressing the run's record", .spent = 0, .budget = 0});
    if (!writeRecord(*disassembly.record, disassembly.imageBytes, disassembly.header.checksum, directory, error)) {
      return false;
    }
  }
  for (const AssetFile& asset : disassembly.assets) {
    const std::string_view bytes(reinterpret_cast<const char*>(asset.written.data()), asset.written.size());
    if (!writeFile(directory / asset.file, bytes, error)) return false;
  }
  for (const PreviewFile& preview : disassembly.previews) {
    const std::string_view bytes(reinterpret_cast<const char*>(preview.written.data()), preview.written.size());
    if (!writeFile(directory / preview.file, bytes, error)) return false;
  }
  for (const SampleFile& sample : disassembly.samples) {
    const std::string_view bytes(reinterpret_cast<const char*>(sample.written.data()), sample.written.size());
    if (!writeFile(directory / sample.file, bytes, error)) return false;
  }
  return true;
}

std::optional<CartridgeRequest> treeRequest(std::span<const std::uint8_t> rom, const std::filesystem::path& directory,
                                            bool& found, std::string& error, const ProgressSink& progress,
                                            TreeRecords records) {
  CartridgeRequest request;
  request.rom = rom;
  // A lifted file the manifest names is read from the tree as it lies, for a
  // disassembly without a run to take a sheet's depth and palette and a
  // table's unit from.
  request.readFile = [directory](const std::string& file) { return readText(directory / file); };
  // The records under `runs/`, read after the manifest and whether or not the
  // directory holds one.
  const auto withRecords = [&](CartridgeRequest& made) -> std::optional<CartridgeRequest> {
    if (records == TreeRecords::Checked) {
      if (!checkRecords(directory, rom, error)) return std::nullopt;
      return std::move(made);
    }
    std::optional<FoldedRecords> read = readRecords(directory, rom, error, progress);
    if (!read) return std::nullopt;
    if (!read->heads.empty()) made.records = std::make_shared<const FoldedRecords>(std::move(*read));
    return std::move(made);
  };
  const std::filesystem::path manifestPath = directory / "project.snagifest";
  const std::optional<std::string> manifestText = readText(manifestPath);
  found = manifestText.has_value();
  if (!found) return withRecords(request);
  std::string why;
  const std::optional<ManifestInput> input = parseManifest(*manifestText, why);
  if (!input) {
    error = manifestPath.string() + ": " + why;
    return std::nullopt;
  }
  const std::string mismatch = manifestMismatch(*input, rom);
  if (!mismatch.empty()) {
    error = manifestPath.string() + ": " + mismatch;
    return std::nullopt;
  }
  request.entries = input->entries;
  request.regions = input->regions;
  request.reached = input->reached;
  request.ran = input->ran;
  request.moved = input->moved;
  request.assets = input->assets;
  request.derived = input->derived;
  return withRecords(request);
}

}  // namespace snaggletooth::disasm
