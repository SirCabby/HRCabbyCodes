#include "cheats.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <iterator>

#include "gauges.h"
#include "log.h"
#include "mem.h"
#include "stamp.h"

namespace hrcc::cheats {
namespace {

using ue::Addr;
using ue::Args;
using ue::Function;

constexpr Info kInfo[kCount] = {
    {"GodMode", "God mode",
     "Nothing hurts you. The Sister of Mercy who hunts you does not notice you; once she has, her blow does kill: the "
     "game cannot go on without it."},
    {"InfiniteAmmo", "Infinite ammo", "Firing uses no ammunition: there is no need to reload, and even an empty gun fires."},
    {"InfiniteSuffering", "Infinite suffering",
     "Telekinesis, pyrokinesis and hellchains cost no suffering, and the bar is kept full."},
    {"NoDurabilityLoss", "No durability loss",
     "Melee weapons do not wear out or break. The game hides their durability bar while this is on."},
    {"InfiniteLockpickDurability", "Infinite lockpick durability", "Lockpicks do not wear out, and none is used up."},
    {"InfiniteCraftingSupplies", "Infinite crafting supplies",
     "Chemicals, cloth, coils, gunpowder, herbs and scraps are kept at 10, the most the game lets you carry."},
};

std::atomic<bool> g_on[kCount];
std::atomic<bool> g_unsaved{false};
std::atomic<int> g_set_difficulty{-1};

// --- the tags ---------------------------------------------------------------------
struct Tag {
  Kind kind;
  const char* text;
  const char* what = nullptr;  // for the log, where it is not the switch itself
  ue::Name name{};
  bool ours = false;   // the mod put it on this character
  bool asked = false;  // what the switch was when it was last looked at
};
Tag g_tags[] = {{Kind::God, "Cheats.Character.Invulnerable"},
                {Kind::Ammo, "Cheats.Character.infiniteAmmo"},
                {Kind::Durability, "Cheats.Character.infiniteDurability"},
                {Kind::Lockpicks, "Cheats.Character.LockpickHack"},
                {Kind::God, "Cheats.Character.Invisible", "the cover from the Sister of Mercy"}};
constexpr int kTags = static_cast<int>(std::size(g_tags));

struct TagList {  // FGameplayTagContainer: the tags, and their parents (which the callee does not need)
  ue::Array tags, parents;
};

Function f_system{"/Script/GameplayAbilities.AbilitySystemBlueprintLibrary", "GetAbilitySystemComponent"};
Function f_add{"/Script/GameplayAbilities.AbilitySystemBlueprintLibrary", "AddLooseGameplayTags"};
Function f_remove{"/Script/GameplayAbilities.AbilitySystemBlueprintLibrary", "RemoveLooseGameplayTags"};
Function f_count{"/Script/GameplayAbilities.AbilitySystemComponent", "GetGameplayTagCount"};
Function f_difficulty{"/Script/Project.DifficultySubsystem", "SetDifficulty"};
Function f_durability{"/Script/Project.DurabilityItemInfoInterface", "SetDurability"};

// The manual saves a game on Hellraiser has left. Any other difficulty has no
// such limit, but the count is only set when a game is begun.
Addr g_saves_class = 0, g_saves = 0;
int g_save_data = -1, g_manual_saves = -1;

// The melee weapon in hand, and how much it has been seen to last.
Addr g_melee_class = 0;
int g_in_hand = -1, g_durability = -1;
struct Wear {
  Addr weapon = 0;
  int32_t kept = 0;
  bool refused = false;  // the game would not have it: left alone
} g_wear;

// The lock being picked, while there is one.
int g_camera = -1;     // the controller's camera manager
int g_views[2] = {};   // there: what the view is moving to (0 when it is not), and what the player looks through
struct Lock {
  Addr target = 0;               // what the player looks through
  Addr puzzle_at = 0;            // where that says which puzzle it is for (0: for none)
  Addr puzzle = 0;
  Addr limit = 0, pressure = 0;  // a lock's: the seconds a pick lasts, and those it has had (0: it is no lock)
  double was = 0;                // the limit the lock had (0: it still has it)
} g_lock;
constexpr double kNever = 1e9;  // (seconds)

// The fights God mode has to look after (watch_fights).
enum Foe { kHunting, kKilling, kTerror, kFoeNames };
constexpr const char* kFoeTexts[kFoeNames] = {
    "Enemies.SisterOfMercy.Types.Stealth",      // the type of a Sister of Mercy who hunts
    "Enemies.SisterOfMercy.StealtKillPlayer",   // on her once she goes for the kill (the game's own spelling)
    "Character.Class.Enemy.CH_MingledTerror"};  // what the Mingled Terror is
ue::Name g_foe[kFoeNames];
bool g_fights = false;                          // all of it is there (the cheats do without)
Addr g_manager_class = 0;                       // the world's enemies: their manager...
int g_enemies = -1;                             // ...and its list of those alive
int g_type = -1, g_class = -1, g_state = -1;    // an enemy's type, its class, and what it is about
constexpr uint8_t kCombat = 3;                  // (0 idle, 1 alerted, 2 investigating)
struct Hold {          // the Mingled Terror strangling the player
  Addr ability = 0;    // its own...
  Addr model = 0;      // ...and the one that was made from: the game's values
  int seconds = 0;     // where in both the time is that the player has to get free
  int clock = 0;       // ...the timer that runs then (0: none)
  ue::Prop active;     // ...and whether it is under way
  DWORD searched = 0;  // when it was looked for
  DWORD at = 0;        // while the player is held: the last tick...
  DWORD ms = 0;        // ...and for how long by then, the pause menu aside
  bool slam = false;   // the slam has to come through
};
constexpr float kMoreTime = 10;                 // times the game's (4 s)
constexpr DWORD kHoldMs = 20'000;               // (well within that)
struct Fights {
  Addr world = 0, manager = 0, player = 0;
  DWORD looked = 0;      // when the manager was looked for
  Addr sister = 0;       // the one who hunts, while there is one
  bool noticed = false;  // ...and she has noticed the player
  Addr terror = 0;       // the Mingled Terror
  Hold hold;
} g_fight;

// What the powers cost: a value of each on the player's character.
constexpr const char* kCosts[] = {"SufferingCostTelekinesis", "SufferingCostPyrokinesis", "SufferingCostHellchains"};
constexpr int kPowers = static_cast<int>(std::size(kCosts));
int g_cost[kPowers];
float g_cost_was[kPowers];  // what the mod found there (0: it has changed nothing yet)
constexpr DWORD kSettleMs = 2000;  // for a load to come to what the save says is in the bar
constexpr DWORD kFillMs = 1000;    // how often the bar is looked at
DWORD g_bar_looked = 0;
bool g_bar_refused = false;  // the last filling came to nothing

bool g_ready = false;
Addr g_player = 0;
DWORD g_since = 0;  // when this character came
DWORD g_checked = 0;

Addr ability_system(Addr actor) {
  Args a(f_system);
  a.in("Actor", actor);
  return a.call() ? a.out<Addr>("ReturnValue") : 0;
}

int tag_count(Addr system, ue::Name tag) {
  Args a(f_count);
  a.in("GameplayTag", tag);
  return a.call(system) ? a.out<int32_t>("ReturnValue") : -1;
}

bool change_tag(const Function& f, Addr player, const Tag& t) {
  const TagList list{{reinterpret_cast<Addr>(&t.name), 1, 1}, {}};
  Args a(f);
  a.in("Actor", player).in("GameplayTags", list).in("bShouldReplicate", uint8_t{0});
  return a.call() && a.out<uint8_t>("ReturnValue") != 0;
}

// Two of the game's blows are meant to kill, and it has nothing for a player who
// lives through one: the fight stands still for good.
//
// The Sister of Mercy's, where she hunts (episode 4). When she notices the player
// the game shuts the ways on, and from then on she goes for the kill and does
// nothing else. So with God mode on she is not to notice: the developers have a
// tag for that as well, and every enemy's senses leave out whoever has it. If she
// noticed before it was there, God mode lets her blow through, and the hunt begins
// anew at the checkpoint, as the game means it.
void watch_sister(Addr sister, Addr player) {
  const bool knew = g_fight.noticed;
  if (sister != g_fight.sister || player != g_fight.player) {
    g_fight.sister = sister;
    g_fight.player = player;
    const Addr system = sister ? ability_system(sister) : 0;
    g_fight.noticed = system && tag_count(system, g_foe[kKilling]) > 0;
  }
  uint8_t state = 0;
  if (sister && mem::read_safe(sister + g_state, &state) && state == kCombat) g_fight.noticed = true;
  if (g_fight.noticed && !knew) logf("cheats: the Sister of Mercy has noticed the player: her blow is let through");
}

// The Mingled Terror's (episode 5): it holds the player, who has 4 seconds to stab
// or shoot it off, and then slams them down. With God mode on they have ten times
// that. No more: a gun cannot be loaded or changed there, and an empty one would
// be the end of it. So who is still held after a while, or was before the time
// could be changed, takes the slam.
bool find_strangling(Addr terror, Hold* h) {
  if (stamp::within(h->searched, 1000)) return false;
  h->searched = stamp::now();
  const Addr system = ability_system(terror);
  const ue::Prop all = system ? ue::find_prop(ue::class_of(system), "ActivatableAbilities") : ue::Prop{};
  const ue::Prop items = all.kind == ue::Kind::Struct ? ue::find_prop(all.type, "Items") : ue::Prop{};
  const ue::Prop spec = items.kind == ue::Kind::Array ? ue::prop_at(items.inner) : ue::Prop{};
  const ue::Prop model = spec.kind == ue::Kind::Struct ? ue::find_prop(spec.type, "Ability") : ue::Prop{};
  const ue::Prop own = model.kind == ue::Kind::Object ? ue::find_prop(spec.type, "NonReplicatedInstances") : ue::Prop{};
  ue::Array specs{};
  if (own.kind != ue::Kind::Array || !mem::read_safe(system + all.offset + items.offset, &specs)) return false;
  for (int i = 0; i < std::min(specs.num, 256); ++i) {
    const Addr at = specs.data + static_cast<Addr>(i) * spec.size;
    const Addr from = mem::read_ptr(at + model.offset);
    const Addr cls = from ? ue::class_of(from) : 0;
    if (!cls || !ue::name_is(ue::name_of(cls), "GA_MingledTerror_Strangle_C")) continue;
    ue::Array made{};
    if (!mem::read_safe(at + own.offset, &made) || made.num <= 0) return false;  // (not yet)
    const ue::Prop time = ue::find_prop(cls, "TimeToStrangleKill"), timer = ue::find_prop(cls, "TimerStrangleKilled");
    const ue::Prop value = time.kind == ue::Kind::Struct ? ue::find_prop(time.type, "Value") : ue::Prop{};
    const ue::Prop handle = timer.kind == ue::Kind::Struct ? ue::find_prop(timer.type, "Handle") : ue::Prop{};
    h->active = ue::find_prop(cls, "bIsActive");
    if (value.kind != ue::Kind::Float || handle.size != sizeof(uint64_t) || h->active.kind != ue::Kind::Bool) {
      static bool told = false;
      if (!told) logf("ERROR: cheats: the Mingled Terror's strangling is not the one the mod knows");
      told = true;
      return false;
    }
    h->seconds = time.offset + value.offset;
    h->clock = timer.offset + handle.offset;
    h->model = from;
    h->ability = mem::read_ptr(made.data);
    return h->ability != 0;
  }
  return false;
}

void watch_terror(Addr terror, bool paused) {
  Hold& h = g_fight.hold;
  if (terror != g_fight.terror || (h.ability && !ue::alive(h.ability))) {
    g_fight.terror = terror;
    h = Hold{};
  }
  if (!terror || (!h.ability && !find_strangling(terror, &h))) return;
  float seconds = 0, game = 0;
  uint64_t clock = 0;
  if (!mem::read_safe(h.ability + h.seconds, &seconds) || !mem::read_safe(h.model + h.seconds, &game) ||
      !mem::read_safe(h.ability + h.clock, &clock))
    return;
  const bool more = seconds == game * kMoreTime;
  const DWORD now = stamp::now();
  if (!ue::read_bool(h.ability, h.active) || (!clock && !h.slam)) {  // it is over, or the player got free
    h.at = h.ms = 0;
    h.slam = false;
  } else if (!h.at) {
    h.at = now;
    h.slam = !more;  // (the timer took what was there as it began)
    if (h.slam) logf("cheats: the Mingled Terror held the player before there was more time: its slam is let through");
  } else if (!h.slam) {
    if (!paused) h.ms += now - h.at;
    h.at = now;
    h.slam = h.ms >= kHoldMs;
    if (h.slam) logf("cheats: the Mingled Terror still holds the player: its slam is let through");
  }
  if (!more && game > 0 && mem::store(h.ability + h.seconds, game * kMoreTime))
    logf("cheats: more time to get free of the Mingled Terror");
}

// God mode is off: the game's time is put back.
void leave_fights() {
  const Hold& h = g_fight.hold;
  float game = 0;
  if (h.ability && ue::alive(h.ability) && mem::read_safe(h.model + h.seconds, &game)) mem::store(h.ability + h.seconds, game);
  g_fight = Fights{};
}

void watch_fights(const game::Run& run) {
  if (!g_fights) return;
  if (!on(Kind::God)) {
    leave_fights();
    return;
  }
  if (run.world != g_fight.world || (g_fight.manager && !ue::alive(g_fight.manager))) {
    g_fight = Fights{};
    g_fight.world = run.world;
  }
  if (!g_fight.manager) {
    if (stamp::within(g_fight.looked, 5000)) return;
    g_fight.looked = stamp::now();
    g_fight.manager = ue::first_instance(g_manager_class, run.world);
    if (!g_fight.manager) return;
  }
  ue::Array alive{};
  Addr enemies[256];
  Addr sister = 0, terror = 0;
  int n = 0;
  if (mem::read_safe(g_fight.manager + g_enemies, &alive)) n = std::clamp(alive.num, 0, static_cast<int>(std::size(enemies)));
  if (n && !mem::copy_from(enemies, alive.data, n * sizeof(Addr))) n = 0;
  for (int i = 0; i < n; ++i) {
    ue::Name type{}, cls{};
    if (!mem::plausible(enemies[i]) || !mem::read_safe(enemies[i] + g_type, &type) || !mem::read_safe(enemies[i] + g_class, &cls))
      continue;
    if (type == g_foe[kHunting]) sister = enemies[i];
    if (cls == g_foe[kTerror]) terror = enemies[i];
  }
  watch_sister(sister, run.player);
  watch_terror(terror, run.paused);
}

// Whether a tag is to be on the character now.
bool wanted(const Tag& t) {
  if (!on(t.kind)) return false;
  if (t.what) return g_fight.sister && !g_fight.noticed;  // the cover from her
  return t.kind != Kind::God || !(g_fight.noticed || g_fight.hold.slam);
}

const char* label(const Tag& t) { return t.what ? t.what : info(t.kind).label; }

// Tags are counted, so one is added only while there is none, and only the mod's
// own is taken away. The character is a new one after every load.
void keep_tags(const game::Run& run) {
  const DWORD now = GetTickCount();
  bool look = run.player != g_player || now - g_checked >= 1000;
  if (run.player != g_player) {
    g_player = run.player;
    g_since = stamp::now();
    for (Tag& t : g_tags) t.ours = false;
  }
  for (Tag& t : g_tags) look |= wanted(t) != t.asked;
  if (!look) return;
  g_checked = now;
  const Addr system = ability_system(run.player);
  if (!system) return;
  for (Tag& t : g_tags) {
    const bool want = wanted(t);
    t.asked = want;
    if (!want && !t.ours) continue;
    const int n = tag_count(system, t.name);
    if (want && n == 0) {
      t.ours = change_tag(f_add, run.player, t);
      logf("cheats: %s %s", label(t), t.ours ? "is on" : "could not be put on this character");
    } else if (!want) {
      if (n > 0) change_tag(f_remove, run.player, t);
      t.ours = false;
      logf("cheats: %s is off", label(t));
    }
  }
}

// A hit asks for the tag before it takes a point off the weapon. A takedown takes
// one without asking, and with the last point the weapon breaks on the spot: so
// what is gone is given back, and no weapon stays at its last point. One that has
// none is not worn: the knife, or one that is breaking already.
void keep_weapon(const game::Run& run) {
  const Addr weapon = on(Kind::Durability) ? mem::read_ptr(run.player + g_in_hand) : 0;
  int32_t now = 0;
  if (!weapon || !ue::is_a(weapon, g_melee_class) || !mem::read_safe(weapon + g_durability, &now) || now <= 0) {
    g_wear = Wear{};
    return;
  }
  if (weapon != g_wear.weapon) g_wear = Wear{weapon, now};
  g_wear.kept = std::max({g_wear.kept, now, 2});  // (repaired: more than it had)
  if (now == g_wear.kept || g_wear.refused) return;
  Args a(f_durability);
  a.in("NewDurability", g_wear.kept);
  a.call(weapon);
  int32_t then = 0;
  g_wear.refused = !mem::read_safe(weapon + g_durability, &then) || then != g_wear.kept;
  logf("cheats: a weapon's durability %d -> %d%s", now, g_wear.kept, g_wear.refused ? ": the game did not take it" : "");
}

// A lock counts the seconds in which its pick is forced the wrong way, shows them
// as the pick's durability, and breaks it when they come to a limit: 1.7 to 2.4 of
// them. The developers' tag has that pick replaced, and one that is worn made
// whole as a lock is begun. With a limit out of reach none wears or breaks in the
// first place. The lock sets its own again each time it is begun.
void keep_lockpick(const game::Run& run) {
  const bool want = on(Kind::Lockpicks);
  if (!want && g_lock.was == 0) return;
  // While a lock is picked the player looks through the camera of its task. (The
  // view takes half a second to get there.)
  const Addr camera = mem::read_ptr(run.controller + g_camera);
  Addr target = 0;
  for (const int view : g_views)
    if (camera && !target) target = mem::read_ptr(camera + view);
  if (target != g_lock.target) {
    g_lock = Lock{};
    g_lock.target = target;
    const ue::Prop p = target ? ue::find_prop(ue::class_of(target), "PuzzleActorRef") : ue::Prop{};
    if (p.kind == ue::Kind::Object) g_lock.puzzle_at = target + p.offset;
  }
  const Addr puzzle = g_lock.puzzle_at ? mem::read_ptr(g_lock.puzzle_at) : 0;
  if (puzzle != g_lock.puzzle) {
    g_lock.puzzle = puzzle;
    g_lock.limit = g_lock.pressure = 0;
    g_lock.was = 0;
    const Addr cls = puzzle ? ue::class_of(puzzle) : 0;
    const ue::Prop limit = cls ? ue::find_prop(cls, "ScrewdriverPressureLimitTime") : ue::Prop{};
    const ue::Prop pressure = limit.ok() ? ue::find_prop(cls, "ScrewdriverPressureTotal") : ue::Prop{};
    if (limit.kind == ue::Kind::Double && pressure.kind == ue::Kind::Double) {
      g_lock.limit = puzzle + limit.offset;
      g_lock.pressure = puzzle + pressure.offset;
    }
  }
  double limit = 0;
  if (!g_lock.limit || !mem::read_safe(g_lock.limit, &limit)) return;
  if (want) {
    if (limit <= 0 || limit == kNever || !mem::store(g_lock.limit, kNever)) return;
    if (g_lock.was == 0) logf("cheats: a lock: its pick lasts for ever, not %g s", limit);
    g_lock.was = limit;
  } else {
    // (what the pick has had by now would break it on the spot)
    if (limit == kNever && mem::store(g_lock.pressure, 0.0)) mem::store(g_lock.limit, g_lock.was);
    g_lock.was = 0;
  }
}

// Each time the game asks what a power costs - may it be used, what does it take,
// what does the HUD mark off - it works that out of a value on the character: with
// a 0 there it is free. A new character comes with the same ones as the last, and
// they are not in the save.
void keep_costs(const game::Run& run) {
  const bool want = on(Kind::Suffering);
  int changed = 0;
  for (int i = 0; i < kPowers; ++i) {
    const Addr at = run.player + g_cost[i];
    float now = 0;
    if ((!want && g_cost_was[i] == 0) || !mem::read_safe(at, &now) || (now == 0) == want) continue;
    if (want) g_cost_was[i] = now;
    changed += mem::store(at, want ? 0.0f : g_cost_was[i]);
  }
  if (changed) logf("cheats: %s is %s", info(Kind::Suffering).label, want ? "on" : "off");
}

// With that nothing takes anything out of the bar but the story (once, before the
// hellchains are first used). It is filled for the hellchains, which the HUD
// offers with 100 in it, and it is not filled more often than it has to be: the
// game has a sound for a bar that gets full.
void keep_bar(const game::Run& run) {
  if (!on(Kind::Suffering) || stamp::within(g_since, kSettleMs) || stamp::within(g_bar_looked, kFillMs)) return;
  g_bar_looked = stamp::now();
  const Addr set = gauges::attributes(run.player);
  if (!set) return;
  const gauges::Figures f = gauges::read(set);
  const float now = f.now[gauges::kSuffering], most = f.most[gauges::kSuffering];
  if (f.now[gauges::kHealth] <= 0 || now >= most) return;  // (one who has died is about to be loaded again)
  gauges::set_now(run.player, gauges::kSuffering, now, most);
  const float then = gauges::read(set).now[gauges::kSuffering];
  const bool refused = then <= now;
  if (!refused || !g_bar_refused) logf("cheats: the suffering %g -> %g of %g", now, then, most);
  g_bar_refused = refused;
}

void change_difficulty(const game::Run& run, int d) {
  if (!run.difficulty_system || run.difficulty == d) return;
  Args a(f_difficulty);
  a.in("NewDifficulty", static_cast<uint8_t>(d));
  if (!a.call(run.difficulty_system)) return;
  logf("cheats: difficulty %s -> %s", game::difficulty_name(run.difficulty), game::difficulty_name(d));
  if (run.difficulty != game::kHellraiser) return;
  // What is left of Hellraiser's manual saves would go on running out.
  if (!g_saves || !ue::alive(g_saves)) g_saves = ue::first_instance(g_saves_class);
  const Addr data = g_saves ? mem::read_ptr(g_saves + g_save_data) : 0;
  if (data && ue::alive(data) && mem::store<int32_t>(data + g_manual_saves, -1)) logf("cheats: the limit on manual saves is lifted");
}

}  // namespace

const Info& info(Kind k) { return kInfo[static_cast<int>(k)]; }

const config::CheatKey* config_keys() {
  static config::CheatKey keys[kCount];
  for (int i = 0; i < kCount; ++i) keys[i] = {kInfo[i].key, kInfo[i].label};
  return keys;
}

void init() {
  for (int i = 0; i < kCount; ++i) g_on[i] = config::get().cheat[i];
}

bool on(Kind k) { return g_on[static_cast<int>(k)]; }

void set(Kind k, bool want) {
  if (g_on[static_cast<int>(k)].exchange(want) != want) g_unsaved = true;
}

void service() {
  if (!g_unsaved.exchange(false)) return;
  bool all[kCount];
  for (int i = 0; i < kCount; ++i) all[i] = g_on[i];
  config::save_cheats(all, kCount);
}

int count_on() {
  int n = 0;
  for (const std::atomic<bool>& b : g_on) n += b;
  return n;
}

// Without these God mode is what it is everywhere else.
bool discover_fights() {
  Addr enemy = 0;
  const ue::Wanted list[] = {{"/Script/Project.EnemyManagerSubsystem", &g_manager_class}, {"/Script/Project.EnemyCharacter", &enemy}};
  if (ue::find_objects(list, 2) != 2) {
    logf("ERROR: cheats: the game's enemies are not where the mod knows them");
    return false;
  }
  bool ok = ue::field(g_manager_class, "AliveEnemies", ue::Kind::Array, &g_enemies);
  ok &= ue::field(enemy, "EnemyType", ue::Kind::Struct, &g_type);
  ok &= ue::field(enemy, "ClassTag", ue::Kind::Struct, &g_class);
  ok &= ue::field(enemy, "EnemyState", ue::Kind::Enum, &g_state);
  ok &= ue::find_names(kFoeTexts, g_foe, kFoeNames) == kFoeNames;
  for (int i = 0; i < kFoeNames; ++i)
    if (g_foe[i].none()) logf("ERROR: cheats: the game has no %s", kFoeTexts[i]);
  return ok;
}

bool discover() {
  if (g_ready) return true;
  Addr library = 0, library_defaults = 0, system = 0, difficulty = 0, save_data = 0, durability = 0, camera_manager = 0;
  const ue::Wanted list[] = {
      {"/Script/GameplayAbilities.AbilitySystemBlueprintLibrary", &library},
      {"/Script/GameplayAbilities.Default__AbilitySystemBlueprintLibrary", &library_defaults},
      {"/Script/GameplayAbilities.AbilitySystemComponent", &system},
      {"/Script/Project.DifficultySubsystem", &difficulty},
      {"/Script/Project.SaveGameSubsystem", &g_saves_class},
      {"/Script/Project.CoreSaveGame", &save_data},
      {"/Script/Project.DurabilityItemInfoInterface", &durability},
      {"/Script/Project.ItemInfoMeleeWeapon", &g_melee_class},
      {"/Script/Engine.PlayerCameraManager", &camera_manager},
  };
  const int n = static_cast<int>(sizeof(list) / sizeof(list[0]));
  if (ue::find_objects(list, n) != n) {
    logf("ERROR: cheats: not all of the game's classes are there");
    return false;
  }
  bool ok = ue::find_function(&f_system, library, library_defaults) && ue::find_function(&f_add, library, library_defaults) &&
            ue::find_function(&f_remove, library, library_defaults) && ue::find_function(&f_count, system, 0) &&
            ue::find_function(&f_difficulty, difficulty, 0) && ue::find_function(&f_durability, durability, 0);
  if (!ok) logf("ERROR: cheats: the game has not all of the functions the mod needs");
  ok &= ue::field(g_saves_class, "SaveDataCache", ue::Kind::Object, &g_save_data);
  ok &= ue::field(save_data, "ManualSavesLeft", ue::Kind::Int, &g_manual_saves);
  f_durability.home = g_melee_class;  // (an interface's function, called on the weapons)
  ok &= ue::field(game::classes().player, "CurrentEquipmentItemInfo", ue::Kind::Object, &g_in_hand);
  ok &= ue::field(g_melee_class, "Durability", ue::Kind::Int, &g_durability);
  ok &= ue::field(game::classes().controller, "PlayerCameraManager", ue::Kind::Object, &g_camera);
  for (int i = 0; i < 2; ++i) {
    const char* name = i ? "ViewTarget" : "PendingViewTarget";
    const ue::Prop view = ue::find_prop(camera_manager, name);
    const ue::Prop target = view.kind == ue::Kind::Struct ? ue::find_prop(view.type, "Target") : ue::Prop{};
    g_views[i] = view.offset + target.offset;
    if (target.kind == ue::Kind::Object) continue;
    ok = false;
    logf("ERROR: cheats: PlayerCameraManager.%s is not what the mod knows", name);
  }
  for (int i = 0; i < kPowers; ++i) {
    const ue::Prop p = ue::find_prop(game::classes().player, kCosts[i]);
    const ue::Prop value = p.kind == ue::Kind::Struct ? ue::find_prop(p.type, "Value") : ue::Prop{};
    g_cost[i] = p.offset + value.offset;
    if (value.kind == ue::Kind::Float) continue;
    ok = false;
    logf("ERROR: cheats: PlayerCharacter.%s is not what the mod knows", kCosts[i]);
  }
  const char* texts[kTags];
  ue::Name names[kTags];
  for (int i = 0; i < kTags; ++i) texts[i] = g_tags[i].text;
  ok &= ue::find_names(texts, names, kTags) == kTags;
  for (int i = 0; i < kTags; ++i) {
    g_tags[i].name = names[i];
    if (names[i].none()) logf("ERROR: cheats: the game has no %s", texts[i]);
  }
  if (ok) g_fights = discover_fights();
  g_ready = ok;
  return ok;
}

bool ready() { return g_ready; }

void tick(const game::Run& run) {
  if (!g_ready) return;
  if (!run.in_game) {
    g_player = 0;
    g_wear = Wear{};
    g_lock = Lock{};
    g_fight = Fights{};
    g_set_difficulty = -1;
    return;
  }
  watch_fights(run);
  keep_tags(run);
  keep_weapon(run);
  keep_lockpick(run);
  keep_costs(run);
  keep_bar(run);
  const int d = g_set_difficulty.exchange(-1);
  if (d >= 0) change_difficulty(run, d);
}

void set_difficulty(int d) {
  if (d >= 0 && d < game::kDifficulties) g_set_difficulty = d;
}

}  // namespace hrcc::cheats
