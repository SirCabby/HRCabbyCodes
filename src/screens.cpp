#include "screens.h"

#include <windows.h>

#include <atomic>
#include <cstdio>

#include "log.h"

namespace hrcc::screens {
namespace {

using ue::Addr;
using ue::Args;
using ue::Function;

constexpr DWORD kPatience = 3000;  // the pause menu's closing, the screen's opening: ms

// What the game's screens are doing (EUIStateType).
enum State { kDefault, kMenu, kDeath, kCinematic, kPuzzle, kMinimalistic, kLabyrinth };

bool g_known = false;  // looked for
bool g_ready = false;
Function f_state{"/Script/Project.UIAPI", "GetCurrentUIState"};
Function f_can_open{"/Script/Project.UIAPI", "CanOpenPauseMenuScreen"};
Function f_level{"/Script/Project.ShopFunctions", "GetShopItemAvailability"};
Function f_set_level{"/Script/Project.ShopFunctions", "SetShopItemAvailability"};

std::atomic<int> g_want{-1};      // Screen, -1: none
DWORD g_since = 0;                // when the current request was taken up
enum class Step { Start, Closing, Opened } g_step = Step::Start;
std::atomic<const char*> g_note{""};

int g_storage = -1, g_shop = -1, g_tab_menu = -1;  // where the HUD keeps those screens
int field_of(Screen s) { return s == Screen::Storage ? g_storage : g_shop; }

bool discover() {
  Addr api = 0, shop = 0, shop_defaults = 0;
  const ue::Wanted list[] = {{"/Script/Project.UIAPI", &api},
                             {"/Script/Project.ShopFunctions", &shop},
                             {"/Script/Project.Default__ShopFunctions", &shop_defaults}};
  g_known = true;
  g_ready = ue::find_objects(list, 3) == 3 && ue::find_function(&f_state, api, 0) && ue::find_function(&f_can_open, api, 0) &&
            ue::find_function(&f_level, shop, shop_defaults) && ue::find_function(&f_set_level, shop, shop_defaults);
  f_state.home = f_can_open.home = game::classes().hud;  // an interface's: the HUD has it
  g_storage = game::screen_field("StorageScreenWidget");
  g_shop = game::screen_field("ShopScreenWidget");
  g_tab_menu = game::screen_field("TabMenuScreenWidget");
  g_ready &= g_storage >= 0 && g_shop >= 0 && g_tab_menu >= 0;
  if (!g_ready) logf("ERROR: screens: the game's HUD is not what the mod knows");
  return g_ready;
}

// One of the HUD's own events (its Blueprint plays the sounds too).
bool hud_event(const game::Run& run, const char* name) {
  Function f{"(the HUD)", name};
  if (!ue::find_function(&f, ue::class_of(run.hud), 0)) return false;
  Args a(f);
  return a.call(run.hud);
}

void give_up(const char* why) {
  logf("screens: not opened: %s", why);
  g_note = why;
  g_want = -1;
}

bool open_now(const game::Run& run, Screen s) {
  if (s == Screen::Storage) return hud_event(run, "OpenStorageScreen");
  // The merchant's stock grows with the story, from the first meeting on: before
  // that there is none. The meeting sets it to the first; so does this.
  Args level(f_level);
  level.in("WorldContextObject", run.player);
  if (level.call() && level.out<int32_t>("ReturnValue") < 0) {
    Args first(f_set_level);
    first.in("WorldContextObject", run.player).in("NewShopItemAvailability", 0).in("bIncreaseInsteadOfSetting", uint8_t{0});
    first.call();
    logf("screens: the merchant's stock is set to the first");
  }
  Function f{"(the HUD)", "OpenShopScreen"};
  if (!ue::find_function(&f, ue::class_of(run.hud), 0)) return false;
  Args a(f);
  a.in("bShowTutorial", uint8_t{0}).in("InShopActor", Addr{0});
  return a.call(run.hud);
}

}  // namespace

void tick(const game::Run& run) {
  if (!g_known && run.in_game) discover();
  const int want = g_want;
  if (want < 0) {
    g_step = Step::Start;
    return;
  }
  const Screen s = static_cast<Screen>(want);
  const DWORD now = GetTickCount();
  if (!run.in_game) return give_up("no game is being played");
  if (!g_ready) return give_up("this version of the game is not one the mod understands");
  if (g_step == Step::Start) {
    g_since = now;
    g_step = Step::Closing;
    if (run.paused && !hud_event(run, "ClosePauseMenuScreen")) return give_up("the pause menu would not close");
    if (!run.paused && game::screen_open(run.hud, g_tab_menu)) hud_event(run, "CloseTabMenuScreen");
    return;  // the screens are looked at again next tick
  }
  if (g_step == Step::Closing) {
    if (run.paused || game::screen_open(run.hud, g_tab_menu)) {
      if (now - g_since > kPatience) give_up("the game's menu would not close");
      return;
    }
    Args state(f_state), can(f_can_open);
    const int st = state.call(run.hud) ? state.out<uint8_t>("ReturnValue") : static_cast<int>(kDefault);
    if (st == kCinematic) return give_up("not during a cutscene");
    if (st == kDeath) return give_up("not while you are dead");
    if (st == kPuzzle) return give_up("not during a puzzle");
    if (can.call(run.hud) && !can.out<uint8_t>("ReturnValue")) {
      // (the pause menu may still be on its way out)
      if (now - g_since > kPatience) give_up("the game does not allow a menu right now");
      return;
    }
    if (!open_now(run, s)) return give_up("the game's HUD has no such screen");
    g_step = Step::Opened;
    g_since = now;
    return;
  }
  if (game::screen_open(run.hud, field_of(s))) {
    logf("screens: the %s is open", s == Screen::Storage ? "storage" : "merchant");
    g_want = -1;
  } else if (now - g_since > kPatience) {
    give_up("the game did not open it");
  }
}

void open(Screen s) {
  g_note = "";
  g_want = static_cast<int>(s);
}

bool opening() { return g_want >= 0; }

Note note() {
  Note n;
  const char* why = g_note;
  if (why[0]) {
    n.bad = true;
    std::snprintf(n.text, sizeof(n.text), "Not opened: %s.", why);
  }
  return n;
}

}  // namespace hrcc::screens
