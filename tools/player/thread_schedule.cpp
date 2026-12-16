#include "player/thread_schedule.h"

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#endif

namespace snaggletooth::player {

#if defined(__APPLE__)

namespace {

// The policy is given in the clock's ticks, which are nanoseconds times
// `denom / numer`.
[[nodiscard]] mach_timebase_info_data_t timebase() {
  mach_timebase_info_data_t base{};
  mach_timebase_info(&base);
  return base;
}

}  // namespace

bool scheduleAsGame(std::uint64_t frameNanos) {
  const mach_timebase_info_data_t base = timebase();
  const auto ticks = [&base](std::uint64_t nanos) {
    return static_cast<std::uint32_t>(nanos * base.denom / base.numer);
  };
  thread_time_constraint_policy_data_t policy{};
  policy.period = ticks(frameNanos);
  policy.computation = ticks(frameNanos * 3u / 10u);
  policy.constraint = ticks(frameNanos * 3u / 4u);
  policy.preemptible = TRUE;
  const thread_port_t self = mach_thread_self();
  const kern_return_t set = thread_policy_set(self, THREAD_TIME_CONSTRAINT_POLICY,
                                              reinterpret_cast<thread_policy_t>(&policy),
                                              THREAD_TIME_CONSTRAINT_POLICY_COUNT);
  mach_port_deallocate(mach_task_self(), self);
  return set == KERN_SUCCESS;
}

std::optional<GameSchedule> gameSchedule() {
  const mach_timebase_info_data_t base = timebase();
  const auto nanos = [&base](std::uint32_t ticks) {
    return static_cast<std::uint64_t>(ticks) * base.numer / base.denom;
  };
  thread_time_constraint_policy_data_t policy{};
  mach_msg_type_number_t count = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
  // Asked for the thread's own policy; the system answers its default, and says
  // so, where none was set.
  boolean_t asDefault = FALSE;
  const thread_port_t self = mach_thread_self();
  const kern_return_t got = thread_policy_get(self, THREAD_TIME_CONSTRAINT_POLICY,
                                              reinterpret_cast<thread_policy_t>(&policy), &count, &asDefault);
  mach_port_deallocate(mach_task_self(), self);
  if (got != KERN_SUCCESS || asDefault) return std::nullopt;
  return GameSchedule{.periodNanos = nanos(policy.period),
                      .computationNanos = nanos(policy.computation),
                      .constraintNanos = nanos(policy.constraint)};
}

#else

bool scheduleAsGame(std::uint64_t frameNanos) {
  static_cast<void>(frameNanos);
  return false;
}

std::optional<GameSchedule> gameSchedule() { return std::nullopt; }

#endif

}  // namespace snaggletooth::player
