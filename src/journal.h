#pragma once

#include <vector>

#include "game.h"

// The journal: notes and tapes, found or not. Which entries there are comes from
// the game's own table of collections. Finding one is the game's own call; it
// has none for the opposite, so unticking an entry takes it off the lists of
// found ones - the journal's and the save's - directly.
namespace hrcc::journal {

bool discover();  // the mod's thread, after game::discover(); false until everything is there
bool ready();
void tick(const game::Run& run);

struct Entry {
  const char* title;  // as the journal shows it (journal_titles.h), or its tag
  bool tape;
  bool found;
};
struct Collection {
  const char* title;
  std::vector<Entry> entries;
  int found = 0;
};
struct View {
  std::vector<Collection> collections;  // empty until read
  int entries = 0, found = 0;
  unsigned serial = 0;  // changes when anything in it does
};
View view();
unsigned view_serial();

// The panel's requests; the next ticks apply them.
void set(int collection, int entry, bool found);
void set_all(bool found);

struct Note {
  char text[200] = "";
  bool bad = false;
};
Note note();

}  // namespace hrcc::journal
