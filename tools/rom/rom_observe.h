#pragma once

// The run as oracle: the cartridge booted on the machine and watched, one
// instruction at a time, for the jumps the bytes alone cannot follow.
//
// A trace names a target only when the instruction names it. Four forms do not:
// `JMP (!abs)`, `JMP (!abs,X)`, `JML [!abs]` and `JSR (!abs,X)` take their
// destination from a pointer in memory, and a cartridge whose dispatch runs
// through one of them is a wall to the trace — everything past it is data until
// a person supplies the destinations. A run knows them. Every time the machine is
// about to execute one of those four, the pointer it is about to read is read
// first, the way the CPU reads it, and the target is recorded with the mode the
// instruction carries in. Those targets are entries: the disassembler traces from
// them exactly as it traces from a vector or from an entry a person added.
//
// Nothing is inferred from where the CPU landed. The pointer is read before the
// step, and the landing only confirms it — a step that services an interrupt
// instead lands in the handler, and records nothing; the instruction runs later,
// and is seen then.
//
// The same run watches the transfer engines. Every byte a general-purpose DMA
// or an HDMA channel moves crosses the bus in the engine's name, and the run
// records where each range of them came from, where it went, how many there
// were and which instruction started it — the transfers a cartridge sets up from
// pointers, which the bytes alone never name a source for. Where a range's
// bytes went on the other side of a video data port — which words of VRAM,
// which palette entries, which bytes of OAM — is what the machine reports
// for every write through the port, and the run keeps each range's extent
// and reads, at the first frame the PPU draws after the range closed, what
// the screen mode and the bases then say the memory was: a layer's map, a
// name base, the sprite tiles, or nothing; a run that ends before a frame is
// drawn says so. With the areas it keeps what a lifted file's editable form
// needs and the areas alone do not say: the color depth of the tile areas
// a landing lies in, the palette as it stood at the frame the landing was
// read at, and the transfer unit an HDMA channel walked a table under.
//
// The same run lifts every instruction the CPU executes from the bytes it
// fetched — wherever they lay: the image through any mirror, work RAM, a byte
// the program rewrote — and holds that node to the machine through the
// differential's own check (`ir/ir_lockstep.h`), so every fact the run computes
// from a node is a fact the machine agreed with. From those nodes the run sees
// two more things. Every place the CPU arrived that the instruction before did
// not name — a return to an address the code itself put on the stack, an `RTI`
// into flow the bytes do not carry — is a landing, recorded with the mode the
// CPU arrived in, and the trace starts from it exactly as it starts from a
// reached target. And at every site in the image the run executed, the values
// the direct register and the data bank held are recorded, which is what the
// run saw against what every path proves.
//
// Beside the interpreter runs its shadow (`ir/ir_provenance.h`): every value
// carries the image offsets it was computed from, work RAM keeps the origin
// and the last writer of every byte, and the engines' and the port's moves
// keep the shadow current. So a range an engine carries out of work RAM — the
// tiles a routine decompressed, the sprite table a frame assembled — names the
// image bytes it was built from and the routine that built it; a buffer the
// CPU carries out itself, a store at a time, is such a range too; and a
// sequence of stores the CPU made to a data register from consecutive image
// bytes is recorded as the stream it is, with the run of image bytes its
// carrier read as the file it is lifted as. The bytes an extent of work RAM
// was carried out with are kept too, once per distinct content, with where
// they landed — which is what a preview of a source the run cannot turn back
// into an editable file is made from.
//
// The sound CPU is held to the same check. The audio machine reports every
// access the sound CPU makes and every instruction boundary it crosses; at
// each boundary the run decodes the instruction about to run from the bytes at
// the program counter, lifts it, and at the boundary after holds that node to
// what the machine did between them — the upload stub's instructions and the
// driver's alike, whatever the bytes came from. From the same accesses the run
// keeps a copy of the DSP's register file — every write through `$F2` and
// `$F3` — and at each key-on reads, for every voice named, the sample the DSP
// is about to play: the directory entry the voice's source number selects,
// and the blocks from its start to the first carrying the end flag. Those
// samples, each once with how many key-ons named it, are what a listening
// copy is written from.
//
// A run sees what it exercised. A host that must not wait for any of this binds a
// `BufferedRun` (`rom/rom_buffered_run.h`), whose observers copy and whose
// watching runs on threads of its own. Left alone, a cartridge reaches its title
// and its attract mode; with a recorded run replayed into its controller ports it
// reaches what a player does, and the trace follows.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "cpu65816/cpu65816_disasm.h"
#include "disasm/disasm.h"
#include "ir/ir_provenance.h"
#include "rom/input_script.h"
#include "rom/progress.h"
#include "rom/rom_byte_origins.h"

namespace snaggletooth {
class Snes;
}  // namespace snaggletooth

