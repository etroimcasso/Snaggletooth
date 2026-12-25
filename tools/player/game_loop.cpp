#include "player/game_loop.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <span>
#include <utility>

namespace snaggletooth::player {
namespace {

// The rate a frame's interval works out to, in thousandths of a frame a second, so a
// rate is reported exactly without leaving the integers.
[[nodiscard]] std::uint64_t milliFps(std::uint64_t nanos, std::uint64_t frames) {
  if (nanos == 0u) return 0u;
  return frames * 1000u * kNanosPerSecond / nanos;
}

[[nodiscard]] gpu::FieldPlacement placementOf(Interlace mode) noexcept {
  switch (mode) {
    case Interlace::Weave: return gpu::FieldPlacement::Weave;
    case Interlace::Bob: return gpu::FieldPlacement::Bob;
    default: return gpu::FieldPlacement::Field;
  }
}

}  // namespace

std::string rateText(std::uint64_t milli) {
  char text[32];
  std::snprintf(text, sizeof(text), "%llu.%03llu", static_cast<unsigned long long>(milli / 1000u),
                static_cast<unsigned long long>(milli % 1000u));
  return text;
}

GameLoop::GameLoop(Snes& machine, FramePort& port, GameClock clock, GameSetup setup)
    : machine_(machine),
      port_(port),
      clock_(std::move(clock)),
      deadline_(setup.region),
      console_(consoleClock(setup.region)),
      script_(setup.script),
      weaver_(setup.interlace),
      interlace_(setup.interlace),
      device_(setup.device),
      gpuVerify_(setup.gpuVerify),
      live_(setup.live),
      pauseAnyGame_(setup.pauseAnyGame),
      sound_(std::move(setup.sound)) {
  pace(setup.plan);
  // How much the machine is run between drains of its sound: a quarter of a frame,
  // so the queue stays short without the loop spinning.
  chunk_ = console_.masterCyclesPerFrame / 4u;
  bound_ = setup.seconds * (console_.hertzNumerator / console_.hertzDenominator);
  started_ = clock_.now();
  lastFrame_ = started_;
  resumed_ = started_;
  firstFrameEnd_ = started_;
  titleAt_ = started_;
  anchor_ = started_;
}

GameLoop::~GameLoop() = default;

void GameLoop::record(const std::filesystem::path& directory, const std::string& stem,
                      const std::filesystem::path& script) {
  recordAt_ = directory / (stem + ".avi");
  scriptAt_ = script;
  // The sound is kept only where it is going to be written out; a run nobody asked
  // to record hands each chunk on and lets it go.
  keepSound_ = true;
  table_.open(directory / (stem + ".csv"));
  if (table_) {
    table_ << "frame,wall_ns,emulated_ns,master,dots,milli_fps,mean_milli_fps,gpu_ns\n";
  } else {
    std::cerr << "cannot write the table; the run goes on without one\n";
  }
}

void GameLoop::beginRun() { presentPads(0u); }

bool GameLoop::step() {
  if (port_.closing() || (bound_ != 0u && masterOffset_ + static_cast<std::int64_t>(machine_.state().master) >=
                                              static_cast<std::int64_t>(bound_))) {
    return false;
  }
  if (const std::optional<Speed> asked = port_.takeSpeedAsked()) pendingSpeed_ = *asked;
  machine_.run(chunk_);
  const std::vector<StereoFrame> produced = machine_.takeFrames();
  if (sound_) sound_(produced);
  if (keepSound_) kept_.insert(kept_.end(), produced.begin(), produced.end());
  // The game stops here, between two runs of the machine, as the reset is taken:
  // at the buffer's ceilings, or by the pause chord. A stop runs no cycle.
  if (live_ != nullptr) {
    LiveDisassembly& live = *live_;
    // The chord, or the host's pause or resume, each a toggle as the chord is.
    const auto toggled = [this] {
      const bool chord = port_.takePause();
      return port_.takeToggle() || chord;
    };
    if (toggled()) live.togglePause();
    Stopped stop = live.afterRun(clock_.now());
    if (stop != Stopped::No) {
      const std::uint64_t began = clock_.now();
      if (stop == Stopped::AtLimit) port_.attention();
      while (stop != Stopped::No && !port_.closing()) {
        port_.stopped(live.statusText());
        if (const std::optional<PanelActions> did = port_.takePanel()) apply(*did);
        port_.idle();
        if (toggled()) live.togglePause();
        clock_.sleep(kStopPassNanos);
        stop = live.whileStopped(clock_.now());
      }
      resume(clock_.now() - began);
    }
  } else {
    if (port_.takePause()) {
      if (pauseAnyGame_) {
        port_.setHandPaused(!port_.handPaused());
      } else if (!std::exchange(pauseRefused_, true)) {
        std::cerr << "pause: this run disassembles nothing, so there is nothing to wait for; the game goes on\n";
      }
    }
    // A pause by hand: the game stops here, between two runs of the machine, as a
    // disassembly's stop does, until the host resumes it or the chord does.
    if (port_.handPaused()) {
      const std::uint64_t began = clock_.now();
      while (port_.handPaused() && !port_.closing()) {
        port_.stopped("Paused");
        port_.idle();
        if (port_.takePause() && pauseAnyGame_) port_.setHandPaused(false);
        clock_.sleep(kStopPassNanos);
      }
      resume(clock_.now() - began);
    }
  }
  // The button is taken here, between two runs of the machine: the events are
  // taken from inside one, where the machine is part-way through a cycle.
  if (port_.takeReset()) {
    masterOffset_ += static_cast<std::int64_t>(machine_.state().master);
    if (live_ != nullptr) {
      live_->reset();
    } else {
      machine_.reset();
    }
  }
  // A save or a load is taken here too, one a step: a save copies the state out,
  // and a load puts the window's state in, the bound's count kept where it was.
  if (std::optional<StateRequest> request = port_.takeStateRequest()) {
    StateOutcome outcome{.action = request->action, .slot = request->slot, .done = false, .bytes = {}, .why = {}};
    if (request->action == StateAction::Save) {
      outcome.bytes = machine_.state().asBytes();
      outcome.done = true;
    } else if (request->state) {
      const std::int64_t before = static_cast<std::int64_t>(machine_.state().master);
      outcome.done = machine_.restore(*request->state);
      if (outcome.done) {
        masterOffset_ += before - static_cast<std::int64_t>(machine_.state().master);
      } else {
        outcome.why = "the state's save is another size than this cartridge's";
      }
    }
    port_.stateDone(std::move(outcome));
  }
  port_.idle();
  return true;
}

void GameLoop::apply(const PanelActions& did) {
  if (live_ == nullptr) return;
  if (did.toggle) live_->togglePause();
  if (did.pause) live_->setPauseSettings(*did.pause);
  if (did.limits) live_->setLimits(did.limits->memoryBytes, did.limits->diskBytes, did.limits->snapshotBytes);
}

void GameLoop::finish() {
  if (recording_) recording_->finish();
  if (table_) table_.close();
  if (scriptAt_.empty()) return;
  std::ofstream out(scriptAt_, std::ios::binary);
  const std::string text = disasm::writeInputScript(recorder_.script());
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::uint64_t GameLoop::meanMilliFps() const {
  if (frames_ < 2u) return 0u;
  return milliFps(lastFrame_ - firstFrameEnd_ - heldNanos_, frames_ - 1u);
}

void GameLoop::frame(const VideoFrame& picture) {
  if (device_ != nullptr) {
    // Under --gpu-verify the machine's own frame is kept until the timeline report of
    // the same cycle, where the device's picture is compared with it.
    verifyPixels_.assign(picture.pixels.begin(), picture.pixels.end());
    verifyWidth_ = picture.width;
    verifyHeight_ = picture.height;
    verifyField_ = picture.field;
    verifyAt_ = machine_.state().master;
    verifyPending_ = true;
    return;
  }
  const std::uint64_t emulated = clock_.now() - resumed_;
  // A cartridge running interlaced hands over one field a frame; the weaver composes
  // the two into the full-height picture the console's signal carried, the way the
  // run asked for. A progressive run, or --interlace off, passes straight through.
  const bool interlaced = machine_.state().ppu.interlace();
  const Shown shown = weaver_.present(picture.pixels.data(), picture.width, picture.height, picture.field, interlaced);
  // An unthrottled run, or one at a speed other than the console's, shows the
  // picture only once the show interval has passed since it was last shown; every
  // other run shows every frame.
  const std::uint64_t at = clock_.now();
  if (!thinned() || at - lastShown_ >= showEvery_) {
    port_.presentWithin(untilDue(at));
    port_.show(shown);
    lastShown_ = at;
    shownAt_[++shows_ % kShownKept] = at;
  }
  endFrame(shown.pixels, shown.width, shown.height, picture.field, emulated, 0u);
}

// Under --gpu-ppu: the frame the device has just drawn, shown from its texture. Under
// --gpu-verify the texture, drawn line for line, is first compared with the machine's
// frame of the same cycle, and then drawn again under the run's field placement.
void GameLoop::frame(const PpuTimeline& timeline) {
  const std::uint64_t emulated = clock_.now() - resumed_;
  if (gpuVerify_) verify(timeline);
  const gpu::RowMap rows = device_->lastRows();
  const unsigned shownRows = gpu::rowsUnder(rows, timeline.height);
  port_.shape(timeline.width, shownRows);
  const std::uint64_t at = clock_.now();
  if (!thinned() || at - lastShown_ >= showEvery_) {
    port_.presentWithin(untilDue(at));
    port_.showDevice(timeline.width, shownRows);
    lastShown_ = at;
    shownAt_[++shows_ % kShownKept] = at;
  }
  // A recording takes the shown picture back from the texture.
  const std::uint8_t* pixels = nullptr;
  if (!recordAt_.empty() && device_->readBack(timeline.width, shownRows, shownPixels_)) pixels = shownPixels_.data();
  endFrame(pixels, timeline.width, shownRows, timeline.field, emulated, device_->lastDrawNanos());
}

void GameLoop::endFrame(const std::uint8_t* pixels, unsigned width, unsigned height, std::uint8_t field,
                        std::uint64_t emulated, std::uint64_t gpuNanos) {
  ++frames_;
  // The finished frame's line counts, valid inside the report.
  const Snes::LineReuse lines = machine_.lineReuse();
  linesReused_ += lines.reused;
  linesDrawn_ += lines.drawn;
  mismatches_ += lines.mismatches;

  // The recording keeps every frame as the window shows it, woven and all, the ones a
  // thinned run leaves unshown included: what a recording keeps is the machine's output.
  const VideoFrame kept{
      .pixels = std::span<const std::uint8_t>(pixels, pixels == nullptr ? 0u : static_cast<std::size_t>(width) * height * 4u),
      .width = width,
      .height = height,
      .field = field};
  if (!recordAt_.empty() && !recording_ && pixels != nullptr) {
    recording_ = std::make_unique<video::AviRecording>(
        recordAt_, kept.width, kept.height,
        video::FrameRate{.rate = static_cast<std::uint32_t>(console_.hertzNumerator),
                         .scale = static_cast<std::uint32_t>(console_.masterCyclesPerFrame * console_.hertzDenominator)});
    if (!recording_->open()) {
      std::cerr << "cannot write the recording; the run goes on without one\n";
      recordAt_.clear();
      recording_.reset();
    }
  }
  if (recording_ && pixels != nullptr) recording_->add(kept);

  // Each frame is held until its share of the run has passed, so a machine that
  // emulates faster than the console runs is watchable. The share is the panel's
  // where the run is held to one and the console's where it is not, and it bounds the
  // rate whether or not the present waits — a panel that will not wait, or a
  // compositor that hands back a present without one, then costs the run its phase
  // rather than its speed. An unthrottled run skips the wait, and the next frame
  // begins as soon as this one is done. A speed asked for since the last frame is
  // taken here, and the frames after this one are owed from here at its rate.
  if (pendingSpeed_) {
    const Speed speed = *std::exchange(pendingSpeed_, std::nullopt);
    pace(port_.takeSpeed(speed));
    anchor_ = clock_.now();
    anchorFrames_ = frames_;
    if (speedApplied_) speedApplied_(speed);
  }
  if (!unthrottled_) {
    const std::uint64_t due = anchor_ + owedAt(frames_ - anchorFrames_);
    const std::uint64_t before = clock_.now();
    if (before < due) {
      clock_.sleep(due - before);
    } else if (before - due > kForgivenDebt * interval()) {
      // The run lost real time — the window went away, the machine was descheduled —
      // and it is not getting it back. The origin moves forward by what was lost, so
      // the frames after this one are owed from here. Without that, every deadline is
      // still counted from an origin the run cannot reach any more, every one of them
      // has already gone by, and the machine runs flat out until it catches a schedule
      // that stopped being true — a second of lost time replayed as a second of the
      // game at several times its speed. A run that lost time stays late.
      started_ += before - due;
      anchor_ += before - due;
    }
  }
  follow();

  // The controllers are read after that wait rather than before it. The report stands
  // at the start of the vertical blank of frame `frames_ - 1`, whose auto-read has not
  // begun, so what is read here is what that frame's auto-read latches the moment this
  // returns; a sample taken ahead of the wait would already be a frame's wait old by
  // then — a frame of delay bought for nothing.
  presentPads(static_cast<std::uint32_t>(frames_ - 1u));

  const std::uint64_t now = clock_.now();
  if (table_) {
    table_ << frames_ << ',' << (now - lastFrame_) << ',' << emulated << ',' << machine_.state().master << ','
           << (width * height) << ',' << milliFps(now - lastFrame_, 1u) << ',' << milliFps(now - started_, frames_)
           << ',' << gpuNanos << '\n';
  }
  lastFrame_ = now;
  resumed_ = now;
  if (frames_ == 1u) firstFrameEnd_ = now;
  // The rate over the frames since it was last told, rather than over the whole
  // run: a mean since the run began takes half a minute to approach the truth and
  // reads as though the machine were speeding up, which is not what a rate in a
  // window's title is read as.
  if ((frames_ % kTitleFrames) == 0u) {
    port_.rate(rateText(milliFps(now - titleAt_, frames_ - titleFrames_)) + " fps", now);
    titleAt_ = now;
    titleFrames_ = frames_;
  }
}

void GameLoop::presentPads(std::uint32_t at) {
  // The port takes its events at every sample point, whoever drives the pads.
  const PortsHeld live = port_.pads(at, script_ == nullptr);
  const PortsHeld held = script_ != nullptr
                             ? PortsHeld{.one = script_->portAt(JoypadPort::One, at),
                                         .two = script_->portAt(JoypadPort::Two, at)}
                             : live;
  disasm::presentPort(machine_, JoypadPort::One, held.one);
  disasm::presentPort(machine_, JoypadPort::Two, held.two);
  if (live_ != nullptr) {
    live_->port(JoypadPort::One, held.one);
    live_->port(JoypadPort::Two, held.two);
  }
  if (!scriptAt_.empty()) recorder_.frame(at, held);
}

void GameLoop::verify(const PpuTimeline& timeline) {
  if (!verifyPending_ || verifyAt_ != machine_.state().master) return;
  verifyPending_ = false;
  ++gpuCompared_;
  if (verifyWidth_ != timeline.width || verifyHeight_ != timeline.height || verifyField_ != timeline.field) {
    ++gpuShapesDiffered_;
    if (gpuFirst_.empty()) gpuFirst_ = std::to_string(frames_) + ":shape";
  } else if (!device_->readBack(timeline.width, timeline.height, verifyGpu_)) {
    ++gpuDiffered_;
    if (gpuFirst_.empty()) gpuFirst_ = std::to_string(frames_) + ":read-back";
  } else {
    // A 512-wide frame is compared column for column, a 256-wide one position for
    // position.
    bool differed = false;
    for (unsigned row = timeline.firstLine - 1u; row < timeline.height && !differed; ++row) {
      for (unsigned x = 0u; x < timeline.width; ++x) {
        const std::size_t at = (static_cast<std::size_t>(row) * timeline.width + x) * 4u;
        if (!std::equal(verifyPixels_.begin() + static_cast<std::ptrdiff_t>(at),
                        verifyPixels_.begin() + static_cast<std::ptrdiff_t>(at + 4u),
                        verifyGpu_.begin() + static_cast<std::ptrdiff_t>(at))) {
          differed = true;
          if (gpuFirst_.empty()) {
            gpuFirst_ = std::to_string(frames_) + ":" + std::to_string(row + 1u) + ":" + std::to_string(x);
          }
          break;
        }
      }
    }
    if (differed) ++gpuDiffered_;
  }
  const bool interlaced = machine_.state().ppu.interlace();
  if (interlaced && interlace_ != Interlace::Off) {
    device_->redraw(gpu::rowMapFor(placementOf(interlace_), true, timeline.field));
  }
}

void GameLoop::follow() {
  // The window says when each show reached the display, and the schedule moves a
  // bounded step toward showing half a frame ahead of the refresh, so no frame lands
  // on a refresh's edge and the run keeps the display's own rate. A present for a
  // show not yet made, one too old to be read against its show, and one dated
  // before its show move nothing.
  if (!pacing_.locked || unthrottled_ || scaled_) return;
  const std::optional<Present> present = port_.takePresent();
  if (!present || present->sequence == 0u || present->sequence > shows_ || present->sequence + kShownKept <= shows_) {
    return;
  }
  const std::uint64_t shownAt = shownAt_[present->sequence % kShownKept];
  if (present->nanos < shownAt) return;
  const std::int64_t lead = static_cast<std::int64_t>(interval() / 2u);
  const std::int64_t error = static_cast<std::int64_t>(present->nanos - shownAt) - lead;
  const std::int64_t bound = static_cast<std::int64_t>(interval() / kNudgeBound);
  const std::int64_t nudge = std::clamp(error / kNudgeGain, -bound, bound);
  anchor_ = static_cast<std::uint64_t>(static_cast<std::int64_t>(anchor_) + nudge);
}

void GameLoop::pace(const SpeedPlan& plan) {
  pacing_ = plan.pacing;
  panel_.reset();
  if (plan.paced) panel_.emplace(*plan.paced);
  unthrottled_ = plan.unthrottled;
  scaled_ = plan.scaled;
  showEvery_ = plan.showEvery;
}

void GameLoop::resume(std::uint64_t nanos) {
  started_ += nanos;
  anchor_ += nanos;
  lastFrame_ += nanos;
  resumed_ += nanos;
  titleAt_ += nanos;
  if (frames_ >= 1u) heldNanos_ += nanos;
  port_.resumed(nanos);
}

std::uint64_t GameLoop::owedAt(std::uint64_t frames) const {
  return panel_ ? panel_->owedAt(frames) : deadline_.owedAt(frames);
}

std::uint64_t GameLoop::interval() const { return panel_ ? panel_->wholeNanos() : deadline_.wholeNanos(); }

std::uint64_t GameLoop::untilDue(std::uint64_t now) const {
  // The frame being shown ends as `frames_ + 1`, owed where `endFrame` will hold it.
  if (unthrottled_) return 0u;
  const std::uint64_t due = anchor_ + owedAt(frames_ + 1u - anchorFrames_);
  return due > now ? due - now : 0u;
}

}  // namespace snaggletooth::player
