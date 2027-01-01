#include "overlay.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "cheats.h"
#include "config.h"
#include "dispatch.h"
#include "game.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_win32.h"
#include "input.h"
#include "inventory.h"
#include "items.h"
#include "journal.h"
#include "log.h"
#include "mem.h"
#include "pillars.h"
#include "screens.h"
#include "ue.h"
#include "version.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace hrcc::overlay {
namespace {

HWND g_hwnd = nullptr;
WNDPROC g_orig_wndproc = nullptr;
bool g_context_ready = false;
bool g_given_up = false;  // the panel cannot be had here: not tried again every frame
volatile LONG g_visible = 0;

// The toggle key (under the context lock): at the pause menu it hides and shows
// the panel; in play it opens it over the game; out of a game (the title, the
// main menu) there is no panel. Where the mod cannot see the game, it opens the
// panel to say why. Both are forgotten whenever that changes, so the panel is
// back the next time the pause menu opens.
bool g_user_hidden = false;
bool g_forced = false;
int g_was_place = -1;  // Place at the last frame

// The panel is drawn half as big again as ImGui's own sizes: ImGui's 13-pixel
// font is small at the resolutions the game runs at. Every size below that is
// written in pixels is at ImGui's own scale and goes through scaled().
constexpr int kScalePercent = 150;
constexpr float kScale = kScalePercent / 100.0f;
float scaled(float px) { return px * kScale; }

// Kept in the ImGui layout file ([HRCabbyCodes][Panel]) beside the panel's
// position and size: which sections are folded away, which of the journal's
// collections are open, and the scale that size was saved at (a size saved at
// another scale is brought to this one once).
enum Fold { kCheatsFold, kPillarsFold, kPlacesFold, kSizeFold, kItemsFold, kJournalFold, kFolds };
const char* const kFoldKeys[kFolds] = {"CheatsOpen", "PillarsOpen", "StorageOpen", "SizeOpen", "ItemsOpen", "JournalOpen"};
bool g_open[kFolds] = {true, true, true, true, true, true};
std::vector<std::string> g_open_collections;
int g_layout_percent = kScalePercent;
bool g_layout_settled = false;

// The version is only in the title (after ### comes the name ImGui keeps the
// window by), so a new version keeps the layout.
const char* const kPanelWindow = "Hellraiser: Revival - Cabby Codes  v" HRCC_VERSION "###HRCC panel";

// The pause menu is up, as of a recent tick (a tick that stopped coming is not a pause menu).
bool fresh(const dispatch::Snapshot& s) { return s.ticking && s.age_ms < 2000; }
bool at_screen(const dispatch::Snapshot& s) { return fresh(s) && s.show_panel; }

// Where the toggle key is pressed: at the pause menu, in play, out of a game, or
// where the mod cannot tell (no tick, or the game not understood).
enum Place : int { kAtScreen = 0, kInPlay, kOutOfGame, kUnknown };
Place place(const dispatch::Snapshot& s) {
  if (at_screen(s) || config::get().always_show) return kAtScreen;
  if (!fresh(s) || !s.game_ready) return kUnknown;
  return s.run.in_game ? kInPlay : kOutOfGame;
}

void toggle(Place where) {
  if (where == kAtScreen) {
    g_user_hidden = !g_user_hidden;
    logf("panel %s by the toggle key", g_user_hidden ? "hidden" : "shown");
  } else if (where == kOutOfGame) {
    logf("the toggle key out of a game: there is no panel there");
  } else {
    g_forced = !g_forced;
    logf("panel %s by the toggle key outside the pause menu", g_forced ? "opened" : "closed");
  }
}

// The context lock (see overlay.h). Created in install_early(), from DllMain,
// before either path that takes it exists; never destroyed, because a frame
// can be in progress while the process tears down.
CRITICAL_SECTION g_imgui_cs;
bool g_imgui_cs_ready = false;

// What the panel is taking this frame, published for the input guard.
volatile LONG g_capture_mouse = 0;
volatile LONG g_capture_keyboard = 0;
volatile LONG g_beside_screen = 0;  // the panel is up at the pause menu (not opened over play)

void watch_message(UINT msg, WPARAM wp);

// ImGui's own message handler takes the mouse's capture while a button is down
// and lets it go after - and in play that capture is the game's. So the buttons
// are handed to ImGui here, and only the rest goes through its handler.
bool mouse_button(UINT msg, WPARAM wp) {
  int button = -1;
  bool down = false;
  switch (msg) {
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: down = true; [[fallthrough]];
    case WM_LBUTTONUP: button = 0; break;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: down = true; [[fallthrough]];
    case WM_RBUTTONUP: button = 1; break;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: down = true; [[fallthrough]];
    case WM_MBUTTONUP: button = 2; break;
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: down = true; [[fallthrough]];
    case WM_XBUTTONUP: button = GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? 3 : 4; break;
    default: return false;
  }
  ImGui::GetIO().AddMouseButtonEvent(button, down);
  return true;
}

LRESULT CALLBACK hk_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (dispatch::message(hwnd, msg)) return 0;
  watch_message(msg, wp);
  // F10 arrives as WM_SYSKEYDOWN; accept both, ignore auto-repeat.
  if (g_context_ready && (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && static_cast<int>(wp) == config::get().toggle_key) {
    if (!(lp & (1 << 30))) {
      ImGuiLock guard;  // wants_draw reads and clears these
      toggle(place(dispatch::snapshot()));
    }
    return 0;
  }
  // The game turns the camera by Raw Input: a packet for the device the panel is
  // using goes no further. ImGui reads none of it, so these - as many as the
  // mouse's polling rate - never wait for the lock a frame of the panel holds:
  // what the panel takes is as its last frame published it.
  if (msg == WM_INPUT) {
    if (g_context_ready && g_visible && !config::get().disable_input && g_capture_mouse &&
        input::raw_input_type(lp) == RIM_TYPEMOUSE)
      return DefWindowProcW(hwnd, msg, wp, lp);
    return CallWindowProcW(g_orig_wndproc, hwnd, msg, wp, lp);
  }
  // ImGui sees every other message, visible or not: a button release that
  // arrives after the panel is hidden would otherwise never be delivered.
  if (g_context_ready) {
    ImGuiLock guard;
    if (!mouse_button(msg, wp) && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    if (g_visible && !config::get().disable_input) {
      const ImGuiIO& io = ImGui::GetIO();
      if (io.WantCaptureMouse && msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return 0;
      // What is typed into a field is not the game's - but Escape, which leaves the
      // pause menu, and every release: the game may have seen that key go down.
      const bool typed = msg == WM_KEYDOWN || msg == WM_CHAR || msg == WM_DEADCHAR || msg == WM_UNICHAR;
      if (io.WantTextInput && typed && wp != VK_ESCAPE) return 0;
    }
  }
  // The game's own window procedure runs outside the lock.
  return CallWindowProcW(g_orig_wndproc, hwnd, msg, wp, lp);
}

// --- the pointer -------------------------------------------------------------------------------
// The game shows its own cursor in its menus, and that one serves the panel too.
// While it is hidden - in play, or in a menu after the gamepad was used - the
// panel draws one (ImGui's); the game's is never shown for it: under gamescope a
// cursor shown ends the mouse look (Xwayland locks the pointer only while the X
// cursor is hidden, and gamescope's relative mouse needs that lock).
//
// One thing is done to the game's ClipCursor calls: a rectangle the pointer is
// already held to is not asked for again - the call returns TRUE, as Windows
// would, with nothing to change. Under Proton such a call is not nothing: each
// one reaches the foreground window's thread as a message, and Wine keeps its
// fullscreen clipping (the pointer grab gamescope's mouse look needs) only if
// the thread was clipping when the message came - two of them merging lets the
// pointer go for good. The calls that change the clip, and every release (NULL),
// pass as before.
using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
ClipCursorFn g_real_clip = nullptr;
uintptr_t g_clip_slot = 0;
CRITICAL_SECTION g_cursor_cs;

// What the log is told about the pointer: the game's lock calls (and how many of
// them asked for the clip already in place), raw mouse input reaching its window
// and its focus, counted between reports (pointer_report, from the tick at the
// pause menu's open and close).
std::atomic<long> g_clip_rect_calls{0}, g_clip_kept_calls{0}, g_clip_free_calls{0}, g_raw_mouse{0};
std::atomic<int> g_clip_last{-1};  // the game's last lock call: 1 a rectangle, 0 none (-1: no call yet)
RECT g_clip_last_rect{};           // under g_cursor_cs
std::atomic<int> g_focus_logs{0};

BOOL WINAPI hk_clip_cursor(const RECT* r) {
  RECT now{};
  const bool kept = r && GetClipCursor(&now) && EqualRect(&now, r);  // held there already: not asked again
  (r ? g_clip_rect_calls : g_clip_free_calls).fetch_add(1, std::memory_order_relaxed);
  if (kept) g_clip_kept_calls.fetch_add(1, std::memory_order_relaxed);
  const int kind = r ? 1 : 0;
  bool changed = false;
  RECT rect{};
  EnterCriticalSection(&g_cursor_cs);
  if (r) {
    changed = !EqualRect(r, &g_clip_last_rect);
    g_clip_last_rect = *r;
    rect = *r;
  }
  LeaveCriticalSection(&g_cursor_cs);
  changed = g_clip_last.exchange(kind, std::memory_order_relaxed) != kind || changed;
  static std::atomic<int> s_logs{0};
  if (changed && s_logs.fetch_add(1, std::memory_order_relaxed) < 40) {
    if (r) logf("pointer: the game locks the pointer to (%ld,%ld)-(%ld,%ld)", rect.left, rect.top, rect.right, rect.bottom);
    else logf("pointer: the game lets the pointer go");
  }
  return kept ? TRUE : g_real_clip(r);
}

// Messages the log is told about (the window's thread, every message): focus and
// activation, and a count of raw input. And where the mouse is, for the guard.
void watch_message(UINT msg, WPARAM wp) {
  switch (msg) {
    case WM_INPUT:
      g_raw_mouse.fetch_add(1, std::memory_order_relaxed);
      return;
    case WM_MOUSEMOVE: {
      const DWORD at = GetMessagePos();
      input::pointer_seen(static_cast<short>(LOWORD(at)), static_cast<short>(HIWORD(at)));
      return;
    }
    case WM_ACTIVATEAPP:
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
      if (g_focus_logs.fetch_add(1, std::memory_order_relaxed) >= 60) return;
      logf("focus: %s", msg == WM_ACTIVATEAPP ? (wp ? "the game is the active app" : "the game is no longer the active app")
                        : msg == WM_SETFOCUS  ? "the game's window takes the keyboard focus"
                                              : "the game's window loses the keyboard focus");
      return;
    }
    default:
      return;
  }
}

bool game_cursor_shown() {
  CURSORINFO ci{};
  ci.cbSize = sizeof(ci);
  return GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor;
}

// --- panel helpers ----------------------------------------------------------------------------------
const ImVec4 kOrange(1.0f, 0.6f, 0.3f, 1.0f);

// Keep the current window inside the display: moved back whenever any part of
// it has ended up outside (a saved position from a bigger window, a panel that
// grew).
void keep_in_reach(const ImVec2& display) {
  const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
  ImVec2 want = pos;
  if (want.x + size.x > display.x) want.x = display.x - size.x;
  if (want.y + size.y > display.y) want.y = display.y - size.y;
  if (want.x < 0) want.x = 0;
  if (want.y < 0) want.y = 0;
  if (want.x != pos.x || want.y != pos.y) ImGui::SetWindowPos(want);
}

// The toggle key by its name: "F7", or what Windows calls it.
std::string toggle_key_name() {
  const int vk = config::get().toggle_key;
  if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
  char name[64] = "";
  // (the keys apart from the number pad share its scan codes, and say so with a bit of their own)
  const bool apart = (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE;
  const LONG scan = static_cast<LONG>(MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
  if (scan && GetKeyNameTextA(scan << 16 | (apart ? 1 << 24 : 0), name, sizeof(name)) > 0) return name;
  std::snprintf(name, sizeof(name), "Key 0x%02X", vk);
  return name;
}

// The help for the item just drawn, on hover (a disabled one too), and a line more under it.
void item_help(const char* help, const char* more = nullptr) {
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::BeginTooltip()) {
    ImGui::PushTextWrapPos(scaled(380.0f));
    if (help[0]) ImGui::TextUnformatted(help);
    if (more) ImGui::TextUnformatted(more);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

void help_marker(const char* help) {
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  item_help(help);
}

// What went wrong with something asked for here (what went right shows in the panel itself).
void trouble(const char* text) {
  ImGui::PushStyleColor(ImGuiCol_Text, kOrange);
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
}

// A section heading that folds, remembered in the layout file.
bool section(const char* label, Fold fold) {
  ImGui::SetNextItemOpen(g_open[fold], ImGuiCond_Always);
  const bool now = ImGui::CollapsingHeader(label);
  if (now != g_open[fold]) {
    g_open[fold] = now;
    ImGui::MarkIniSettingsDirty();
  }
  return now;
}

// Whether a name answers a search: every word typed is part of it (case aside).
// Nothing typed: every name.
bool matches(const char* name, const char* query) {
  auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
  for (const char* q = query; *q;) {
    while (*q == ' ') ++q;
    const char* word = q;
    while (*q && *q != ' ') ++q;
    const size_t n = static_cast<size_t>(q - word);
    if (!n) break;
    bool hit = false;
    for (const char* p = name; *p && !hit; ++p) {
      size_t i = 0;
      while (i < n && p[i] && lower(p[i]) == lower(word[i])) ++i;
      hit = i == n;
    }
    if (!hit) return false;
  }
  return true;
}

// A search box as wide as the panel leaves it, with Clear once something is
// typed: true when what is typed changed. *enter: Enter was pressed in it.
bool search_box(const char* id, char* query, size_t size, const char* hint, float keep, bool* enter) {
  const ImGuiStyle& style = ImGui::GetStyle();
  const float clear = query[0] ? ImGui::CalcTextSize("Clear").x + style.FramePadding.x * 2.0f + style.ItemSpacing.x : 0.0f;
  ImGui::PushID(id);
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - clear - keep);
  const bool pressed = ImGui::InputTextWithHint("##search", hint, query, size, ImGuiInputTextFlags_EnterReturnsTrue);
  if (enter) *enter = pressed;
  bool edited = ImGui::IsItemEdited();
  if (query[0]) {
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) {
      query[0] = '\0';
      edited = true;
    }
  }
  ImGui::PopID();
  return edited;
}

// A tick box for many rows at once: ticked when all of them are, half ticked
// when some are. A click ticks them all, or unticks them when all were: true,
// with what they are to be in *all.
bool tick_all(const char* label, int on, int of, bool* all) {
  bool v = of > 0 && on == of;
  const bool some = on > 0 && on < of;
  if (some) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
  const bool clicked = ImGui::Checkbox(label, &v);
  if (some) ImGui::PopItemFlag();
  *all = v;
  return clicked;
}

// A change of many things, asked about once: the question, a line for each,
// what it says under them, its button, and what the button does.
struct Ask {
  std::string question, note, button;
  std::vector<std::string> lines;
  std::function<void()> go;
  bool open = false;  // to be opened this frame
};
Ask g_ask;

void draw_ask() {
  constexpr const char* kId = "HRCabbyCodes###ask";
  if (g_ask.open) {
    g_ask.open = false;
    ImGui::OpenPopup(kId);
  }
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() * 0.5f,
                                 ImGui::GetWindowPos().y + ImGui::GetWindowHeight() * 0.5f),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(kId, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) return;
  keep_in_reach(ImGui::GetIO().DisplaySize);
  ImGui::TextUnformatted(g_ask.question.c_str());
  // A line for each thing, scrolled past a dozen.
  const ImGuiStyle& style = ImGui::GetStyle();
  float w = 0.0f;
  for (const std::string& l : g_ask.lines) w = std::max(w, ImGui::CalcTextSize(l.c_str()).x);
  w = std::clamp(w + style.WindowPadding.x * 2.0f + style.ScrollbarSize, scaled(260.0f), scaled(560.0f));
  if (!g_ask.lines.empty()) {
    const float n = static_cast<float>(std::min<size_t>(g_ask.lines.size(), 12));
    if (ImGui::BeginChild("##lines", ImVec2(w, ImGui::GetTextLineHeightWithSpacing() * n + style.WindowPadding.y * 2.0f),
                          ImGuiChildFlags_Borders))
      for (const std::string& l : g_ask.lines) ImGui::TextUnformatted(l.c_str());
    ImGui::EndChild();
  }
  if (!g_ask.note.empty()) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
    ImGui::TextDisabled("%s", g_ask.note.c_str());
    ImGui::PopTextWrapPos();
  }
  bool close = false;
  if (ImGui::Button(g_ask.button.c_str())) {
    if (g_ask.go) g_ask.go();
    close = true;
  }
  ImGui::SameLine();
  close |= ImGui::Button("Cancel");
  if (close) {
    ImGui::CloseCurrentPopup();
    g_ask = Ask{};
  }
  ImGui::EndPopup();
}

// --- the cheats --------------------------------------------------------------------------
// An amount the panel is typing: kept until Set, then let go so the field follows the game again.
struct Edit {
  int v = 0;
  bool typing = false;
};
Edit g_supply_edit[kSupplyCount];

void draw_supplies(const inventory::View& iv) {
  ImGui::Indent();
  float label_w = 0.0f;  // the widest "Name: 10", so the fields stand in line behind all of them
  for (int i = 0; i < kSupplyCount; ++i) {
    char longest[32];
    std::snprintf(longest, sizeof(longest), "%s: %d", kSupplies[i][0], kSupplyStack);
    label_w = std::max(label_w, ImGui::CalcTextSize(longest).x);
  }
  if (ImGui::BeginTable("supplies", 2, ImGuiTableFlags_SizingStretchSame)) {
    for (int i = 0; i < kSupplyCount; ++i) {
      ImGui::TableNextColumn();
      ImGui::PushID(i);
      Edit& e = g_supply_edit[i];
      if (!e.typing) e.v = iv.supply[i];
      const float left = ImGui::GetCursorPosX();
      ImGui::AlignTextToFramePadding();
      ImGui::Text("%s: %d", kSupplies[i][0], iv.supply[i]);
      ImGui::SameLine();
      ImGui::SetCursorPosX(left + label_w + ImGui::GetStyle().ItemSpacing.x);
      ImGui::SetNextItemWidth(scaled(46.0f));
      if (ImGui::InputInt("##n", &e.v, 0, 0)) e.typing = true;
      e.v = std::clamp(e.v, 0, kSupplyStack);
      ImGui::SameLine();
      if (ImGui::SmallButton("Set")) {
        inventory::set_supply(i, e.v);
        e.typing = false;
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  const inventory::Note n = inventory::note(inventory::Part::Supplies);
  if (n.bad) trouble(n.text);
  ImGui::Unindent();
}

void draw_difficulty(const game::Run& run) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Difficulty");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(scaled(130.0f));
  if (ImGui::BeginCombo("##difficulty", game::difficulty_name(run.difficulty))) {
    for (int d = 0; d < game::kDifficulties; ++d)
      if (ImGui::Selectable(game::difficulty_name(d), d == run.difficulty) && d != run.difficulty) cheats::set_difficulty(d);
    ImGui::EndCombo();
  }
  help_marker(
      "Changes at once, the way the game's own options do it. On Hellraiser a manual save takes a Save Token, and the game "
      "removes all of yours when you leave it. There are no autosaves on Hard and Hellraiser.");
}

void draw_cheats(const game::Run& run, const inventory::View& iv) {
  for (int i = 0; i < cheats::kCount; ++i) {
    const auto k = static_cast<cheats::Kind>(i);
    bool on = cheats::on(k);
    if (ImGui::Checkbox(cheats::info(k).label, &on)) {
      cheats::set(k, on);
      logf("%s %s (panel)", cheats::info(k).label, on ? "ON" : "OFF");
    }
    help_marker(cheats::info(k).help);
    // (kept at the most there can be while the switch is on: nothing to set then)
    if (k == cheats::Kind::Supplies && !on && iv.known) draw_supplies(iv);
  }
  if (run.in_game && run.difficulty >= 0) draw_difficulty(run);
}

// --- the pillars -------------------------------------------------------------------------------
// The health's and the suffering's side by side, a few rows to an episode: down
// each column they are in the order the game comes to them. A tick shows as asked
// for until the next view says how it went.
void draw_pillars(pillars::View& v) {
  using pillars::kEach, pillars::kGauges;
  static const char* const kNames[kGauges] = {"Maximum health: %d###all health", "Maximum suffering: %d###all suffering"};
  if (ImGui::BeginTable("pillars", 1 + kGauges, ImGuiTableFlags_SizingFixedFit)) {
    ImGui::TableSetupColumn("episode", ImGuiTableColumnFlags_WidthFixed, scaled(70.0f));
    ImGui::TableSetupColumn("health", ImGuiTableColumnFlags_WidthFixed, scaled(215.0f));
    ImGui::TableSetupColumn("suffering", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableNextRow();
    for (int g = 0; g < kGauges; ++g) {
      ImGui::TableSetColumnIndex(1 + g);
      char name[64];
      std::snprintf(name, sizeof(name), kNames[g], v.most[g]);
      bool all = false;
      if (tick_all(name, static_cast<int>(std::count(v.used[g], v.used[g] + kEach, true)), kEach, &all)) {
        pillars::set_all(g, all);
        std::fill(v.used[g], v.used[g] + kEach, all);
      }
    }
    help_marker(
        "The labyrinths' pillars, in the order you come to them. Each gives 10, once, and fills the bar. Tick one to have what "
        "it gives; untick it to give that back, and you can use the pillar again.");
    int next[kGauges] = {}, episode = 0;
    const auto here = [&](int g) { return next[g] < kEach && pillars::place(g, next[g]).episode == episode; };
    while (next[pillars::kHealth] < kEach || next[pillars::kSuffering] < kEach) {
      const bool begins = !here(pillars::kHealth) && !here(pillars::kSuffering);
      if (begins) {
        ++episode;
        if (!here(pillars::kHealth) && !here(pillars::kSuffering)) continue;
      }
      ImGui::TableNextRow();
      if (begins) {
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Episode %d", episode);
      }
      for (int g = 0; g < kGauges; ++g) {
        if (!here(g)) continue;
        const int i = next[g]++;
        ImGui::TableSetColumnIndex(1 + g);
        ImGui::PushID(g * kEach + i);
        if (ImGui::Checkbox(pillars::place(g, i).where, &v.used[g][i])) pillars::set(g, i, v.used[g][i]);
        ImGui::PopID();
      }
    }
    if (v.idle) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(1 + pillars::kSuffering);
      ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
      ImGui::TextWrapped("With %s it is %d at least: the first %s add nothing now.", v.power, v.floor, v.idle == 2 ? "two" : "four");
      ImGui::PopStyleColor();
    }
    ImGui::EndTable();
  }
  const pillars::Note n = pillars::note();
  if (n.bad) trouble(n.text);
}

// --- the storage and the merchant ------------------------------------------------------------
void draw_places() {
  auto open = [](const char* label, screens::Screen s) {
    if (!ImGui::Button(label)) return;
    screens::open(s);
    g_forced = false;  // the game's screen takes the panel's place
  };
  open("Open the storage", screens::Screen::Storage);
  ImGui::SameLine();
  open("Open the merchant", screens::Screen::Merchant);
  help_marker(
      "Leaves the pause menu and opens the game's own screen, as a storage box or the merchant would. If you have not met "
      "the merchant yet, the stock is the first one.");
  const screens::Note n = screens::note();
  if (n.bad) trouble(n.text);
}

// --- the inventory's size ----------------------------------------------------------------------
void draw_size(const inventory::View& iv) {
  auto name = [&iv](int upgrades, char* out, size_t n) {
    std::snprintf(out, n, "%d x %d  -  %d upgrade%s%s", inventory::kBaseColumns + upgrades, iv.rows, upgrades,
                  upgrades == 1 ? "" : "s", upgrades == inventory::kSoldUpgrades ? ", all the merchant sells" : "");
  };
  const int have = iv.units / inventory::kUnitsPerUpgrade;
  char text[80];
  name(have, text, sizeof(text));
  ImGui::SetNextItemWidth(scaled(300.0f));
  if (ImGui::BeginCombo("##size", text)) {
    for (int u = 0; u <= inventory::kMaxUpgrades; ++u) {
      const bool taken = inventory::kBaseColumns + u < iv.used_columns;
      name(u, text, sizeof(text));
      ImGui::BeginDisabled(taken);
      if (ImGui::Selectable(text, u == have) && u != have) inventory::set_upgrades(u);
      ImGui::EndDisabled();
      if (taken) {
        std::snprintf(text, sizeof(text), "Something lies in column %d: move it further left first.", iv.used_columns);
        item_help(text);
      }
    }
    ImGui::EndCombo();
  }
  help_marker("The capacity upgrades you have: each adds a column. The merchant sells four; the game takes up to six.");
  const inventory::Note n = inventory::note(inventory::Part::Size);
  if (n.bad) trouble(n.text);
}

// --- the Add list -------------------------------------------------------------------------------
// A search box, tabs for the kinds of items, the items each with a tick box (and
// how many, once ticked), and Add for every one ticked, asked once.
struct Picker {
  char query[48] = {};
  int tab = -1;         // the kind shown, -1 every one
  int want_tab = -2;    // a tab to bring forward next frame (-2 none)
  int listed_tab = -1;  // the tab the list was last drawn for
  int scroll_to = -1;   // an item to scroll the list to (Enter ticked it), -1 none
  int num[kItemCount] = {};  // how many of each are to be added: 0 not ticked
};
Picker g_add;

// Every item is in the list, whether it can be added now or not - but the Deluxe
// Edition's weapon in that edition only.
bool offered(int i, const inventory::View& iv) { return !kItems[i].deluxe || iv.deluxe; }

// Why one cannot be added now (its row is greyed out), or null: a second one of
// what the game allows one of would throw the first one out, and it takes Save
// Tokens away on any difficulty but Hellraiser.
const char* not_now(int i, const game::Run& run, const inventory::View& iv) {
  if (kItems[i].single && iv.held[i]) return "You have it, and the game allows only one.";
  if (kItems[i].single && iv.stored[i]) return "It is in your storage, and the game allows only one.";
  if (i == kSaveToken && run.difficulty != game::kHellraiser)
    return "Only on Hellraiser: on any other difficulty the game takes them away.";
  return nullptr;
}

// The most one Add asks for: what an empty inventory would hold.
int most(int i, const inventory::View& iv) {
  const ItemRow& r = kItems[i];
  if (r.single) return 1;
  const int cells = r.w * r.h;
  if (!cells) return r.stack ? r.stack : 99999;
  return std::max(1, iv.columns * iv.rows / cells) * std::max<int>(1, r.stack);
}

int cells_of(int i, int n) {
  const ItemRow& r = kItems[i];
  const int stack = std::max<int>(1, r.stack);
  return (n + stack - 1) / stack * r.w * r.h;
}

void ask_add(const inventory::View& iv) {
  std::vector<inventory::Order> orders;
  g_ask = Ask{};
  for (int i = 0; i < kItemCount; ++i) {
    const int n = g_add.num[i];
    if (n <= 0) continue;
    orders.push_back(inventory::Order{i, n});
    char line[96];
    if (n > 1) std::snprintf(line, sizeof(line), "%s x%d", kItems[i].name, n);
    else std::snprintf(line, sizeof(line), "%s", kItems[i].name);
    g_ask.lines.push_back(line);
  }
  if (orders.empty()) return;
  g_ask.question = orders.size() == 1 ? "Add this item?" : "Add these items?";
  g_ask.note = "Each goes where the game finds it room, as one bought from the merchant would. What finds no room is not added.";
  g_ask.button = orders.size() == 1 ? "Add" : "Add " + std::to_string(orders.size());
  g_ask.go = [orders] {
    inventory::add(orders.data(), static_cast<int>(orders.size()));
    std::fill(std::begin(g_add.num), std::end(g_add.num), 0);
  };
  g_ask.open = true;
  (void)iv;
}

void draw_add(const game::Run& run, const inventory::View& iv) {
  Picker& p = g_add;
  const ImGuiStyle& style = ImGui::GetStyle();
  bool enter = false;
  const float help_w = ImGui::CalcTextSize("(?)").x + style.ItemSpacing.x;
  const bool edited = search_box("add", p.query, sizeof(p.query), "search: part of a name", help_w, &enter);
  help_marker(
      "Tick what you want, say how many, and press Add. The guns, upgrades and recipes you have are greyed out: the game "
      "allows only one of each. Key items are not offered.");

  // How many are offered under each tab, and how many of those answer the search.
  int matched[kCats] = {}, offers[kCats] = {}, total = 0;
  for (int i = 0; i < kItemCount; ++i) {
    const bool there = offered(i, iv);
    if (!there || not_now(i, run, iv)) p.num[i] = 0;  // a tick for what cannot be added any more is let go
    if (!there) continue;
    const int c = static_cast<int>(kItems[i].cat);
    ++offers[c];
    if (!matches(kItems[i].name, p.query)) continue;
    ++matched[c];
    ++total;
  }
  // (closer together than other tabs would be, so all of them fit in the row)
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(scaled(2.5f), style.FramePadding.y));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(scaled(2.0f), style.ItemInnerSpacing.y));
  if (ImGui::BeginTabBar("kinds")) {
    for (int c = -1; c < kCats; ++c) {
      if (c >= 0 && !offers[c]) continue;
      char tab[48];
      std::snprintf(tab, sizeof(tab), "%s %d###kind%d", c < 0 ? "All" : kCatNames[c], c < 0 ? total : matched[c], c + 1);
      if (ImGui::BeginTabItem(tab, nullptr, c == p.want_tab ? ImGuiTabItemFlags_SetSelected : 0)) {
        p.tab = c;
        ImGui::EndTabItem();
      }
    }
    p.want_tab = -2;
    ImGui::EndTabBar();
  }
  ImGui::PopStyleVar(2);

  // The list; it keeps its height while it is narrowed. Under All the kinds have headings.
  int rows = 0;
  std::vector<int> listed;  // those that can be added
  if (ImGui::BeginChild("##items", ImVec2(-FLT_MIN, ImGui::GetTextLineHeightWithSpacing() * 10.0f + style.WindowPadding.y * 2.0f),
                        ImGuiChildFlags_Borders)) {
    if (edited || p.tab != p.listed_tab) ImGui::SetScrollY(0.0f);  // a new search or tab starts at the top
    p.listed_tab = p.tab;
    int heading = -1;
    const float left = ImGui::GetCursorPosX();
    const float num_x = left + scaled(290.0f), size_x = left + scaled(350.0f), have_x = left + scaled(390.0f);
    // The tick boxes and counts a line of text high.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, 0.0f));
    for (int i = 0; i < kItemCount; ++i) {
      const ItemRow& r = kItems[i];
      const int c = static_cast<int>(r.cat);
      if (!offered(i, iv) || (p.tab >= 0 && c != p.tab) || !matches(r.name, p.query)) continue;
      ++rows;
      const char* const no = not_now(i, run, iv);
      if (!no) listed.push_back(i);
      if (p.tab < 0 && c != heading) {
        heading = c;
        ImGui::SeparatorText(kCatNames[c]);
      }
      ImGui::PushID(i);
      bool on = p.num[i] > 0;
      ImGui::BeginDisabled(no != nullptr);
      if (ImGui::Checkbox(r.name, &on)) p.num[i] = on ? 1 : 0;
      ImGui::EndDisabled();
      if (r.note[0] || no) item_help(r.note, no);
      const int max = most(i, iv);
      if (on && max > 1) {
        ImGui::SameLine(num_x);
        ImGui::SetNextItemWidth(scaled(50.0f));
        ImGui::InputInt("##num", &p.num[i], 0, 0);
        p.num[i] = std::clamp(p.num[i], 1, max);
        if (r.stack > 1) {
          char h[48];
          std::snprintf(h, sizeof(h), "How many: %d to a stack.", r.stack);
          item_help(h);
        }
      }
      if (r.w) {
        ImGui::SameLine(size_x);
        ImGui::TextDisabled("%dx%d", r.w, r.h);
      }
      if (iv.held[i] || iv.stored[i]) {
        ImGui::SameLine(have_x);
        if (!iv.stored[i]) ImGui::TextDisabled("have %d", iv.held[i]);
        else if (!iv.held[i]) ImGui::TextDisabled("%d in storage", iv.stored[i]);
        else ImGui::TextDisabled("have %d, %d in storage", iv.held[i], iv.stored[i]);
      } else if (no) {
        ImGui::SameLine(have_x);
        ImGui::TextDisabled("only on Hellraiser");
      }
      if (i == p.scroll_to) ImGui::SetScrollHereY(0.5f);
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
    p.scroll_to = -1;
    if (!rows && total > 0 && p.tab >= 0) {
      ImGui::TextDisabled("Nothing under %s matches \"%s\".", kCatNames[p.tab], p.query);
      char all[32];
      std::snprintf(all, sizeof(all), "Show all %d", total);
      if (ImGui::SmallButton(all)) p.want_tab = -1;
    } else if (!rows) {
      ImGui::TextDisabled("Nothing matches \"%s\".", p.query);
    }
  }
  ImGui::EndChild();
  if (enter && !listed.empty()) {  // Enter ticks the first match that can be added
    const int first = listed.front();
    if (p.num[first] <= 0) p.num[first] = 1;
    p.scroll_to = first;
  }

  // Under the list: ticks for every one that can be added, how many are ticked and the cells they take, and Add.
  int on = 0, cells = 0, listed_on = 0;
  for (int i = 0; i < kItemCount; ++i)
    if (p.num[i] > 0) {
      ++on;
      cells += cells_of(i, p.num[i]);
    }
  for (const int i : listed) listed_on += p.num[i] > 0;
  char id[64];
  ImGui::BeginDisabled(listed.empty() || listed_on == static_cast<int>(listed.size()));
  std::snprintf(id, sizeof(id), "Tick all %d###tick all", static_cast<int>(listed.size()));
  if (ImGui::SmallButton(id))
    for (const int i : listed)
      if (p.num[i] <= 0) p.num[i] = 1;
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (!on) {
    ImGui::TextDisabled("%d of %d cells are free.", iv.free_cells, iv.columns * iv.rows);
  } else {
    if (ImGui::SmallButton("Untick all")) std::fill(std::begin(p.num), std::end(p.num), 0);
    ImGui::SameLine();
    if (cells > iv.free_cells) ImGui::TextColored(kOrange, "%d ticked: %d cells, %d free", on, cells, iv.free_cells);
    else ImGui::Text("%d ticked: %d cells, %d free", on, cells, iv.free_cells);
    ImGui::SameLine();
    if (on == 1) std::snprintf(id, sizeof(id), "Add###add");
    else std::snprintf(id, sizeof(id), "Add %d###add", on);
    if (ImGui::SmallButton(id)) ask_add(iv);
  }
  if (inventory::busy()) {
    ImGui::TextDisabled("Adding...");
  } else {
    const inventory::Note n = inventory::note(inventory::Part::Add);
    if (n.bad) trouble(n.text);
  }
}

// --- the journal --------------------------------------------------------------------------------
char g_journal_query[48] = {};

bool collection_open(const char* title) {
  return std::find(g_open_collections.begin(), g_open_collections.end(), title) != g_open_collections.end();
}

void set_collection_open(const char* title, bool open) {
  const auto it = std::find(g_open_collections.begin(), g_open_collections.end(), title);
  if ((it != g_open_collections.end()) == open) return;
  if (open) g_open_collections.emplace_back(title);
  else g_open_collections.erase(it);
  ImGui::MarkIniSettingsDirty();
}

// Taking out more than one entry is asked about: those the player found go too.
void ask_take_out(int found, const std::string& of, std::function<void()> go) {
  g_ask = Ask{};
  g_ask.question = "Take " + std::to_string(found) + " entries out of " + of + "?";
  g_ask.note = "The ones you found yourself go too.";
  g_ask.button = "Take out";
  g_ask.go = std::move(go);
  g_ask.open = true;
}

void draw_journal(journal::View& v) {
  const ImGuiStyle& style = ImGui::GetStyle();
  if (v.collections.empty()) {
    ImGui::TextDisabled("Reading the journal...");
    return;
  }
  bool all = false;
  if (tick_all("All entries", v.found, v.entries, &all)) {
    if (all) journal::set_all(true);
    else ask_take_out(v.found, "the journal", [] { journal::set_all(false); });
  }
  ImGui::SameLine();
  const float help_w = ImGui::CalcTextSize("(?)").x + style.ItemSpacing.x;
  search_box("journal", g_journal_query, sizeof(g_journal_query), "search: part of a title", help_w, nullptr);
  help_marker("Ticked entries are in your journal, to read there. Untick one to take it out again.");
  if (ImGui::BeginChild("##journal", ImVec2(-FLT_MIN, ImGui::GetTextLineHeightWithSpacing() * 10.0f + style.WindowPadding.y * 2.0f),
                        ImGuiChildFlags_Borders)) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, 0.0f));
    int shown = 0;
    for (size_t ci = 0; ci < v.collections.size(); ++ci) {
      journal::Collection& c = v.collections[ci];
      // A collection whose own title answers the search shows all of its entries.
      const bool whole = matches(c.title, g_journal_query);
      std::vector<int> rows;
      for (size_t e = 0; e < c.entries.size(); ++e)
        if (whole || matches(c.entries[e].title, g_journal_query)) rows.push_back(static_cast<int>(e));
      if (rows.empty()) continue;
      ++shown;
      ImGui::PushID(static_cast<int>(ci));
      const int of = static_cast<int>(c.entries.size()), index = static_cast<int>(ci);
      if (tick_all("##all", c.found, of, &all)) {
        const auto set = [index, of](bool found) {
          for (int e = 0; e < of; ++e) journal::set(index, e, found);
        };
        if (all || c.found < 2) set(all);
        else ask_take_out(c.found, c.title, [set] { set(false); });
      }
      ImGui::SameLine();
      const bool searching = g_journal_query[0] != '\0';
      const bool was = searching || collection_open(c.title);
      char head[128];
      std::snprintf(head, sizeof(head), "%s  (%d of %d)###head", c.title, c.found, of);
      ImGui::SetNextItemOpen(was, ImGuiCond_Always);
      const bool open = ImGui::TreeNodeEx(head, ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen);
      if (open != was && !searching) set_collection_open(c.title, open);
      if (open) {
        ImGui::Indent(style.IndentSpacing * 2.0f);
        for (const int e : rows) {
          journal::Entry& entry = c.entries[static_cast<size_t>(e)];
          ImGui::PushID(e);
          // (shown as asked for until the next view says how it went)
          if (ImGui::Checkbox(entry.title, &entry.found)) journal::set(index, e, entry.found);
          if (entry.tape) {
            ImGui::SameLine();
            ImGui::TextDisabled("tape");
          }
          ImGui::PopID();
        }
        ImGui::Unindent(style.IndentSpacing * 2.0f);
      }
      ImGui::PopID();
    }
    if (!shown) ImGui::TextDisabled("Nothing matches \"%s\".", g_journal_query);
    ImGui::PopStyleVar();
  }
  ImGui::EndChild();
  const journal::Note n = journal::note();
  if (n.bad) trouble(n.text);
}

