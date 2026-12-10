#pragma once

// The run over a machine a host runs, with the host's thread copying each
// boundary's record into a buffer and the watching on threads of the run's own.
//
// `ObservedRun` (`rom/rom_observe.h`) does its work inside the machine's reports,
// on the thread that runs the machine. A `BufferedRun` sets the same three
// observers, and each of them copies what it is told into a buffer
// (`rom/rom_buffer.h`) and does nothing else: no decode, no compare, no file
// call, no lock. The run works through the buffer on threads of its own. The
// two CPUs' instruction checks run on a pool, a block of the buffer to a thread
// at a time, each from the register file at the block's first boundary; the
// shadow and the recorder run on one thread, which takes each block's checks in
// order and plays the shadow's calls the checks kept; the sound CPU's register
// copy and its samples run on another. The buffer holds what the threads have
// not reached, in memory to the size the host names and then in files under the
// directory it names, so a host on a slow CPU runs at its own pace and the
// threads catch up; the host names both sizes, which are the buffer's ceilings.
// A planned routine's snapshot goes to a file under `directory/snapshots` as it
// is taken, up to the ceiling the host names for those files, and is read back
// when `enumerate` runs the routine's values; one the ceiling has no room for
// stays in RAM instead.
// The thread that plays the main CPU's blocks in order works at the class a
// thread starts with, since the pool and the observation wait on it. Every
// other thread the run starts works at a class under the host's thread's while
// the host runs its machine (`ThreadClass`), and at the class a thread starts
// with once the host says it has stopped (`hostStopped`).
//
// The observation is the one `observeRun` makes of the same play, field for
// field, with the same notes. Once a frame the host puts the whole machine into
// the buffer with `keyframe()`, and the run checks the work RAM it keeps against
// it. The host tells the run what it presents to each port with `port()`.
//
//   Snes machine{SnesConfig{.rom = rom}};
//   disasm::BufferedRun run{machine, rom, directory, {}};  // 1 GB of RAM, 10 GB of files
//   for (int frame = 0; frame < 3600; ++frame) {
//     machine.run(357'366u);  // the host's own loop
//     run.keyframe();
//   }
//   std::vector<std::string> notes;
//   const disasm::RunObservation seen = run.finish(notes);

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "rom/rom_observe.h"

namespace snaggletooth::disasm {

// What a stream does once what its budget holds stands at the two ceilings.
enum class AtLimit : std::uint8_t {
  Refuse,  // `put` answers null from then on: the stream is full
  Keep,    // `put` goes on answering room for the write in flight, in blocks that stay in RAM
};

// The scheduling class of a thread that works beside a host's thread.
enum class ThreadClass : std::uint8_t {
  // Under the host's thread: `QOS_CLASS_BACKGROUND` on macOS, `SCHED_IDLE` on
  // Linux, `THREAD_PRIORITY_LOWEST` on Windows. On a host with fewer cores than
  // threads, every thread at a higher class is scheduled first.
  Lowered,
  // The same for a thread that writes and reads files: `QOS_CLASS_UTILITY` on
  // macOS, whose background class also throttles a thread's file access.
  LoweredForFiles,
  // The class a thread starts with: `QOS_CLASS_DEFAULT`, `SCHED_OTHER`,
  // `THREAD_PRIORITY_NORMAL`.
  Normal,
};
// Sets the calling thread's class.
void setThisThreadClass(ThreadClass which) noexcept;
// The class the calling thread last set, `Normal` before it set one.
[[nodiscard]] ThreadClass thisThreadClass() noexcept;

struct BufferedRunOptions {
  std::uint64_t memoryBytes = 1'000'000'000;  // the most RAM the buffer holds, both streams together
  std::uint64_t diskBytes = 10'000'000'000;   // the most it holds in files
  std::uint64_t snapshotBytes = 10'000'000'000;  // the most its snapshot files hold
  unsigned threads = 0;  // the pool's threads; 0: two fewer than the host's cores, at least 1
  // At the ceilings: `Refuse` stops the observers copying, and the observation
  // is of everything before; `Keep` copies the host's call in flight into RAM
  // past its ceiling, for a host that stops running its machine when
  // `atLimit()` says so.
  AtLimit atLimit = AtLimit::Refuse;
  // The level the buffer's RAM is kept to while its files hold blocks, a
  // percent of `memoryBytes`, over 100 taken as 100
  // (`StreamBudget::setMemoryLevel`): once RAM has passed its ceiling, blocks
  // are moved to files until RAM stands at the level, and read back only up to
  // it. At 100 the level is the ceiling.
  unsigned memoryLevelPercent = 100;
  // Whether the thread that plays the main CPU's records waits for `plan()`
  // before it plays the first block; the buffer holds the records meanwhile and
  // the sound CPU's thread plays. Off, the run plays from the start and a plan
  // handed later is kept from the block the thread plays next.
  bool awaitPlan = false;
};

// Bound like ObservedRun — to a machine at power-on, from the image it was built
// from, with no bus, audio or instruction observer set — it sets the three
// observers; the host runs the machine as it likes with `step()` or `run()`,
// presents its own pads, and calls `keyframe()` between two of its calls once a
// frame. Every member but `progress()`, `full()`, `atLimit()`, `memoryOver()`,
// `memoryAtLevel()`, `observation()`, `plan()` and `enumerate()` is called on
// the host's thread between two of its calls into the machine, and none from
// inside a report, but port(), which a frame report may call.
class BufferedRun {
 public:
  // Throws `std::logic_error` as `ObservedRun`'s constructor does: a machine that
  // has run a master cycle, one with an observer set, an image with no cartridge
  // header. Throws `std::runtime_error` when `directory` cannot be created. The
  // buffer's files go under `directory/cpu` and `directory/sound`, the snapshots
  // under `directory/snapshots`. The host makes no call into the guest and
  // restores no state while the run is bound.
  BufferedRun(Snes& machine, std::span<const std::uint8_t> rom, std::filesystem::path directory,
              BufferedRunOptions options);
  // `finish()` when it was not called: the observers are cleared and every
  // thread is joined. The buffer's files and the snapshots' are removed, and
  // `directory` when that leaves it empty.
  ~BufferedRun();
  BufferedRun(const BufferedRun&) = delete;
  BufferedRun& operator=(const BufferedRun&) = delete;

