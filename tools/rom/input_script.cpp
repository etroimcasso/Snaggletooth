#include "rom/input_script.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <string>
#include <vector>

namespace snaggletooth::disasm {
namespace {

std::string lower(std::string_view word) {
  std::string out(word);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// The words of a line up to its comment, split on spaces and tabs.
std::vector<std::string> words(std::string_view line) {
  const std::size_t comment = line.find(';');
  if (comment != std::string_view::npos) line = line.substr(0, comment);
  std::vector<std::string> out;
  std::string word;
  for (const char c : line) {
    if (c == ' ' || c == '\t' || c == '\r') {
      if (!word.empty()) out.push_back(word);
      word.clear();
    } else {
      word.push_back(c);
    }
  }
  if (!word.empty()) out.push_back(word);
  return out;
}

// Sets the named button on `pad`; false for a word that names none. The names are
// the machine's own, so a script, a configuration file and a program that prints a
// button all spell the twelve the same way.
bool press(Joypad& pad, const std::string& name, bool& already) {
  const std::optional<Button> button = buttonFromName(name);
  if (!button) return false;
  already = pad.holds(*button);
  pad.hold(*button, true);
  return true;
}

// The twelve, spaced, for the refusal that names what a button word may be.
std::string buttonList() {
  std::string out;
  for (const Button button : snaggletooth::buttons()) {
    if (!out.empty()) out.push_back(' ');
    out.append(buttonName(button));
  }
  return out;
}

// The word a line names its port or socket by: `1`, `2`, or `1a` to `2d`.
std::string portWord(JoypadPort port, const std::optional<std::uint8_t>& socket) {
  std::string out = port == JoypadPort::One ? "1" : "2";
  if (socket) out.push_back(static_cast<char>('a' + *socket));
  return out;
}

// What a run of lines leaves in one place, a port or a socket, at `frame`: the
// last of them at or before the frame, and before the first, what the first puts
// there with nothing pressed. Nothing where no line names the place.
struct Place {
  const InputEvent* first = nullptr;
  const InputEvent* governing = nullptr;

  void see(const InputEvent& e, std::uint32_t frame) {
    if (first == nullptr) first = &e;
    if (e.frame <= frame) governing = &e;
  }
  [[nodiscard]] const InputEvent* said() const { return governing != nullptr ? governing : first; }
  [[nodiscard]] std::optional<Joypad> pad() const {
    const InputEvent* line = said();
    if (line == nullptr || !line->plugged) return std::nullopt;
    return governing != nullptr ? governing->pad : Joypad{};
  }
};

}  // namespace

void presentPort(Snes& machine, JoypadPort port, const PortState& held) noexcept {
  switch (held.kind) {
    case PortKind::Empty:
      machine.setJoypad(port, std::nullopt);
      return;
    case PortKind::Pad:
      machine.setJoypad(port, held.pads[0]);
      return;
    case PortKind::Multitap:
      machine.setMultitap(port, Multitap{.pads = held.pads});
      return;
  }
}

bool InputScript::names(JoypadPort port) const noexcept {
  return std::any_of(events.begin(), events.end(),
                     [port](const InputEvent& e) { return e.port == port; });
}

PortState InputScript::portAt(JoypadPort port, std::uint32_t frame) const noexcept {
  // The port's own lines say what is in it; the lines run in frame order, so the
  // last one at or before the frame is the one that governs it.
  Place own;
  std::size_t at = events.size();
  for (std::size_t i = 0; i < events.size(); ++i) {
    const InputEvent& e = events[i];
    if (e.port != port || e.socket) continue;
    if (e.frame > frame && own.first != nullptr) break;
    own.see(e, frame);
    at = i;
    if (e.frame > frame) break;  // the first line, after the frame
  }
  const InputEvent* said = own.said();
  if (said == nullptr) return PortState{};  // a port the script never names
  if (!said->multitap) {
    const std::optional<Joypad> pad = own.pad();
    if (!pad) return PortState{};
    return PortState{.kind = PortKind::Pad, .pads = {pad, std::nullopt, std::nullopt, std::nullopt}};
  }
  // A multitap: each socket from the socket's own lines after the multitap's line,
  // up to the port's next line of its own, which takes the multitap out.
  std::array<Place, 4> sockets;
  for (std::size_t i = at + 1; i < events.size(); ++i) {
    const InputEvent& e = events[i];
    if (e.port != port) continue;
    if (!e.socket) break;
    sockets[*e.socket].see(e, frame);
  }
  PortState held{.kind = PortKind::Multitap, .pads = {}};
  for (std::size_t s = 0; s < sockets.size(); ++s) held.pads[s] = sockets[s].pad();
  return held;
}

std::optional<Joypad> InputScript::padAt(JoypadPort port, std::uint32_t frame) const noexcept {
  const PortState held = portAt(port, frame);
  if (held.kind != PortKind::Pad) return std::nullopt;
  return held.pads[0];
}

std::string writeInputScript(const InputScript& script) {
  std::string out;
  for (const InputEvent& e : script.events) {
    out += "frame ";
    out += std::to_string(e.frame);
    out.push_back(' ');
    out += portWord(e.port, e.socket);
    out.push_back(' ');
    if (e.multitap) {
      out += "multitap";
    } else if (!e.plugged) {
      out += "unplugged";
    } else {
      std::size_t written = 0;
      for (const Button button : snaggletooth::buttons()) {
        if (!e.pad.holds(button)) continue;
        if (written++ != 0) out.push_back(' ');
        out.append(buttonName(button));
      }
      if (written == 0) out += "none";
    }
    out.push_back('\n');
  }
  return out;
}

std::optional<InputScript> parseInputScript(std::string_view text, std::string& error) {
  InputScript script;
  // Whether each port holds a multitap as of the lines read so far, which a
  // socket's line needs.
  std::array<bool, 2> tapStands{};
  std::size_t lineNumber = 0;
  std::size_t start = 0;
  while (start <= text.size()) {
    const std::size_t end = text.find('\n', start);
    const std::string_view line =
        text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    start = end == std::string_view::npos ? text.size() + 1 : end + 1;
    ++lineNumber;

    const std::vector<std::string> field = words(line);
    if (field.empty()) continue;
    const auto fail = [&](const std::string& why) {
      error = "line " + std::to_string(lineNumber) + ": " + why;
      return std::optional<InputScript>{};
    };

    if (lower(field[0]) != "frame") return fail("a line begins with `frame`, not `" + field[0] + "`");
    if (field.size() < 4) return fail("`frame <n> <port> <buttons>` needs a frame, a port and at least one button word");

    std::uint32_t frame = 0;
    const std::string& number = field[1];
    const std::from_chars_result parsed =
        std::from_chars(number.data(), number.data() + number.size(), frame);
    if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size()) {
      return fail("`" + number + "` is not a frame number");
    }
    if (!script.events.empty() && frame < script.events.back().frame) {
      return fail("frame " + number + " comes after frame " +
                  std::to_string(script.events.back().frame) + "; lines run in frame order");
    }

    const std::string word = lower(field[2]);
    JoypadPort port;
    std::optional<std::uint8_t> socket;
    if (word.empty() || (word[0] != '1' && word[0] != '2') || word.size() > 2 ||
        (word.size() == 2 && (word[1] < 'a' || word[1] > 'd'))) {
      return fail("`" + field[2] + "` is not a port; the ports are 1 and 2, and a multitap's sockets 1a to 1d and 2a to 2d");
    }
    port = word[0] == '1' ? JoypadPort::One : JoypadPort::Two;
    if (word.size() == 2) socket = static_cast<std::uint8_t>(word[1] - 'a');
    for (const InputEvent& e : script.events) {
      if (e.frame == frame && e.port == port && e.socket == socket) {
        return fail("port " + word + " is already given for frame " + number);
      }
    }

    Joypad pad;
    bool plugged = true;
    bool multitap = false;
    if (field.size() == 4 && lower(field[3]) == "multitap") {
      if (socket) return fail("`multitap` names what is in a port; `" + word + "` is a socket");
      multitap = true;
    } else if (field.size() == 4 && lower(field[3]) == "none") {
      // a controller with nothing pressed
    } else if (field.size() == 4 && lower(field[3]) == "unplugged") {
      plugged = false;  // no controller in the port or the socket from this frame
    } else {
      for (std::size_t i = 3; i < field.size(); ++i) {
        const std::string name = lower(field[i]);
        bool already = false;
        if (name == "none") return fail("`none` stands alone; it is not a button");
        if (name == "unplugged") return fail("`unplugged` stands alone; it is not a button");
        if (name == "multitap") return fail("`multitap` stands alone; it is not a button");
        if (!press(pad, name, already)) {
          return fail("`" + field[i] + "` is not a button; the buttons are " + buttonList() +
                      ", or none");
        }
        if (already) return fail("`" + field[i] + "` is named twice");
      }
    }
    bool& stands = tapStands[static_cast<std::size_t>(port)];
    if (socket && !stands) {
      const char* const portNumber = port == JoypadPort::One ? "1" : "2";
      return fail("`" + word + "` is a socket of a multitap, and port " + portNumber +
                  " holds none; say `frame <n> " + portNumber + " multitap` first");
    }
    if (!socket) stands = multitap;
    script.events.push_back(InputEvent{
        .frame = frame, .port = port, .socket = socket, .multitap = multitap, .plugged = plugged, .pad = pad});
  }
  return script;
}

std::filesystem::path scriptPathFor(const std::filesystem::path& directory,
                                    const std::filesystem::path& image) {
  return directory / (image.stem().string() + ".snaginput");
}

std::filesystem::path scriptFor(const std::filesystem::path& directory,
                                const std::filesystem::path& image) {
  const std::filesystem::path own = scriptPathFor(directory, image);
  if (std::filesystem::is_regular_file(own)) return own;
  const std::filesystem::path fallback = directory / "default.snaginput";
  if (std::filesystem::is_regular_file(fallback)) return fallback;
  return own;
}

}  // namespace snaggletooth::disasm
