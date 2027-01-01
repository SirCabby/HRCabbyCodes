#pragma once

#include "ue.h"

// Where the game is, and the objects everything else starts from: the player's
// character, its controller, the HUD with the menu screens, and the item manager
// that holds the inventory. All of it is read from the engine down, every tick
// (a dozen reads), so nothing of an earlier level is ever used.
namespace hrcc::game {

struct Run {
  bool in_game = false;  // a game is being played: all of the objects below are there, and no main menu is up
  bool paused = false;   // ...and its pause menu is open
  int difficulty = -1;   // the game's own number (kDifficulties), -1 not known
  bool watched = false;  // the panel is showing: its figures are kept fresh
  // This tick's objects; never kept.
  ue::Addr world = 0, controller = 0, player = 0, hud = 0, items = 0, difficulty_system = 0;
};

constexpr int kDifficulties = 4;
constexpr int kHellraiser = 3;
const char* difficulty_name(int d);  // as the options screen has them: "Easy", "Normal", "Hard", "Hellraiser"

bool discover();  // the mod's thread, once ue is ready: the classes and their fields; false until all are there
bool ready();
const char* status();

Run run();  // the tick

// The game's own classes, for the parts of the mod that call into them or read
// more of them (0: not there - the part says so and stays off).
struct Classes {
  ue::Addr player = 0, controller = 0, hud = 0, host_widget = 0, items = 0, item = 0, item_info = 0;
};
const Classes& classes();

// The HUD's screens (each a HostWidget it has made): where it keeps one, by the
// field's name (-1: it has none), and whether that one is open.
int screen_field(const char* widget);
bool screen_open(ue::Addr hud, int field);

}  // namespace hrcc::game
