#pragma once

#include "game.h"
#include "items.h"

// What the player holds, and the changes to it. The inventory is the game's
// item manager: a set of "item infos", each pointing at its item (a data asset),
// its owner and its cell in the grid. It is read straight from memory; every
// change goes through the item manager's own functions, on the game's thread,
// the way its merchant does it - so the grid, the save and the screens follow.
namespace hrcc::inventory {

bool discover();  // the mod's thread, after game::discover(): the functions and fields; false until all are there
bool ready();

void tick(const game::Run& run);  // applies the panel's requests, keeps the supplies up, reads the figures

// The figures, as the last tick read them.
struct View {
  bool known = false;
  int held[kItemCount] = {};      // of each item in the Add list: pieces, or units of what stacks
  int stored[kItemCount] = {};    // ...in the storage
  int supply[kSupplyCount] = {};
  int units = 0;                  // of the capacity upgrade, kUnitsPerUpgrade to one bought
  int columns = 0, rows = 0;      // the grid
  int free_cells = 0;
  int used_columns = 0;           // the columns something lies in: the grid cannot get narrower than that
  bool deluxe = false;            // the game is its Deluxe Edition, by its own word
};
View view();

constexpr int kUnitsPerUpgrade = 8;
constexpr int kMaxUpgrades = 6;    // the game's own limit (48 units)
constexpr int kSoldUpgrades = 4;   // ...of which the merchant sells these
constexpr int kBaseColumns = 4;

// --- the panel's requests; the ticks that follow apply them ------------------------
struct Order {
  int item;   // in kItems
  int count;  // pieces, or units of what stacks
};
void add(const Order* list, int n);
void set_supply(int which, int count);
void set_upgrades(int upgrades);
bool busy();  // some of it is still to be done

// What came of a request: one line for the panel, by the part it belongs to.
enum class Part { Add, Supplies, Size };
struct Note {
  char text[400] = "";
  bool bad = false;
};
Note note(Part part);

}  // namespace hrcc::inventory
