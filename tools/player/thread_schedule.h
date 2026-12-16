#pragma once

// How the game's thread is scheduled: as a thread due every frame interval, working
// for a part of one and done within three quarters of it. On macOS
// that is the time-constraint policy, which the system's sound and the games on it
// use: a thread under it is woken for its deadline within tens of microseconds and
// is not left unscheduled for ordinary work. Elsewhere a thread runs as it is
// created.
//
//   std::thread game([frameNanos] {
//     static_cast<void>(player::scheduleAsGame(frameNanos));  // first, on the thread itself
//     while (loop.step()) {
//     }
//   });
//
// The period is the console's frame whatever speed the run plays at: the policy
// says how often the thread works, and the run's clock still says when.

#include <cstdint>
#include <optional>

namespace snaggletooth::player {

// The policy a thread runs under, in nanoseconds: how often it is due, how long
// it works each time, and how soon after it is due the work is done.
struct GameSchedule {
  std::uint64_t periodNanos = 0;
  std::uint64_t computationNanos = 0;
  std::uint64_t constraintNanos = 0;
};

// Schedules the calling thread for a frame every `frameNanos`: a computation of
// three tenths of it and a constraint of three quarters, preemptible. macOS holds a
// computation at no less than half the constraint, so the thread runs with three
// eighths of the frame, which `gameSchedule` reads back. True where the system took
// the policy; false where it refused it, and on a system without one.
bool scheduleAsGame(std::uint64_t frameNanos);

// The policy the calling thread runs under, where one was set on it; nothing on a
// thread scheduled as created, and on a system without the policy.
[[nodiscard]] std::optional<GameSchedule> gameSchedule();

}  // namespace snaggletooth::player