namespace snaggletooth::disasm {

// One destination a run saw an indirect jump or call take: where it landed, in
// the bank the CPU arrived in — the disassembler places it to trace from it and
// to name it — the mode it arrived in, and the instruction that took it, as the
// tree places it. `call` says which of the four forms it was — a call's target
// is a routine, a jump's a location.
struct ReachedTarget {
  Address target = 0;
  Cpu65816Mode mode;
  Address site = 0;
  bool call = false;
  // The label the target carries in the tree: a vector's or a person's entry's
  // name for the address; otherwise `sub_` and its address when anything that
  // reaches it calls it — a sighting of a call, a derived call or a call the
  // trace decoded — and `loc_` and its address when nothing does. Empty as the
  // run reports it; the disassembler fills it in.
  std::string name;
  friend bool operator==(const ReachedTarget&, const ReachedTarget&) = default;
};

// Two sightings are the same when the same site reached the same target under
// the same mode; what it was called is not part of what was seen.
[[nodiscard]] bool sameSighting(const ReachedTarget& a, const ReachedTarget& b);

// What a range of bytes was to the engine that moved it: a general-purpose
// transfer; an HDMA channel's table, read as the frame walked it — the line
// counts, a direct table's inline values, an indirect table's pointers; or the
// block an indirect entry pointed at. The last four are not an engine's: they
// name a lifted file whose bytes the CPU carried to a data register itself,
// one store at a time (`Stream`), the image source of a range a routine built
// in work RAM before an engine carried it (`Staged`), a range the code proves
// a channel was set up to carry that no run has moved (`Proven`,
// `rom_facts.h`), or the image bytes a routine read when the toolkit ran it
// for an entry the run did not select (`Enumerated`); no range an engine moved
// is ever of those kinds.
enum class MovedKind : std::uint8_t { Dma, Table, Indirect, Stream, Staged, Proven, Enumerated };

// A kind as a manifest names it: `dma`, `table`, `indirect`, `stream`,
// `staged`, `proven`, `enumerated`.
[[nodiscard]] std::string_view movedKindName(MovedKind kind);

// How the memory address moved from one byte to the next, as the channel's
// `DMAP` said: up, down, or not at all — a fill from one byte, which is not a
// range of anything. A table and an indirect block always step up.
enum class MovedStep : std::uint8_t { Increment, Decrement, Fixed };

// A step as a manifest names it: `increment`, `decrement`, `fixed`.
[[nodiscard]] std::string_view movedStepName(MovedStep step);

// One contiguous range of bytes one channel moved under one trigger, as the
// engine performed it. `site` is the instruction that started it: the write to
// `MDMAEN` for a general-purpose transfer, the write to `HDMAEN` that enabled
// the channel for a table and its blocks. `registerAddress` is the B-bus
// register the channel's `BBAD` named, with its name and class where the
// address has one; a pattern that reaches a second register is implied by the
// count. `memory` is the A-bus address the range began at and `bytes` how many
// followed it under `step`. `times` is how many sightings of exactly this range
// the run made — a sprite table sent every frame is one range, seen once a frame.
struct MovedRange {
  Address site = 0;
  std::uint8_t channel = 0;
  bool toRegister = true;  // memory to the register; false for a read back into memory
  Address registerAddress = 0;
  std::string_view registerName;  // empty when no register has the address
  std::optional<RegisterClass> registerClass;
  Address memory = 0;
  MovedStep step = MovedStep::Increment;
  std::uint32_t bytes = 0;
  MovedKind kind = MovedKind::Dma;
  std::uint32_t times = 1;
  friend bool operator==(const MovedRange&, const MovedRange&) = default;
};

// Two sightings are the same range when every field but the count agrees.
[[nodiscard]] bool sameRange(const MovedRange& a, const MovedRange& b);

// The lowest address a range covered: its memory address, or for a range read
// downward the address its last byte came from.
[[nodiscard]] Address extentStart(const MovedRange& range);

// The order ranges are reported and written in: by site, then channel, then
// memory address, then kind, then the longer first — so a table's blocks follow
// the table, and a walk the run's end cut short follows the whole one.
[[nodiscard]] bool rangeBefore(const MovedRange& a, const MovedRange& b);

// One place the CPU arrived that the instruction before it did not name: a
// return to an address the code itself put on the stack, an `RTI` into flow the
// bytes do not carry — any successor the node does not name that the four
// indirect forms do not cover. `target` is where it arrived, in the bank the CPU
// arrived in — the disassembler places it to trace from it — and `site` the
// instruction that took it, as the tree places it; `mode` is the mode the CPU
// arrived in. A landing outside the image is a note, not a landing. The
// name is given as a reached target's is; a landing itself calls nothing, so it
// is `loc_` and the address unless something else calls the address or an entry
// names it. Empty as the run reports it; the disassembler fills it in.
struct Landing {
  Address target = 0;
  Cpu65816Mode mode;
  Address site = 0;
  std::string name;
  friend bool operator==(const Landing&, const Landing&) = default;
};

// Two landings are the same when the same site arrived at the same target under
// the same mode.
[[nodiscard]] bool sameLanding(const Landing& a, const Landing& b);

// The values the run saw at one site in the image, before the instruction
// there ran: every direct register and every data bank, each set in ascending
// order. A site the run executed under one direct register has one value.
struct SeenState {
  Address address = 0;
  std::vector<std::uint16_t> d;
  std::vector<std::uint8_t> dbr;
  friend bool operator==(const SeenState&, const SeenState&) = default;
};

// One writer of a staged range's bytes — an instruction, as the tree places it,
// or the trigger of an engine — with how many of the range's bytes it wrote,
// over every sighting, the origin of those bytes together, and their sources:
// the runs of image bytes the writer's invocations read that hold the origin
// (`ir/ir_provenance.h`), ascending, no two touching. Bytes nothing wrote since
// power-on are counted under a writer that is `unwritten`.
struct StagedWriter {
  ir::Writer writer;
  bool unwritten = false;
  std::uint64_t bytes = 0;
  ir::OriginSet origin;
  std::vector<ir::OriginInterval> sources;
  friend bool operator==(const StagedWriter&, const StagedWriter&) = default;
};

// The video memory a data port reaches: `VMDATAL`/`VMDATAH` VRAM, `CGDATA`
// the palette, `OAMDATA` the sprite table.
enum class PortMemory : std::uint8_t { Vram, Cgram, Oam };

// What the PPU used a stretch of video memory as, one bit per area, as the
// screen mode and the bases said at the first frame the PPU drew after a
// landing: a layer's screen (its one, two or four screens of a thousand
// words), a layer's name base (the eight, sixteen or thirty-two thousand words
// its thousand tiles take at the layer's color depth in that mode), the
// sprite tiles (four thousand words at the base and four thousand after the
// gap), the whole of VRAM under Mode 7, where the map and the tiles are
// interleaved; and, for the other two memories, the palette and the sprite
// table, which depend on no base.
constexpr std::uint16_t kAreaTilemap1 = 1u << 0;
constexpr std::uint16_t kAreaTilemap2 = 1u << 1;
constexpr std::uint16_t kAreaTilemap3 = 1u << 2;
constexpr std::uint16_t kAreaTilemap4 = 1u << 3;
constexpr std::uint16_t kAreaTiles1 = 1u << 4;
constexpr std::uint16_t kAreaTiles2 = 1u << 5;
constexpr std::uint16_t kAreaTiles3 = 1u << 6;
constexpr std::uint16_t kAreaTiles4 = 1u << 7;
constexpr std::uint16_t kAreaSprites = 1u << 8;
constexpr std::uint16_t kAreaMode7 = 1u << 9;
constexpr std::uint16_t kAreaPalette = 1u << 10;
constexpr std::uint16_t kAreaOam = 1u << 11;
constexpr std::uint16_t kAreaTilemaps = kAreaTilemap1 | kAreaTilemap2 | kAreaTilemap3 | kAreaTilemap4;
constexpr std::uint16_t kAreaTiles = kAreaTiles1 | kAreaTiles2 | kAreaTiles3 | kAreaTiles4 | kAreaSprites;

// The color depths a landing's tile areas were read at, one bit each: a
// layer's name base at the layer's depth in the mode, the sprite tiles at
// four bits a pixel, the whole of VRAM under Mode 7 at eight.
constexpr std::uint8_t kDepth2 = 1u << 0;
constexpr std::uint8_t kDepth4 = 1u << 1;
constexpr std::uint8_t kDepth8 = 1u << 2;

// Where the bytes of a range or a stream went on the other side of the port:
// the memory, the lowest and the highest address the port put a byte at — a
// VRAM word, a palette word, an OAM byte — what the PPU used that memory as,
// and at what depth. A VRAM landing is read at the first frame the PPU drew
// after its bytes landed — bytes that land after a reading are read at the
// next drawn frame, and the areas and the depths are the union — so `shown`
// is false for a landing no frame was drawn after, and `areas` is then
// nothing; a palette or OAM landing is read as it lands. `areas` empty with
// `shown` set is a stretch of VRAM no base reaches. `depths` is a bit per
// depth the landing's tile areas were read at (`kDepth2`, `kDepth4`,
// `kDepth8`), and `palette` names, among `RunObservation::palettes`, the
// palette RAM as it stood at the first drawn frame a VRAM landing was read
// at — nothing for a landing no frame drew, and for the palette and the
// sprite table, which no palette colors.
struct PortLanding {
  PortMemory memory = PortMemory::Vram;
  std::uint16_t lowest = 0;
  std::uint16_t highest = 0;
  bool shown = false;
  std::uint16_t areas = 0;
  std::uint8_t depths = 0;
  std::optional<std::size_t> palette;
  friend bool operator==(const PortLanding&, const PortLanding&) = default;
};

// The areas as a manifest writes them: the names joined by `+`, `none` for a
// shown landing in no area, `unshown` for one no frame drew.
[[nodiscard]] std::string areaText(const PortLanding& landing);

// The one depth a landing's tile areas share — 2, 4 or 8 — or nothing when
// they were read at two depths or the landing lies in no tile area.
[[nodiscard]] std::optional<unsigned> landingDepth(const PortLanding& landing);

// The depth as a manifest writes it: `2`, `4`, `8` or `none`.
[[nodiscard]] std::string depthText(const PortLanding& landing);

// The bytes an extent of work RAM held when it was carried out, once per
// distinct content: the bytes in address order, the origin of those bytes
// together as the shadow held it at the carry — the image bytes they were
// built from, which names the source file the content is a preview of — the
// class of the register they went to and what the carry was to the engine — a
// transfer, a table, an indirect block, or the CPU's own stores (`Stream`) —
// where they landed on the other side of the port, read as a range's landing
// is, for a table, the unit and the form the engine walked it under, the
// origin of each of its bytes on its own — as runs of consecutive bytes with
// one origin, in address order, held as `ByteOrigins` over the observation's
// `origins`, which is what says how much of the content each source supplied
// and how much the routine made itself — and the carry's
// place in the run's order of carries, from zero, so contents from several
// extents can be put in the order the run first carried each. A buffer a
// decoder fills twice from one source is two contents; a table the engine
// walks every frame from one buffer is one.
struct ContentOrigin {
  std::uint32_t bytes = 0;
  ir::OriginSet origin;  // empty for bytes with no image origin: cleared, computed, read from a register
  friend bool operator==(const ContentOrigin&, const ContentOrigin&) = default;
};

struct CarriedContent {
  std::vector<std::uint8_t> bytes;
  ir::OriginSet origin;
  RegisterClass cls = RegisterClass::Display;
  MovedKind kind = MovedKind::Dma;
  std::optional<PortLanding> landing;
  unsigned unit = 1;
  bool indirect = false;
  ByteOrigins byteOrigins;
  std::uint32_t order = 0;
};

// Two contents are the same when the same bytes went to the same class the
// same way, under the same unit and form for a table.
[[nodiscard]] bool sameContent(const CarriedContent& a, const CarriedContent& b);

// A hash of what `sameContent` compares — the bytes, the class, the kind, the
// unit and the form — so two contents that are the same hash alike.
[[nodiscard]] std::size_t contentHash(const CarriedContent& content) noexcept;

// Contents by address, two that are the same (`sameContent`) one member: what
// finds whether an extent already holds a content in one lookup. The set
// owns none of them; each must outlive its place in the set.
struct ContentHash {
  std::size_t operator()(const CarriedContent* content) const noexcept { return contentHash(*content); }
};
struct ContentEqual {
  bool operator()(const CarriedContent* a, const CarriedContent* b) const { return sameContent(*a, *b); }
};
using ContentSet = std::unordered_set<const CarriedContent*, ContentHash, ContentEqual>;

// One extent of work RAM carried to a register — by an engine, or by the CPU
// a store at a time — and where its bytes came from: the lowest address and
// the count, the origin of every byte together over every sighting of every
// range and stream with that extent, the writers, most bytes first, and the
// contents the extent was carried out with, in the order the run first
// carried each, each content made once and shared by handle: a copy of a
// range, an observation or a fold copies the handles. An extent whose origin
// is empty was built from constants alone.
struct StagedRange {
  Address memory = 0;
  std::uint32_t bytes = 0;
  ir::OriginSet origin;
  std::vector<StagedWriter> writers;
  std::vector<std::shared_ptr<const CarriedContent>> contents;
};

// Two staged ranges are the same extent when they begin at the same address
// and run for the same count.
[[nodiscard]] bool sameExtent(const StagedRange& a, const StagedRange& b);

// Whether two lists of staged extents are the same, field for field, each
// content's byte origins compared run for run through the tables they name.
[[nodiscard]] bool sameStaged(const std::vector<StagedRange>& a, const OriginTable& ta,
                              const std::vector<StagedRange>& b, const OriginTable& tb);

// A port address as a manifest writes it: four hexadecimal digits for a VRAM
// word, two for a palette word, three for an OAM byte.
[[nodiscard]] std::string portAddressText(PortMemory memory, std::uint16_t address);

// One landing of one range the engines moved: the fields that identify the
// range — its `moved` line's site, channel, memory address, count and kind —
// the landing, and how many sightings of exactly this landing the run made. A
// range sent to two places is two landings.
struct LandedRange {
  Address site = 0;
  std::uint8_t channel = 0;
  Address memory = 0;
  std::uint32_t bytes = 0;
  MovedKind kind = MovedKind::Dma;
  PortLanding landing;
  std::uint32_t times = 1;
  friend bool operator==(const LandedRange&, const LandedRange&) = default;
};

// The order landings are reported and written in: their ranges' order, then
// by memory, lowest address, highest address, what the memory was used as,
// and the depth.
[[nodiscard]] bool landedBefore(const LandedRange& a, const LandedRange& b);

// How the HDMA engine read one table or indirect block: the fields that
// identify the range — its `moved` line's site, channel, memory address,
// count and kind — the bytes one line of the table transfers, as the
// channel's `DMAP` pattern said at the walk (patterns 0 → 1, 1 and 2 → 2, 3
// through 5 → 4, 6 → 2, 7 → 4), whether the entries carry pointers rather
// than their data, and how many sightings of exactly this walk the run made.
// The two are what a table's bytes do not carry, and what its text form
// states on its first line.
struct WalkedRange {
  Address site = 0;
  std::uint8_t channel = 0;
  Address memory = 0;
  std::uint32_t bytes = 0;
  MovedKind kind = MovedKind::Table;
  unsigned unit = 1;
  bool indirect = false;
  std::uint32_t times = 1;
  friend bool operator==(const WalkedRange&, const WalkedRange&) = default;
};

// The bytes one line of an HDMA table transfers under a `DMAP` transfer
// pattern, 0 through 7.
[[nodiscard]] unsigned hdmaUnitOf(std::uint8_t pattern);

// The order walks are reported and written in: their ranges' order, then by
// unit, then direct before indirect.
[[nodiscard]] bool walkedBefore(const WalkedRange& a, const WalkedRange& b);

// A stream the CPU carried a byte at a time: consecutive stores to one data
// register — `VMDATAL`/`VMDATAH` as one, `CGDATA`, `OAMDATA`, the audio ports
// in pairs — of consecutive bytes, made at one site or by instructions one
// after another. `site` is the first store's, as the tree places it;
// `registerAddress` is the register the stream names, with its name and class;
// `bytes` how many consecutive bytes were carried and `times` how many
// sightings of exactly this stream the run made. The bytes were one of two
// things. Loaded from work RAM and stored as they were, they are the buffer at
// `memory` — an extent among `RunObservation::staged`, exactly as if an engine
// had carried it, whose sources are what is lifted. Otherwise they are the
// image from `romOffset`, and `source` is the run holding the first among
// those the invocation that carried them read, followed out through its
// callers as a staged byte's source is (`ir/ir_provenance.h`): the file the
// stream is lifted as, which may be wider than the bytes carried. `landing`
// is where the bytes went on the other side of the port, absent for a stream
// to the audio ports; a stream seen again landing somewhere else is another
// stream, with its own count.
struct StreamedRange {
  Address site = 0;
  Address registerAddress = 0;
  std::string_view registerName;
  std::optional<RegisterClass> registerClass;
  std::size_t romOffset = 0;
  std::uint32_t bytes = 0;
  std::uint32_t times = 1;
  ir::OriginInterval source;
  std::optional<Address> memory;
  std::optional<PortLanding> landing;
  friend bool operator==(const StreamedRange&, const StreamedRange&) = default;
};

// Two streams are the same when every field but the count and the source agrees.
[[nodiscard]] bool sameStream(const StreamedRange& a, const StreamedRange& b);

// A register the toolkit sets when it runs a routine for each value its index
// can take.
enum class InputRegister : std::uint8_t { A, X, Y };

// A register as a manifest and a note name it: `A`, `X`, `Y`.
[[nodiscard]] std::string_view inputRegisterName(InputRegister reg);

// An input as a manifest and a note name it: `A`, `X` or `Y` for a register,
// `$7E:XXXX` or `$7F:XXXX` for a work-RAM address.
[[nodiscard]] std::string inputName(InputRegister reg, std::optional<Address> memory);

// The values a line names: sorted runs, `$lo-$hi` for consecutive values, `$lo-$hi/d` for three or more a step `d`
// apart, a value alone otherwise, joined by `,`; `$XX` at eight bits, `$XXXX` at sixteen, the step in decimal.
[[nodiscard]] std::string inputValuesText(unsigned bits, std::span<const std::uint32_t> values);

// One input of a routine: a register every path into it bounds, with the width
// the mode at the routine's entry gives it, or a work-RAM address it loads a
// value from and bounds, with the width of the load — 8 or 16 bits — and the
// values the paths admit, ascending, distinct, each below `1 << bits`.
struct EnumerationInput {
  InputRegister reg = InputRegister::X;
  unsigned bits = 8;
  std::vector<std::uint32_t> values;
  // A memory input: the work-RAM address the routine loads the value from, in
  // bank `$7E` or `$7F`, and `reg` is not read; nothing for a register input.
  std::optional<Address> memory;
};

// A routine a run is to run once for each value of each of its inputs: its
// address, as the tree places it, its label, and its inputs — the registers in
// the order A, X, Y, then the work-RAM addresses in address order and then
// width — only those with two values or more.
struct PlannedRoutine {
  Address address = 0;
  std::string label;
  std::vector<EnumerationInput> inputs;
};

// The routines to run, in address order, and for every byte of work RAM
// (`0x20000` entries, by work-RAM index) a bit per register class a recorded
// staged extent holding the byte went to, as `1u << class`: the classes a
// value's write of that byte can take. A routine with no input is not here;
// the note that says why is (`rom/rom_enumerate.h`).
struct EnumerationPlan {
  std::vector<PlannedRoutine> routines;
  std::vector<std::uint16_t> recordedClasses;
};

// One transfer a value's own frames started from work RAM, as its recorder saw it.
struct OwnCarry {
  RegisterClass cls = RegisterClass::Display;
  MovedKind kind = MovedKind::Dma;
  Address registerAddress = 0;
  Address site = 0;
  friend bool operator==(const OwnCarry&, const OwnCarry&) = default;
};

// One run of consecutive work-RAM bytes a routine wrote when the toolkit ran
// it, every byte of it under the same classes: the lowest address, in bank
// `$7E` or `$7F`, the count, the bytes as work RAM held them when the routine
// returned, the origin of every byte together, and the runs of image bytes
// those bytes were built from — read from the shadow exactly as a staged
// byte's sources are — ascending, no two touching. `classes` are the classes
// the recorded staged extents holding its bytes went to and those of the
// value's own transfers that carried them, ascending, each once; `carried` is
// every one of the value's own transfers that carried a byte of it, in the
// order the recorder closed them.
struct EnumeratedExtent {
  Address memory = 0;
  std::uint32_t bytes = 0;
  std::vector<std::uint8_t> values;
  ir::OriginSet origin;
  std::vector<ir::OriginInterval> sources;
  std::vector<RegisterClass> classes;
  std::vector<OwnCarry> carried;
  friend bool operator==(const EnumeratedExtent&, const EnumeratedExtent&) = default;
};

// One outcome of the toolkit's runs of a routine: the routine's address, the
// input it set and at what width, the values that built it — ascending,
// distinct; every one of them, entered from the same call, built these same
// extents field for field — the call the run entered the routine from, as the
// tree places it, and the extents, in address order.
struct EnumeratedRun {
  Address routine = 0;
  InputRegister reg = InputRegister::X;
  unsigned bits = 8;
  // The address it set, for a memory input.
  std::optional<Address> memory;
  std::vector<std::uint32_t> values;
  Address enteredFrom = 0;
  std::vector<EnumeratedExtent> extents;
  friend bool operator==(const EnumeratedRun&, const EnumeratedRun&) = default;
};

// One sample a key-on named: the address in the audio memory its first block
// lies at and the address the directory entry gives the DSP to continue from
// at the end flag — both read from the sample directory as the DSP reads
// them, at the write to `KON` — the sample's bytes from its first block to
// the first carrying the end flag, nine a block, as the audio memory held
// them then, and how many key-ons named exactly this sample. A driver that
// loads another sample over the same address names another sample.
struct KeyedSample {
  std::uint16_t start = 0;
  std::uint16_t loop = 0;
  std::vector<std::uint8_t> bytes;
  std::uint32_t times = 1;
  friend bool operator==(const KeyedSample&, const KeyedSample&) = default;
};

// Two samples are the same when they begin at the same address and hold the
// same bytes.
[[nodiscard]] bool sameSample(const KeyedSample& a, const KeyedSample& b);

// Everything one run recorded: the targets the indirect jumps took, in site
// order, then target order, each site/target/mode once; the ranges the engines
// moved, in `rangeBefore` order, each distinct range once with its count;
// where those ranges landed, in `landedBefore` order, each distinct landing
// once with its count; how each table was walked, in `walkedBefore` order,
// each distinct walk once with its count; the palette RAM as it stood at
// each drawn frame a landing was read at, each distinct palette once, which
// the landings name by index; the
// landings, in site order, then target order, each site/target/mode once; the
// values seen, in address order; the staged extents, in address order, then
// by count, with the table their byte origins name; the streams, in site order, then register, then where the bytes
// came from, then where they landed; the samples the key-ons named, in start
// order, then the shorter first, then by bytes, each distinct sample once
// with its count; and what
// the run beside the interpreter checked. `divergences` counts the steps on
// which the node lifted from the fetches disagreed with the machine — each site
// once in the notes, the interpreter realigned after — and is zero on every
// cartridge the lift is right for. The `spc700` counts are the sound CPU's
// under the same check: the instructions it executed and checked, the distinct
// nodes lifted — an address and its bytes — and the steps that disagreed.
// `originSets` is how many distinct origins the run interned, and `originCap`
// the cap above which one is widened. A run given a plan also answers the
// outcomes of the values it ran each planned routine for and kept, in routine
// address order, then register, then the first value of each, and counts the
// values: planned, run, returned, and returned having written only where the
// recorded run saw the routine write; `enumerationCycles` is the master cycles
// the runs spent together.
struct RunObservation {
  std::vector<ReachedTarget> reached;
  std::vector<MovedRange> moved;
  std::vector<LandedRange> landed;
  std::vector<WalkedRange> walked;
  std::vector<std::vector<std::uint8_t>> palettes;  // 512 bytes each: the 256 words of palette RAM
  std::vector<Landing> ran;
  std::vector<SeenState> seen;
  std::vector<StagedRange> staged;
  // The table the staged contents' byte origins name their sets in
  // (`rom/rom_byte_origins.h`): each set that is not one plain image interval
  // once, by index. A content's `byteOrigins` are read over this table.
  OriginTable origins;
  std::vector<StreamedRange> streamed;
  std::vector<KeyedSample> samples;
  std::uint64_t instructions = 0;  // steps the interpreter ran a node for and checked
  std::uint64_t interrupts = 0;    // hardware sequences run and checked
  std::size_t nodes = 0;           // distinct nodes lifted from fetches: an address, a mode, the bytes
  std::uint64_t divergences = 0;
  std::uint64_t spc700Instructions = 0;  // sound-CPU instructions run through a node and checked
  std::size_t spc700Nodes = 0;           // distinct sound-CPU nodes lifted: an address and its bytes
  std::uint64_t spc700Divergences = 0;
  std::size_t originSets = 0;
  std::size_t originCap = 0;
  std::vector<EnumeratedRun> enumerated;
  std::uint64_t variantsPlanned = 0;
  std::uint64_t variantsRun = 0;
  std::uint64_t variantsReturned = 0;
  std::uint64_t variantsConfined = 0;
  std::uint64_t enumerationCycles = 0;
  // Every field the same, the staged contents' byte origins compared run for
  // run through each observation's `origins`; the tables themselves are not
  // compared, since two observations holding the same runs may have interned
  // their sets in two orders.
  friend bool operator==(const RunObservation& a, const RunObservation& b);
};

// The run on a machine the host runs. Built over a machine at power-on, it sets
// the machine's bus, audio and instruction observers (`snes/snes.h`) and records,
// from the boundaries the machine reports, everything `observeRun` records; the
// host runs the machine as it likes in the meantime, with `step()` or `run()`,
// presents its own pads, and draws its own frames. The run is the same however
// the machine is driven: it rides the boundaries `step()` returns at, which the
// machine reports from `run()` as from `step()`, and a machine built with either
// thread keeps its batches.
//
//   Snes machine{SnesConfig{.rom = rom}};
//   disasm::ObservedRun run{machine, rom};
//   for (int second = 0; second < 60; ++second) machine.run(21'477'272u);  // the host's own loop
//   std::vector<std::string> notes;
//   const disasm::RunObservation seen = run.finish(notes);
//
// The constructor throws `std::logic_error` when the machine has run a master
// cycle, when it already has a bus, audio or instruction observer, or when the
// image holds no cartridge header. `rom` is the image the machine was built
// from, without a copier's header, and outlives the run; the machine is built
// with no `map` and no `saveRamBytes` of its own, so its board is the header's.
// From construction to `finish()` the host makes no call into the guest, sets
// none of the three observers, and resets the machine only through `reset()`.
class ObservedRun {
 public:
  ObservedRun(Snes& machine, std::span<const std::uint8_t> rom);
  // Clears the three observers when `finish()` was not called.
  ~ObservedRun();
  ObservedRun(const ObservedRun&) = delete;
  ObservedRun& operator=(const ObservedRun&) = delete;

