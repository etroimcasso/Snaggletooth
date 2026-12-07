#pragma once

// The New Disassembly window's contents, drawn with Dear ImGui's core into the
// frame the caller began: the game and the folder, each with Choose…, the line
// saying the game is copied in, and Cancel and Create, Create answering only once
// both are chosen.
//
//   Game:    Some Game.sfc                      Choose…
//   Folder:  /Users/me/Disassemblies/Game       Choose…
//   Snaggles copies the game into the folder, so the disassembly has everything it needs in one place.
//                                                Cancel   Create
//
//   const snaggles::NewDisassemblyActions did = snaggles::drawNewDisassembly(chosen);
//   if (did.chooseGame) snaggles::askForFile(snaggles::Ask::DisassemblyGame, window);
//   if (did.create) create(*chosen.game, *chosen.folder);
//
// Nothing here opens a window or touches a file.

#include <filesystem>
#include <optional>

#include "snaggles/view_layout.h"

namespace snaggletooth::snaggles {

// What the person has chosen so far.
struct NewDisassemblyChoice {
  std::optional<std::filesystem::path> game;
  std::optional<std::filesystem::path> folder;
};

struct NewDisassemblyActions {
  bool chooseGame = false;
  bool chooseFolder = false;
  bool cancel = false;
  bool create = false;  // only with both chosen
};

[[nodiscard]] NewDisassemblyActions drawNewDisassembly(const NewDisassemblyChoice& chosen,
                                                       ViewLayout* layout = nullptr);

}  // namespace snaggletooth::snaggles
