#pragma once

#include "game.h"

// The storage and the merchant, anywhere: the game's own screens, opened by its
// own HUD the way the storage box and the merchant open them. From the pause
// menu that menu is closed first, as they are never open together.
namespace hrcc::screens {

enum class Screen { Storage, Merchant };

void tick(const game::Run& run);

void open(Screen s);  // from the panel; the next ticks do it
bool opening();       // one is on its way

struct Note {
  char text[200] = "";
  bool bad = false;
};
Note note();

}  // namespace hrcc::screens
