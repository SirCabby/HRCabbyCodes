#pragma once

#include "ue.h"

// The player's two bars, health and suffering: how much there is of each, and the
// most there can be. They are read out of the character's attributes, and changed
// by the effects the game itself changes them with, so its HUD and its limits
// follow. All of it on the tick.
namespace hrcc::gauges {

enum Gauge { kHealth, kSuffering, kGauges };

bool discover();  // the mod's thread, after game::discover(); false until everything is there
bool ready();

struct Figures {
  float now[kGauges] = {}, most[kGauges] = {};
};
ue::Addr attributes(ue::Addr player);  // where this character has them; 0: nowhere yet
Figures read(ue::Addr attributes);

bool set_most(ue::Addr player, int gauge, float to);
bool set_now(ue::Addr player, int gauge, float from, float to);  // `from`: what there is now

}  // namespace hrcc::gauges
