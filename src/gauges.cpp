#include "gauges.h"

#include <windows.h>

#include "log.h"
#include "mem.h"
#include "stamp.h"

namespace hrcc::gauges {
namespace {

using ue::Addr;
using ue::Args;
using ue::Function;
using ue::Kind;

Function f_amount{"/Script/Project.CoreCharacter", "Client_AddAttributeAmount"};

int g_system = -1, g_sets = -1;             // CoreCharacter.AbilitySystem, AbilitySystemComponent.SpawnedAttributes
int g_now[kGauges], g_most[kGauges];        // PlayerAttributeSet.Health ... (the current value of each)
int g_set_most[kGauges], g_set_health = -1, g_add_suffering = -1;  // CoreAbilitySystemGlobals' effects
Addr g_attributes_class = 0, g_effects_class = 0;
Addr g_effects = 0;  // the one there is of that class: it lasts as long as the game runs
DWORD g_tried = 0;
bool g_ready = false;

Addr effects() {
  if (g_effects && ue::alive(g_effects)) return g_effects;
  if (stamp::within(g_tried, 5000)) return 0;  // (a walk of all the objects: not at every tick)
  g_tried = stamp::now();
  return g_effects = ue::first_instance(g_effects_class);
}

bool change(Addr player, int effect, float amount) {
  const Addr all = effects();
  const Addr cls = all ? mem::read_ptr(all + effect) : 0;
  Args a(f_amount);
  a.in("Effect", cls).in("Amount", amount).in("duration", 0.0f);
  return cls && a.call(player);
}

}  // namespace

bool discover() {
  if (g_ready) return true;
  Addr character = 0, system = 0;
  const ue::Wanted list[] = {
      {"/Script/Project.CoreCharacter", &character},
      {"/Script/GameplayAbilities.AbilitySystemComponent", &system},
      {"/Script/Project.PlayerAttributeSet", &g_attributes_class},
      {"/Script/Project.CoreAbilitySystemGlobals", &g_effects_class},
  };
  const int n = static_cast<int>(sizeof(list) / sizeof(list[0]));
  if (ue::find_objects(list, n) != n) {
    logf("ERROR: gauges: not all of the game's classes are there");
    return false;
  }
  bool ok = ue::find_function(&f_amount, character, 0);
  if (!ok) logf("ERROR: gauges: the game has no %s", f_amount.name);
  ok &= ue::field(character, "AbilitySystem", Kind::Object, &g_system);
  ok &= ue::field(system, "SpawnedAttributes", Kind::Array, &g_sets);
  const auto amount = [&](const char* name, int* offset) {
    const ue::Prop p = ue::find_prop(g_attributes_class, name);
    const ue::Prop value = p.kind == Kind::Struct ? ue::find_prop(p.type, "CurrentValue") : ue::Prop{};
    *offset = value.kind == Kind::Float ? p.offset + value.offset : -1;
    if (*offset < 0) logf("ERROR: gauges: PlayerAttributeSet.%s is not what the mod knows", name);
    return *offset >= 0;
  };
  ok &= amount("Health", &g_now[kHealth]) && amount("MaxHealth", &g_most[kHealth]);
  ok &= amount("Suffering", &g_now[kSuffering]) && amount("MaxSuffering", &g_most[kSuffering]);
  ok &= ue::field(g_effects_class, "SetMaxHealthClass", Kind::Object, &g_set_most[kHealth]);
  ok &= ue::field(g_effects_class, "SetMaxSufferingEffectClass", Kind::Object, &g_set_most[kSuffering]);
  ok &= ue::field(g_effects_class, "SetHealthEffectClass", Kind::Object, &g_set_health);
  ok &= ue::field(g_effects_class, "AddSufferingEffectClass", Kind::Object, &g_add_suffering);
  g_ready = ok;
  return ok;
}

bool ready() { return g_ready; }

Addr attributes(Addr player) {
  if (!g_ready) return 0;
  const Addr system = mem::read_ptr(player + g_system);
  ue::Array sets;
  if (!system || !mem::read_safe(system + g_sets, &sets)) return 0;
  for (int i = 0; i < sets.num && i < 64; ++i) {
    const Addr set = mem::read_ptr(sets.data + static_cast<Addr>(i) * 8);
    if (set && ue::is_a(set, g_attributes_class)) return set;
  }
  return 0;
}

Figures read(Addr attributes) {
  Figures f;
  for (int g = 0; g < kGauges; ++g) {
    mem::read_safe(attributes + g_now[g], &f.now[g]);
    mem::read_safe(attributes + g_most[g], &f.most[g]);
  }
  return f;
}

bool set_most(Addr player, int gauge, float to) { return g_ready && change(player, g_set_most[gauge], to); }

bool set_now(Addr player, int gauge, float from, float to) {
  if (!g_ready) return false;
  return gauge == kHealth ? change(player, g_set_health, to) : change(player, g_add_suffering, to - from);
}

}  // namespace hrcc::gauges
