#include "pillars.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "log.h"
#include "mem.h"
#include "stamp.h"

namespace hrcc::pillars {
namespace {

using ue::Addr;
using ue::Args;
using ue::Function;
using ue::Kind;

constexpr DWORD kViewMs = 250;     // how old the panel's figures get
constexpr DWORD kKeepMs = 1000;    // how often a playthrough the panel had a hand in is looked at
constexpr DWORD kSettleMs = 2000;  // for a load, or for a power gained, to come to what it does to the maximum

// --- the pillars --------------------------------------------------------------------
struct Guid {
  uint32_t a = 0, b = 0, c = 0, d = 0;
  bool operator==(const Guid&) const = default;
};
struct Pillar {
  Place at;
  Guid task;   // its entry among the save's records
  Guid touch;  // its interaction's
};
constexpr Pillar kPillars[kGauges][kEach] = {
    {{{2, "The labyrinth"}, {0x9DEBBED4, 0x47B056B7, 0x13B4C586, 0x64207A0A}, {0xB2D283A8, 0x46AAA890, 0x3B3FD69B, 0x03699E65}},
     {{3, "Charlotte's labyrinth"}, {0xBA70EF3B, 0x44C6FC19, 0xDC842D98, 0xBD584358}, {0x877742FB, 0x46602F96, 0xE0955F9A, 0xFC34564E}},
     {{4, "The labyrinth's portals"}, {0xF230F389, 0x4BFCDB60, 0x8E3A6BB4, 0x3E12C273}, {0x41F859DC, 0x458CC1C6, 0x3D8C30BA, 0x793A3EEE}},
     {{4, "The club's VIP rooms"}, {0xD0DD0607, 0x47E54CFE, 0x56A2B0AC, 0x555FD9A1}, {0xA4F0F2D2, 0x4DBBF5C7, 0xD4FF769E, 0x914B92EC}},
     {{5, "Bruno's private rooms"}, {0x6B4ADB16, 0x47B85A4E, 0x48FF31A0, 0x98B33C57}, {0x3BB8F3CD, 0x43F9D27E, 0xDEF411BA, 0x278961D5}}},
    {{{2, "After the falling ceiling"}, {0x18078418, 0x4E4F45FB, 0x188CB6A8, 0x87B7FB2B}, {0x34704C84, 0x4C5CD0F6, 0xA07D9189, 0x0C175E05}},
     {{2, "Before the jail"}, {0xD1DAADDD, 0x4A1F6C81, 0x7495238B, 0xC9D28758}, {0xCDBBEE03, 0x412B92D9, 0x7CC723B1, 0x27EA808B}},
     {{3, "Charlotte's labyrinth"}, {0x00D54D07, 0x4C76BFE7, 0xEE5E4289, 0xA20D9C91}, {0x71306B22, 0x43FB066D, 0x64515FA6, 0x1C82E1FF}},
     {{4, "The labyrinth's blade traps"}, {0x391574B9, 0x4E6A98B3, 0x9F5584AF, 0x31EA6236}, {0x999F428E, 0x478B8748, 0x94FAEEAF, 0x85E1BBAB}},
     {{5, "The labyrinth"}, {0x1867FB81, 0x487BF44B, 0xC2D20CA5, 0x2D249297}, {0xB8293F73, 0x4EC810DB, 0xA7CC2889, 0x31B465F9}}},
};
constexpr int kStep = 10;                    // what each gives
constexpr int kStart[kGauges] = {100, 30};  // the maximums a game begins with

// Three of the powers lift the suffering's maximum to a floor when they are
// gained - and again at every load. The game comes to each after so many of the
// suffering pillars; what those gave is less than its floor.
struct Power {
  const char* name;  // the last part of its tag
  const char* tier;  // PlayerCharacter's floor for it
  int after;
};
constexpr int kPowers = 3;
constexpr Power kPower[kPowers] = {{"Telekinesis", "SufferingTier1", 0}, {"Pyrokinesis", "SufferingTier2", 2}, {"Hellchains", "SufferingTier3", 4}};

using Set = bool[kGauges][kEach];

// The maximum these pillars and powers come to when a game is played in order.
int expected(int gauge, const bool (&used)[kEach], const int (&floors)[kPowers]) {
  int v = kStart[gauge];
  for (int i = 0; i < kEach; ++i) {
    for (int p = 0; gauge == kSuffering && p < kPowers; ++p)
      if (kPower[p].after == i) v = std::max(v, floors[p]);
    v += used[i] ? kStep : 0;
  }
  return v;
}
int lowest(int gauge, const int (&floors)[kPowers]) {
  int v = kStart[gauge];
  for (int p = 0; gauge == kSuffering && p < kPowers; ++p) v = std::max(v, floors[p]);
  return v;
}
bool counts(int gauge, const bool (&used)[kEach], const int (&floors)[kPowers], int i) {  // ticking this one changes something
  bool other[kEach];
  std::copy(used, used + kEach, other);
  other[i] = !other[i];
  return expected(gauge, used, floors) != expected(gauge, other, floors);
}

// --- the game's functions, and its fields ----------------------------------------------
Function f_state{"/Script/Project.COMP_Task", "SetTaskState"};
Function f_record{"/Script/Project.COMP_Task", "PushToSaveGame"};
Function f_value{"/Script/Project.CoreAbilitySystemGlobals", "GetValueAtLevel"};
constexpr uint8_t kDisabled = 0, kEnabled = 1, kCompleted = 2;  // ETaskState

struct Offsets {
  int powers, tier[kPowers];              // PlayerCharacter
  int game_state, tasks;                  // World.GameState, CoreGameState.AllTasks
  int id, startup, state, save_id, triggers;  // COMP_Task
  ue::Prop saved;                         // ...its bShouldSave
  int save_data, begun, save_episode;     // SaveGameSubsystem.SaveDataCache, CoreSaveGame
  ue::Prop records;                       // CoreSaveGame.TaskSaveData
  int record_state;                       // TaskSaveData.TaskState
  int achieved = -1, picked[kGauges] = {-1, -1};  // AchievementsSubsystem.SaveData, and its lists
} g_at;
Addr g_task_class = 0, g_saves_class = 0, g_achievements_class = 0;
struct One {  // the one there is of a class: it lasts as long as the game runs
  Addr at = 0;
  DWORD tried = 0;
} g_saves, g_achievements;
bool g_ready = false;

// --- between the panel's thread and the tick --------------------------------------------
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
  int gauge, i;
  bool used;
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

Addr the_one(One* o, Addr cls) {
  if (o->at && ue::alive(o->at)) return o->at;
  if (stamp::within(o->tried, 5000)) return 0;  // (a walk of all the objects: not at every tick)
  o->tried = stamp::now();
  return o->at = ue::first_instance(cls);
}

// --- reading ------------------------------------------------------------------------------
// Whose records they are: the game makes them anew at every load, and goes on
// with the same from one episode to the next.
struct Playthrough {
  Addr data = 0;
  ue::Name name;
  int64_t begun = 0;
  bool operator==(const Playthrough&) const = default;
};

struct Look {  // what one tick finds
  Playthrough of;
  int episode = -1;
  Set there = {};  // it has an entry among the records
  Set used = {};
  int held = 0;               // the powers, a bit each
  int floors[kPowers] = {};   // of those held
  Addr attributes = 0;
  int now[kGauges] = {}, most[kGauges] = {};
};

// The episode being played: the world's name says it ("MAP_EP_3").
int episode_of(Addr world, Addr data) {
  char name[96];
  if (ue::name_text(ue::name_of(world), name, sizeof(name))) {
    if (_strnicmp(name, "MAP_EP_", 7) == 0 && name[7] >= '0' && name[7] <= '9') return name[7] - '0';
    if (_stricmp(name, "MAP_Epilogue") == 0) return 6;
  }
  return get<int32_t>(data + g_at.save_episode);
}

bool read_records(Look* l) {
  ue::SetView v;
  if (!ue::set_view(l->of.data + g_at.records.offset, g_at.records, &v)) return false;
  std::vector<uint8_t> all(static_cast<size_t>(v.num) * static_cast<size_t>(v.stride));
  if (!mem::copy_from(all.data(), v.data, all.size())) return false;
  for (int n = 0; n < v.num; ++n) {
    const uint8_t* e = &all[static_cast<size_t>(n) * static_cast<size_t>(v.stride)];
    Guid id;
    std::memcpy(&id, e, sizeof(id));
    for (int g = 0; g < kGauges; ++g)
      for (int i = 0; i < kEach; ++i)
        if (id == kPillars[g][i].task && ue::set_element(v, n)) {
          l->there[g][i] = true;
          l->used[g][i] = e[v.value_at + g_at.record_state] == kCompleted;
        }
  }
  return true;
}

void read_figures(Look* l) {
  const gauges::Figures f = gauges::read(l->attributes);
  for (int g = 0; g < kGauges; ++g) {
    l->now[g] = static_cast<int>(f.now[g] + 0.5f);
    l->most[g] = static_cast<int>(f.most[g] + 0.5f);
  }
}

// The records once more, after something was written there.
bool read_again(Look* l) {
  std::fill(&l->there[0][0], &l->there[0][0] + kGauges * kEach, false);
  std::fill(&l->used[0][0], &l->used[0][0] + kGauges * kEach, false);
  return read_records(l);
}

struct Curve { uint8_t bytes[0x28]; };  // ScalableFloat
struct Text {                             // FString
  const wchar_t* data;
  int32_t num, max;
};

bool look(const game::Run& run, Look* l) {
  const Addr saves = the_one(&g_saves, g_saves_class);
  l->of.data = saves ? mem::read_ptr(saves + g_at.save_data) : 0;
  if (!l->of.data || !ue::alive(l->of.data)) return false;
  l->of.name = ue::name_of(l->of.data);
  l->of.begun = get<int64_t>(l->of.data + g_at.begun);
  l->episode = episode_of(run.world, l->of.data);
  l->attributes = gauges::attributes(run.player);
  if (!l->attributes || !read_records(l)) return false;
  read_figures(l);
  const ue::Array tags = get<ue::Array>(run.player + g_at.powers);
  for (int i = 0; i < tags.num && i < 64; ++i) {
    char tag[160];
    if (!ue::name_text(get<ue::Name>(tags.data + static_cast<Addr>(i) * sizeof(ue::Name)), tag, sizeof(tag))) continue;
    const char* leaf = std::strrchr(tag, '.');
    for (int p = 0; p < kPowers; ++p)
      if (_stricmp(leaf ? leaf + 1 : tag, kPower[p].name) == 0) l->held |= 1 << p;
  }
  for (int p = 0; p < kPowers; ++p) {
    if (!(l->held & (1 << p))) continue;
    Args a(f_value);
    a.in("ScalableFloat", get<Curve>(run.player + g_at.tier[p])).in("Level", 0.0f).in("ContextString", Text{nullptr, 0, 0});
    if (a.call()) l->floors[p] = static_cast<int>(a.out<float>("ReturnValue") + 0.5f);
  }
  return l->most[kHealth] > 0;
}

// --- the game's own ways to change it -------------------------------------------------------
std::vector<Addr> live_tasks(const game::Run& run) {
  std::vector<Addr> tasks;
  const Addr state = mem::read_ptr(run.world + g_at.game_state);
  const ue::Array a = state ? get<ue::Array>(state + g_at.tasks) : ue::Array{};
  if (a.num <= 0 || a.num > 100000) return tasks;
  tasks.resize(static_cast<size_t>(a.num));
  if (!mem::copy_from(tasks.data(), a.data, tasks.size() * sizeof(Addr))) tasks.clear();
  return tasks;
}

// The save's entry for a task whose part of the level is not loaded. A task
// writes its own: one that is loaded does it under the other's number, and is
// itself again before anything else sees it. A task that is as it starts out has
// no entry, so asked for that the game takes it away.
bool write_record(const std::vector<Addr>& tasks, const Guid& id, uint8_t state, uint8_t startup) {
  for (const Addr t : tasks) {
    if (!t || ue::class_of(t) != g_task_class || !ue::alive(t) || !ue::alive(ue::outer_of(t)) || !ue::read_bool(t, g_at.saved)) continue;
    const Guid was_id = get<Guid>(t + g_at.id);
    const uint8_t was_state = get<uint8_t>(t + g_at.state), was_startup = get<uint8_t>(t + g_at.startup);
    const int32_t was_save_id = get<int32_t>(t + g_at.save_id), was_triggers = get<int32_t>(t + g_at.triggers + 8);
    bool ok = mem::store(t + g_at.id, id) && mem::store(t + g_at.state, state) && mem::store(t + g_at.startup, startup) &&
              mem::store<int32_t>(t + g_at.save_id, 0) && mem::store<int32_t>(t + g_at.triggers + 8, 0);
    Args a(f_record);
    ok = ok && a.call(t);
    mem::store(t + g_at.id, was_id);
    mem::store(t + g_at.state, was_state);
    mem::store(t + g_at.startup, was_startup);
    mem::store(t + g_at.save_id, was_save_id);
    mem::store(t + g_at.triggers + 8, was_triggers);
    return ok;
  }
  return false;
}

// A pillar used, or not. A loaded one is told, as the game tells it: it writes
// its own entry, and looks and answers accordingly.
bool mark(const std::vector<Addr>& tasks, const Pillar& p, bool used, int episode) {
  for (const Addr t : tasks) {
    if (!t || get<Guid>(t + g_at.id) != p.task || !ue::alive(t)) continue;
    Args a(f_state);
    a.in("NewState", used ? kCompleted : kEnabled).in("bBroadcastEvent", uint8_t{1}).in("bForceBroadcast", uint8_t{0});
    if (!a.call(t)) return false;
    const Addr pillar = ue::outer_of(t);
    Function f{"(a pillar)", "OnTaskStateLoaded"};  // (its light goes out: the one part of a load it has to be told again)
    if (used && ue::find_function(&f, ue::class_of(pillar), 0)) {
      Args b(f);
      b.in("TaskState", kCompleted).in("TaskComponent", t);
      b.call(pillar);
    }
    return true;
  }
  if (used) return write_record(tasks, p.task, kCompleted, kEnabled);
  // One of an episode gone by says so with an entry: with none it could be either.
  return write_record(tasks, p.task, kEnabled, p.at.episode < episode ? kDisabled : kEnabled) &&
         write_record(tasks, p.touch, kDisabled, kDisabled);
}

// A new maximum. A higher one comes filled, as a pillar's does.
bool set_most(const game::Run& run, Look* l, int gauge, int to) {
  const int was = l->now[gauge], had = l->most[gauge], now = to > had ? to : std::min(was, to);
  if (to == had) return true;
  bool ok = gauges::set_most(run.player, gauge, static_cast<float>(to));
  read_figures(l);
  if (ok && l->now[gauge] != now) ok = gauges::set_now(run.player, gauge, static_cast<float>(l->now[gauge]), static_cast<float>(now));
  read_figures(l);
  logf("pillars: the most %s %d -> %d (now %d)", gauge == kHealth ? "health" : "suffering", had, l->most[gauge], l->now[gauge]);
  return ok && l->most[gauge] == to;
}

// --- what is remembered from one look to the next ---------------------------------------------
struct Memory {
  Playthrough of;
  int episode = -1;
  Set used = {};
  int held = 0;
  // The panel changed something here, now or before a load: entries no game
  // makes - of pillars ahead, or of an episode gone by - say so.
  bool ours = false;
};
Memory g_memory;
Addr g_player = 0;
DWORD g_since = 0;    // when this character came
bool g_seen = false;  // it was looked at
DWORD g_looked = 0;   // when that was last tried
DWORD g_gained = 0;   // a power was gained then

// The achievements' list of the pillars used, in whatever playthrough. (None: all of them.)
void picked(int gauge, bool (&out)[kEach]) {
  const Addr system = g_achievements_class ? the_one(&g_achievements, g_achievements_class) : 0;
  const Addr save = system ? mem::read_ptr(system + g_at.achieved) : 0;
  std::fill(out, out + kEach, !save);
  const ue::Array list = save ? get<ue::Array>(save + g_at.picked[gauge]) : ue::Array{};
  for (int n = 0; n < list.num && n < 64; ++n) {
    char text[64];
    if (!ue::read_string(list.data + static_cast<Addr>(n) * sizeof(ue::Array), text, sizeof(text))) continue;
    for (int i = 0; i < kEach; ++i) {
      const Guid& id = kPillars[gauge][i].task;
      char own[40];
      std::snprintf(own, sizeof(own), "%08X%08X%08X%08X", id.a, id.b, id.c, id.d);
      out[i] |= _stricmp(text, own) == 0;
    }
  }
}

// The game empties the records at an episode's end, so nothing says of an
// earlier one's pillars which were used - but how many were is in the maximum.
// What was seen before, if it still comes to that; else the likeliest, then as
// many as it takes.
void fill_in(Look* l, bool same) {
  for (int g = 0; g < kGauges; ++g) {
    bool(&used)[kEach] = l->used[g];
    bool open[kEach], any = false;
    for (int i = 0; i < kEach; ++i) any |= open[i] = !l->there[g][i] && kPillars[g][i].at.episode < l->episode;
    if (!any) continue;
    const auto take = [&](const bool(&from)[kEach]) {
      for (int i = 0; i < kEach; ++i)
        if (open[i]) used[i] = from[i];
      return expected(g, used, l->floors) == l->most[g];
    };
    if (same && take(g_memory.used[g])) continue;
    bool likely[kEach];
    picked(g, likely);
    take(likely);
    for (int i = kEach - 1; i >= 0; --i)
      if (open[i] && used[i] && expected(g, used, l->floors) > l->most[g] && counts(g, used, l->floors, i)) used[i] = false;
    for (int i = 0; i < kEach; ++i)
      if (open[i] && !used[i] && expected(g, used, l->floors) < l->most[g] && counts(g, used, l->floors, i)) used[i] = true;
  }
}

// The next episode begun: the entries written for pillars ahead went with the
// rest, and those pillars would be there to be used once more.
void carry_over(const game::Run& run, Look* l) {
  const std::vector<Addr> tasks = live_tasks(run);
  int n = 0;
  for (int g = 0; g < kGauges; ++g)
    for (int i = 0; i < kEach; ++i) {
      const Pillar& p = kPillars[g][i];
      const bool used = g_memory.used[g][i];
      if (l->there[g][i] || (!used && p.at.episode >= l->episode)) continue;
      if (mark(tasks, p, used, l->episode)) ++n;
    }
  logf("pillars: episode %d: %d kept as they were", l->episode, n);
  read_again(l);
}

void publish(const Look& l, bool answered) {
  View v;
  v.known = true;
  std::memcpy(v.used, l.used, sizeof(v.used));
  std::copy(l.now, l.now + kGauges, v.now);
  std::copy(l.most, l.most + kGauges, v.most);
  while (v.idle < kEach && !counts(kSuffering, l.used[kSuffering], l.floors, v.idle)) ++v.idle;
  for (int p = 0; p < kPowers; ++p)
    if (v.idle && l.floors[p] && kPower[p].after == v.idle) {
      v.power = kPower[p].name;
      v.floor = l.floors[p];
    }
  Hold hold;
  v.serial = g_view.serial;
  if (answered || v != g_view) ++v.serial;
  g_view = v;
}

void apply(const game::Run& run, const std::vector<Request>& requests, Look* l) {
  const std::vector<Addr> tasks = live_tasks(run);
  Set want;
  std::memcpy(want, l->used, sizeof(want));
  for (const Request& r : requests) want[r.gauge][r.i] = r.used;
  Set told = {};
  for (int g = 0; g < kGauges; ++g)
    for (int i = 0; i < kEach; ++i)
      if (want[g][i] != l->used[g][i]) told[g][i] = mark(tasks, kPillars[g][i], want[g][i], l->episode);
  // What the records say now is what became of it.
  Look after = *l;
  const bool read = read_again(&after);
  int failed = 0;
  for (int g = 0; g < kGauges; ++g) {
    const int before = expected(g, l->used[g], l->floors);
    for (int i = 0; i < kEach; ++i) {
      if (want[g][i] == l->used[g][i]) continue;
      const bool ok = told[g][i] && read && after.used[g][i] == want[g][i];
      if (ok) l->used[g][i] = want[g][i];
      failed += !ok;
      g_memory.ours |= ok;
      logf("pillars: %s %d (episode %d: %s) %s%s", g == kHealth ? "health" : "suffering", i + 1, kPillars[g][i].at.episode,
           kPillars[g][i].at.where, want[g][i] ? "used" : "not used", ok ? "" : ": the game did not take it");
    }
    const int more = expected(g, l->used[g], l->floors) - before;
    if (more) failed += !set_most(run, l, g, std::max(lowest(g, l->floors), l->most[g] + more));
  }
  Hold hold;
  g_note = Note{};
  if (failed) {
    g_note.bad = true;
    std::snprintf(g_note.text, sizeof(g_note.text), "The game did not take all of it (the log says what).");
  }
}

void forget() {
  g_player = 0;
  g_seen = false;
  g_looked = g_gained = 0;
  Hold hold;
  g_requests.clear();
  g_note = Note{};
  const unsigned serial = g_view.serial + 1;
  g_view = View{};
  g_view.serial = serial;
}

}  // namespace

Place place(int gauge, int i) { return kPillars[gauge][i].at; }

bool discover() {
  if (g_ready) return true;
  if (!gauges::ready()) {
    logf("ERROR: pillars: without the player's health and suffering there is nothing for them to raise");
    return false;
  }
  Addr values = 0, values_defaults = 0, world = 0, game_state = 0, save_data = 0;
  const ue::Wanted list[] = {
      {"/Script/Project.CoreAbilitySystemGlobals", &values},
      {"/Script/Project.Default__CoreAbilitySystemGlobals", &values_defaults},
      {"/Script/Engine.World", &world},
      {"/Script/Project.CoreGameState", &game_state},
      {"/Script/Project.COMP_Task", &g_task_class},
      {"/Script/Project.SaveGameSubsystem", &g_saves_class},
      {"/Script/Project.CoreSaveGame", &save_data},
  };
  const int n = static_cast<int>(sizeof(list) / sizeof(list[0]));
  if (ue::find_objects(list, n) != n) {
    logf("ERROR: pillars: not all of the game's classes are there");
    return false;
  }
  bool ok = ue::find_function(&f_state, g_task_class, 0) && ue::find_function(&f_record, g_task_class, 0) &&
            ue::find_function(&f_value, values, values_defaults);
  if (!ok) logf("ERROR: pillars: the game has not all of the functions the mod needs");
  const Addr player = game::classes().player;
  ok &= ue::field(player, "GivenGenesisConfigurationAbilities", Kind::Struct, &g_at.powers);
  for (int p = 0; p < kPowers; ++p) ok &= ue::field(player, kPower[p].tier, Kind::Struct, &g_at.tier[p]);
  ok &= ue::field(world, "GameState", Kind::Object, &g_at.game_state);
  ok &= ue::field(game_state, "AllTasks", Kind::Array, &g_at.tasks);
  ok &= ue::field(g_task_class, "TaskGuid", Kind::Struct, &g_at.id);
  ok &= ue::field(g_task_class, "TaskState", Kind::Enum, &g_at.state);
  ok &= ue::field(g_task_class, "StartupTaskState", Kind::Enum, &g_at.startup);
  ok &= ue::field(g_task_class, "TaskSaveStateID", Kind::Int, &g_at.save_id);
  ok &= ue::field(g_task_class, "TriggerActivated", Kind::Array, &g_at.triggers);
  g_at.saved = ue::find_prop(g_task_class, "bShouldSave");
  ok &= ue::field(g_saves_class, "SaveDataCache", Kind::Object, &g_at.save_data);
  ok &= ue::field(save_data, "PlaythroughStartDateTime", Kind::Struct, &g_at.begun);
  ok &= ue::field(save_data, "Episode", Kind::Int, &g_at.save_episode);
  g_at.records = ue::find_prop(save_data, "TaskSaveData");
  const ue::Prop record = ue::prop_at(g_at.records.value);
  const ue::Prop state = record.kind == Kind::Struct ? ue::find_prop(record.type, "TaskState") : ue::Prop{};
  g_at.record_state = state.offset;
  if (g_at.records.kind != Kind::Map || state.size != 1 || g_at.saved.kind != Kind::Bool) {
    ok = false;
    logf("ERROR: pillars: the save's records of tasks are not what the mod knows");
  }
  // Only a hint, and only read: without them the pillars are taken in order.
  Addr achievements = 0, achievements_save = 0;
  const ue::Wanted hints[] = {{"/Script/MHGAchievements.AchievementsSubsystem", &achievements},
                              {"/Script/MHGAchievements.AchievementsSubsystemSave", &achievements_save}};
  if (ue::find_objects(hints, 2) == 2 && ue::field(achievements, "SaveData", Kind::Object, &g_at.achieved) &&
      ue::field(achievements_save, "PickedHealthRewardGuids", Kind::Array, &g_at.picked[kHealth]) &&
      ue::field(achievements_save, "PickedSufferingRewardGuids", Kind::Array, &g_at.picked[kSuffering]))
    g_achievements_class = achievements;
  g_ready = ok;
  return ok;
}

bool ready() { return g_ready; }

void tick(const game::Run& run) {
  if (!g_ready) return;
  if (!run.in_game) {
    if (g_player) forget();
    return;
  }
  if (run.player != g_player) {
    g_player = run.player;
    g_since = stamp::now();
    g_seen = false;
    g_looked = 0;
  }
  bool asked;
  {
    Hold hold;
    asked = !g_requests.empty();
  }
  // One look at a character that is new, once its load is through; after that the
  // figures while they are shown, and - where the panel had a hand in it - what
  // the game does next.
  const bool idle = !run.watched && !g_memory.ours;
  if (!asked && ((idle && (g_seen || stamp::within(g_since, kSettleMs))) ||
                 stamp::within(g_looked, run.watched || !g_seen ? kViewMs : kKeepMs)))
    return;
  g_looked = stamp::now();
  Look l;
  if (!look(run, &l)) return;
  g_seen = true;
  const bool same = l.of == g_memory.of;
  if (!same) {
    g_memory = Memory{};
    g_gained = 0;
  } else if (g_memory.ours && g_memory.episode >= 0 && l.episode > g_memory.episode) {
    carry_over(run, &l);
  }
  for (int g = 0; g < kGauges; ++g)
    for (int i = 0; i < kEach; ++i)
      g_memory.ours |= l.there[g][i] && (kPillars[g][i].at.episode < l.episode ||
                                         (kPillars[g][i].at.episode > l.episode && l.used[g][i]));
  fill_in(&l, same);
  std::vector<Request> requests;
  {
    Hold hold;
    requests.swap(g_requests);
  }
  // (one who has died is about to be loaded again: there is nothing to change)
  if (!requests.empty() && l.now[kHealth] > 0) apply(run, requests, &l);
  // A power gained lifts the suffering's maximum to its floor and no further:
  // pillars ticked ahead of it that come after it would have given nothing.
  if (same && g_memory.ours && (l.held & ~g_memory.held)) g_gained = stamp::now();
  if (g_gained && !stamp::within(g_gained, kSettleMs)) {
    g_gained = 0;
    const int due = expected(kSuffering, l.used[kSuffering], l.floors);
    if (l.most[kSuffering] < due) set_most(run, &l, kSuffering, due);
  }
  g_memory.of = l.of;
  g_memory.episode = l.episode;
  g_memory.held = l.held;
  std::memcpy(g_memory.used, l.used, sizeof(l.used));
  publish(l, !requests.empty());
}

View view() {
  Hold hold;
  return g_view;
}

unsigned view_serial() {
  Hold hold;
  return g_view.serial;
}

void set(int gauge, int i, bool used) {
  if (gauge < 0 || gauge >= kGauges || i < 0 || i >= kEach) return;
  Hold hold;
  g_requests.push_back(Request{gauge, i, used});
}

void set_all(int gauge, bool used) {
  for (int i = 0; i < kEach; ++i) set(gauge, i, used);
}

Note note() {
  Hold hold;
  return g_note;
}

}  // namespace hrcc::pillars