// Once, before the window is first drawn (ImGui has read the layout file by
// then): a size kept at another scale is brought to this one.
void settle_layout() {
  if (g_layout_percent == kScalePercent) return;
  const float r = static_cast<float>(kScalePercent) / static_cast<float>(g_layout_percent);
  if (ImGuiWindowSettings* ws = ImGui::FindWindowSettingsByID(ImHashStr(kPanelWindow)))
    ws->Size = ImVec2ih(static_cast<short>(ws->Size.x * r), static_cast<short>(ws->Size.y * r));
  g_layout_percent = kScalePercent;
  ImGui::MarkIniSettingsDirty();
}

void forget_dialogs() {
  g_ask = Ask{};
  for (Edit& e : g_supply_edit) e.typing = false;
}

// The window gets its own procedure back - unless another program has put one of
// its own there since, which goes on calling the mod's.
void leave_window() {
  if (!g_orig_wndproc || !g_hwnd) return;
  if (IsWindow(g_hwnd) && GetWindowLongPtrW(g_hwnd, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(hk_wndproc))
    SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_orig_wndproc));
}

}  // namespace

// --- context --------------------------------------------------------------------------------------------
bool watch_window(HWND hwnd) {
  if (!hwnd) return false;
  if (hwnd == g_hwnd && g_orig_wndproc) return true;
  leave_window();  // (the game made itself another one)
  // What it had is known before it is replaced: a message may come in at once.
  const auto had = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
  if (!had) return false;
  g_orig_wndproc = had;
  g_hwnd = hwnd;
  if (SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hk_wndproc))) return true;
  static bool logged = false;
  if (!logged) logf("ERROR: the game's window procedure could not be replaced (error %lu) - no panel, and no cheats", GetLastError());
  logged = true;
  g_orig_wndproc = nullptr;
  g_hwnd = nullptr;
  return false;
}

