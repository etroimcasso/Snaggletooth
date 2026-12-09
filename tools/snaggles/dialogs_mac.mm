// What the Mac needs of AppKit that SDL's calls do not give: a folder the person
// may make as they choose it, with the open panel's New Folder button; a game
// chosen with no window under the chooser, a panel of its own beside the menu bar
// rather than a modal one that holds the menus until it is answered; and a window
// that floats over Snaggles's others, as an inspector does, a full-screen game's
// among them.

#include "snaggles/dialogs.h"

#import <AppKit/AppKit.h>

#include <filesystem>
#include <optional>

#include "SDL3/SDL_properties.h"
#include "SDL3/SDL_video.h"

namespace snaggletooth::snaggles {
namespace {

// The game chooser open with no window under it, and what it answers.
NSOpenPanel* freePanel = nil;
Ask freeAsk = Ask::OpenGame;

NSWindow* windowOf(SDL_Window* window) {
  if (window == nullptr) return nil;
  return (__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                    SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
}

// `panel` as a sheet over `parent`, or as a panel of its own where there is none;
// its answer pushed as `ask`'s.
void begin(NSOpenPanel* panel, Ask ask, SDL_Window* parent) {
  void (^chosen)(NSModalResponse) = ^(NSModalResponse response) {
    if (panel == freePanel) freePanel = nil;
    std::optional<std::filesystem::path> path;
    if (response == NSModalResponseOK && panel.URL != nil) path = std::filesystem::path(panel.URL.fileSystemRepresentation);
    pushAnswer(ask, path);
  };
  if (NSWindow* over = windowOf(parent)) {
    [panel beginSheetModalForWindow:over completionHandler:chosen];
    return;
  }
  freePanel = panel;
  freeAsk = ask;
  [panel beginWithCompletionHandler:chosen];
}

}  // namespace

void askForNewFolder(Ask ask, SDL_Window* parent) {
  NSOpenPanel* panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = NO;
  panel.canChooseDirectories = YES;
  panel.canCreateDirectories = YES;
  panel.allowsMultipleSelection = NO;
  panel.prompt = @"Choose";
  begin(panel, ask, parent);
}

void askForGame(Ask ask, SDL_Window* parent) {
  // A game chooser already open on its own is brought forward where it answers the
  // same question, and closed where it answers another.
  if (parent == nullptr && freePanel != nil) {
    if (freeAsk == ask) {
      [freePanel makeKeyAndOrderFront:nil];
      return;
    }
    dismissFreeChooser();
  }
  NSOpenPanel* panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = YES;
  panel.canChooseDirectories = NO;
  panel.allowsMultipleSelection = NO;
  begin(panel, ask, parent);
}

void dismissFreeChooser() {
  if (freePanel != nil) [freePanel cancel:nil];
}

void floatOverSnaggles(SDL_Window* window) {
  NSWindow* floating = windowOf(window);
  if (floating == nil) return;
  floating.level = NSFloatingWindowLevel;
  floating.hidesOnDeactivate = YES;
  // It shows over a game's window in full screen, in that window's own space.
  floating.collectionBehavior |= NSWindowCollectionBehaviorFullScreenAuxiliary;
}

}  // namespace snaggletooth::snaggles
