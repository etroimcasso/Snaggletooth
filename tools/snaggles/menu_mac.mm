// The Mac's menu bar: AppKit's own, built from the menu model.

#include "snaggles/menu_platform.h"

#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "player/pad_config.h"
#include "snaggles/dialogs.h"
#include "snaggletooth/version.h"

namespace snaggles = snaggletooth::snaggles;

namespace {

// Every item of the last model, depth first, each NSMenuItem's tag its place
// here; and what the bar was built from, so a model that differs only in what is
// enabled and checked keeps the bar AppKit already has.
std::vector<snaggles::MenuItem> modelItems;
std::string builtFrom;

NSString* text(std::string_view utf8) {
  return [[NSString alloc] initWithBytes:utf8.data() length:utf8.size() encoding:NSUTF8StringEncoding];
}

// The model's items, depth first, as the tags number them.
void flatten(const std::vector<snaggles::MenuItem>& items, std::vector<snaggles::MenuItem>& out) {
  for (const snaggles::MenuItem& item : items) {
    out.push_back(item);
    flatten(item.submenu, out);
  }
}

// What the bar's shape is made of: every title, chord and command in order.
void describe(const std::vector<snaggles::MenuItem>& items, std::string& out) {
  for (const snaggles::MenuItem& item : items) {
    out += item.separator ? std::string("-") : item.title;
    out += '\t';
    out += item.chord;
    out += '\t';
    out += std::to_string(static_cast<int>(item.command));
    out += '\n';
    if (!item.submenu.empty()) {
      out += "{\n";
      describe(item.submenu, out);
      out += "}\n";
    }
  }
}

}  // namespace

// The one target of every item Snaggles acts on itself.
@interface SnagglesMenuTarget : NSObject <NSMenuItemValidation>
@end

@implementation SnagglesMenuTarget

- (void)perform:(NSMenuItem*)sender {
  const auto at = static_cast<std::size_t>(sender.tag);
  if (at < modelItems.size()) snaggles::pushCommand(modelItems[at].command, modelItems[at].value);
}

- (void)about:(id)sender {
  (void)sender;
  [NSApp orderFrontStandardAboutPanelWithOptions:@{
    NSAboutPanelOptionApplicationName : @"Snaggles",
    NSAboutPanelOptionApplicationVersion : text(snaggletooth::version()),
  }];
}

- (BOOL)validateMenuItem:(NSMenuItem*)item {
  if (item.action == @selector(about:)) return YES;
  const auto at = static_cast<std::size_t>(item.tag);
  if (at >= modelItems.size()) return NO;
  item.state = modelItems[at].checked ? NSControlStateValueOn : NSControlStateValueOff;
  return modelItems[at].enabled ? YES : NO;
}

// A click on the Dock icon: the request to show a window, where none shows.
- (void)reopen:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)reply {
  (void)event;
  (void)reply;
  for (NSWindow* window in NSApp.windows) {
    if (window.visible || window.miniaturized) return;
  }
  snaggles::pushReopen();
}

@end

