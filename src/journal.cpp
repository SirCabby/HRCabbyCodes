#include "journal.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>

#include "journal_titles.h"
#include "log.h"
#include "mem.h"
#include "stamp.h"

namespace hrcc::journal {
namespace {

using ue::Addr;
using ue::Args;
using ue::Function;
using ue::Kind;

constexpr DWORD kViewMs = 250;

bool g_ready = false;
Function f_note{"/Script/Project.JournalSubsystemFunctions", "NoteFound"};
Function f_tape{"/Script/Project.JournalSubsystemFunctions", "AudioTapeFound"};

// A list of found entries lies in two places: the journal's own, and its copy in
// the save's data (which the next save writes). Each is the entries' tags, their
// parents, and beside it one flag per entry: not looked at yet.
struct List {
  int tags = -1, fresh = -1;
};
struct Offsets {
  int collections;              // JournalSubsystem.Collections, a data table
  int rows;                     // DataTable's rows
  ue::Prop row_entries;         // CollectionData.CollectiblesIDs
  List journal[2], save[2];     // notes, tapes
  int save_data;                // SaveGameSubsystem.SaveDataCache
} g_at;
Addr g_journal_class = 0, g_saves_class = 0;
Addr g_saves = 0;

// The journal belongs to a level's world, and is a new one with each.
Addr g_journal = 0, g_world = 0;

struct Item {  // an entry, as the tick knows it
  ue::Name tag;
  bool tape;
};
std::vector<std::vector<Item>> g_items;  // by collection
std::deque<std::string> g_names;         // titles that are not in the table

struct Lock {
  CRITICAL_SECTION cs;
  Lock() { InitializeCriticalSection(&cs); }
};
Lock g_lock;
struct Hold {
  Hold() { EnterCriticalSection(&g_lock.cs); }
  ~Hold() { LeaveCriticalSection(&g_lock.cs); }
};
struct Request {
  int collection, entry;
  bool found;
};
std::vector<Request> g_requests;  // (under the lock, as are the rest)
View g_view;
Note g_note;

template <typename T>
T get(Addr at) {
  T v{};
  mem::read_safe(at, &v);
  return v;
}

const char* title_of(const JournalTitle* list, size_t n, const char* tag) {
  for (size_t i = 0; i < n; ++i)
    if (_stricmp(list[i].tag, tag) == 0) return list[i].title;
  for (const std::string& s : g_names)
    if (s == tag) return s.c_str();
  g_names.emplace_back(tag);
  return g_names.back().c_str();
}

bool read_tags(Addr container, std::vector<ue::Name>* out) {
  const ue::Array a = get<ue::Array>(container);
  out->clear();
  if (a.num < 0 || a.num > 4096) return false;
  out->resize(static_cast<size_t>(a.num));
  return a.num == 0 || mem::copy_from(out->data(), a.data, out->size() * sizeof(ue::Name));
}

// The collections and their entries, from the game's table: once a level.
bool read_table() {
  const Addr table = mem::read_ptr(g_journal + g_at.collections);
  if (!table) return false;
  // The rows: a map from a name to a row's memory, right behind the table's row type.
  constexpr int kStride = 24;  // name 8, pointer 8, and the set's own 8
  const ue::Array rows = get<ue::Array>(table + g_at.rows);
  if (!rows.data || rows.num <= 0 || rows.num > 512) return false;
  const Addr heap = mem::read_ptr(table + g_at.rows + 0x20);
  const Addr bits = heap ? heap : table + g_at.rows + 0x10;
  View v;
  std::vector<std::vector<Item>> items;
  for (int i = 0; i < rows.num; ++i) {
    if (!((get<uint32_t>(bits + static_cast<Addr>(i / 32) * 4) >> (i % 32)) & 1)) continue;
    const Addr at = rows.data + static_cast<Addr>(i) * kStride;
    const Addr row = mem::read_ptr(at + 8);
    std::vector<ue::Name> tags;
    char text[160];
    if (!row || !ue::name_text(get<ue::Name>(at), text, sizeof(text)) || !read_tags(row + g_at.row_entries.offset, &tags))
      return false;
    Collection c;
    c.title = title_of(kCollectionTitles, std::size(kCollectionTitles), text);
    std::vector<Item> list;
    for (const ue::Name& t : tags) {
      if (!ue::name_text(t, text, sizeof(text))) continue;
      const bool tape = _strnicmp(text, "VideoTape.", 10) == 0;
      list.push_back(Item{t, tape});
      c.entries.push_back(Entry{title_of(kEntryTitles, std::size(kEntryTitles), text), tape, false});
    }
    v.entries += static_cast<int>(c.entries.size());
    v.collections.push_back(std::move(c));
    items.push_back(std::move(list));
  }
  if (!v.entries) return false;
  g_items = std::move(items);
  Hold hold;
  v.serial = g_view.serial + 1;
  g_view = std::move(v);
  return true;
}

void read_found() {
  std::vector<ue::Name> found[2];
  for (int k = 0; k < 2; ++k)
    if (!read_tags(g_journal + g_at.journal[k].tags, &found[k])) return;
  Hold hold;
  if (g_view.collections.size() != g_items.size()) return;
  bool changed = false;
  int all = 0;
  for (size_t c = 0; c < g_items.size(); ++c) {
    Collection& col = g_view.collections[c];
    col.found = 0;
    for (size_t e = 0; e < g_items[c].size(); ++e) {
      const std::vector<ue::Name>& list = found[g_items[c][e].tape ? 1 : 0];
      const bool is = std::find(list.begin(), list.end(), g_items[c][e].tag) != list.end();
      changed |= is != col.entries[e].found;
      col.entries[e].found = is;
      col.found += is;
    }
    all += col.found;
  }
  g_view.found = all;
  if (changed) ++g_view.serial;
}

// One tag off a list, with its flag; the rest move up, as the engine's own removal does it.
bool take_off(Addr owner, const List& l, ue::Name tag) {
  std::vector<ue::Name> tags;
  if (!read_tags(owner + l.tags, &tags)) return false;
  const auto it = std::find(tags.begin(), tags.end(), tag);
  if (it == tags.end()) return true;
  const size_t at = static_cast<size_t>(it - tags.begin()), left = tags.size() - 1;
  const Addr data = mem::read_ptr(owner + l.tags);
  tags.erase(it);
  const ue::Array fresh = get<ue::Array>(owner + l.fresh);
  if (fresh.num == static_cast<int>(left) + 1 && fresh.num <= 4096) {
    std::vector<uint8_t> flags(static_cast<size_t>(fresh.num));
    if (!mem::copy_from(flags.data(), fresh.data, flags.size())) return false;
    flags.erase(flags.begin() + static_cast<ptrdiff_t>(at));
    if (left && !mem::copy_to(fresh.data, flags.data(), left)) return false;
    if (!mem::store<int32_t>(owner + l.fresh + 8, static_cast<int32_t>(left))) return false;
  }
  if (left && !mem::copy_to(data, tags.data(), left * sizeof(ue::Name))) return false;
  if (!mem::store<int32_t>(owner + l.tags + 8, static_cast<int32_t>(left))) return false;
  // With the last entry gone, so are its parents.
  return left != 0 || mem::store<int32_t>(owner + l.tags + static_cast<Addr>(sizeof(ue::Array)) + 8, 0);
}

bool apply(const game::Run& run, const Item& item, bool found) {
  const int k = item.tape ? 1 : 0;
  std::vector<ue::Name> now;
  if (!read_tags(g_journal + g_at.journal[k].tags, &now)) return false;
  const bool is = std::find(now.begin(), now.end(), item.tag) != now.end();
  if (is == found) return true;
  if (found) {
    Args a(item.tape ? f_tape : f_note);
    a.in("WorldContextObject", run.player).in("EntryID", item.tag);
    a.in("bShowNotification", uint8_t{0}).in("NotificationDuration", 0.0f);
    return a.call() && a.out<uint8_t>("ReturnValue") != 0;
  }
  if (!take_off(g_journal, g_at.journal[k], item.tag)) return false;
  if (!g_saves || !ue::alive(g_saves)) g_saves = ue::first_instance(g_saves_class);
  const Addr data = g_saves ? mem::read_ptr(g_saves + g_at.save_data) : 0;
  return !data || !ue::alive(data) || take_off(data, g_at.save[k], item.tag);
}

DWORD g_viewed = 0;

void forget() {
  g_journal = g_world = 0;
  g_items.clear();
  g_viewed = 0;
  Hold hold;
  g_requests.clear();
  if (!g_view.collections.empty()) {
    const unsigned serial = g_view.serial + 1;
    g_view = View{};
    g_view.serial = serial;
  }
  g_note = Note{};
}

}  // namespace

bool discover() {
  if (g_ready) return true;
  Addr functions = 0, functions_defaults = 0, table = 0, collection = 0, save_data = 0;
  const ue::Wanted list[] = {
      {"/Script/Project.JournalSubsystem", &g_journal_class},
      {"/Script/Project.JournalSubsystemFunctions", &functions},
      {"/Script/Project.Default__JournalSubsystemFunctions", &functions_defaults},
      {"/Script/Project.CollectionData", &collection},
      {"/Script/Project.SaveGameSubsystem", &g_saves_class},
      {"/Script/Project.CoreSaveGame", &save_data},
      {"/Script/Engine.DataTable", &table},
  };
  const int n = static_cast<int>(sizeof(list) / sizeof(list[0]));
  if (ue::find_objects(list, n) != n) {
    logf("ERROR: journal: not all of the game's classes are there");
    return false;
  }
  bool ok = ue::find_function(&f_note, functions, functions_defaults) && ue::find_function(&f_tape, functions, functions_defaults);
  if (!ok) logf("ERROR: journal: the game has not both of its \"found\" functions");
  ok &= ue::field(g_journal_class, "Collections", Kind::Object, &g_at.collections);
  int row_type = -1;
  ok &= ue::field(table, "RowStruct", Kind::Object, &row_type);
  g_at.rows = row_type + 8;
  g_at.row_entries = ue::find_prop(collection, "CollectiblesIDs");
  if (g_at.row_entries.kind != Kind::Array) {
    ok = false;
    logf("ERROR: journal: CollectionData.CollectiblesIDs is not what the mod knows");
  }
  const char* const tags[2] = {"FoundNotes", "FoundAudioTapes"};
  const char* const fresh[2] = {"NewNotes", "NewAudioTapes"};
  for (int k = 0; k < 2; ++k) {
    ok &= ue::field(g_journal_class, tags[k], Kind::Struct, &g_at.journal[k].tags);
    ok &= ue::field(g_journal_class, fresh[k], Kind::Array, &g_at.journal[k].fresh);
    ok &= ue::field(save_data, tags[k], Kind::Struct, &g_at.save[k].tags);
    ok &= ue::field(save_data, fresh[k], Kind::Array, &g_at.save[k].fresh);
  }
  ok &= ue::field(g_saves_class, "SaveDataCache", Kind::Object, &g_at.save_data);
  g_ready = ok;
  return ok;
}

bool ready() { return g_ready; }

void tick(const game::Run& run) {
  if (!g_ready) return;
  if (!run.in_game) {
    if (g_world) forget();
    return;
  }
  bool asked;
  {
    Hold hold;
    asked = !g_requests.empty();
  }
  if (!asked && (!run.watched || stamp::within(g_viewed, kViewMs))) return;
  g_viewed = stamp::now();
  if (run.world != g_world || !g_journal || !ue::alive(g_journal)) {
    const bool another = g_world && run.world != g_world;
    if (another) forget();
    g_journal = ue::first_instance(g_journal_class, run.world);  // (that of a level on its way out may still be about)
    if (!g_journal || !read_table()) {
      g_journal = 0;
      return;
    }
    g_world = run.world;
  }
  std::vector<Request> requests;
  {
    Hold hold;
    requests.swap(g_requests);
  }
  int done = 0, failed = 0;
  bool found = false;
  for (const Request& r : requests) {
    if (r.collection < 0 || r.collection >= static_cast<int>(g_items.size())) continue;
    const std::vector<Item>& list = g_items[static_cast<size_t>(r.collection)];
    if (r.entry < 0 || r.entry >= static_cast<int>(list.size())) continue;
    found = r.found;
    ++(apply(run, list[static_cast<size_t>(r.entry)], r.found) ? done : failed);
  }
  read_found();
  if (requests.empty()) return;
  {
    Hold hold;
    ++g_view.serial;  // (the panel shows a change as asked for until it sees the next view)
  }
  logf("journal: %d entries %s, %d not", done, found ? "found" : "taken out", failed);
  Hold hold;
  g_note = Note{};
  if (failed) {
    g_note.bad = true;
    std::snprintf(g_note.text, sizeof(g_note.text), "The game did not take %d of %d changes.", failed, done + failed);
  }
}

View view() {
  Hold hold;
  return g_view;
}

unsigned view_serial() {
  Hold hold;
  return g_view.serial;
}

void set(int collection, int entry, bool found) {
  Hold hold;
  g_requests.push_back(Request{collection, entry, found});
}

void set_all(bool found) {
  Hold hold;
  for (size_t c = 0; c < g_view.collections.size(); ++c)
    for (size_t e = 0; e < g_view.collections[c].entries.size(); ++e)
      if (g_view.collections[c].entries[e].found != found)
        g_requests.push_back(Request{static_cast<int>(c), static_cast<int>(e), found});
}

Note note() {
  Hold hold;
  return g_note;
}

}  // namespace hrcc::journal