  // The whole machine, once a frame, between two of the host's calls.
  void keyframe();

  // Pulls the console's reset line (`Snes::reset()`) and takes the run through
  // it, as `ObservedRun::reset` does.
  void reset();

  // What the host presents to a port, told as the host presents it, from
  // wherever it calls `Snes::setJoypad` or `Snes::setMultitap` — inside a frame
  // report included, the one member a report may call. The run keeps it for the
  // values it runs (`enumerate`) and for the machine it rebuilds at a planned
  // routine's entry. What was presented before the run was bound is in the state
  // the run was bound at and need not be told. Does nothing once the buffer is
  // full or the run is finished.
  //
  //   disasm::presentPort(machine, JoypadPort::Two, held);
  //   run.port(JoypadPort::Two, held);
  void port(JoypadPort port, const PortState& held);

  // The routines to keep a footprint and a snapshot for, as the toolkit's
  // second run keeps them (`rom/rom_observe.h`): each one's first entry from
  // here on takes its snapshot, the machine rebuilt from the keyframe before it,
  // written to a file under `directory/snapshots` while those files stand under
  // their ceiling and kept in RAM otherwise.
  // Called once, on any thread but a report's; a second call, or one after
  // `finish()`, throws `std::logic_error`. An empty plan releases a run built
  // with `awaitPlan` and keeps nothing.
  void plan(const EnumerationPlan& plan);

  // Runs, on the calling thread, each value of each input of each routine of
  // `plan` that the run holds a snapshot for, from the snapshot, read back from
  // its file where it has one, one routine's at a time, and the footprint
  // and the registers as they stood at the last `observation()`, or at
  // `finish()` once the run is finished, with the pads the host presented, as
  // `observeRun`'s second run runs them at its end; the classes are
  // `plan.recordedClasses`. Answers an observation holding the outcomes and the
  // five enumeration counts and nothing else; the values' notes go to `notes`,
  // and `progress` is told `enumerating` once a value. A routine of `plan` the
  // run was handed and has not entered is noted; one the run was never handed
  // is not; one whose snapshot file does not read back is noted
  // `enumerate <label>: its snapshot could not be read back: <why>; nothing
  // run`. Throws `std::logic_error` before the first `observation()` or
  // `finish()` after `plan()`.
  [[nodiscard]] RunObservation enumerate(const EnumerationPlan& plan, std::vector<std::string>& notes,
                                         const ProgressSink& progress);

  // How many times the beam has wrapped to line 0 since power-on, counted on
  // the host's thread: the frame a host presents an input script's pads for.
  [[nodiscard]] std::uint32_t frame() const noexcept;

  // Whether the buffer filled: what it holds would pass the RAM and the disk
  // together. The observers copy nothing more, and the observation is of
  // everything before. A host that stops calling into the machine before the
  // buffer fills, by `progress()`, loses nothing. Under `AtLimit::Keep` only a
  // block the system would not allocate fills the buffer.
  [[nodiscard]] bool full() const noexcept;

  // Whether the buffer stands at its ceilings (`StreamBudget::atLimit`). Under
  // `AtLimit::Keep` nothing is lost past it: the host's call in flight is kept,
  // and a host that stops running its machine here holds the buffer to its
  // ceilings.
  [[nodiscard]] bool atLimit() const noexcept;

