#pragma once

// Turning what a person is holding into what the machine's controller ports hold.
//
// The controller itself is the machine's — `Button`, `Joypad` and `JoypadPort` are
// the console's own, declared in `snaggletooth/snes/snes.h`, and an application
// embedding the core speaks them without any of this. What is here is the other
// side: the modern hardware a person actually has in their hands, and the mapping
// from one to the other. It answers with the `Joypad` value `Snes::setJoypad` takes,
// and for a whole port, a multitap's four sockets included, with the
// `disasm::PortState` `disasm::presentPort` puts into the machine, so this layer
// composes or it disappears.
//
// Nothing here opens a device, reads an event or touches a file. An application that
// owns a keyboard and some gamepads reports their state; these functions do the rest.
// An application that already knows which pad is player one and what its buttons
// mean links none of it and loses nothing.
//
// A press on a pad is named by WHERE IT SITS rather than by the letter printed on
// it, because the letter moves between families and the position does not: the
// button under the thumb's south position is the SNES's B on every pad ever made,
// whatever its face says. The one family addressed by its letters is the GameCube,
// whose four letters are the SNES's four letters — and it is addressed that way by
// naming the letters a pad prints, which the application reports, so no table here
// can drift from a pad.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "rom/input_script.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {

// Where a press sits on a modern pad. The four face positions are compass points
// because that is what they are — the letters printed over them differ by family and
// are handled separately, below.
enum class PadButton : std::uint8_t {
  South, East, West, North,
  DpadUp, DpadDown, DpadLeft, DpadRight,
  LeftShoulder, RightShoulder,
  Start, Back, Guide,
  LeftStickClick, RightStickClick,
};
inline constexpr std::size_t kPadButtonCount = 15;

// A pad's two sticks and two triggers. A stick runs from -1 to 1 with its Y positive
// DOWNWARD, which is how every pad reports one; a trigger runs from 0 to 1.
enum class PadAxis : std::uint8_t {
  LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger,
};
inline constexpr std::size_t kPadAxisCount = 6;

// How far a stick leaves its center before it counts as pointing somewhere. A stick
// is an analog control answering a question with two answers, so the line is drawn
// once here rather than per button.
inline constexpr float kStickThreshold = 0.5f;

// The letter printed on a face button. `None` is a pad that prints nothing there,
// which is an ordinary answer rather than an error.
enum class FaceLabel : std::uint8_t { None, A, B, X, Y };

// The four letters a pad prints at its four face positions, in the order south,
// east, west, north. The application that owns the pad reports them — no table here
// decides what a pad prints, so nothing here can be wrong about one.
struct FaceLabels {
  std::array<FaceLabel, 4> at{FaceLabel::None, FaceLabel::None, FaceLabel::None, FaceLabel::None};

  // Which position carries a letter, or nothing where the pad prints it nowhere.
  [[nodiscard]] std::optional<PadButton> position(FaceLabel label) const noexcept;

  [[nodiscard]] bool operator==(const FaceLabels&) const noexcept = default;
};

// The three face layouts a pad has, as values to write a configuration against and to
// hand to these functions in a test. A running tool reads the letters off the pad in
// front of it instead.
inline constexpr FaceLabels kAbxy{{FaceLabel::A, FaceLabel::B, FaceLabel::X, FaceLabel::Y}};
inline constexpr FaceLabels kAxby{{FaceLabel::A, FaceLabel::X, FaceLabel::B, FaceLabel::Y}};
inline constexpr FaceLabels kBayx{{FaceLabel::B, FaceLabel::A, FaceLabel::Y, FaceLabel::X}};
inline constexpr FaceLabels kNoLabels{};

// One pad's state for one frame, as the application that owns the device reports it.
struct PadInput {
  std::array<bool, kPadButtonCount> pressed{};
  std::array<float, kPadAxisCount> axis{};

