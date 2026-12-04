#pragma once

// The origin of each byte of a carried content (`rom/rom_observe.h`), held as
// bytes over a table of origin sets. A run's observation owns one
// `OriginTable`; each content's `ByteOrigins` names the sets it needs by their
// index there, and holds a set of one plain image interval itself.
//
//   OriginTable table;
//   ByteOrigins runs;
//   const ir::OriginSet blob{.image = {{.first = 0x2500, .last = 0x2507}}, .registers = {}, .save = false,
//                            .approximate = false};
//   runs.add(8, blob, table);              // eight bytes from one image interval, held inline
//   runs.add(24, ir::OriginSet{}, table);  // twenty-four with no image origin: index zero
//   runs.each(table, [](std::uint32_t bytes, const ir::OriginSet& set) { /* each run, in order */ });
//
// Runs added over one table are read over that table, or over a table that
// stands on it; `over` writes them over another.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "ir/ir_provenance.h"

namespace snaggletooth::disasm {

struct ContentOrigin;  // rom/rom_observe.h

// An origin set's place in an `OriginTable`, zero the empty set.
using OriginIndex = std::uint32_t;
constexpr OriginIndex kEmptyOrigin = 0;

// The sets a run's byte origins name, each once, by index: the sets that are
// not one plain image interval — the empty set at index zero, a set with
// registers, the save or the approximate mark, a set of several intervals —
// since a run of one plain interval carries its interval itself
// (`ByteOrigins`). A table may stand on a base: the indices below the base's
// count are the base's sets, this table holds only the sets interned past
// them, and the base is read and never changed. The table is the
// observation's (`RunObservation::origins`); a tree over a fold stands its
// table on the fold's (`observationOver`).
class OriginTable {
 public:
  OriginTable();
  explicit OriginTable(std::shared_ptr<const OriginTable> base);

  // The set's index, interned here when neither this table nor its base holds
  // it. The empty set is `kEmptyOrigin`.
  [[nodiscard]] OriginIndex intern(const ir::OriginSet& set);
  // The set's index, or nothing when neither this table nor its base holds it.
  [[nodiscard]] std::optional<OriginIndex> find(const ir::OriginSet& set) const;
  // The set at `index`, through the base for an index below its count.
  [[nodiscard]] const ir::OriginSet& of(OriginIndex index) const noexcept;
  // The base's count and this table's own.
  [[nodiscard]] std::size_t size() const noexcept;
  // The sets this table holds itself, past its base.
  [[nodiscard]] std::size_t own() const noexcept;
  [[nodiscard]] const std::shared_ptr<const OriginTable>& base() const noexcept;

  // The same sets at the same indices, the bases read through.
  friend bool operator==(const OriginTable& a, const OriginTable& b);

 private:
  std::shared_ptr<const OriginTable> base_;
  std::size_t first_ = 0;  // the index of this table's first own set: the base's count
  std::vector<ir::OriginSet> sets_;
  std::map<ir::OriginSet, OriginIndex> index_;
};

// The origin of each byte of a content, as runs of consecutive bytes with one
// origin in address order, held as bytes. A run whose set is one plain image
// interval — one interval, no register, not the save, not approximate — is
// held with its interval; runs that continue one another — one count of bytes
// each, intervals of one length, the start moved by one step from run to run
// — are held once, as the first run, the step and how many follow; any other
// run is held as its count of bytes and its set's index in the `OriginTable`
// the runs were added over. The bytes are a function of the runs, so two
// `ByteOrigins` over one table are equal under `==` exactly when they hold
// the same runs; `same` compares two over two tables.
class ByteOrigins {
 public:
  // Appends a run: `bytes` of them whose origin is `set`, interned in `table`
  // unless it is one plain image interval. A run with the set of the run
  // before it is a run of its own, as the record carries it.
  void add(std::uint32_t bytes, const ir::OriginSet& set, OriginTable& table);
  // Every run in order, as `f(bytes, set)`: a set of one plain interval
  // computed from its run, any other read from `table`, which is the table
  // the runs were added over or one standing on it.
  void each(const OriginTable& table, const std::function<void(std::uint32_t, const ir::OriginSet&)>& f) const;
  // Every run as a `ContentOrigin`, in order.
  [[nodiscard]] std::vector<ContentOrigin> decoded(const OriginTable& table) const;
  // The same runs written over `into`, each set that `table` holds interned there.
  [[nodiscard]] ByteOrigins over(const OriginTable& table, OriginTable& into) const;
  [[nodiscard]] std::size_t runs() const noexcept { return runs_; }
  [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }  // over every run
  [[nodiscard]] std::size_t segments() const noexcept { return segments_; }  // the runs and progressions held, each once
  [[nodiscard]] bool empty() const noexcept { return runs_ == 0; }

  // Whether `a` over `ta` and `b` over `tb` hold the same runs.
  friend bool same(const ByteOrigins& a, const OriginTable& ta, const ByteOrigins& b, const OriginTable& tb);
  friend bool operator==(const ByteOrigins&, const ByteOrigins&) = default;

 private:
  std::vector<std::uint8_t> encoded_;
  std::size_t runs_ = 0;
  std::uint64_t bytes_ = 0;
  std::size_t segments_ = 0;
  std::size_t lastAt_ = 0;  // where the last segment begins in `encoded_`
  // The last segment, kept decoded so a run that continues it rewrites it.
  struct Last {
    bool plain = false;         // one plain interval, inline; false: a table set
    std::uint32_t bytes = 0;
    std::size_t first = 0;      // the first run's interval start
    std::size_t length = 0;     // the interval's bytes
    std::int64_t step = 0;      // between consecutive runs' starts; 0 with one run
    std::uint32_t count = 0;    // the runs the segment holds
    OriginIndex origin = kEmptyOrigin;
    friend bool operator==(const Last&, const Last&) = default;
  };
  std::optional<Last> last_;

  void write(const Last& segment);
};

}  // namespace snaggletooth::disasm
