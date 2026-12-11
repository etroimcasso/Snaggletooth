#include "player/pads.h"

#include <algorithm>
#include <cstddef>

namespace snaggletooth::player {
namespace {

constexpr PadSource fromButton(PadButton button) {
  return PadSource{.kind = PadSource::Kind::Button,
                   .button = button,
                   .axis = PadAxis::LeftX,
                   .label = FaceLabel::None};
}

constexpr PadSource fromAxisHigh(PadAxis axis) {
  return PadSource{.kind = PadSource::Kind::AxisHigh,
                   .button = PadButton::South,
                   .axis = axis,
                   .label = FaceLabel::None};
}

constexpr PadSource fromAxisLow(PadAxis axis) {
  return PadSource{.kind = PadSource::Kind::AxisLow,
                   .button = PadButton::South,
                   .axis = axis,
                   .label = FaceLabel::None};
}

constexpr PadSource fromLabel(FaceLabel label) {
  return PadSource{.kind = PadSource::Kind::Label,
                   .button = PadButton::South,
                   .axis = PadAxis::LeftX,
                   .label = label};
}

struct NamedSource {
  std::string_view name;
  PadSource source;
};

// Every phrase a configuration file may name a press by. The four face positions
// are compass points and the four letters are letters, which is the distinction the
// whole vocabulary exists to keep: a pad library's own strings call the south
// position "a", and that is exactly the confusion this avoids. A stick's Y runs
// positive downward, so its up is the negative direction.
constexpr NamedSource kSources[] = {
    {"south", fromButton(PadButton::South)},
    {"east", fromButton(PadButton::East)},
    {"west", fromButton(PadButton::West)},
    {"north", fromButton(PadButton::North)},
    {"dpad up", fromButton(PadButton::DpadUp)},
    {"dpad down", fromButton(PadButton::DpadDown)},
    {"dpad left", fromButton(PadButton::DpadLeft)},
    {"dpad right", fromButton(PadButton::DpadRight)},
    {"left shoulder", fromButton(PadButton::LeftShoulder)},
    {"right shoulder", fromButton(PadButton::RightShoulder)},
    {"start", fromButton(PadButton::Start)},
    {"back", fromButton(PadButton::Back)},
    {"guide", fromButton(PadButton::Guide)},
    {"left stick click", fromButton(PadButton::LeftStickClick)},
    {"right stick click", fromButton(PadButton::RightStickClick)},
    {"left trigger", fromAxisHigh(PadAxis::LeftTrigger)},
    {"right trigger", fromAxisHigh(PadAxis::RightTrigger)},
    {"left stick up", fromAxisLow(PadAxis::LeftY)},
    {"left stick down", fromAxisHigh(PadAxis::LeftY)},
    {"left stick left", fromAxisLow(PadAxis::LeftX)},
    {"left stick right", fromAxisHigh(PadAxis::LeftX)},
    {"right stick up", fromAxisLow(PadAxis::RightY)},
    {"right stick down", fromAxisHigh(PadAxis::RightY)},
    {"right stick left", fromAxisLow(PadAxis::RightX)},
    {"right stick right", fromAxisHigh(PadAxis::RightX)},
    {"a", fromLabel(FaceLabel::A)},
    {"b", fromLabel(FaceLabel::B)},
    {"x", fromLabel(FaceLabel::X)},
    {"y", fromLabel(FaceLabel::Y)},
};

constexpr PadFamily kFamilies[] = {
    PadFamily::Nintendo, PadFamily::Sony,     PadFamily::Xbox,
    PadFamily::GameCube, PadFamily::Standard, PadFamily::Unknown,
};

constexpr std::string_view kFamilyNames[] = {
    "nintendo", "sony", "xbox", "gamecube", "standard", "unknown",
};

// A phrase as the tables spell it: lower case, no leading or trailing spaces, and
// runs of spaces and tabs read as one, so `Left  Stick   Up` is `left stick up`.
std::string normalized(std::string_view text) {
  std::string out;
  bool pending = false;
  for (const char c : text) {
    if (c == ' ' || c == '\t') {
      pending = !out.empty();
      continue;
    }
    if (pending) {
      out.push_back(' ');
      pending = false;
    }
    out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
  }
  return out;
}

bool sourceHeld(const PadInput& input, const PadSource& source) {
  switch (source.kind) {
    case PadSource::Kind::Button:
      return input.down(source.button);
    case PadSource::Kind::AxisHigh:
      return input.at(source.axis) > kStickThreshold;
    case PadSource::Kind::AxisLow:
      return input.at(source.axis) < -kStickThreshold;
    case PadSource::Kind::Label:
      // A resolved mapping holds no label: resolving one against the letters a pad
      // prints turns it into the position that carries it, or drops it.
      return false;
  }
  return false;
}

}  // namespace

std::optional<PadButton> FaceLabels::position(FaceLabel label) const noexcept {
  if (label == FaceLabel::None) return std::nullopt;
  constexpr PadButton kFace[4] = {PadButton::South, PadButton::East, PadButton::West,
                                  PadButton::North};
  for (std::size_t i = 0; i < at.size(); ++i) {
    if (at[i] == label) return kFace[i];
  }
  return std::nullopt;
}

void PadInput::press(PadButton button, bool down) noexcept {
  pressed[static_cast<std::size_t>(button)] = down;
}

void PadInput::move(PadAxis which, float position) noexcept {
  axis[static_cast<std::size_t>(which)] = position;
}

bool PadInput::down(PadButton button) const noexcept {
  return pressed[static_cast<std::size_t>(button)];
}

float PadInput::at(PadAxis which) const noexcept {
  return axis[static_cast<std::size_t>(which)];
}

std::string padSourceName(const PadSource& source) {
  for (const NamedSource& named : kSources) {
    if (named.source == source) return std::string(named.name);
  }
  return std::string();
}

std::optional<PadSource> padSourceFromName(std::string_view name) {
  const std::string wanted = normalized(name);
  for (const NamedSource& named : kSources) {
    if (named.name == wanted) return named.source;
  }
  return std::nullopt;
}

std::string_view portSettingName(PortSetting setting) noexcept {
  switch (setting) {
    case PortSetting::Automatic: return "automatic";
    case PortSetting::Controller: return "controller";
    case PortSetting::Multitap: return "multitap";
    case PortSetting::None: return "none";
  }
  return "automatic";
}

std::optional<PortSetting> portSettingFromName(std::string_view name) {
  const std::string wanted = normalized(name);
  for (const PortSetting setting :
       {PortSetting::Automatic, PortSetting::Controller, PortSetting::Multitap, PortSetting::None}) {
    if (portSettingName(setting) == wanted) return setting;
  }
  return std::nullopt;
}

std::string socketName(Socket socket) {
  std::string out = socket.port == JoypadPort::One ? "1" : "2";
  if (socket.slot != 0) out.push_back(static_cast<char>('a' + socket.slot));
  return out;
}

std::string_view portChoiceName(PortChoice choice) noexcept {
  switch (choice) {
    case PortChoice::Auto: return "auto";
    case PortChoice::One: return "1";
    case PortChoice::Two: return "2";
    case PortChoice::OneB: return "1b";
    case PortChoice::OneC: return "1c";
    case PortChoice::OneD: return "1d";
    case PortChoice::TwoB: return "2b";
    case PortChoice::TwoC: return "2c";
    case PortChoice::TwoD: return "2d";
  }
  return "auto";
}

std::optional<PortChoice> portChoiceFromName(std::string_view name) {
  const std::string wanted = normalized(name);
  if (wanted == "1a") return PortChoice::One;
  if (wanted == "2a") return PortChoice::Two;
  for (const PortChoice choice : {PortChoice::Auto, PortChoice::One, PortChoice::Two, PortChoice::OneB,
                                  PortChoice::OneC, PortChoice::OneD, PortChoice::TwoB, PortChoice::TwoC,
                                  PortChoice::TwoD}) {
    if (portChoiceName(choice) == wanted) return choice;
  }
  return std::nullopt;
}

std::optional<Socket> pinnedSocket(PortChoice choice) noexcept {
  switch (choice) {
    case PortChoice::Auto: return std::nullopt;
    case PortChoice::One: return Socket{.port = JoypadPort::One, .slot = 0};
    case PortChoice::Two: return Socket{.port = JoypadPort::Two, .slot = 0};
    case PortChoice::OneB: return Socket{.port = JoypadPort::One, .slot = 1};
    case PortChoice::OneC: return Socket{.port = JoypadPort::One, .slot = 2};
    case PortChoice::OneD: return Socket{.port = JoypadPort::One, .slot = 3};
    case PortChoice::TwoB: return Socket{.port = JoypadPort::Two, .slot = 1};
    case PortChoice::TwoC: return Socket{.port = JoypadPort::Two, .slot = 2};
    case PortChoice::TwoD: return Socket{.port = JoypadPort::Two, .slot = 3};
  }
  return std::nullopt;
}

std::span<const PadFamily> padFamilies() noexcept { return kFamilies; }

std::string_view padFamilyName(PadFamily family) noexcept {
  return kFamilyNames[static_cast<std::size_t>(family)];
}

std::optional<PadFamily> padFamilyFromName(std::string_view name) {
  const std::string wanted = normalized(name);
  for (std::size_t i = 0; i < std::size(kFamilyNames); ++i) {
    if (kFamilyNames[i] == wanted) return kFamilies[i];
  }
  return std::nullopt;
}

std::span<const PadSource> GamepadMap::sourcesFor(Button button) const noexcept {
  return sources[static_cast<std::size_t>(button)];
}

std::span<const KeyId> KeyboardMap::keysFor(Button button) const noexcept {
  return keys[static_cast<std::size_t>(button)];
}

Joypad padFromGamepad(const PadInput& input, const GamepadMap& map) {
  Joypad pad;
  for (const Button button : buttons()) {
    for (const PadSource& source : map.sourcesFor(button)) {
      if (sourceHeld(input, source)) {
        pad.hold(button, true);
        break;
      }
    }
  }
  return pad;
}

Joypad padFromKeyboard(std::span<const KeyId> down, const KeyboardMap& map) {
  Joypad pad;
  for (const Button button : buttons()) {
    for (const KeyId key : map.keysFor(button)) {
      if (std::find(down.begin(), down.end(), key) != down.end()) {
        pad.hold(button, true);
        break;
      }
    }
  }
  return pad;
}

Joypad padFromKeyboard(std::span<const KeyId> down, const KeyboardMap& map, std::span<const KeyId> modifiers) {
  for (const KeyId modifier : modifiers) {
    if (std::find(down.begin(), down.end(), modifier) == down.end()) continue;
    bool mapped = false;
    for (const Button button : buttons()) {
      const std::span<const KeyId> keys = map.keysFor(button);
      if (std::find(keys.begin(), keys.end(), modifier) != keys.end()) {
        mapped = true;
        break;
      }
    }
    // A modifier that is no button makes every key held with it another key.
    if (!mapped) return Joypad{};
  }
  return padFromKeyboard(down, map);
}

Joypad either(const Joypad& a, const Joypad& b) noexcept {
  Joypad both;
  for (const Button button : buttons()) {
    both.hold(button, a.holds(button) || b.holds(button));
  }
  return both;
}

disasm::PortState portState(PortSetting kind, const std::array<std::optional<Joypad>, 4>& seated) {
  disasm::PortState state;
  switch (kind) {
    case PortSetting::None:
      break;
    case PortSetting::Automatic:
      if (seated[0]) {
        state.kind = PortKind::Pad;
        state.pads[0] = seated[0];
      }
      break;
    case PortSetting::Controller:
      state.kind = PortKind::Pad;
      state.pads[0] = seated[0].value_or(Joypad{});
      break;
    case PortSetting::Multitap:
      state.kind = PortKind::Multitap;
      state.pads = seated;
      break;
  }
  return state;
}

void PortAssignment::setKinds(std::array<PortSetting, 2> kinds) {
  kinds_ = kinds;
  for (Seat& seat : seats_) seat.socket.reset();
  for (Seat& seat : seats_) seat.socket = free(seat.wanted);
}

std::optional<Socket> PortAssignment::plug(int controller, PortChoice wanted) {
  for (Seat& seat : seats_) {
    if (seat.controller != controller) continue;
    if (!seat.socket) {
      seat.wanted = wanted;
      seat.socket = free(wanted);
    }
    return seat.socket;
  }
  const std::optional<Socket> socket = free(wanted);
  seats_.push_back(Seat{.controller = controller, .wanted = wanted, .socket = socket});
  return socket;
}

void PortAssignment::unplug(int controller) {
  std::erase_if(seats_, [controller](const Seat& seat) { return seat.controller == controller; });
}

std::optional<int> PortAssignment::on(Socket socket) const noexcept {
  if (!offers(socket)) return std::nullopt;
  for (const Seat& seat : seats_) {
    if (seat.socket == socket) return seat.controller;
  }
  return std::nullopt;
}

std::optional<Socket> PortAssignment::socketOf(int controller) const noexcept {
  for (const Seat& seat : seats_) {
    if (seat.controller == controller) return seat.socket;
  }
  return std::nullopt;
}

bool PortAssignment::offers(Socket socket) const noexcept {
  switch (kinds_[static_cast<std::size_t>(socket.port)]) {
    case PortSetting::Automatic:
    case PortSetting::Controller: return socket.slot == 0;
    case PortSetting::Multitap: return socket.slot < 4;
    case PortSetting::None: return false;
  }
  return false;
}

bool PortAssignment::taken(Socket socket) const noexcept {
  return std::any_of(seats_.begin(), seats_.end(), [socket](const Seat& seat) { return seat.socket == socket; });
}

std::optional<Socket> PortAssignment::free(PortChoice wanted) const noexcept {
  if (const std::optional<Socket> pinned = pinnedSocket(wanted)) {
    if (!offers(*pinned) || taken(*pinned)) return std::nullopt;  // the controller is left idle
    return pinned;
  }
  for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
    for (std::uint8_t slot = 0; slot < 4; ++slot) {
      const Socket socket{.port = port, .slot = slot};
      if (offers(socket) && !taken(socket)) return socket;
    }
  }
  return std::nullopt;  // every socket is full; the controller is left idle
}

