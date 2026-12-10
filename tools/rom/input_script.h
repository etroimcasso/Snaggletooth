#pragma once

// A recorded run: which buttons are held on which port from which frame, as a
// text file a person writes or a tool exports. The disassembler replays one
// while it runs the cartridge, so the run exercises what a player would — a
// title screen left behind, a menu entered, a level begun — and the trace
// reaches what the boot alone never does. The grammar is `docs/input-script.md`.
//
// A script names frames from power-on, the first being frame 0. A port the
// script names has from power-on what its first line puts in it, with nothing
// pressed until that line; a port it never names has no controller, and reads as
// an empty port. A port may hold a multitap, whose four sockets the script names
// `1a` to `1d` and `2a` to `2d`.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "snaggletooth/snes/snes.h"

namespace snaggletooth::disasm {

// What a controller port holds: nothing, a pad in `pads[0]`, or a multitap with
// its four sockets A to D in `pads`, each a pad or nothing. Under `PortKind::Pad`
// `pads[0]` always holds a pad and the other three are empty; under
// `PortKind::Empty` all four are empty.
struct PortState {
  PortKind kind = PortKind::Empty;
  std::array<std::optional<Joypad>, 4> pads{};

  [[nodiscard]] bool operator==(const PortState&) const noexcept = default;
};

// Puts what `held` describes into `port`: `Snes::setJoypad` for an empty port or a
// pad, `Snes::setMultitap` for a multitap.
//
//   disasm::presentPort(machine, JoypadPort::Two, script.portAt(JoypadPort::Two, frame));
void presentPort(Snes& machine, JoypadPort port, const PortState& held) noexcept;

// One line of a script. A line naming the port itself (`socket` nothing) says
// what is in the port from `frame` on: a multitap where `multitap` is set, no
// controller where `plugged` is false, and otherwise a pad holding exactly the
// buttons in `pad`. A line naming a socket (`socket` 0 to 3 for A to D) says the
// same of one socket of the multitap the port holds, which is never a multitap.
// `pad` is nothing pressed on a line that holds no pad.
struct InputEvent {
  std::uint32_t frame = 0;
  JoypadPort port = JoypadPort::One;
  std::optional<std::uint8_t> socket;
  bool multitap = false;
  bool plugged = true;
  Joypad pad;
};

// A parsed script: its events in frame order, each port word at most once per
// frame, and every socket's line after a `multitap` line for its port.
struct InputScript {
  std::vector<InputEvent> events;

  // Whether the script names `port` anywhere, by the port's own word or by a
  // socket's. A port it names is a port it says something about, which may be
  // that nothing is plugged into it.
  [[nodiscard]] bool names(JoypadPort port) const noexcept;

  // What `port` holds at `frame`. The port's own last line at or before the frame
  // says what is in it, and before the port's first line, what that first line
  // puts there, with nothing pressed. Under a multitap each socket is worked from
  // the socket's lines after that multitap's line, as a port is worked from its
  // own: a socket named there holds a pad from the multitap's line, nothing
  // pressed until its own first line, unless that line is `unplugged`; a socket
  // not named there is empty. A port the script never names is empty at every
  // frame.
  [[nodiscard]] PortState portAt(JoypadPort port, std::uint32_t frame) const noexcept;

  // The pad in `port` at `frame` where the port holds a pad, and nothing where it
  // is empty or holds a multitap.
  [[nodiscard]] std::optional<Joypad> padAt(JoypadPort port, std::uint32_t frame) const noexcept;
};

// A script as text, in the one form this writes: a `frame <n> <port> <buttons>`
// line per event in event order, the port word `1`, `2`, or a socket's `1a` to
// `2d`; buttons in the order the pad shifts them out, `none` for a controller with
// nothing pressed, `unplugged` for no controller and `multitap` for a multitap;
// lower case, single spaces, a newline after every line, no comments.
//
// Two laws hold over it, and the suite pins both: parsing what this writes
// presents the same thing in every port and every socket at every frame as the
// script it was given, and writing that parse back is byte for byte the same text.
[[nodiscard]] std::string writeInputScript(const InputScript& script);

// Reads a script. Nothing, with `error` naming the line and what is wrong with
// it, when a line does not parse: a frame out of order, a port word named twice
// on one frame, a button named twice, a word that is not a button, `multitap` on
// a socket, a socket of a port that holds no multitap.
[[nodiscard]] std::optional<InputScript> parseInputScript(std::string_view text, std::string& error);

// The run a directory holds for `image`: the file `scriptPathFor` names when it
// exists, otherwise the directory's `default.snaginput` when that exists — the run
// every image without one of its own is played through — and otherwise the
// image's own path, which does not exist, so a caller finds no run to replay.
[[nodiscard]] std::filesystem::path scriptFor(const std::filesystem::path& directory,
                                              const std::filesystem::path& image);

// Where a directory of recorded runs keeps the one for `image`: the image's file
// name without its extension, exactly as it is, with `.snaginput` — so
// `Some Game (U).sfc` has `Some Game (U).snaginput`. The file need not exist.
[[nodiscard]] std::filesystem::path scriptPathFor(const std::filesystem::path& directory,
                                                  const std::filesystem::path& image);

}  // namespace snaggletooth::disasm
