#include "player/emulation_thread.h"

#include <chrono>
#include <cstddef>
#include <utility>

namespace snaggletooth::player {

PostedPort::PostedPort(PostedSetup setup) : setup_(std::move(setup)), speedPlan_(setup_.plan), plan_(setup_.plan) {}

PostedPort::~PostedPort() = default;

void PostedPort::wake(std::unique_lock<std::mutex>& lock) {
  const bool outstanding = std::exchange(woken_, true);
  lock.unlock();
  if (!outstanding && setup_.wake) setup_.wake();
}

// ---- the window's thread: what the game posted ----

void PostedPort::beginPass() {
  const std::lock_guard lock(mutex_);
  woken_ = false;
}

bool PostedPort::takePicture(PostedPicture& into) {
  const std::lock_guard lock(mutex_);
  if (!std::exchange(pictureNew_, false)) return false;
  into.pixels.swap(ready_.pixels);
  into.width = ready_.width;
  into.height = ready_.height;
  into.sequence = ready_.sequence;
  return true;
}

std::optional<PostedDevice> PostedPort::takeDevice() {
  const std::lock_guard lock(mutex_);
  if (!std::exchange(deviceNew_, false)) return std::nullopt;
  return device_;
}

std::optional<PostedShape> PostedPort::takeShape() {
  const std::lock_guard lock(mutex_);
  if (!std::exchange(shapeNew_, false)) return std::nullopt;
  return shape_;
}

void PostedPort::presented(std::uint64_t sequence, std::uint64_t nanos) {
  {
    const std::lock_guard lock(mutex_);
    if (sequence > presented_) presented_ = sequence;
    if (!present_ || sequence >= present_->sequence) present_ = Present{.sequence = sequence, .nanos = nanos};
    presentsCome_ = true;
  }
  changed_.notify_all();
}

std::optional<PostedRate> PostedPort::takeRate() {
  const std::lock_guard lock(mutex_);
  return std::exchange(rate_, std::nullopt);
}

bool PostedPort::takeAttention() {
  const std::lock_guard lock(mutex_);
  return std::exchange(attention_, false);
}

std::optional<std::string> PostedPort::stopStatus() const {
  const std::lock_guard lock(mutex_);
  return stopStatus_;
}

std::optional<std::uint64_t> PostedPort::takeResumed() {
  const std::lock_guard lock(mutex_);
  return std::exchange(resumed_, std::nullopt);
}

std::optional<StateOutcome> PostedPort::takeStateOutcome() {
  const std::lock_guard lock(mutex_);
  if (stateDone_.empty()) return std::nullopt;
  StateOutcome outcome = std::move(stateDone_.front());
  stateDone_.pop_front();
  return outcome;
}

bool PostedPort::ended() const {
  const std::lock_guard lock(mutex_);
  return ended_;
}

std::uint64_t PostedPort::showsUnpresented() const {
  const std::lock_guard lock(mutex_);
  return unpresented_;
}

// ---- the window's thread: what the game takes between two runs ----

void PostedPort::close() {
  {
    const std::lock_guard lock(mutex_);
    closed_ = true;
  }
  changed_.notify_all();
}

void PostedPort::askPause() {
  const std::lock_guard lock(mutex_);
  pauseAsked_ = true;
}

void PostedPort::askToggle() {
  const std::lock_guard lock(mutex_);
  toggleAsked_ = true;
}

void PostedPort::askReset() {
  const std::lock_guard lock(mutex_);
  resetAsked_ = true;
}

void PostedPort::askState(StateRequest request) {
  const std::lock_guard lock(mutex_);
  stateAsked_.push_back(std::move(request));
}

void PostedPort::postPanel(const PanelActions& did) {
  const std::lock_guard lock(mutex_);
  panel_.push_back(did);
}

void PostedPort::postSpeed(const Speed& speed, const SpeedPlan& plan) {
  const std::lock_guard lock(mutex_);
  speedAsked_ = speed;
  speedPlan_ = plan;
}

// ---- the thread's start and end ----

void PostedPort::begin() {
  const std::lock_guard lock(mutex_);
  running_ = true;
}

void PostedPort::end() {
  std::unique_lock lock(mutex_);
  running_ = false;
  ended_ = true;
  wake(lock);
}

// ---- FramePort, on the game's thread ----

void PostedPort::show(const Shown& picture) {
  // The copy is made into the game's own buffer with nothing held, and the
  // buffer changes places with the one the window takes from.
  const std::size_t bytes = static_cast<std::size_t>(picture.width) * picture.height * 4u;
  drawing_.assign(picture.pixels, picture.pixels + bytes);
  std::uint64_t sequence = 0;
  {
    std::unique_lock lock(mutex_);
    drawing_.swap(ready_.pixels);
    ready_.width = picture.width;
    ready_.height = picture.height;
    sequence = ++shows_;
    ready_.sequence = sequence;
    pictureNew_ = true;
    wake(lock);
  }
  awaitPresent(sequence);
}

void PostedPort::shape(unsigned width, unsigned rows) {
  std::unique_lock lock(mutex_);
  if (shape_.width == width && shape_.rows == rows) return;
  shape_ = PostedShape{.width = width, .rows = rows};
  shapeNew_ = true;
  wake(lock);
}

void PostedPort::showDevice(unsigned width, unsigned rows) {
  std::uint64_t sequence = 0;
  {
    std::unique_lock lock(mutex_);
    sequence = ++shows_;
    device_ = PostedDevice{.width = width, .rows = rows, .sequence = sequence};
    deviceNew_ = true;
    wake(lock);
  }
  awaitPresent(sequence);
}

void PostedPort::presentWithin(std::uint64_t nanos) { within_ = nanos; }

std::optional<Present> PostedPort::takePresent() {
  const std::lock_guard lock(mutex_);
  return std::exchange(present_, std::nullopt);
}

void PostedPort::awaitPresent(std::uint64_t sequence) {
  // The frame's deadline bounds the wait, so a display that presents late, or seldom,
  // as one in the background does, never holds the run under its rate: the machine,
  // and the sound it makes, keep the run's clock, and the window shows what it can.
  const std::optional<std::uint64_t> within = std::exchange(within_, std::nullopt);
  std::unique_lock lock(mutex_);
  if (!running_ || closed_ || !plan_.pacing.locked || !presentsCome_) return;
  const std::uint64_t longest =
      setup_.showWaitNanos != 0u ? setup_.showWaitNanos : 2u * FramePace(plan_.pacing.rate).wholeNanos();
  const bool cut = within.has_value() && *within < longest;
  const bool came = changed_.wait_for(lock, std::chrono::nanoseconds(cut ? *within : longest),
                                      [this, sequence] { return closed_ || presented_ >= sequence; });
  if (!came && !cut) {
    presentsCome_ = false;
    ++unpresented_;
  }
}

SpeedPlan PostedPort::takeSpeed(const Speed&) {
  const std::lock_guard lock(mutex_);
  plan_ = speedPlan_;
  return plan_;
}

PortsHeld PostedPort::pads(std::uint32_t, bool live) {
  // The devices are read here, on the thread at the sample point, and nothing
  // is posted or waited for.
  if (!live || !setup_.readPads) return PortsHeld{};
  return setup_.readPads();
}

void PostedPort::rate(const std::string& text, std::uint64_t nanos) {
  std::unique_lock lock(mutex_);
  rate_ = PostedRate{.text = text, .nanos = nanos};
  wake(lock);
}

bool PostedPort::closing() {
  const std::lock_guard lock(mutex_);
  return closed_;
}

bool PostedPort::takePause() {
  const std::lock_guard lock(mutex_);
  return std::exchange(pauseAsked_, false);
}

bool PostedPort::takeToggle() {
  const std::lock_guard lock(mutex_);
  return std::exchange(toggleAsked_, false);
}

bool PostedPort::handPaused() {
  const std::lock_guard lock(mutex_);
  return handPaused_;
}

void PostedPort::setHandPaused(bool paused) {
  const std::lock_guard lock(mutex_);
  handPaused_ = paused;
}

bool PostedPort::takeReset() {
  const std::lock_guard lock(mutex_);
  return std::exchange(resetAsked_, false);
}

std::optional<Speed> PostedPort::takeSpeedAsked() {
  const std::lock_guard lock(mutex_);
  return std::exchange(speedAsked_, std::nullopt);
}

std::optional<PanelActions> PostedPort::takePanel() {
  const std::lock_guard lock(mutex_);
  if (panel_.empty()) return std::nullopt;
  const PanelActions did = panel_.front();
  panel_.pop_front();
  return did;
}

std::optional<StateRequest> PostedPort::takeStateRequest() {
  const std::lock_guard lock(mutex_);
  if (stateAsked_.empty()) return std::nullopt;
  StateRequest request = std::move(stateAsked_.front());
  stateAsked_.pop_front();
  return request;
}

void PostedPort::stateDone(StateOutcome outcome) {
  std::unique_lock lock(mutex_);
  stateDone_.push_back(std::move(outcome));
  wake(lock);
}

void PostedPort::idle() {}

void PostedPort::attention() {
  std::unique_lock lock(mutex_);
  attention_ = true;
  wake(lock);
}

void PostedPort::stopped(const std::string& status) {
  std::unique_lock lock(mutex_);
  stopStatus_ = status;
  wake(lock);
}

void PostedPort::resumed(std::uint64_t heldNanos) {
  std::unique_lock lock(mutex_);
  stopStatus_.reset();
  resumed_ = heldNanos;
  wake(lock);
}

// ---- the thread ----

EmulationThread::EmulationThread(GameLoop& game, PostedPort& port, std::function<void()> atStart)
    : game_(game), port_(port), atStart_(std::move(atStart)) {}

EmulationThread::~EmulationThread() {
  if (!thread_.joinable()) return;
  stop();
  join();
}

void EmulationThread::start() {
  port_.begin();
  thread_ = std::thread([this] {
    if (atStart_) atStart_();
    while (game_.step()) {
    }
    port_.end();
  });
}

void EmulationThread::stop() { port_.close(); }

void EmulationThread::join() {
  if (thread_.joinable()) thread_.join();
}

}  // namespace snaggletooth::player