void PadRecorder::frame(std::uint32_t at, const PortsHeld& held) {
  if (!first_) first_ = at;
  const bool again = !script_.events.empty() && at == at_;
  at_ = at;
  for (const JoypadPort which : {JoypadPort::One, JoypadPort::Two}) {
    const std::size_t p = static_cast<std::size_t>(which);
    if (!again) before_[p] = last_[p];
    // The first frame writes every port whatever it holds, so a replay's ports are
    // the live run's ports from power-on rather than from the first button pressed.
    if (at == *first_ || held[which] != before_[p] || again) port(at, which, held[which], at == *first_);
    last_[p] = held[which];
  }
}

void PadRecorder::port(std::uint32_t at, JoypadPort which, const disasm::PortState& held, bool whole) {
  const std::size_t p = static_cast<std::size_t>(which);
  const disasm::PortState& was = before_[p];
  std::vector<disasm::InputEvent> lines;
  const auto socketLine = [&](std::uint8_t s) {
    const std::optional<Joypad>& pad = held.pads[s];
    lines.push_back(disasm::InputEvent{.frame = at,
                                       .port = which,
                                       .socket = s,
                                       .multitap = false,
                                       .plugged = pad.has_value(),
                                       .pad = pad.value_or(Joypad{})});
  };
  switch (held.kind) {
    case PortKind::Empty:
      if (whole || was.kind != PortKind::Empty) {
        lines.push_back(disasm::InputEvent{.frame = at,
                                           .port = which,
                                           .socket = std::nullopt,
                                           .multitap = false,
                                           .plugged = false,
                                           .pad = Joypad{}});
      }
      break;
    case PortKind::Pad:
      if (whole || was != held) {
        lines.push_back(disasm::InputEvent{.frame = at,
                                           .port = which,
                                           .socket = std::nullopt,
                                           .multitap = false,
                                           .plugged = true,
                                           .pad = held.pads[0].value_or(Joypad{})});
      }
      break;
    case PortKind::Multitap:
      if (whole || was.kind != PortKind::Multitap) {
        lines.push_back(disasm::InputEvent{.frame = at,
                                           .port = which,
                                           .socket = std::nullopt,
                                           .multitap = true,
                                           .plugged = true,
                                           .pad = Joypad{}});
        for (std::uint8_t s = 0; s < 4; ++s) socketLine(s);
      } else {
        for (std::uint8_t s = 0; s < 4; ++s) {
          if (held.pads[s] != was.pads[s]) socketLine(s);
        }
      }
      break;
  }
  // A frame told again replaces the port's lines for it, in their place.
  std::vector<disasm::InputEvent>& events = script_.events;
  std::size_t place = events.size();
  for (std::size_t i = events.size(); i > 0 && events[i - 1].frame == at; --i) {
    if (events[i - 1].port != which) continue;
    place = i - 1;
    events.erase(events.begin() + static_cast<std::ptrdiff_t>(i - 1));
  }
  events.insert(events.begin() + static_cast<std::ptrdiff_t>(std::min(place, events.size())), lines.begin(),
                lines.end());
}

}  // namespace snaggletooth::player
