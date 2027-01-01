#pragma once

#include "config.h"
#include "game.h"

// The switches: god mode, infinite ammo, infinite suffering, no durability loss,
// infinite lockpick durability, infinite crafting supplies - and the difficulty.
// God mode, the ammo, the durability and the lockpicks are the developers' own: a
// gameplay tag on the player's character that the game's damage, ammunition, melee
// and lock code asks for. The mod puts the tag there and takes it away again. (The
// game has a tag for the suffering too, but nothing in it asks for that one: there
// it is what the powers cost.) It changes no code.
namespace hrcc::cheats {

enum class Kind { God, Ammo, Suffering, Durability, Lockpicks, Supplies, Count };
constexpr int kCount = static_cast<int>(Kind::Count);

struct Info {
  const char* key;    // in the ini
  const char* label;  // in the panel
  const char* help;
};
const Info& info(Kind k);
const config::CheatKey* config_keys();  // the switches' lines in the ini, by Kind

void init();  // from DllMain, once the ini is read: each switch as it was left
bool on(Kind k);
void set(Kind k, bool on);  // from the panel
int count_on();
void service();             // the mod's thread: switches that changed, into the ini

bool discover();  // the mod's thread, after game::discover(); false until everything is there
bool ready();
void tick(const game::Run& run);

// The difficulty, by the game's own number (game.h).
void set_difficulty(int d);

}  // namespace hrcc::cheats
