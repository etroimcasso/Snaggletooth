#pragma once

// When a run's sound plays and when it waits: the sound queued ahead of the speakers
// is kept at a cushion, so a frame that comes late — the machine descheduled, the
// window held by the system — is heard as nothing at all rather than as a click.
//
// The device starts once the cushion is queued. Where it then runs dry while playing,
// it stops and waits until the cushion is queued again: one short silence in place of
// the run of clicks a device starved a frame at a time would make. Nothing here
// opens a device; the run's sound asks it around each chunk it queues:
//
//   if (cushion.dry(queuedBefore)) SDL_PauseAudioStreamDevice(stream);
//   SDL_PutAudioStreamData(stream, frames, bytes);
//   if (cushion.full(queuedAfter)) SDL_ResumeAudioStreamDevice(stream);

namespace snaggletooth::player {

// The cushion a run keeps: 60 ms of the sound as it arrives.
inline constexpr int kCushionMillis = 60;

class SoundCushion {
 public:
  // `bytes` of sound queued before the device plays.
  explicit SoundCushion(int bytes = 0) noexcept : bytes_(bytes) {}

  // The cushion the device waits for from here; one that plays goes on playing.
  void setBytes(int bytes) noexcept { bytes_ = bytes; }
  [[nodiscard]] int bytes() const noexcept { return bytes_; }

  // Before a chunk is queued, with `queued` bytes left: true where the device was
  // playing and has run dry, and is to stop until the cushion is full again.
  [[nodiscard]] bool dry(int queued) noexcept {
    if (!playing_ || queued > 0) return false;
    playing_ = false;
    return true;
  }

  // After a chunk is queued, with `queued` bytes waiting: true where the device was
  // waiting and the cushion is now full, and it is to play.
  [[nodiscard]] bool full(int queued) noexcept {
    if (playing_ || queued < bytes_) return false;
    playing_ = true;
    return true;
  }

  // The device was opened again, or closed: it waits for the cushion.
  void stopped() noexcept { playing_ = false; }

  [[nodiscard]] bool playing() const noexcept { return playing_; }

 private:
  int bytes_ = 0;
  bool playing_ = false;
};

}  // namespace snaggletooth::player