bool ensure_context(HWND hwnd) {
  static HWND s_for = nullptr;  // the window ImGui's backend was started for
  if (!watch_window(hwnd)) return false;
  if (g_context_ready) {
    if (hwnd == s_for) return true;
    logf("overlay: the game has another window now (%p) - the panel goes there", static_cast<void*>(hwnd));
    ImGui_ImplWin32_Shutdown();
    s_for = hwnd;
    if (ImGui_ImplWin32_Init(hwnd)) return true;
    logf("ERROR: overlay: the panel could not follow");
    g_context_ready = false;  // (its context stays: the renderer's part of it is still up)
    g_given_up = true;
    return false;
  }
  if (g_given_up) return false;
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  static char ini_path[MAX_PATH + 32] = {};
  std::snprintf(ini_path, sizeof(ini_path), "%sHRCabbyCodes.imgui.ini", config::dir());
  io.IniFilename = ini_path;
  // ImGui writes the file a moment after a change: half a second, not its usual
  // five, so a game closed straight after a click loses nothing.
  io.IniSavingRate = 0.5f;
  // The panel's own lines in that file, registered before the first frame,
  // which is when ImGui reads it.
  ImGuiSettingsHandler panel{};
  panel.TypeName = "HRCabbyCodes";
  panel.TypeHash = ImHashStr("HRCabbyCodes");
  panel.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler*, const char* name) -> void* {
    return std::strcmp(name, "Panel") == 0 ? g_open : nullptr;
  };
  panel.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void*, const char* line) {
    if (std::strncmp(line, "Collection=", 11) == 0) {
      if (line[11] && !collection_open(line + 11)) g_open_collections.emplace_back(line + 11);
      return;
    }
    char key[32];
    int v = 0;
    if (std::sscanf(line, "%31[^=]=%d", key, &v) != 2) return;
    if (std::strcmp(key, "ScalePercent") == 0 && v > 0) g_layout_percent = v;
    for (int i = 0; i < kFolds; ++i)
      if (std::strcmp(key, kFoldKeys[i]) == 0) g_open[i] = v != 0;
  };
  panel.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* out) {
    out->appendf("[%s][Panel]\n", h->TypeName);
    for (int i = 0; i < kFolds; ++i) out->appendf("%s=%d\n", kFoldKeys[i], g_open[i]);
    for (const std::string& c : g_open_collections) out->appendf("Collection=%s\n", c.c_str());
    out->appendf("ScalePercent=%d\n\n", g_layout_percent);
  };
  ImGui::AddSettingsHandler(&panel);
  // No keyboard navigation: the game's menus keep their keys. Dragging is
  // limited to the title bar so a click on the panel's background cannot pick
  // the window up by accident. The cursor's shape is the game's.
  io.ConfigWindowsMoveFromTitleBarOnly = true;
  io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = 4.0f;
  style.ScaleAllSizes(kScale);  // the padding, spacing and the rest; the font has its own factor
  style.FontScaleMain = kScale;
  style.MouseCursorScale = kScale;
  if (!ImGui_ImplWin32_Init(hwnd)) {
    logf("ERROR: overlay: ImGui's Win32 backend did not start - no panel");
    ImGui::DestroyContext();
    g_given_up = true;
    return false;
  }
  s_for = hwnd;
  g_context_ready = true;
  RECT rc{};
  GetClientRect(hwnd, &rc);
  char cls[64] = "?";
  GetClassNameA(hwnd, cls, sizeof(cls));
  logf("overlay ready (hwnd=%p class '%s' %ldx%ld, scale %d%%, render thread %lu, window thread %lu)",
       static_cast<void*>(hwnd), cls, rc.right - rc.left, rc.bottom - rc.top, kScalePercent, GetCurrentThreadId(),
       GetWindowThreadProcessId(hwnd, nullptr));
  return true;
}

