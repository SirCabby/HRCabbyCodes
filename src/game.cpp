#include "game.h"

#include <cstdio>
#include <cstring>

#include "log.h"
#include "mem.h"

namespace hrcc::game {
namespace {

using ue::Addr;
using ue::Kind;

bool g_ready = false;
char g_status[200] = "the game's classes are not loaded yet";
Classes g_cls;
Addr g_engine_class = 0, g_difficulty_class = 0;
Addr g_engine = 0, g_difficulty = 0;  // both live as long as the game does; looked for again should they go

// The way down from the engine, each field by its name.
struct Offsets {
  int engine_instance, engine_viewport;    // GameEngine.GameInstance, .GameViewport
  int instance_players;                    // GameInstance.LocalPlayers
  int player_controller;                   // LocalPlayer.PlayerController
  int controller_pawn, controller_hud;     // PlayerController.AcknowledgedPawn, .MyHUD
  int viewport_world, world_state;         // GameViewportClient.World, World.GameState
  int state_items;                         // CoreGameState.ItemManagerReference
  int hud_main_menu, hud_pause_menu;       // InfernoHUD.MainMenuScreenWidget, .PauseMenuScreenWidget
  int widget_open;                         // HostWidget's own "open" flag (see open_flag)
  int difficulty = -1;                     // DifficultySubsystem.CurrentDifficulty
} g_at;

// Whether a screen is open is a flag of its widget's that reflection does not
// list. The game answers for it with one function, HostWidget.IsOpen, whose
// native body reads it: `movzx eax, byte ptr [rcx + flag]`, then the return.
int open_flag(Addr host_widget) {
  ue::Function f{"/Script/Project.HostWidget", "IsOpen"};
  if (!ue::find_function(&f, host_widget, 0)) return -1;
  const int own = ue::struct_size(host_widget);
  constexpr int kFnBody = 0xD8;  // UFunction's native body
  const Addr code = mem::read_ptr(f.fn + kFnBody);
  uint8_t c[0x40];
  if (!code || !mem::copy_from(c, code, sizeof(c))) return -1;
  for (size_t i = 0; i + 7 < sizeof(c); ++i) {
    if (c[i] == 0xC3) break;  // the return: nothing read before it
    if (c[i] != 0x0F || c[i + 1] != 0xB6 || c[i + 2] != 0x81) continue;
    int32_t at = 0;
    std::memcpy(&at, &c[i + 3], 4);
    return at > 0x28 && at < own ? at : -1;
  }
  return -1;
}

bool say(const char* what) {
  if (std::strcmp(g_status, what) != 0) {
    std::snprintf(g_status, sizeof(g_status), "%s", what);
    logf("game: %s", what);
  }
  return false;
}

Addr object_in(Addr object, int offset) { return object && offset >= 0 ? mem::read_ptr(object + offset) : 0; }

}  // namespace

const char* difficulty_name(int d) {
  static const char* const names[kDifficulties] = {"Easy", "Normal", "Hard", "Hellraiser"};
  return d >= 0 && d < kDifficulties ? names[d] : "?";
}

bool ready() { return g_ready; }
const char* status() { return g_status; }
const Classes& classes() { return g_cls; }

bool discover() {
  if (g_ready) return true;
  Addr instance = 0, local_player = 0, controller = 0, viewport = 0, world = 0, state = 0;
  const ue::Wanted list[] = {
      {"/Script/Engine.GameEngine", &g_engine_class},
      {"/Script/Engine.GameInstance", &instance},
      {"/Script/Engine.LocalPlayer", &local_player},
      {"/Script/Engine.PlayerController", &controller},
      {"/Script/Engine.GameViewportClient", &viewport},
      {"/Script/Engine.World", &world},
      {"/Script/Project.CoreGameState", &state},
      {"/Script/Project.DifficultySubsystem", &g_difficulty_class},
      {"/Script/Project.PlayerCharacter", &g_cls.player},
      {"/Script/Project.InfernoHUD", &g_cls.hud},
      {"/Script/Project.HostWidget", &g_cls.host_widget},
      {"/Script/Project.ItemManager", &g_cls.items},
      {"/Script/Project.Item", &g_cls.item},
      {"/Script/Project.ItemInfoBase", &g_cls.item_info},
  };
  const int n = static_cast<int>(sizeof(list) / sizeof(list[0]));
  if (ue::find_objects(list, n) != n) return false;  // not all registered yet
  g_cls.controller = controller;
  bool ok = ue::field(g_engine_class, "GameInstance", Kind::Object, &g_at.engine_instance);
  ok &= ue::field(g_engine_class, "GameViewport", Kind::Object, &g_at.engine_viewport);
  ok &= ue::field(instance, "LocalPlayers", Kind::Array, &g_at.instance_players);
  ok &= ue::field(local_player, "PlayerController", Kind::Object, &g_at.player_controller);
  ok &= ue::field(controller, "AcknowledgedPawn", Kind::Object, &g_at.controller_pawn);
  ok &= ue::field(controller, "MyHUD", Kind::Object, &g_at.controller_hud);
  ok &= ue::field(viewport, "World", Kind::Object, &g_at.viewport_world);
  ok &= ue::field(world, "GameState", Kind::Object, &g_at.world_state);
  ok &= ue::field(state, "ItemManagerReference", Kind::Object, &g_at.state_items);
  ok &= ue::field(g_cls.hud, "MainMenuScreenWidget", Kind::Object, &g_at.hud_main_menu);
  ok &= ue::field(g_cls.hud, "PauseMenuScreenWidget", Kind::Object, &g_at.hud_pause_menu);
  g_at.widget_open = open_flag(g_cls.host_widget);
  if (g_at.widget_open < 0) {
    ok = false;
    logf("ERROR: game: how a screen says it is open was not found");
  }
  if (!ok) return say("this version of the game is not one the mod understands (the log says what is missing)");
  const ue::Prop level = ue::find_prop(g_difficulty_class, "CurrentDifficulty");
  if (level.ok() && level.size == 1) g_at.difficulty = level.offset;
  else logf("ERROR: game: DifficultySubsystem.CurrentDifficulty is not there - the difficulty cannot be shown or changed");
  std::snprintf(g_status, sizeof(g_status), "ready");
  logf("game: its classes are known (a screen's open flag at +0x%X)", g_at.widget_open);
  g_ready = true;
  return true;
}

int screen_field(const char* widget) {
  int at = -1;
  return ue::field(g_cls.hud, widget, Kind::Object, &at) ? at : -1;
}

bool screen_open(Addr hud, int field) {
  const Addr w = object_in(hud, field);
  uint8_t open = 0;
  return w && mem::read_safe(w + g_at.widget_open, &open) && open != 0;
}

Run run() {
  Run r;
  if (!g_ready) return r;
  if (!g_engine || !ue::alive(g_engine)) g_engine = ue::first_instance(g_engine_class);
  const Addr instance = object_in(g_engine, g_at.engine_instance);
  ue::Array players;
  if (!instance || !mem::read_safe(instance + g_at.instance_players, &players) || players.num < 1) return r;
  const Addr controller = object_in(mem::read_ptr(players.data), g_at.player_controller);
  const Addr pawn = object_in(controller, g_at.controller_pawn), hud = object_in(controller, g_at.controller_hud);
  const Addr world = object_in(object_in(g_engine, g_at.engine_viewport), g_at.viewport_world);
  const Addr items = object_in(object_in(world, g_at.world_state), g_at.state_items);
  if (!controller || !pawn || !hud || !items || !ue::alive(controller) || !ue::alive(pawn) || !ue::alive(hud) ||
      !ue::alive(items) || !ue::is_a(pawn, g_cls.player) || !ue::is_a(hud, g_cls.hud) || !ue::is_a(items, g_cls.items))
    return r;
  uint8_t open = 0;
  const Addr main_menu = object_in(hud, g_at.hud_main_menu), pause_menu = object_in(hud, g_at.hud_pause_menu);
  if (main_menu && mem::read_safe(main_menu + g_at.widget_open, &open) && open) return r;
  r.in_game = true;
  r.paused = pause_menu && mem::read_safe(pause_menu + g_at.widget_open, &open) && open;
  r.world = world;
  r.controller = controller;
  r.player = pawn;
  r.hud = hud;
  r.items = items;
  if (g_at.difficulty >= 0 && !(g_difficulty && ue::alive(g_difficulty))) g_difficulty = ue::first_instance(g_difficulty_class);
  uint8_t level = 0;
  if (g_at.difficulty >= 0 && g_difficulty && mem::read_safe(g_difficulty + g_at.difficulty, &level)) {
    r.difficulty = level;
    r.difficulty_system = g_difficulty;
  }
  return r;
}

}  // namespace hrcc::game