  void press(PadButton button, bool down) noexcept;
  void move(PadAxis which, float position) noexcept;

  [[nodiscard]] bool down(PadButton button) const noexcept;
  [[nodiscard]] float at(PadAxis which) const noexcept;
};

// A key, as the application that owns the keyboard numbers them. Nothing here reads
// the number: a key is compared to the keys a configuration named and to nothing
// else, so whatever numbering the application already has is the right one.
using KeyId = int;

// Where a press on a pad comes from.
struct PadSource {
  enum class Kind : std::uint8_t {
    Button,     // a position on the pad
    AxisHigh,   // an axis past the threshold in its positive direction
    AxisLow,    // an axis past the threshold in its negative direction
    Label,      // the button a pad prints this letter on, whichever position that is
  };

  Kind kind = Kind::Button;
  PadButton button = PadButton::South;
  PadAxis axis = PadAxis::LeftX;
  FaceLabel label = FaceLabel::None;

  [[nodiscard]] bool operator==(const PadSource&) const noexcept = default;
};

// What a pad source is called in a configuration file — `south`, `left stick up`,
// `right trigger` — and the source a phrase stands for, or nothing for a phrase that
// names none. Read in any case, with runs of spaces read as one.
[[nodiscard]] std::string padSourceName(const PadSource& source);
[[nodiscard]] std::optional<PadSource> padSourceFromName(std::string_view name);

// What a person says a controller port holds. `Automatic` is a controller while
// the keyboard or a pad is seated in the port, and an empty port while neither
// is; `Controller` is a controller whether or not anything drives it, so a
// program sees a pad with nothing pressed; `Multitap` is a multitap with four
// sockets, each filled as an `Automatic` port is; `None` is an empty port
// whatever is plugged into the computer. The names are `automatic`,
// `controller`, `multitap` and `none`, read in any case.
enum class PortSetting : std::uint8_t { Automatic, Controller, Multitap, None };
[[nodiscard]] std::string_view portSettingName(PortSetting setting) noexcept;
[[nodiscard]] std::optional<PortSetting> portSettingFromName(std::string_view name);

// A place a controller is put: `slot` 0 is the port itself, which is socket A
// where the port holds a multitap, and 1 to 3 are sockets B to D. `socketName`
// answers `1` or `2` for slot 0 and `1b` to `2d` for the others.
struct Socket {
  JoypadPort port = JoypadPort::One;
  std::uint8_t slot = 0;

  [[nodiscard]] bool operator==(const Socket&) const noexcept = default;
};
[[nodiscard]] std::string socketName(Socket socket);

// Which port or socket a controller is put on. `Auto` takes the lowest socket
// free when the controller arrives, in the order port 1, then port 2, each
// port's sockets in order where it holds a multitap. `One` and `Two` are a
// port, which is its socket A where a multitap stands; the other six are
// sockets B to D, which exist only where the port holds a multitap.
//
// The names are `auto`, `1`, `2`, and `1b` to `1d` and `2b` to `2d`; `1a` and
// `2a` read as `1` and `2`. `portChoiceFromName` reads any case;
// `portChoiceName` writes lower case, `1` and `2` for a port.
enum class PortChoice : std::uint8_t { Auto, One, Two, OneB, OneC, OneD, TwoB, TwoC, TwoD };
[[nodiscard]] std::string_view portChoiceName(PortChoice choice) noexcept;
[[nodiscard]] std::optional<PortChoice> portChoiceFromName(std::string_view name);

// The socket a choice pins a controller to, and nothing for `Auto`.
[[nodiscard]] std::optional<Socket> pinnedSocket(PortChoice choice) noexcept;

// The pad families a configuration can give a section of its own. The family decides
// which section applies and what the tool reports when a pad is opened; it decides
// nothing about which button is which, because the positions answer that and the
// printed letters answer the rest.
enum class PadFamily : std::uint8_t { Nintendo, Sony, Xbox, GameCube, Standard, Unknown };