void pointer_report(char* out, size_t n) {
  if (n) out[0] = '\0';
  const HWND w = g_hwnd;
  if (!w || !n) return;
  const HWND fg = GetForegroundWindow();
  CURSORINFO ci{};
  ci.cbSize = sizeof(ci);
  const bool got = GetCursorInfo(&ci) != FALSE;
  RECT client{}, clip{};
  POINT origin{0, 0};
  GetClientRect(w, &client);
  ClientToScreen(w, &origin);
  OffsetRect(&client, origin.x, origin.y);
  GetClipCursor(&clip);
  const long locks = g_clip_rect_calls.exchange(0, std::memory_order_relaxed);
  const long kept = g_clip_kept_calls.exchange(0, std::memory_order_relaxed);
  const long frees = g_clip_free_calls.exchange(0, std::memory_order_relaxed);
  const long raw = g_raw_mouse.exchange(0, std::memory_order_relaxed);
  const int last = g_clip_last.load(std::memory_order_relaxed);
  long moved = 0, held = 0;
  input::take_moves(&moved, &held);
  std::snprintf(out, n,
                "the game's window is %s; the cursor is %s at (%ld,%ld), %s the window (%ld,%ld)-(%ld,%ld); the clip "
                "(%ld,%ld)-(%ld,%ld), screen %dx%d; since the last report the game locked the pointer %ld time(s) (%ld of "
                "them to the clip already in place, not passed on) and let it go %ld time(s) (last: %s), moved it %ld "
                "time(s) (%ld of them left undone), and %ld raw input packet(s) reached its window",
                fg == w ? "the foreground window" : fg ? "NOT the foreground window" : "NOT the foreground window (none is)",
                !got ? "?" : !(ci.flags & CURSOR_SHOWING) ? "hidden" : ci.hCursor ? "shown" : "shown without a shape",
                got ? ci.ptScreenPos.x : -1, got ? ci.ptScreenPos.y : -1,
                got && PtInRect(&client, ci.ptScreenPos) ? "inside" : "outside", client.left, client.top, client.right,
                client.bottom, clip.left, clip.top, clip.right, clip.bottom, GetSystemMetrics(SM_CXVIRTUALSCREEN),
                GetSystemMetrics(SM_CYVIRTUALSCREEN), locks, kept, frees, last < 0 ? "none" : last ? "locked" : "let go",
                moved, held, raw);
}