  // Whether the buffer's RAM stands past its own ceiling while its files have
  // room (`StreamBudget::memoryOver`): where the files are written more slowly
  // than the host fills the buffer. A host that stops running its
  // machine here until `memoryAtLevel()` holds RAM to its ceiling.
  [[nodiscard]] bool memoryOver() const noexcept;

  // New ceilings for the buffer, as `StreamBudget::setLimits` takes them.
  // Throws `std::logic_error` once the run is finished.
  void setLimits(std::uint64_t memoryBytes, std::uint64_t diskBytes);

  // Whether the buffer's RAM stands at or under its level
  // (`StreamBudget::memoryAtLevel`): where a host that stopped at
  // `memoryOver()` runs its machine again.
  [[nodiscard]] bool memoryAtLevel() const noexcept;

  // A new level for the buffer's RAM, as `StreamBudget::setMemoryLevel` takes
  // it. Throws `std::logic_error` once the run is finished.
  void setMemoryLevel(unsigned percent);

  // A new ceiling for the snapshot files, for the snapshots taken from here on;
  // one in a file stays there. Throws `std::logic_error` once the run is finished.
  void setSnapshotLimit(std::uint64_t bytes);

  // Tells the run the host has stopped running its machine, or runs it again.
  // While it is stopped every thread of the run works at `ThreadClass::Normal`;
  // while it runs, each but the one that plays the main CPU's blocks works at
  // its lowered class. `finish()` tells the run the host has
  // stopped before it waits. Throws `std::logic_error` once the run is finished.
  void hostStopped(bool stopped);

  // What the threads have reached: the master cycles of the last boundary they
  // played, against the host's; the bytes the buffer holds, the RAM its blocks
  // take and the bytes in its files now, against the two ceilings, and the
  // level its RAM is kept to while files hold blocks; the bytes written to
  // files so far; how many keyframes the work RAM the run keeps
  // differed from, which is 0 for a record that holds everything the run reads;
  // the pool's threads; how many of the run's threads stand at a lowered
  // class; the planned routines whose entry the run kept a snapshot at, and
  // those whose machine could not be rebuilt there (noted once each); and the
  // snapshots in files, the bytes those files take, their ceiling, and the
  // snapshots kept in RAM, past the ceiling or in a file that did not read back
  // as written.
  struct Progress {
    std::uint64_t playedMaster = 0;
    std::uint64_t hostMaster = 0;
    std::uint64_t held = 0;
    std::uint64_t memoryUsed = 0;
    std::uint64_t memoryBytes = 0;
    std::uint64_t memoryLevel = 0;
    std::uint64_t diskUsed = 0;
    std::uint64_t diskBytes = 0;
    std::uint64_t diskWritten = 0;
    std::uint64_t keyframesDiffered = 0;
    unsigned threads = 0;
    unsigned threadsLowered = 0;
    std::uint64_t snapshotsTaken = 0;
    std::uint64_t snapshotsRefused = 0;
    std::uint64_t snapshotFiles = 0;      // snapshots in files now
    std::uint64_t snapshotFileBytes = 0;  // the bytes those files take
    std::uint64_t snapshotBytes = 0;      // their ceiling
    std::uint64_t snapshotsInRam = 0;     // snapshots kept in RAM: past the ceiling, or a file that did not read back
  };
  [[nodiscard]] Progress progress() const noexcept;

  // The observation of everything the threads have played, with the run left
  // going, as `ObservedRun::observation` gives one. Asked on the host's thread,
  // the blocks being written are handed over first, so it is the observation at
  // the host's boundary; asked on another thread, it is of every block the
  // buffer had handed over when it was asked. It waits for the threads to reach
  // that block. `notes` gains the notes so far, the main CPU's and then the sound
  // CPU's. Under `awaitPlan` it waits for `plan()` as well. Throws
  // `std::logic_error` once the run is finished.
  [[nodiscard]] RunObservation observation(std::vector<std::string>& notes);

  // Ends the run: the observers are cleared, the buffer ends, the threads play
  // everything buffered, every thread is joined, and the whole observation is
  // answered, as `ObservedRun::finish` answers it. Called once; a second call
  // throws `std::logic_error`.
  [[nodiscard]] RunObservation finish(std::vector<std::string>& notes);

  // The first failure a thread of the run met — a buffer file that could not
  // be written or read, a block that did not play — or nothing. From a failure
  // on, the threads play nothing more; `observation()` and `finish()` answer
  // everything played before it, and their notes end with
  // `run: <failure>; the observation holds what was played before it`.
  [[nodiscard]] std::string failure() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace snaggletooth::disasm