// Every family, and what a family is called in a section header and in a report.
[[nodiscard]] std::span<const PadFamily> padFamilies() noexcept;
[[nodiscard]] std::string_view padFamilyName(PadFamily family) noexcept;
[[nodiscard]] std::optional<PadFamily> padFamilyFromName(std::string_view name);

// A pad's mapping, resolved for one pad: what each of the console's twelve buttons
// is held by, and which port or socket the pad goes to.
struct GamepadMap {
  std::array<std::vector<PadSource>, kButtonCount> sources{};
  PortChoice port = PortChoice::Auto;

  // Whether the configuration named a letter this pad does not print, so nothing is
  // bound to it. The tool says so once when the pad is opened rather than leaving a
  // button quietly dead.
  bool unprintedLabel = false;

  [[nodiscard]] std::span<const PadSource> sourcesFor(Button button) const noexcept;
};

// The keyboard's mapping: what each of the twelve buttons is held by, and which
// port or socket the keyboard is on.
struct KeyboardMap {
  std::array<std::vector<KeyId>, kButtonCount> keys{};
  Socket port;

  [[nodiscard]] std::span<const KeyId> keysFor(Button button) const noexcept;
};

// The twelve buttons a pad in this state holds under this mapping. A button with more
// than one source is held when any of them is.
[[nodiscard]] Joypad padFromGamepad(const PadInput& input, const GamepadMap& map);

// The twelve buttons the keys held down hold under this mapping.
[[nodiscard]] Joypad padFromKeyboard(std::span<const KeyId> down, const KeyboardMap& map);

// The same for a keyboard whose modifier keys the application names, where a key
// held with a modifier is another key than the key alone: while a key of
// `modifiers` is down that the mapping gives to no button, the keyboard holds no
// button at all, so Alt+Return is not Return. A modifier key the mapping gives to a
// button is that button and makes no chord. The answer is worked from the keys
// down at the moment of the call, and nothing is held back or remembered.
//
//   const player::KeyId modifiers[] = {leftControl, rightControl, leftShift, rightShift,
//                                      leftAlt, rightAlt, leftCommand, rightCommand};
//   machine.setJoypad(JoypadPort::One, player::padFromKeyboard(down, map, modifiers));
[[nodiscard]] Joypad padFromKeyboard(std::span<const KeyId> down, const KeyboardMap& map,
                                     std::span<const KeyId> modifiers);

// Every button either of them holds. A person with a pad in hand and a hand on the
// keyboard is one player, so the two sources on a port are added rather than one
// replacing the other.
[[nodiscard]] Joypad either(const Joypad& a, const Joypad& b) noexcept;

// Which socket each controller takes as controllers arrive and leave, over the
// kinds the two ports are set to. A port set to `Automatic` or `Controller`
// offers one socket, slot 0; a multitap offers four; `None` offers none. The
// first controller to arrive takes the lowest socket free, a controller that
// pins a socket takes that one, and a controller with nowhere to go is kept,
// idle. Pulling one out frees its socket for the next to arrive. Setting the
// kinds again seats every controller kept afresh, in the order each arrived and
// each with its own choice, so one idle for want of a socket takes one when a
// multitap appears, and one in socket C is left idle when the multitap goes.
//
// It is a value with no device in it: an application drives it from whatever its own
// device layer tells it, and one that assigns ports its own way ignores it.
//
//   player::PortAssignment ports;
//   ports.setKinds({player::PortSetting::Automatic, player::PortSetting::Multitap});
//   ports.plug(10, player::PortChoice::Auto);  // port 1
//   ports.plug(20, player::PortChoice::Auto);  // port 2, socket A
//   ports.plug(30, player::PortChoice::TwoD);  // port 2, socket D
class PortAssignment {
 public:
  // What each port is set to hold; both `Automatic` until this is called.
  void setKinds(std::array<PortSetting, 2> kinds);
  [[nodiscard]] std::array<PortSetting, 2> kinds() const noexcept { return kinds_; }