bool capturing_mouse() { return g_capture_mouse != 0; }
bool capturing_keyboard() { return g_capture_keyboard != 0; }
bool visible() { return g_visible != 0; }
bool beside_screen() { return g_beside_screen != 0; }

void lock_imgui() {
  if (g_imgui_cs_ready) EnterCriticalSection(&g_imgui_cs);
}
void unlock_imgui() {
  if (g_imgui_cs_ready) LeaveCriticalSection(&g_imgui_cs);
}

bool wants_draw() {
  const dispatch::Snapshot s = dispatch::snapshot();
  const Place where = place(s);
  if (where != g_was_place) {
    g_was_place = where;
    g_user_hidden = false;  // the next time the pause menu opens, the panel is back
    g_forced = false;
  }
  const bool focused = GetForegroundWindow() == g_hwnd;
  const bool vis = g_context_ready && (where == kAtScreen ? !g_user_hidden : g_forced && where != kOutOfGame);
  InterlockedExchange(&g_beside_screen, vis && at_screen(s) ? 1 : 0);
  if (InterlockedExchange(&g_visible, vis ? 1 : 0) != (vis ? 1 : 0) && !vis) {
    forget_dialogs();
    // What ImGui still has to write of the layout (a section folded a moment ago) is written now.
    if (GImGui->SettingsDirtyTimer > 0.0f && GImGui->IO.IniFilename) ImGui::SaveIniSettingsToDisk(GImGui->IO.IniFilename);
  }
  if (!vis) {
    InterlockedExchange(&g_capture_mouse, 0);
    InterlockedExchange(&g_capture_keyboard, 0);
  }
  if (!g_context_ready) return false;
  ImGuiIO& io = ImGui::GetIO();
  io.MouseDrawCursor = vis && !config::get().disable_cursor && (io.WantCaptureMouse || !at_screen(s)) && !game_cursor_shown();
  if (vis) {
    // The physical buttons are the truth: a press or release the window never
    // got as a message is still the panel's. GetAsyncKeyState reads the physical
    // buttons, the messages say the logical ones: with the buttons swapped in
    // Windows' mouse settings (left-handed), the panel's left button is the
    // physical right one.
    static const int kVk[3] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    for (int b = 0; b < 3; ++b) {
      const int vk = swapped && b < 2 ? kVk[1 - b] : kVk[b];
      const bool down = focused && (GetAsyncKeyState(vk) & 0x8000) != 0;
      if (io.MouseDown[b] != down) io.AddMouseButtonEvent(b, down);
    }
  } else {
    // Input made while the panel is away is not the panel's.
    io.ClearEventsQueue();
    io.ClearInputMouse();
    io.ClearInputKeys();
  }
  return vis;
}

