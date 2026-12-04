// The table of origin sets and a content's runs held as bytes. The byte form:
// each integer an unsigned LEB128 varint, the step a zigzag varint; a segment
// is a tag byte then its fields — tag 0, a table run: the count of bytes and
// the set's index; tag 1, plain runs: the count of bytes, the first run's
// interval start, the interval's length, the step and how many runs.

#include "rom/rom_byte_origins.h"

#include <utility>

#include "rom/rom_observe.h"

namespace snaggletooth::disasm {
namespace {

constexpr std::uint8_t kTableRun = 0;
constexpr std::uint8_t kPlainRuns = 1;

void putVarint(std::vector<std::uint8_t>& out, std::uint64_t value) {
  while (value >= 0x80u) {
    out.push_back(static_cast<std::uint8_t>(value | 0x80u));
    value >>= 7;
  }
  out.push_back(static_cast<std::uint8_t>(value));
}

void putSigned(std::vector<std::uint8_t>& out, std::int64_t value) {
  putVarint(out, (static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63));
}

std::uint64_t getVarint(const std::uint8_t*& at) {
  std::uint64_t value = 0;
  for (unsigned shift = 0;; shift += 7) {
    const std::uint8_t byte = *at++;
    value |= static_cast<std::uint64_t>(byte & 0x7Fu) << shift;
    if ((byte & 0x80u) == 0) return value;
  }
}

std::int64_t getSigned(const std::uint8_t*& at) {
  const std::uint64_t value = getVarint(at);
  return static_cast<std::int64_t>(value >> 1) ^ -static_cast<std::int64_t>(value & 1u);
}

// One interval of the image, with no register, not the save, not approximate.
bool plain(const ir::OriginSet& set) {
  return set.image.size() == 1 && set.registers.empty() && !set.save && !set.approximate;
}

// Reads the runs of a byte form one at a time, each plain set filled into one
// set the reader holds.
class Reader {
 public:
  Reader(const std::vector<std::uint8_t>& encoded, const OriginTable& table)
      : at_(encoded.data()), end_(encoded.data() + encoded.size()), table_(table) {
    plainSet_.image.resize(1);
  }

  // The next run, or false after the last.
  bool next(std::uint32_t& bytes, const ir::OriginSet*& set) {
    if (left_ == 0) {
      if (at_ == end_) return false;
      const std::uint8_t tag = *at_++;
      bytes_ = static_cast<std::uint32_t>(getVarint(at_));
      if (tag == kTableRun) {
        bytes = bytes_;
        set = &table_.of(static_cast<OriginIndex>(getVarint(at_)));
        return true;
      }
      start_ = static_cast<std::int64_t>(getVarint(at_));
      length_ = static_cast<std::size_t>(getVarint(at_));
      step_ = getSigned(at_);
      left_ = static_cast<std::uint32_t>(getVarint(at_));
    }
    const std::size_t first = static_cast<std::size_t>(start_);
    plainSet_.image[0] = ir::OriginInterval{.first = first, .last = first + length_ - 1u};
    start_ += step_;
    --left_;
    bytes = bytes_;
    set = &plainSet_;
    return true;
  }

 private:
  const std::uint8_t* at_;
  const std::uint8_t* end_;
  const OriginTable& table_;
  ir::OriginSet plainSet_;
  std::uint32_t bytes_ = 0;
  std::int64_t start_ = 0;
  std::size_t length_ = 0;
  std::int64_t step_ = 0;
  std::uint32_t left_ = 0;
};

}  // namespace

OriginTable::OriginTable() {
  sets_.emplace_back();
  index_.emplace(ir::OriginSet{}, kEmptyOrigin);
}

OriginTable::OriginTable(std::shared_ptr<const OriginTable> base) : base_(std::move(base)), first_(base_->size()) {}

OriginIndex OriginTable::intern(const ir::OriginSet& set) {
  if (const std::optional<OriginIndex> found = find(set)) return *found;
  const OriginIndex index = static_cast<OriginIndex>(first_ + sets_.size());
  sets_.push_back(set);
  index_.emplace(set, index);
  return index;
}

std::optional<OriginIndex> OriginTable::find(const ir::OriginSet& set) const {
  if (base_) {
    if (const std::optional<OriginIndex> found = base_->find(set)) return found;
  }
  const auto found = index_.find(set);
  if (found == index_.end()) return std::nullopt;
  return found->second;
}

const ir::OriginSet& OriginTable::of(OriginIndex index) const noexcept {
  if (index < first_) return base_->of(index);
  return sets_[index - first_];
}

std::size_t OriginTable::size() const noexcept { return first_ + sets_.size(); }

std::size_t OriginTable::own() const noexcept { return sets_.size(); }

const std::shared_ptr<const OriginTable>& OriginTable::base() const noexcept { return base_; }

bool operator==(const OriginTable& a, const OriginTable& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a.of(static_cast<OriginIndex>(i)) != b.of(static_cast<OriginIndex>(i))) return false;
  }
  return true;
}

