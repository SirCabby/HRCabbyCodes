#include "inventory.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "cheats.h"
#include "log.h"
#include "mem.h"
#include "stamp.h"

namespace hrcc::inventory {
namespace {

using ue::Addr;
using ue::Args;
using ue::Function;
using ue::Kind;

constexpr DWORD kViewMs = 150;      // how old the panel's figures get
constexpr DWORD kIdleViewMs = 1000; // ...while nothing shows them
constexpr int kGridItems = 1;       // the inventory's tab for what lies in the grid (EInventoryTabCategory::Items)
constexpr int kKeyItems = 3;        // ...and for key items (SpecialItems)

bool g_ready = false;

// --- the game's functions --------------------------------------------------------
Function f_room{"/Script/Project.ItemManager", "CanPlaceItemsInsideGrid"};
Function f_make{"/Script/Project.ItemManager", "ConstructAndInitializeItem"};
Function f_add{"/Script/Project.ItemManager", "AddItemInInventory"};
Function f_remove{"/Script/Project.ItemManager", "RemoveItem"};
Function f_variant{"/Script/Project.PlayerCharacter", "SetCorrectItemForGenesisConfiguration"};
Function f_set_stack{"/Script/Project.StackableItemInfoInterface", "SetStackableCount"};
Function f_path{"/Script/Engine.KismetSystemLibrary", "MakeSoftObjectPath"};
Function f_reference{"/Script/Engine.KismetSystemLibrary", "Conv_SoftObjPathToSoftObjRef"};
Function f_load{"/Script/Engine.KismetSystemLibrary", "LoadAsset_Blocking"};
Function f_value{"/Script/Project.CoreAbilitySystemGlobals", "GetValueAtLevel"};

// --- its fields -------------------------------------------------------------------
struct Vec2 {
  double x = 0, y = 0;
};
struct Offsets {
  ue::Prop infos;                       // ItemManager.ItemsInfos, a set of item infos
  int grid, upgrade_item;               // ItemManager.InventoryScreenGridSize, .InventoryGridSizeUpgradeItem
  int info_item, info_owner, info_pos, info_rot, info_stash;  // ItemInfoBase
  int stack;                            // ItemInfoStackable.StackableCount
  int size, type, max_count, max_stack; // Item.InventorySize, .InventoryType, .MaxCount, .MaxStackSize
  int durability;                       // WeaponMeleeItem.MaxDurability
  int tab_menu, storage;                // the HUD's screens that show the inventory
  ue::Prop deluxe;                      // ExtraContentSubsystem.bIsDeluxe
} g_at;
Addr g_stackable = 0, g_melee = 0;  // their classes
Addr g_extras_class = 0, g_extras = 0;  // ExtraContentSubsystem, and the one there is: it lasts as long as the game runs

// --- requests and results, between the panel's thread and the tick ---------------------
struct Lock {
  CRITICAL_SECTION cs;
  Lock() { InitializeCriticalSection(&cs); }
};
Lock g_lock;
struct Hold {
  Hold() { EnterCriticalSection(&g_lock.cs); }
  ~Hold() { LeaveCriticalSection(&g_lock.cs); }
};

struct Pending {  // one line of an Add, as far as it got
  int item = 0;
  int left = 0;
  int done = 0;
};
std::deque<Pending> g_adding;  // (under the lock, as are the rest)
int g_set_supply[kSupplyCount] = {-1, -1, -1, -1, -1, -1};  // -1: nothing asked
int g_set_upgrades = -1;
View g_view;
Note g_notes[3];
// What the current Add came to so far.
int g_added_kinds = 0;
char g_added_last[160] = "";
char g_refused[240] = "";
int g_refused_n = 0;

void put_note(Part part, bool bad, const char* text) {
  Hold hold;
  Note& n = g_notes[static_cast<int>(part)];
  n.bad = bad;
  std::snprintf(n.text, sizeof(n.text), "%s", text);
}

// --- reading ----------------------------------------------------------------------------
// The assets met so far and which line of which table they are. An asset stays
// where it is while anything holds it; its name is compared too, should another
// come to lie at its place.
struct Known {
  Addr asset;
  ue::Name name;
  int item;    // in kItems, -1 for one that is not in the list
  int supply;  // in kSupplies, -1 for none
};
std::vector<Known> g_known;

bool same(const char* a, const char* b) { return _stricmp(a, b) == 0; }

// The table's name for an item: weapons have a second form each, which the game
// puts in their place while the player carries the Genesis Configuration, and
// bandages and medkits come in two makes.
const char* plain(const char* name, char* buf, size_t size) {
  if (same(name, "Item_Bandage")) return "Item_BandageClean";
  if (same(name, "Item_MedKitClean")) return "Item_MedKit";
  if (same(name, "Item_GenesisColt")) return "Item_Colt_1911";
  constexpr char kGenesis[] = "Item_Genesis";
  if (_strnicmp(name, kGenesis, sizeof(kGenesis) - 1) != 0) return name;
  std::snprintf(buf, size, "Item_%s", name + sizeof(kGenesis) - 1);
  return buf;
}

const Known& known(Addr asset) {
  const ue::Name name = ue::name_of(asset);
  for (Known& k : g_known)
    if (k.asset == asset && k.name == name) return k;
  char text[128], buf[128];
  ue::name_text(name, text, sizeof(text));
  const char* base = plain(text, buf, sizeof(buf));
  Known k{asset, name, -1, -1};
  for (int i = 0; i < kItemCount && k.item < 0; ++i) {
    const char* slash = std::strrchr(kItems[i].asset, '/');
    if (same(slash ? slash + 1 : kItems[i].asset, base)) k.item = i;
  }
  for (int i = 0; i < kSupplyCount && k.supply < 0; ++i)
    if (same(kSupplies[i][1], text)) k.supply = i;
  if (g_known.size() > 1000) g_known.clear();
  g_known.push_back(k);
  return g_known.back();
}

template <typename T>
T get(Addr at) {
  T v{};
  mem::read_safe(at, &v);
  return v;
}

int stack_of(Addr info) { return ue::is_a(info, g_stackable) ? get<int32_t>(info + g_at.stack) : 1; }

// Everything the player holds, one call each: (info, its item, whether it is in the storage).
template <typename Visit>
void each_held(const game::Run& run, Visit&& visit) {
  ue::SetView set;
  if (!ue::set_view(run.items + g_at.infos.offset, g_at.infos, &set)) return;
  for (int i = 0; i < set.num; ++i) {
    const Addr place = ue::set_element(set, i);
    const Addr info = place ? mem::read_ptr(place) : 0;
    if (!info || mem::read_ptr(info + g_at.info_owner) != run.player) continue;
    const Addr item = mem::read_ptr(info + g_at.info_item);
    if (item) visit(info, item, get<uint8_t>(info + g_at.info_stash) != 0);
  }
}

// The info of one item held (not in the storage), 0 for none.
Addr held_info(const game::Run& run, Addr item) {
  Addr found = 0;
  each_held(run, [&](Addr info, Addr it, bool stored) {
    if (it == item && !stored && !found) found = info;
  });
  return found;
}

int held_count(const game::Run& run, Addr item) {  // the storage's with it: the game's limits count both
  int n = 0;
  each_held(run, [&](Addr info, Addr it, bool) {
    if (it == item) n += stack_of(info);
  });
  return n;
}

Addr g_supply_info[kSupplyCount] = {};  // each supply's stack, as last seen

void read_view(const game::Run& run) {
  View v;
  const Addr upgrade = mem::read_ptr(run.items + g_at.upgrade_item);
  std::memset(g_supply_info, 0, sizeof(g_supply_info));
  int used = 0;
  each_held(run, [&](Addr info, Addr item, bool stored) {
    const int n = stack_of(info);
    const Known& k = known(item);
    if (k.item >= 0) (stored ? v.stored : v.held)[k.item] += n;
    if (k.supply >= 0 && !stored) {
      v.supply[k.supply] += n;
      g_supply_info[k.supply] = info;
    }
    if (item == upgrade) v.units += n;
    if (!stored && get<uint8_t>(item + g_at.type) == kGridItems) {
      const Vec2 at = get<Vec2>(info + g_at.info_pos), size = get<Vec2>(item + g_at.size);
      const bool turned = (get<int32_t>(info + g_at.info_rot) & 1) != 0;
      const int w = static_cast<int>(turned ? size.y : size.x);
      if (at.x >= 0) v.used_columns = std::max(v.used_columns, static_cast<int>(at.x) + w);
      used += static_cast<int>(size.x * size.y);
    }
  });
  const Vec2 grid = get<Vec2>(run.items + g_at.grid);
  v.rows = static_cast<int>(grid.y);
  v.columns = static_cast<int>(grid.x) + (v.rows > 0 ? v.units / v.rows : 0);
  v.free_cells = std::max(0, v.columns * v.rows - used);
  v.deluxe = g_extras && ue::read_bool(g_extras, g_at.deluxe);
  v.known = true;
  Hold hold;
  g_view = v;
}

// --- the game's own ways to change it -------------------------------------------------------
struct Text {  // FString, as a parameter: the game copies it
  const wchar_t* data;
  int32_t num, max;
};
struct SoftPath { uint8_t bytes[0x20]; };
struct SoftRef { uint8_t bytes[0x28]; };
struct Curve { uint8_t bytes[0x28]; };  // ScalableFloat
struct Guid { uint32_t a = 0, b = 0, c = 0, d = 0; };

// A map from one item to a number, laid out as the engine's: one element in use, one bucket.
struct ItemCount {
  struct Element {
    Addr item;
    int32_t count, pad;
    int32_t next, bucket;
  };
  struct Map {
    const Element* data;
    int32_t num, max;
    uint32_t used[4];
    Addr used_heap;
    int32_t used_num, used_max;
    int32_t first_free, free_num;
    int32_t bucket, pad;
    Addr bucket_heap;
    int32_t buckets, pad2;
  };
  static_assert(sizeof(Element) == 24 && sizeof(Map) == 0x50);
  Element element;
  ItemCount(Addr item, int count) : element{item, count, 0, -1, 0} {}
  Map map() const { return Map{&element, 1, 1, {1, 0, 0, 0}, 0, 1, 128, -1, 0, 0, 0, 0, 1, 0}; }
};

Addr load(const char* asset) {
  // "/Game/Gameplay/Items/Item_X.Item_X" - plain ASCII, as the game's names are
  const char* slash = std::strrchr(asset, '/');
  const std::string path = std::string(kItemRoot) + asset + "." + (slash ? slash + 1 : asset);
  const std::vector<wchar_t> wide(path.c_str(), path.c_str() + path.size() + 1);
  const int32_t n = static_cast<int32_t>(wide.size());
  Args to_path(f_path);
  to_path.in("PathString", Text{wide.data(), n, n});
  if (!to_path.call()) return 0;
  Args to_reference(f_reference);
  to_reference.in("SoftObjectPath", to_path.out<SoftPath>("ReturnValue"));
  if (!to_reference.call()) return 0;
  Args get_it(f_load);
  get_it.in("Asset", to_reference.out<SoftRef>("ReturnValue"));
  if (!get_it.call()) return 0;
  const Addr item = get_it.out<Addr>("ReturnValue");
  if (item && ue::is_a(item, game::classes().item)) return item;
  logf("ERROR: inventory: %s could not be loaded", asset);
  return 0;
}

bool room_for(const game::Run& run, Addr item, int count) {
  const ItemCount what(item, count);
  Args a(f_room);
  a.in("InItems", what.map()).in("bInStash", uint8_t{0}).in("bAtLeastOneStack", uint8_t{0});
  return a.call(run.items) && a.out<uint8_t>("ReturnValue") != 0;
}

int full_durability(Addr melee) {
  Args a(f_value);
  a.in("ScalableFloat", get<Curve>(melee + g_at.durability)).in("Level", 0.0f).in("ContextString", Text{nullptr, 0, 0});
  const float v = a.call() ? a.out<float>("ReturnValue") : 0;
  return v >= 1 && v < 1000 ? static_cast<int>(v) : 6;
}

// One new item (or stack of `fill`) into the inventory, as the merchant hands one over.
bool give(const game::Run& run, Addr item, int fill) {
  Args a(f_make);
  a.in("Item", item).in("Capacity", static_cast<float>(fill)).in("MaxCapacity", static_cast<float>(fill));
  a.in("AmmoInClip", fill).in("StackableCount", fill).in("StartUsedCount", 0).in("Durability", fill);
  a.in("bHasOwner", uint8_t{0}).in("bIsStartingItem", uint8_t{0}).in("bIsUnlocked", uint8_t{1});
  a.in("bForceIntoInventory", uint8_t{0});  // (1 would throw other items out to make room)
  const Addr info = a.call(run.items) ? a.out<Addr>("ReturnValue") : 0;
  if (!info || !ue::is_a(info, game::classes().item_info)) return false;
  Args b(f_add);
  b.in("ItemInfo", info).in("Owner", run.player).in("bAddToStash", uint8_t{0}).in("bAddStackAsNewItem", uint8_t{0});
  b.in("bBlockCallbackUIUpdate", uint8_t{0}).in("OtherSaveId", Guid{});
  return b.call(run.items) && b.out<uint8_t>("ReturnValue") != 0;
}

bool set_stack(Addr info, int count) {  // (writes the save's entry too)
  Args a(f_set_stack);
  a.in("NewCount", count);
  return a.call(info);
}

bool remove(const game::Run& run, Addr info) {
  Args a(f_remove);
  a.in("ItemInfo", info).in("RemoveCount", -1).in("bSkipCallback", uint8_t{0});
  return a.call(run.items);
}

// The inventory, crafting and storage screens draw what they show when it
// changes under their own hands; for ours they are asked to, if they are up.
void repaint(const game::Run& run) {
  auto within = [](Addr screen, const char* name) -> Addr {
    const ue::Prop p = ue::find_prop(ue::class_of(screen), name);
    return p.kind == Kind::Object ? mem::read_ptr(screen + p.offset) : 0;
  };
  auto draw = [&](Addr w) {
    if (!w || !ue::alive(w)) return;
    Function f{"(a screen)", "RepaintWidget"};
    if (!ue::find_function(&f, ue::class_of(w), 0)) return;
    Args a(f);
    a.call(w);
  };
  if (game::screen_open(run.hud, g_at.tab_menu)) {
    const Addr menu = mem::read_ptr(run.hud + g_at.tab_menu);
    draw(within(menu, "InventoryScreenWidget"));
    draw(within(menu, "CraftingScreenWidget"));
  }
  if (game::screen_open(run.hud, g_at.storage)) draw(mem::read_ptr(run.hud + g_at.storage));
}

// --- the Add list ----------------------------------------------------------------------------
void refuse(const char* name, const char* why) {
  Hold hold;
  const size_t at = std::strlen(g_refused);
  if (++g_refused_n <= 3)
    std::snprintf(g_refused + at, sizeof(g_refused) - at, "%s%s: %s", at ? "; " : "", name, why);
}

void add_done() {  // the last of an Add's lines is through: what came of it
  char text[400];
  {
    Hold hold;
    if (!g_adding.empty()) return;
    if (!g_added_kinds && !g_refused_n) return;
    int n = 0;
    if (g_added_kinds == 1) n = std::snprintf(text, sizeof(text), "Added %s.", g_added_last);
    else if (g_added_kinds) n = std::snprintf(text, sizeof(text), "Added %d kinds of items.", g_added_kinds);
    else text[0] = '\0';
    if (g_refused_n) {
      n += std::snprintf(text + n, sizeof(text) - n, "%sNot added - %s", n ? " " : "", g_refused);
      if (g_refused_n > 3) n += std::snprintf(text + n, sizeof(text) - n, "; and %d more", g_refused_n - 3);
      std::snprintf(text + n, sizeof(text) - n, ".");
    }
  }
  put_note(Part::Add, g_refused_n != 0, text);
  logf("inventory: %s", text);
  Hold hold;
  g_added_kinds = g_refused_n = 0;
  g_added_last[0] = g_refused[0] = '\0';
}

// One step of the first line that is left: one piece, or one stack. A step a
// tick, so that a long list is no hitch.
void add_step(const game::Run& run) {
  Pending p;
  {
    Hold hold;
    if (g_adding.empty()) return;
    p = g_adding.front();
  }
  const ItemRow& row = kItems[p.item];
  const char* why = nullptr;
  int gave = 0;
  Addr item = load(row.asset);
  if (item) {
    Args a(f_variant);
    a.in("InItem", item);
    const Addr variant = a.call(run.player) ? a.out<Addr>("ReturnValue") : 0;
    if (variant && ue::is_a(variant, game::classes().item)) item = variant;
  }
  const int max_count = item ? get<int32_t>(item + g_at.max_count) : 0;
  const int max_stack = item ? get<int32_t>(item + g_at.max_stack) : 0;
  const bool stacks = row.stack != 1;
  // More than the game's limit of an item makes it throw out the ones already held.
  if (!item) {
    why = "the game could not load it";
  } else if (get<uint8_t>(item + g_at.type) == kKeyItems) {
    why = "it is a key item";
  } else if (!stacks && max_count > 0 && held_count(run, item) >= max_count) {
    why = max_count == 1 ? "you have it" : "you have as many as the game allows";
  } else {
    const int want = stacks ? std::min(p.left, max_stack > 0 ? max_stack : p.left) : 1;
    const int fill = stacks ? want : ue::is_a(item, g_melee) ? full_durability(item) : row.fill;
    const bool in_grid = get<uint8_t>(item + g_at.type) != 0;
    if (in_grid && !room_for(run, item, want)) why = "no room";
    else if (!give(run, item, fill)) why = "the game would not take it";
    else gave = want;
  }
  p.left -= gave;
  p.done += gave;
  const bool over = why || p.left <= 0;
  if (over && why) {
    char text[80];
    if (p.done) std::snprintf(text, sizeof(text), "%s for %d more", why, p.left);
    refuse(row.name, p.done ? text : why);
  }
  {
    Hold hold;
    if (g_adding.empty()) return;
    if (over) {
      g_adding.pop_front();
      if (p.done) {
        ++g_added_kinds;
        if (p.done > 1) std::snprintf(g_added_last, sizeof(g_added_last), "%d x %s", p.done, row.name);
        else std::snprintf(g_added_last, sizeof(g_added_last), "%s", row.name);
      }
    } else {
      g_adding.front() = p;
    }
  }
  if (over) add_done();
}

// --- supplies ---------------------------------------------------------------------------------
bool put_supply(const game::Run& run, int which, int count) {
  const Addr info = g_supply_info[which];
  if (info && ue::alive(info) && mem::read_ptr(info + g_at.info_owner) == run.player)
    return count > 0 ? set_stack(info, count) : remove(run, info);
  if (count <= 0) return true;
  const Addr item = load(kSupplies[which][1]);
  return item && give(run, item, count);
}

DWORD g_supply_retry = 0;  // a moment (stamp.h), 0 none

// Infinite crafting supplies: each stack is kept full, and one that ran out is made anew.
bool keep_supplies(const game::Run& run, DWORD now) {
  bool changed = false;
  for (int i = 0; i < kSupplyCount; ++i) {
    const Addr info = g_supply_info[i];
    const bool there = info && ue::alive(info) && mem::read_ptr(info + g_at.info_owner) == run.player;
    if (there && get<int32_t>(info + g_at.stack) >= kSupplyStack) continue;
    if (!there && stamp::within(g_supply_retry, 500, now)) continue;  // read again first
    changed |= put_supply(run, i, kSupplyStack);
    if (!there) g_supply_retry = stamp::now();
  }
  return changed;
}

// --- the grid's size ----------------------------------------------------------------------------
bool put_upgrades(const game::Run& run, int upgrades) {
  View v;
  {
    Hold hold;
    v = g_view;
  }
  char text[200];
  const int columns = v.columns - v.units / std::max(1, v.rows) + upgrades;
  if (columns < v.used_columns) {
    std::snprintf(text, sizeof(text), "Not changed: something lies in column %d. Move it into the first %d columns first.",
                  v.used_columns, columns);
    put_note(Part::Size, true, text);
    return false;
  }
  const Addr item = mem::read_ptr(run.items + g_at.upgrade_item);
  const Addr info = item ? held_info(run, item) : 0;
  const int units = upgrades * kUnitsPerUpgrade;
  bool ok = false;
  if (info) ok = units > 0 ? set_stack(info, units) : remove(run, info);
  else if (units <= 0) ok = true;
  else if (item) ok = give(run, item, units);
  std::snprintf(text, sizeof(text), ok ? "The inventory is %d x %d now." : "The game did not take the change.", columns, v.rows);
  put_note(Part::Size, !ok, text);
  logf("inventory: capacity upgrades set to %d: %s", upgrades, ok ? "done" : "FAILED");
  return ok;
}

DWORD g_viewed = 0;  // when the figures were read (stamp.h), 0: to be read now
Addr g_player = 0;

}  // namespace

bool discover() {
  if (g_ready) return true;
  const game::Classes& c = game::classes();
  Addr stack_interface = 0, system = 0, system_defaults = 0, values = 0, values_defaults = 0;
  const ue::Wanted list[] = {
      {"/Script/Project.ItemInfoStackable", &g_stackable},
      {"/Script/Project.StackableItemInfoInterface", &stack_interface},
      {"/Script/Project.WeaponMeleeItem", &g_melee},
      {"/Script/Engine.KismetSystemLibrary", &system},
      {"/Script/Engine.Default__KismetSystemLibrary", &system_defaults},
      {"/Script/Project.CoreAbilitySystemGlobals", &values},
      {"/Script/Project.Default__CoreAbilitySystemGlobals", &values_defaults},
      {"/Script/Project.ExtraContentSubsystem", &g_extras_class},  // (may be missing: see below)
  };
  const int n = static_cast<int>(sizeof(list) / sizeof(list[0]));
  if (ue::find_objects(list, n) + (g_extras_class ? 0 : 1) != n) {
    logf("ERROR: inventory: not all of the game's classes are there");
    return false;
  }
  bool ok = true;
  auto function = [&](Function* f, Addr cls, Addr defaults) {
    if (ue::find_function(f, cls, defaults)) return;
    ok = false;
    logf("ERROR: inventory: the game has no %s.%s", f->cls, f->name);
  };
  function(&f_room, c.items, 0);
  function(&f_make, c.items, 0);
  function(&f_add, c.items, 0);
  function(&f_remove, c.items, 0);
  function(&f_variant, c.player, 0);
  function(&f_path, system, system_defaults);
  function(&f_reference, system, system_defaults);
  function(&f_load, system, system_defaults);
  function(&f_value, values, values_defaults);
  function(&f_set_stack, stack_interface, 0);
  f_set_stack.home = g_stackable;  // an interface's: called on the class that has it
  g_at.infos = ue::find_prop(c.items, "ItemsInfos");
  if (g_at.infos.kind != Kind::Set) {
    ok = false;
    logf("ERROR: inventory: ItemManager.ItemsInfos is not what the mod knows");
  }
  ok &= ue::field(c.items, "InventoryScreenGridSize", Kind::Struct, &g_at.grid);
  ok &= ue::field(c.items, "InventoryGridSizeUpgradeItem", Kind::Object, &g_at.upgrade_item);
  ok &= ue::field(c.item_info, "Item", Kind::Object, &g_at.info_item);
  ok &= ue::field(c.item_info, "Owner", Kind::Object, &g_at.info_owner);
  ok &= ue::field(c.item_info, "ItemPos", Kind::Struct, &g_at.info_pos);
  ok &= ue::field(c.item_info, "ItemRot", Kind::Int, &g_at.info_rot);
  ok &= ue::field(c.item_info, "bIsInStash", Kind::Bool, &g_at.info_stash);
  ok &= ue::field(g_stackable, "StackableCount", Kind::Int, &g_at.stack);
  ok &= ue::field(c.item, "InventorySize", Kind::Struct, &g_at.size);
  ok &= ue::field(c.item, "InventoryType", Kind::Enum, &g_at.type);
  ok &= ue::field(c.item, "MaxCount", Kind::Int, &g_at.max_count);
  ok &= ue::field(c.item, "MaxStackSize", Kind::Int, &g_at.max_stack);
  ok &= ue::field(g_melee, "MaxDurability", Kind::Struct, &g_at.durability);
  ok &= (g_at.tab_menu = game::screen_field("TabMenuScreenWidget")) >= 0;
  ok &= (g_at.storage = game::screen_field("StorageScreenWidget")) >= 0;
  // Without it only the Deluxe Edition's own item is not offered.
  if (g_extras_class) g_at.deluxe = ue::find_prop(g_extras_class, "bIsDeluxe");
  if (g_at.deluxe.kind != Kind::Bool) {
    g_extras_class = 0;
    logf("inventory: the game does not say which edition it is");
  }
  g_ready = ok;
  return ok;
}

bool ready() { return g_ready; }

void tick(const game::Run& run) {
  if (!g_ready) return;
  if (!run.in_game || run.player != g_player) {
    // Another game, or none: nothing asked of the last one is done in it.
    g_player = run.in_game ? run.player : 0;
    if (g_player && g_extras_class && !(g_extras && ue::alive(g_extras))) g_extras = ue::first_instance(g_extras_class);
    std::memset(g_supply_info, 0, sizeof(g_supply_info));
    g_viewed = 0;
    Hold hold;
    g_adding.clear();
    for (int& s : g_set_supply) s = -1;
    g_set_upgrades = -1;
    g_view = View{};
    g_added_kinds = g_refused_n = 0;
    g_added_last[0] = g_refused[0] = '\0';
  }
  if (!run.in_game) return;

  const DWORD now = GetTickCount();
  bool adding, changed = false;
  int supplies[kSupplyCount], upgrades;
  {
    Hold hold;
    adding = !g_adding.empty();
    std::memcpy(supplies, g_set_supply, sizeof(supplies));
    for (int& s : g_set_supply) s = -1;
    upgrades = g_set_upgrades;
    g_set_upgrades = -1;
  }
  const bool asked = adding || upgrades >= 0 || std::any_of(supplies, supplies + kSupplyCount, [](int s) { return s >= 0; });
  if (asked || !stamp::within(g_viewed, run.watched ? kViewMs : kIdleViewMs, now)) {
    read_view(run);
    g_viewed = stamp::now();
  }
  if (adding) {
    add_step(run);
    g_viewed = 0;
  }
  for (int i = 0; i < kSupplyCount; ++i) {
    if (supplies[i] < 0) continue;
    const bool ok = put_supply(run, i, std::min(supplies[i], kSupplyStack));
    char text[120];
    std::snprintf(text, sizeof(text), ok ? "%s: %d." : "%s: the game did not take the change.", kSupplies[i][0], supplies[i]);
    put_note(Part::Supplies, !ok, text);
    changed |= ok;
    g_viewed = 0;
  }
  if (upgrades >= 0) {
    changed |= put_upgrades(run, std::min(upgrades, kMaxUpgrades));
    g_viewed = 0;
  }
  if (cheats::on(cheats::Kind::Supplies) && keep_supplies(run, now)) {
    changed = true;
    g_viewed = 0;
  }
  if (changed) repaint(run);
}

View view() {
  Hold hold;
  return g_view;
}

void add(const Order* list, int n) {
  Hold hold;
  g_notes[static_cast<int>(Part::Add)] = Note{};
  for (int i = 0; i < n; ++i)
    if (list[i].item >= 0 && list[i].item < kItemCount && list[i].count > 0)
      g_adding.push_back(Pending{list[i].item, list[i].count, 0});
}

void set_supply(int which, int count) {
  if (which < 0 || which >= kSupplyCount) return;
  Hold hold;
  g_set_supply[which] = std::max(0, count);
}

void set_upgrades(int upgrades) {
  Hold hold;
  g_set_upgrades = std::clamp(upgrades, 0, kMaxUpgrades);
}

bool busy() {
  Hold hold;
  return !g_adding.empty();
}

Note note(Part part) {
  Hold hold;
  return g_notes[static_cast<int>(part)];
}

}  // namespace hrcc::inventory