void draw_panel() {
  const dispatch::Snapshot s = dispatch::snapshot();
  const ImGuiIO& io = ImGui::GetIO();
  InterlockedExchange(&g_capture_mouse, io.WantCaptureMouse ? 1 : 0);
  InterlockedExchange(&g_capture_keyboard, io.WantTextInput ? 1 : 0);
  if (!g_layout_settled) {
    g_layout_settled = true;
    settle_layout();
  }
  // Resizable, not auto-fitted, never bigger than the display; folded or open as
  // it was left (ImGui keeps that in the layout file).
  const float width = scaled(620);
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - width - scaled(20), scaled(40)), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(width, scaled(640)), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(scaled(360), scaled(200)), io.DisplaySize);
  if (!ImGui::Begin(kPanelWindow, nullptr)) {
    ImGui::End();
    return;
  }
  keep_in_reach(io.DisplaySize);
  char why[300] = "";
  if (!ue::ready()) std::snprintf(why, sizeof(why), "The game: %s", ue::status());
  else if (!s.ticking) std::snprintf(why, sizeof(why), "The game has not called the mod yet.");
  else if (!fresh(s)) std::snprintf(why, sizeof(why), "The game has not called the mod for %lu s.", s.age_ms / 1000);
  else if (!s.game_ready) std::snprintf(why, sizeof(why), "The game: %s", game::status());
  if (why[0]) {
    trouble(why);
    ImGui::End();
    return;
  }
  const game::Run& run = s.run;
  const inventory::View iv = inventory::view();
  char head[64];
  std::snprintf(head, sizeof(head), "Cheats  (%d on)###cheats", cheats::count_on());
  if (cheats::ready() && section(head, kCheatsFold)) draw_cheats(run, iv);
  if (run.in_game) {
    static pillars::View pv;
    if (pillars::view_serial() != pv.serial) pv = pillars::view();
    if (pv.known) {
      int used = 0;
      for (const auto& gauge : pv.used) used += static_cast<int>(std::count(std::begin(gauge), std::end(gauge), true));
      std::snprintf(head, sizeof(head), "Health & suffering  (%d of %d pillars)###pillars", used, pillars::kGauges * pillars::kEach);
      if (section(head, kPillarsFold)) draw_pillars(pv);
    }
    if (section("Storage & merchant###places", kPlacesFold)) draw_places();
    if (iv.known) {
      std::snprintf(head, sizeof(head), "Inventory size  (%d x %d)###size", iv.columns, iv.rows);
      if (section(head, kSizeFold)) draw_size(iv);
      if (section("Add items###items", kItemsFold)) draw_add(run, iv);
    }
    if (journal::ready()) {
      // Large: one copy, taken again only when the tick has published another.
      static journal::View jv;
      if (journal::view_serial() != jv.serial) jv = journal::view();
      if (jv.entries) std::snprintf(head, sizeof(head), "Journal  (%d of %d)###journal", jv.found, jv.entries);
      else std::snprintf(head, sizeof(head), "Journal###journal");
      if (section(head, kJournalFold)) draw_journal(jv);
    }
  } else {
    ImGui::TextDisabled("The rest is here once a game is being played.");
  }
  draw_ask();
  ImGui::Separator();
  ImGui::TextDisabled("%s %s this panel", toggle_key_name().c_str(), at_screen(s) ? "hides" : "closes");
  ImGui::End();
}