void ByteOrigins::write(const Last& segment) {
  if (segment.plain) {
    encoded_.push_back(kPlainRuns);
    putVarint(encoded_, segment.bytes);
    putVarint(encoded_, segment.first);
    putVarint(encoded_, segment.length);
    putSigned(encoded_, segment.step);
    putVarint(encoded_, segment.count);
  } else {
    encoded_.push_back(kTableRun);
    putVarint(encoded_, segment.bytes);
    putVarint(encoded_, segment.origin);
  }
}

void ByteOrigins::add(std::uint32_t bytes, const ir::OriginSet& set, OriginTable& table) {
  ++runs_;
  bytes_ += bytes;
  if (plain(set)) {
    const std::size_t first = set.image[0].first;
    const std::size_t length = set.image[0].last - first + 1u;
    if (last_ && last_->plain && last_->bytes == bytes && last_->length == length) {
      const std::int64_t moved = static_cast<std::int64_t>(first) - static_cast<std::int64_t>(last_->first);
      const bool continues = last_->count == 1 ? moved != 0
                                               : moved == static_cast<std::int64_t>(last_->count) * last_->step;
      if (continues) {
        if (last_->count == 1) last_->step = moved;
        ++last_->count;
        encoded_.resize(lastAt_);
        write(*last_);
        return;
      }
    }
    last_ = Last{.plain = true,
                 .bytes = bytes,
                 .first = first,
                 .length = length,
                 .step = 0,
                 .count = 1,
                 .origin = kEmptyOrigin};
  } else {
    last_ = Last{.plain = false,
                 .bytes = bytes,
                 .first = 0,
                 .length = 0,
                 .step = 0,
                 .count = 1,
                 .origin = table.intern(set)};
  }
  lastAt_ = encoded_.size();
  ++segments_;
  write(*last_);
}

void ByteOrigins::each(const OriginTable& table,
                       const std::function<void(std::uint32_t, const ir::OriginSet&)>& f) const {
  Reader reader(encoded_, table);
  std::uint32_t bytes = 0;
  const ir::OriginSet* set = nullptr;
  while (reader.next(bytes, set)) f(bytes, *set);
}

std::vector<ContentOrigin> ByteOrigins::decoded(const OriginTable& table) const {
  std::vector<ContentOrigin> out;
  out.reserve(runs_);
  each(table, [&](std::uint32_t bytes, const ir::OriginSet& set) {
    out.push_back(ContentOrigin{.bytes = bytes, .origin = set});
  });
  return out;
}

ByteOrigins ByteOrigins::over(const OriginTable& table, OriginTable& into) const {
  ByteOrigins out;
  each(table, [&](std::uint32_t bytes, const ir::OriginSet& set) { out.add(bytes, set, into); });
  return out;
}

bool same(const ByteOrigins& a, const OriginTable& ta, const ByteOrigins& b, const OriginTable& tb) {
  if (a.runs_ != b.runs_ || a.bytes_ != b.bytes_) return false;
  Reader left(a.encoded_, ta);
  Reader right(b.encoded_, tb);
  std::uint32_t leftBytes = 0;
  std::uint32_t rightBytes = 0;
  const ir::OriginSet* leftSet = nullptr;
  const ir::OriginSet* rightSet = nullptr;
  while (left.next(leftBytes, leftSet)) {
    if (!right.next(rightBytes, rightSet)) return false;
    if (leftBytes != rightBytes || *leftSet != *rightSet) return false;
  }
  return !right.next(rightBytes, rightSet);
}

}  // namespace snaggletooth::disasm
