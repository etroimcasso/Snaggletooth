// A content's byte origins held as bytes over a table of origin sets
// (`rom/rom_byte_origins.h`).
//
// Held here: the runs added are the runs read back, of every form — runs that
// continue one another held once, a run that breaks a step or repeats the run
// before it held on its own, and every set that is not one plain image
// interval named from the table; only those sets enter the table; equal runs
// over one table are equal bytes and other runs are not; runs written over
// another table are the same runs; a byte-by-byte copy is one segment; and a
// table standing on a base answers the base's sets and holds only its own.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "gtest/gtest.h"
#include "ir/ir_provenance.h"
#include "rom/rom_byte_origins.h"
#include "rom/rom_observe.h"

namespace snaggletooth::disasm {
namespace {

ir::OriginSet plainSet(std::size_t first, std::size_t last) {
  return ir::OriginSet{.image = {ir::OriginInterval{.first = first, .last = last}},
                       .registers = {},
                       .save = false,
                       .approximate = false};
}

ir::OriginSet registersSet() {
  return ir::OriginSet{.image = {}, .registers = {0x4214}, .save = false, .approximate = false};
}

ir::OriginSet saveSet() { return ir::OriginSet{.image = {}, .registers = {}, .save = true, .approximate = false}; }

ir::OriginSet approximateSet() {
  return ir::OriginSet{.image = {ir::OriginInterval{.first = 0x500, .last = 0x5FF}},
                       .registers = {},
                       .save = false,
                       .approximate = true};
}

ir::OriginSet threeIntervals() {
  return ir::OriginSet{.image = {ir::OriginInterval{.first = 0x600, .last = 0x601},
                                 ir::OriginInterval{.first = 0x610, .last = 0x610},
                                 ir::OriginInterval{.first = 0x620, .last = 0x623}},
                       .registers = {},
                       .save = false,
                       .approximate = false};
}

// Runs of every form, in order: three one-byte runs whose intervals step up by
// one, a run that breaks that step, two two-byte runs whose intervals step down
// by two, a lone plain interval, a run equal to the run before it, the empty
// set, registers alone, the save, an approximate set and a set of three
// intervals. Ten segments: the two progressions, then each run after them.
std::vector<ContentOrigin> everyForm() {
  return {ContentOrigin{.bytes = 1, .origin = plainSet(0x100, 0x100)},
          ContentOrigin{.bytes = 1, .origin = plainSet(0x101, 0x101)},
          ContentOrigin{.bytes = 1, .origin = plainSet(0x102, 0x102)},
          ContentOrigin{.bytes = 1, .origin = plainSet(0x110, 0x110)},
          ContentOrigin{.bytes = 2, .origin = plainSet(0x220, 0x221)},
          ContentOrigin{.bytes = 2, .origin = plainSet(0x21E, 0x21F)},
          ContentOrigin{.bytes = 4, .origin = plainSet(0x400, 0x403)},
          ContentOrigin{.bytes = 4, .origin = plainSet(0x400, 0x403)},
          ContentOrigin{.bytes = 3, .origin = {}},
          ContentOrigin{.bytes = 1, .origin = registersSet()},
          ContentOrigin{.bytes = 1, .origin = saveSet()},
          ContentOrigin{.bytes = 2, .origin = approximateSet()},
          ContentOrigin{.bytes = 1, .origin = threeIntervals()}};
}

ByteOrigins added(const std::vector<ContentOrigin>& runs, OriginTable& table) {
  ByteOrigins out;
  for (const ContentOrigin& run : runs) out.add(run.bytes, run.origin, table);
  return out;
}

TEST(RomByteOrigins, TheRunsAddedAreTheRunsDecoded) {
  OriginTable table;
  const std::vector<ContentOrigin> runs = everyForm();
  const ByteOrigins origins = added(runs, table);
  EXPECT_EQ(origins.decoded(table), runs);
  EXPECT_EQ(origins.runs(), 13u);
  EXPECT_EQ(origins.bytes(), 24u);
  EXPECT_EQ(origins.segments(), 10u);
  EXPECT_FALSE(origins.empty());
  EXPECT_TRUE(ByteOrigins{}.empty());

  // `each` gives the same runs in the same order.
  std::vector<ContentOrigin> seen;
  origins.each(table, [&](std::uint32_t bytes, const ir::OriginSet& set) {
    seen.push_back(ContentOrigin{.bytes = bytes, .origin = set});
  });
  EXPECT_EQ(seen, runs);
}

TEST(RomByteOrigins, OnlySetsThatAreNotOnePlainIntervalEnterTheTable) {
  OriginTable table;
  const ByteOrigins origins = added(everyForm(), table);
  ASSERT_FALSE(origins.empty());
  // The empty set, then the four sets that are not one plain interval.
  EXPECT_EQ(table.size(), 5u);
  EXPECT_EQ(table.own(), 5u);
  EXPECT_EQ(table.find(ir::OriginSet{}), std::optional<OriginIndex>(kEmptyOrigin));
  for (const ir::OriginSet& set : {registersSet(), saveSet(), approximateSet(), threeIntervals()}) {
    const std::optional<OriginIndex> index = table.find(set);
    ASSERT_TRUE(index.has_value());
    EXPECT_EQ(table.of(*index), set);
  }
  EXPECT_FALSE(table.find(plainSet(0x100, 0x100)).has_value());
  EXPECT_FALSE(table.find(plainSet(0x400, 0x403)).has_value());
}

TEST(RomByteOrigins, TheSameRunsAreTheSameBytesAndOtherRunsAreNot) {
  OriginTable table;
  const ByteOrigins first = added(everyForm(), table);
  const ByteOrigins again = added(everyForm(), table);
  EXPECT_TRUE(first == again);
  EXPECT_TRUE(same(first, table, again, table));

  // Two runs of one byte each are not one run of two.
  const ByteOrigins two = added({ContentOrigin{.bytes = 1, .origin = {}}, ContentOrigin{.bytes = 1, .origin = {}}},
                                table);
  const ByteOrigins one = added({ContentOrigin{.bytes = 2, .origin = {}}}, table);
  EXPECT_EQ(two.bytes(), one.bytes());
  EXPECT_FALSE(two == one);
  EXPECT_FALSE(same(two, table, one, table));
}

TEST(RomByteOrigins, RunsWrittenOverAnotherTableAreTheSameRuns) {
  OriginTable table;
  const ByteOrigins origins = added(everyForm(), table);
  // A table that already holds other sets, so every set lands at another index.
  OriginTable into;
  ASSERT_EQ(into.intern(plainSet(0x700, 0x700)), 1u);
  ASSERT_EQ(into.intern(ir::OriginSet{.image = {}, .registers = {0x2137}, .save = false, .approximate = false}), 2u);
  ByteOrigins written = origins.over(table, into);
  EXPECT_EQ(written.decoded(into), everyForm());
  EXPECT_EQ(written.segments(), origins.segments());
  EXPECT_TRUE(same(origins, table, written, into));
  EXPECT_EQ(into.size(), 7u);
  EXPECT_TRUE(into.find(threeIntervals()).has_value());

  written.add(1, {}, into);
  EXPECT_FALSE(same(origins, table, written, into));
}

TEST(RomByteOrigins, ABytewiseCopyIsOneSegment) {
  OriginTable table;
  std::vector<ContentOrigin> runs;
  for (std::size_t i = 0; i < 544; ++i) {
    runs.push_back(ContentOrigin{.bytes = 1, .origin = plainSet(0x2000 + i, 0x2000 + i)});
  }
  const ByteOrigins origins = added(runs, table);
  EXPECT_EQ(origins.segments(), 1u);
  EXPECT_EQ(origins.runs(), 544u);
  EXPECT_EQ(origins.bytes(), 544u);
  EXPECT_EQ(origins.decoded(table), runs);
  EXPECT_EQ(table.size(), 1u);
}

TEST(RomByteOrigins, ATableOnABaseAnswersTheBasesSetsAndHoldsOnlyItsOwn) {
  // A base of three sets: the empty set, registers alone and the save.
  const auto base = std::make_shared<OriginTable>();
  ASSERT_EQ(base->intern(registersSet()), 1u);
  ASSERT_EQ(base->intern(saveSet()), 2u);
  OriginTable table(base);
  EXPECT_EQ(table.size(), 3u);
  EXPECT_EQ(table.own(), 0u);
  EXPECT_EQ(table.base().get(), base.get());
  EXPECT_EQ(table.of(1), registersSet());
  EXPECT_EQ(table.of(2), saveSet());

  // A base set answers the base's index and adds nothing; a new set lands
  // first past the base, in this table alone.
  EXPECT_EQ(table.intern(saveSet()), 2u);
  EXPECT_EQ(table.own(), 0u);
  EXPECT_EQ(table.intern(threeIntervals()), 3u);
  EXPECT_EQ(table.size(), 4u);
  EXPECT_EQ(table.own(), 1u);
  EXPECT_EQ(table.find(registersSet()), std::optional<OriginIndex>(1u));
  EXPECT_EQ(table.find(threeIntervals()), std::optional<OriginIndex>(3u));
  EXPECT_EQ(table.of(3), threeIntervals());
  EXPECT_EQ(base->size(), 3u);
  EXPECT_FALSE(base->find(threeIntervals()).has_value());

  // Equal to a table that interned the same sets with no base.
  OriginTable flat;
  ASSERT_EQ(flat.intern(registersSet()), 1u);
  ASSERT_EQ(flat.intern(saveSet()), 2u);
  ASSERT_EQ(flat.intern(threeIntervals()), 3u);
  EXPECT_TRUE(table == flat);
  ASSERT_EQ(flat.intern(approximateSet()), 4u);
  EXPECT_FALSE(table == flat);

  // Runs added over the base read the same over the table standing on it, and
  // runs added over the table naming the base's sets are the same runs.
  const std::vector<ContentOrigin> runs = {ContentOrigin{.bytes = 2, .origin = registersSet()},
                                           ContentOrigin{.bytes = 1, .origin = saveSet()}};
  const ByteOrigins onBase = added(runs, *base);
  EXPECT_EQ(onBase.decoded(table), runs);
  const ByteOrigins onTable = added(runs, table);
  EXPECT_TRUE(onTable == onBase);
  EXPECT_TRUE(same(onBase, *base, onTable, table));
  EXPECT_EQ(table.own(), 1u);
}

}  // namespace
}  // namespace snaggletooth::disasm
