#pragma once

// How fast the device plays what the machine makes, so the sound queued ahead of
// the speakers holds at a level instead of drifting. The machine makes its sound at
// the run's pace and the device plays at its own crystal, and the two differ by
// parts in a million that would otherwise drain the queue or fill it. Each chunk the
// run hands over says how much was queued before it; the average of that is held to
// the target by playing up to half a percent faster where it stands above and slower
// where it stands below. Pitch moves with it, by less than a hearing can tell.
//
//   player::SoundFollow follow(player::followTargetBytes(rate, frameNanos, 1.0f));
//   // for each chunk, before it is queued:
//   const float ratio = follow.ratio(SDL_GetAudioStreamQueued(stream));
//   SDL_SetAudioStreamFrequencyRatio(stream, speed * ratio);
//
// Arithmetic alone: it opens no device and reads no clock.

#include <algorithm>
#include <cstdint>

namespace snaggletooth::player {

// The level held for a stream arriving at `rate` samples a second, two channels of
// 16 bits, on a run whose frames are `frameNanos` apart and played at `speed` times
// as fast: two and a half frames of what plays, in the stream's bytes. A stream
// played at half speed drains at half the rate, so half the bytes hold the same time.
[[nodiscard]] constexpr int followTargetBytes(int rate, std::uint64_t frameNanos, float speed) noexcept {
  constexpr std::uint64_t kBytesPerSample = 4u;  // two channels of 16 bits
  const std::uint64_t bytes =
      static_cast<std::uint64_t>(rate) * kBytesPerSample * frameNanos * 5u / (2u * 1'000'000'000u);
  return static_cast<int>(static_cast<float>(bytes) * speed);
}

class SoundFollow {
 public:
  // The fraction the ratio moves at most either way of 1, and the chunks the queue's
  // level is averaged over: sixteen frames of four chunks each.
  static constexpr float kMostDeviation = 0.005f;
  static constexpr int kAveragedOver = 64;

  // Holds the queue at `targetBytes`, the average starting there and the ratio at 1.
  explicit SoundFollow(int targetBytes) noexcept
      : target_(targetBytes), average_(static_cast<float>(targetBytes)) {}

  // A new level to hold; the average is kept, so the ratio moves toward the new
  // level over the chunks that follow.
  void setTarget(int bytes) noexcept { target_ = bytes; }
  // The average at the target and the ratio 1, for a device opened afresh.
  void reset() noexcept {
    average_ = static_cast<float>(target_);
    ratio_ = 1.0f;
  }

  // Told the bytes queued before a chunk; answers the ratio to play at from here,
  // within `kMostDeviation` of 1. A target of nothing answers 1.
  [[nodiscard]] float ratio(int queuedBytes) noexcept {
    average_ += (static_cast<float>(queuedBytes) - average_) / static_cast<float>(kAveragedOver);
    if (target_ <= 0) {
      ratio_ = 1.0f;
      return ratio_;
    }
    const float off = (average_ - static_cast<float>(target_)) / static_cast<float>(target_);
    ratio_ = 1.0f + kMostDeviation * std::clamp(off, -1.0f, 1.0f);
    return ratio_;
  }

  // The ratio last answered, 1 before any.
  [[nodiscard]] float current() const noexcept { return ratio_; }
  [[nodiscard]] int target() const noexcept { return target_; }

 private:
  int target_;
  float average_;
  float ratio_ = 1.0f;
};

}  // namespace snaggletooth::player