namespace {

SnagglesMenuTarget* target = nil;

NSEventModifierFlags maskOf(std::uint8_t modifiers) {
  NSEventModifierFlags mask = 0;
  if ((modifiers & snaggletooth::player::kModifierCmd) != 0u) mask |= NSEventModifierFlagCommand;
  if ((modifiers & snaggletooth::player::kModifierCtrl) != 0u) mask |= NSEventModifierFlagControl;
  if ((modifiers & snaggletooth::player::kModifierAlt) != 0u) mask |= NSEventModifierFlagOption;
  if ((modifiers & snaggletooth::player::kModifierShift) != 0u) mask |= NSEventModifierFlagShift;
  return mask;
}

// The item AppKit shows for `item`, its tag `tag`; the counter moves past every
// item made, the submenu's included, in the order `flatten` numbers them.
NSMenuItem* make(const snaggles::MenuItem& item, NSInteger& tag) {
  if (item.separator) {
    ++tag;
    return [NSMenuItem separatorItem];
  }
  NSMenuItem* made = [[NSMenuItem alloc] initWithTitle:text(item.title) action:nil keyEquivalent:@""];
  made.tag = tag++;
  switch (item.command) {
    case snaggles::Command::About:
      made.action = @selector(about:);
      made.target = target;
      break;
    case snaggles::Command::Services: {
      NSMenu* services = [[NSMenu alloc] initWithTitle:text(item.title)];
      made.submenu = services;
      [NSApp setServicesMenu:services];
      break;
    }
    case snaggles::Command::Hide: made.action = @selector(hide:); break;
    case snaggles::Command::HideOthers: made.action = @selector(hideOtherApplications:); break;
    case snaggles::Command::ShowAll: made.action = @selector(unhideAllApplications:); break;
    case snaggles::Command::Quit: made.action = @selector(terminate:); break;
    case snaggles::Command::Minimize: made.action = @selector(performMiniaturize:); break;
    case snaggles::Command::Zoom: made.action = @selector(performZoom:); break;
    case snaggles::Command::BringAllToFront: made.action = @selector(arrangeInFront:); break;
    default:
      if (item.submenu.empty()) {
        made.action = @selector(perform:);
        made.target = target;
      }
      break;
  }
  if (item.keys && snaggles::menuCarries(*item.keys, snaggles::Platform::Mac)) {
    std::string key = item.keys->key == "Return" ? std::string("\r") : item.keys->key;
    for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    made.keyEquivalent = text(key);
    made.keyEquivalentModifierMask = maskOf(item.keys->modifiers);
  }
  if (!item.submenu.empty()) {
    NSMenu* submenu = [[NSMenu alloc] initWithTitle:text(item.title)];
    for (const snaggles::MenuItem& sub : item.submenu) [submenu addItem:make(sub, tag)];
    made.submenu = submenu;
  }
  return made;
}

void build(const std::vector<snaggles::Menu>& bar) {
  NSMenu* main = [[NSMenu alloc] initWithTitle:@""];
  NSInteger tag = 0;
  for (std::size_t i = 0; i < bar.size(); ++i) {
    const snaggles::Menu& menu = bar[i];
    NSMenuItem* top = [[NSMenuItem alloc] initWithTitle:text(menu.title) action:nil keyEquivalent:@""];
    NSMenu* submenu = [[NSMenu alloc] initWithTitle:text(menu.title)];
    for (const snaggles::MenuItem& item : menu.items) [submenu addItem:make(item, tag)];
    top.submenu = submenu;
    [main addItem:top];
    if (menu.title == "Window") [NSApp setWindowsMenu:submenu];
  }
  [NSApp setMainMenu:main];
}

}  // namespace

namespace snaggletooth::snaggles {

void installMenuBar() {
  // The application menu's title is the process's name.
  [[NSProcessInfo processInfo] setProcessName:@"Snaggles"];
  // View carries the full-screen item, so AppKit adds none of its own to the bar.
  [[NSUserDefaults standardUserDefaults] registerDefaults:@{@"NSFullScreenMenuItemEverywhere" : @NO}];
  target = [[SnagglesMenuTarget alloc] init];
  [[NSAppleEventManager sharedAppleEventManager] setEventHandler:target
                                                     andSelector:@selector(reopen:withReplyEvent:)
                                                   forEventClass:kCoreEventClass
                                                      andEventID:kAEReopenApplication];
  updateMenuBar(menuBar(MenuState{}, Platform::Mac));
}

void attachMenuBar(SDL_Window* window) { (void)window; }

void showMenuBar(SDL_Window* window, bool shown) {
  (void)window;
  (void)shown;
}

bool applicationActive() { return NSApp.active ? true : false; }

void updateMenuBar(const std::vector<Menu>& bar) {
  std::vector<MenuItem> items;
  std::string shape;
  for (const Menu& menu : bar) {
    shape += menu.title + "\n";
    describe(menu.items, shape);
    flatten(menu.items, items);
  }
  modelItems = std::move(items);
  if (shape == builtFrom) return;
  builtFrom = std::move(shape);
  build(bar);
}

}  // namespace snaggletooth::snaggles