  // Puts a controller in and answers the socket it took, or nothing where none
  // is free or the socket it pins is not there, the controller kept, idle. A
  // controller already in keeps the socket it has; one kept idle takes a socket
  // now where one is free.
  [[nodiscard]] std::optional<Socket> plug(int controller, PortChoice wanted);

  // Takes a controller out, freeing whatever socket it held. A controller that is not
  // in does nothing.
  void unplug(int controller);

  // Which controller is in a socket, or nothing where the socket is empty or the
  // port does not offer it.
  [[nodiscard]] std::optional<int> on(Socket socket) const noexcept;

  // The socket a controller is in, or nothing where it is idle or not in.
  [[nodiscard]] std::optional<Socket> socketOf(int controller) const noexcept;

 private:
  struct Seat {
    int controller = 0;
    PortChoice wanted = PortChoice::Auto;
    std::optional<Socket> socket;
  };

  [[nodiscard]] bool offers(Socket socket) const noexcept;
  [[nodiscard]] bool taken(Socket socket) const noexcept;
  [[nodiscard]] std::optional<Socket> free(PortChoice wanted) const noexcept;

  std::array<PortSetting, 2> kinds_{PortSetting::Automatic, PortSetting::Automatic};
  std::vector<Seat> seats_;  // every controller in, in the order each arrived
};

// What a port set to `kind` holds, from what drives each of its sockets:
// `seated[s]` is the buttons of everything seated in socket `s`, added
// (`either`), or nothing where nothing is seated there. `Automatic` is a pad
// where something drives slot 0 and an empty port otherwise; `Controller` a pad
// always, nothing pressed where nothing drives it; `None` an empty port; and
// `Multitap` a multitap whose sockets hold what drives them, each socket nothing
// drives empty. Only slot 0 is read but under `Multitap`.
//
//   const disasm::PortState held = player::portState(PortSetting::Automatic, {keyboard, std::nullopt,
//                                                                            std::nullopt, std::nullopt});
//   disasm::presentPort(machine, JoypadPort::One, held);
[[nodiscard]] disasm::PortState portState(PortSetting kind, const std::array<std::optional<Joypad>, 4>& seated);

// What the two ports hold at a frame's sample point.
struct PortsHeld {
  disasm::PortState one;
  disasm::PortState two;

  [[nodiscard]] const disasm::PortState& operator[](JoypadPort port) const noexcept {
    return port == JoypadPort::One ? one : two;
  }
  [[nodiscard]] bool operator==(const PortsHeld&) const noexcept = default;
};

// The run as a script, so what a person did once is replayed exactly afterwards.
//
// It is told what each port holds every frame and keeps lines only where that
// changed from the frame before: a button, a controller arriving or leaving, a
// multitap put in or taken out, or one of its sockets changing. A multitap put in
// is written as its `multitap` line and a line for each of its four sockets. The
// first frame told writes every port, and every socket of a multitap, whatever it
// holds, so a replay's ports are the live run's ports from power-on and a program
// that looks for a controller before one arrived sees on replay what it saw live.
// A frame told twice keeps what it was told last: the second telling replaces the
// port's lines for that frame in their place.
class PadRecorder {
 public:
  void frame(std::uint32_t at, const PortsHeld& held);

  [[nodiscard]] const disasm::InputScript& script() const noexcept { return script_; }

 private:
  void port(std::uint32_t at, JoypadPort which, const disasm::PortState& held, bool whole);

  disasm::InputScript script_;
  std::array<disasm::PortState, 2> before_{};  // what each port held before the frame last told
  std::array<disasm::PortState, 2> last_{};    // what each port holds as last told
  std::optional<std::uint32_t> first_;         // the first frame told
  std::uint32_t at_ = 0;                       // the frame last told
};

}  // namespace snaggletooth::player
