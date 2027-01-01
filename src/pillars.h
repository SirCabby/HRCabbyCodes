#pragma once

#include "game.h"
#include "gauges.h"

// The labyrinths' pillars: five that raise the most health the player can have
// and five that raise the most suffering, each by 10, each once. Which of them
// have been used is in the save's records of tasks, and what they gave is in the
// player's two maximums; a tick here changes both, as using one in the game does.
namespace hrcc::pillars {

using gauges::kGauges, gauges::kHealth, gauges::kSuffering;
constexpr int kEach = 5;  // pillars of each

struct Place {
  int episode;
  const char* where;
};
Place place(int gauge, int i);  // where one is; they are in the order the game comes to them

bool discover();  // the mod's thread, after game::discover(); false until everything is there
bool ready();
void tick(const game::Run& run);

struct View {
  bool known = false;
  bool used[kGauges][kEach] = {};
  int now[kGauges] = {}, most[kGauges] = {};  // health and suffering, and the most there can be of each
  // A power lifts the suffering's maximum to a floor of its own, whatever the
  // pillars before it gave: how many of the first ones that makes idle, the
  // power, and its floor.
  int idle = 0, floor = 0;
  const char* power = "";
  unsigned serial = 0;  // changes when anything in it does, and with every request answered
  bool operator==(const View&) const = default;
};
View view();
unsigned view_serial();

// The panel's requests; the next tick applies them.
void set(int gauge, int i, bool used);
void set_all(int gauge, bool used);

struct Note {
  char text[200] = "";
  bool bad = false;
};
Note note();

}  // namespace hrcc::pillars