  // Pulls the console's reset line (`Snes::reset()`) and takes the run through
  // it: every range open at the reset closes and is counted, the call stack the
  // shadow held ends there, and both interpreters take the registers the reset
  // left, so the run goes on checking every step after it.
  void reset();

  // How many times the beam has wrapped to line 0 since power-on: the frame a
  // host presents an input script's pads for, as `observeRun` does.
  [[nodiscard]] std::uint32_t frame() const noexcept;

  // What the run has closed so far, with the run left going: the ranges,
  // streams and contents that have closed and the landings a drawn frame has
  // read; a range, a stream or a landing still open is not in it. `notes` gains
  // the run's notes so far, the main CPU's in the order made and then the sound
  // CPU's in the order made.
  [[nodiscard]] RunObservation observation(std::vector<std::string>& notes) const;

  // Ends the run as `observeRun` ends one — every stream and range closes, what
  // the end cut short is counted, a landing no frame drew is unshown — clears
  // the three observers and answers the whole observation; `notes` gains the
  // notes as `observation` gives them. Called once.
  [[nodiscard]] RunObservation finish(std::vector<std::string>& notes);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  // `observeRun` runs the same `Impl` over a machine of its own, and a
  // `BufferedRun` over a state its threads keep current from its buffer.
  friend class BufferedRun;
  friend RunObservation observeRun(std::span<const std::uint8_t> rom, std::uint64_t masterCycles,
                                   const InputScript& input, std::vector<std::string>& notes,
                                   const ProgressSink& progress, const EnumerationPlan& plan,
                                   std::uint64_t firstInstructions, std::uint64_t firstDivergences);
};

// Boots `rom` on the machine and steps it for `masterCycles` of the master clock,
// recording every distinct target the four indirect forms took, every range
// the transfer engines moved, every landing the instructions did not name, the
// direct register and data bank at every site executed in the image, where
// every range carried out of work RAM came from, and every stream the CPU
// carried — with every executed instruction lifted from its fetches and checked
// against the machine, its shadow beside it. A site whose pointer lies where the run cannot read it — anything
// but the image and work RAM — is named once in `notes` and produces nothing;
// so is a site whose pointer did not match where the CPU then went, which the
// design does not expect and reports rather than hides. A range is recorded
// wherever its memory address lies: the engine addressed it, and nothing here
// needs to read it. A landing outside the image is named once in `notes` and
// not recorded: the tree has nothing to trace there. A step on which the lifted
// node disagreed with the machine is named once per site in `notes`, on
// either CPU; so is a sound-CPU step whose bytes do not decode as one
// instruction, or that did not fetch the instruction its program counter
// named, which is not checked; and so is a sample a key-on named whose
// blocks reach the end of the audio memory without an end flag, once per
// start address, which is not recorded.
//
// `input` is replayed into the controller ports as the run goes: at the start
// of every frame, counted from power-on, each port is given what the script
// holds for it there. An empty script leaves both ports empty.
//
// `progress`, when given, is told `running the cartridge` as the run begins
// and every tenth of a second of the master clock after, with the cycles
// spent against `masterCycles`, and once more as it ends (`rom/progress.h`).
[[nodiscard]] RunObservation observeRun(std::span<const std::uint8_t> rom,
                                        std::uint64_t masterCycles, const InputScript& input,
                                        std::vector<std::string>& notes,
                                        const ProgressSink& progress = {});

// The same run again, over the same image, cycles and script, carrying out
// `plan`: the run that runs each planned routine once for every value of each
// of its inputs. The run is deterministic, so it arrives at every instruction
// the first did; it checks that it did against the first run's instruction
// and divergence counts, `firstInstructions` and `firstDivergences`, and runs
// nothing when they differ. Its own findings are the first run's again: its
// notes are not repeated, and only `enumerated` and the counts are new.
//
// At the first instruction of a planned routine's first invocation the run
// keeps a copy of the machine and of the shadow. Over the whole run it keeps,
// for each planned routine, every byte of work RAM its frames wrote — its own
// and every deeper one's, a handler that interrupts them excluded, an engine's
// write while the routine's frames were live included — every register
// `$2100`-`$43FF` its frames wrote, and the cycles of its longest invocation.
// A routine an interrupt handler calls is followed the same way, inside the
// handler. A run a host plays (`BufferedRun::plan`) keeps the same for each
// planned routine and takes the copy at the routine's first entry after the
// plan reaches it.
//
// When the run is over, each value runs on a second machine restored from
// that copy with the register set to it, the rest of the machine as the run
// left it at the entry. A value is refused, with the reason in `notes`, when
// the routine does not return within 64 times its longest invocation and no
// less than one second of the master clock; when its frames write a byte of
// work RAM, or a register, the run never saw them write; or when the lifted
// instruction disagrees with the machine. A value that returns is kept with
// the extents it wrote, each with the image bytes it was built from. A byte it
// wrote takes the classes of the recorded staged extents holding its address
// (`EnumerationPlan::recordedClasses`) and of its own transfers from work RAM
// that carried it, and nothing else; the extents are the runs of written
// bytes with one class set, and a byte no class covers is scratch. Values of
// one input whose extents are equal field for field are one outcome. Once a
// routine's values have run, the scratch its kept values wrote is noted once:
// `enumerate <label>: <k> value(s) wrote <ranges>, extents the run never
// carried; not lifted`, the ranges as `$BB:XXXX` or `$BB:XXXX-$BB:XXXX` in
// address order.
//
// An empty plan is the run above: the overload above calls this one with an
// empty plan and zero counts. `progress` is told `running the cartridge again`
// as the run goes, as the first run's stage is told, and `enumerating`, a
// stage with no measure, once a value.
[[nodiscard]] RunObservation observeRun(std::span<const std::uint8_t> rom, std::uint64_t masterCycles,
                                        const InputScript& input, std::vector<std::string>& notes,
                                        const ProgressSink& progress, const EnumerationPlan& plan,
                                        std::uint64_t firstInstructions, std::uint64_t firstDivergences);

}  // namespace snaggletooth::disasm