void shutdown_imgui() {
  if (!g_context_ready) return;
  ImGui_ImplWin32_Shutdown();
  if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
  g_context_ready = false;
  InterlockedExchange(&g_visible, 0);
}

void install_early() {
  if (!g_imgui_cs_ready) {
    InitializeCriticalSection(&g_imgui_cs);
    InitializeCriticalSection(&g_cursor_cs);
    g_imgui_cs_ready = true;
  }
  if (config::get().disable_overlay) return;
  d3d::install_early();
  if (config::get().disable_cursor) return;
  if (void* prev = mem::iat_hook(GetModuleHandleA(nullptr), "USER32.dll", "ClipCursor",
                                 reinterpret_cast<void*>(&hk_clip_cursor), &g_clip_slot))
    g_real_clip = reinterpret_cast<ClipCursorFn>(prev);
  else
    logf("overlay: the game's ClipCursor import was not found - its lock calls are not in the log");
}

bool install() { return d3d::install(); }

void service() {
  d3d::service();
  static DWORD last = 0;
  const DWORD now = GetTickCount();
  if (now - last >= 1000) {
    last = now;
    d3d::log_rates();
  }
}

void uninstall() {
  leave_window();
  d3d::uninstall();
  shutdown_imgui();
  mem::iat_restore(g_clip_slot, reinterpret_cast<void*>(&hk_clip_cursor), reinterpret_cast<void*>(g_real_clip));
  logf("overlay hooks removed");
}

}  // namespace hrcc::overlay
