// Offline test of the panel (src/overlay.cpp) and of what it asks the rest of the
// mod for: drawn headless with ImGui over a made-up game - an inventory, a journal,
// the difficulty - in a real window, and driven the way a player drives it: mouse,
// keys and typing as window messages, through the mod's window procedure. ImGui's
// test-engine hooks report each widget's label and place, so a click lands on the
// widget it names. The sources are built into this file (their insides are reached
// by name), and ImGui with the hooks:
//
//   x86_64-w64-mingw32-g++ -std=c++20 -O1 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DIMGUI_ENABLE_TEST_ENGINE
//       -DIMGUI_IMPL_WIN32_DISABLE_GAMEPAD -Icontrib/imgui -Isrc -static tests/test_panel.cpp
//       src/config.cpp src/crash.cpp src/game.cpp src/input.cpp src/log.cpp src/mem.cpp
//       contrib/imgui/imgui.cpp contrib/imgui/imgui_draw.cpp contrib/imgui/imgui_tables.cpp
//       contrib/imgui/imgui_widgets.cpp contrib/imgui/backends/imgui_impl_win32.cpp
//       -luser32 -lshell32 -lole32 -lgdi32 -ldwmapi -luuid -o tests/build/test_panel.exe
//   wine tests/build/test_panel.exe 'Z:\some\scratch\dir' [shots]
//
// With "shots" the panel is also drawn to pictures (.ppm) in the scratch directory.
//
// - where: at the pause menu the panel is there, F7 hides and shows it, and it is
//   back the next time the menu opens; in play F7 opens and closes it; out of a game
//   it is never there; without a tick F7 opens it to say why.
// - messages: clicks and typing on the panel are not the game's; those beside it,
//   Escape and every key's release are.
// - cheats, difficulty, storage and merchant, inventory size: each click is one
//   request; what cannot be is not offered.
// - pillars: ten tick boxes, each column in the game's order; one, or all of a kind.
// - add: search, tabs with counts, ticks kept across them, counts typed, one
//   question for all; what cannot be added now is in the list, greyed out.
// - journal: an entry, a collection, all; taking out more than one asks first.
// - folds: what is folded and which collections are open is in the layout file.
#include "../src/ue.cpp"
#include "../src/gauges.cpp"
#include "../src/cheats.cpp"
#include "../src/inventory.cpp"
#include "../src/journal.cpp"
#include "../src/pillars.cpp"
#include "../src/screens.cpp"
#include "../src/overlay.cpp"

#include <cmath>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

// The swap chain's side (overlay_d3d.cpp) and the tick (dispatch.cpp) are not part of this test.
namespace hrcc::overlay::d3d {
void install_early() {}
bool adopting() { return false; }
bool presenting() { return false; }
bool install() { return false; }
void uninstall() {}
void service() {}
void log_rates() {}
}  // namespace hrcc::overlay::d3d
namespace hrcc::dispatch {
Snapshot g_now;  // what the tick would have published
Snapshot snapshot() { return g_now; }
bool message(HWND, UINT) { return false; }
bool in_tick() { return false; }
}  // namespace hrcc::dispatch

// --- ImGui's test-engine hooks: what was drawn where ---------------------------------------
// A widget's place and its label come in two calls, in either order (a tab says
// its label first): each goes to the latest record of its id still missing it.
struct Drawn {
  ImGuiID id = 0;
  ImRect bb;
  std::string label;
  ImGuiItemStatusFlags flags = 0;
  ImGuiItemFlags item = 0;
  bool placed = false, named = false;
  bool ticked() const { return (flags & ImGuiItemStatusFlags_Checked) != 0; }
  bool off() const { return (item & ImGuiItemFlags_Disabled) != 0; }
};
std::vector<Drawn> g_drawn;

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* last) {
  // (as much of it as the window shows)
  ImRect seen = bb;
  if (ctx->CurrentWindow) seen.ClipWithFull(ctx->CurrentWindow->ClipRect);
  const ImGuiItemFlags item = last ? last->ItemFlags : ctx->CurrentItemFlags;
  for (auto it = g_drawn.rbegin(); it != g_drawn.rend(); ++it)
    if (it->id == id && !it->placed) {
      it->bb = seen;
      it->item = item;
      it->placed = true;
      return;
    }
  g_drawn.push_back(Drawn{id, seen, "", 0, item, true, false});
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags flags) {
  for (auto it = g_drawn.rbegin(); it != g_drawn.rend(); ++it)
    if (it->id == id && !it->named) {
      it->label = label ? label : "";
      it->flags = flags;
      it->named = true;
      return;
    }
  g_drawn.push_back(Drawn{id, ImRect(), label ? label : "", flags, 0, false, true});
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

namespace {

using namespace hrcc;
namespace ov = hrcc::overlay;
namespace inv = hrcc::inventory;
namespace jn = hrcc::journal;
namespace pl = hrcc::pillars;

int g_fail = 0;
void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_fail;
}

// --- the made-up game --------------------------------------------------------------------------
int item(const char* name) {
  for (int i = 0; i < kItemCount; ++i)
    if (!std::strcmp(kItems[i].name, name)) return i;
  std::printf("FAIL  no item \"%s\" in the list\n", name);
  std::exit(3);
}

void make_game() {
  ue::g_state = 1;
  cheats::g_ready = inv::g_ready = jn::g_ready = pl::g_ready = true;
  // Episode 3: one health pillar used, two of suffering, telekinesis learnt.
  pl::View p;
  p.known = p.used[pl::kHealth][0] = p.used[pl::kSuffering][0] = p.used[pl::kSuffering][1] = true;
  p.now[pl::kHealth] = 75;
  p.most[pl::kHealth] = 110;
  p.now[pl::kSuffering] = 58;
  p.most[pl::kSuffering] = 60;
  p.serial = 1;
  pl::g_view = p;
  inv::View& v = inv::g_view;
  v.known = true;
  v.held[item("Pistol")] = 1;
  v.held[item("Pistol Ammo")] = 23;
  v.held[item("Bandage")] = 2;
  v.held[item("Lockpick")] = 3;
  v.held[item("Pistol: Hair Trigger")] = 1;
  v.held[item("Recipe: Bandage")] = 1;
  v.held[item("Coins")] = 340;
  v.held[item("Leviathan Idol")] = 1;
  v.stored[item("Shotgun")] = 1;
  v.stored[item("Medkit")] = 2;
  v.stored[item("Pistol Ammo")] = 40;
  const int supply[kSupplyCount] = {4, 10, 0, 7, 2, 9};
  std::copy(supply, supply + kSupplyCount, v.supply);
  v.units = 8;
  v.columns = 5;
  v.rows = 8;
  v.used_columns = 5;
  v.free_cells = 14;
  // The journal as the game's table has it: 16 collections, 89 entries. A few are found.
  const int sizes[] = {5, 6, 4, 8, 11, 4, 9, 5, 7, 6, 4, 12, 3, 3, 1, 1};
  jn::View j;
  size_t next = 0;
  for (size_t c = 0; c < std::size(sizes); ++c) {
    jn::Collection col;
    col.title = kCollectionTitles[c].title;
    for (int e = 0; e < sizes[c]; ++e, ++next) {
      const bool tape = _strnicmp(kEntryTitles[next].tag, "VideoTape.", 10) == 0;
      const bool found = c == 0 || (c == 4 && e < 3) || c == 14;
      col.entries.push_back(jn::Entry{kEntryTitles[next].title, tape, found});
      col.found += found;
    }
    j.entries += sizes[c];
    j.found += col.found;
    j.collections.push_back(col);
  }
  j.serial = 1;
  jn::g_view = j;
  check(j.entries == static_cast<int>(std::size(kEntryTitles)) && std::size(sizes) == std::size(kCollectionTitles),
        "(the made-up journal has every title of the real one)");
}

// Where the game is.
enum class At { Pause, Play, Menu, NoTick, Stale };
void go(At at) {
  dispatch::Snapshot s;
  s.ticking = at != At::NoTick;
  s.game_ready = at != At::NoTick;
  s.run.in_game = at == At::Pause || at == At::Play || at == At::Stale;
  s.run.paused = s.show_panel = at == At::Pause || at == At::Stale;
  s.run.difficulty = s.run.in_game ? dispatch::g_now.run.difficulty < 0 ? 1 : dispatch::g_now.run.difficulty : -1;
  s.age_ms = at == At::Stale ? 5000 : 8;
  dispatch::g_now = s;
}

// --- the window, frames, clicks and typing ----------------------------------------------------------
constexpr int kW = 1920, kH = 1080;
HWND g_window = nullptr;
std::map<UINT, int> g_game_got;  // the messages that reached the game's own window procedure
WPARAM g_game_key = 0;
LRESULT CALLBACK game_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  ++g_game_got[m];
  if (m == WM_KEYDOWN) g_game_key = w;
  return DefWindowProcW(h, m, w, l);
}

std::string g_shots;  // where pictures of the panel go ("" none)
int g_shot = 0;
bool g_shown = false;  // the last frame had the panel in it

// One frame, as the swap chain's side draws it.
void frame() {
  ov::ImGuiLock guard;
  g_drawn.clear();
  g_shown = ov::wants_draw();
  if (!g_shown) return;
  ImGui_ImplWin32_NewFrame();
  ImGui::NewFrame();
  ov::draw_panel();
  ImGui::Render();
  // The font atlas: taken as the renderer would take it.
  for (ImTextureData* t : ImGui::GetPlatformIO().Textures)
    if (t->Status == ImTextureStatus_WantCreate || t->Status == ImTextureStatus_WantUpdates) {
      t->SetTexID(static_cast<ImTextureID>(1));
      t->SetStatus(ImTextureStatus_OK);
    }
}
void frames(int n) {
  for (int i = 0; i < n; ++i) frame();
}

// The n-th widget (0 first) drawn with this label at the last frame, on screen.
const Drawn* find(const char* label, int nth = 0) {
  for (const Drawn& d : g_drawn)
    if (d.label == label && d.bb.GetWidth() > 0 && d.bb.GetHeight() > 0 && nth-- == 0) return &d;
  return nullptr;
}
// One whose label starts so (a count follows).
const Drawn* starts(const char* label) {
  for (const Drawn& d : g_drawn)
    if (!d.label.compare(0, std::strlen(label), label) && d.bb.GetHeight() > 0) return &d;
  return nullptr;
}
// The widget with this label on the same line as `anchor` (a row's count beside its name).
const Drawn* beside(const char* label, const Drawn* anchor) {
  if (!anchor) return nullptr;
  for (const Drawn& d : g_drawn) {
    const float mid = (d.bb.Min.y + d.bb.Max.y) * 0.5f;
    if (d.label == label && mid >= anchor->bb.Min.y && mid <= anchor->bb.Max.y) return &d;
  }
  return nullptr;
}
// One of the panel's own window by its name in the code (a combo reports no label).
const Drawn* by_id(const char* name) {
  const ImGuiWindow* w = ImGui::FindWindowByName(ov::kPanelWindow);
  const ImGuiID id = w ? ImHashStr(name, 0, w->ID) : 0;
  for (const Drawn& d : g_drawn)
    if (d.id == id && d.bb.GetHeight() > 0) return &d;
  return nullptr;
}

LPARAM at(ImVec2 p) { return MAKELPARAM(static_cast<int>(p.x), static_cast<int>(p.y)); }
void point(ImVec2 p) {
  SendMessageW(g_window, WM_MOUSEMOVE, 0, at(p));
  frame();
}
bool click_at(const Drawn* d) {
  if (!d) return false;
  const ImVec2 p((d->bb.Min.x + std::min(d->bb.Max.x, d->bb.Min.x + 60.0f)) * 0.5f, (d->bb.Min.y + d->bb.Max.y) * 0.5f);
  point(p);
  SendMessageW(g_window, WM_LBUTTONDOWN, MK_LBUTTON, at(p));
  frame();
  SendMessageW(g_window, WM_LBUTTONUP, 0, at(p));
  frames(2);
  return true;
}
bool click(const char* label, int nth = 0) {
  if (click_at(find(label, nth))) return true;
  std::printf("      (no \"%s\" #%d on the panel)\n", label, nth);
  return false;
}
bool click(const Drawn* d, const char* what) {
  if (click_at(d)) return true;
  std::printf("      (no %s on the panel)\n", what);
  return false;
}
void key(int vk) {
  SendMessageW(g_window, WM_KEYDOWN, static_cast<WPARAM>(vk), 1);
  frame();
  SendMessageW(g_window, WM_KEYUP, static_cast<WPARAM>(vk), static_cast<LPARAM>(0xC0000001u));
  frame();
}
void type(const char* text) {
  for (const char* c = text; *c; ++c) {
    SendMessageW(g_window, WM_CHAR, static_cast<WPARAM>(static_cast<unsigned char>(*c)), 1);
    frame();
  }
}
// Into a number's field: what is in it goes (it is selected as the field is clicked).
bool type_number(const Drawn* d, const char* text) {
  if (!click(d, "field")) return false;
  type(text);
  key(VK_RETURN);
  frames(2);
  return true;
}
void wheel(const Drawn* over, int notches) {
  if (!over) return;
  point(ImVec2(over->bb.Min.x + 4.0f, over->bb.Min.y + 4.0f));
  SendMessageW(g_window, WM_MOUSEWHEEL, static_cast<WPARAM>(notches * WHEEL_DELTA) << 16, at(over->bb.Min));
  frames(2);
}

// Every tab as wide as its name (they are cut short when there is no room).
bool tabs_whole() {
  bool any = false, whole = true;
  for (int b = 0; b < GImGui->TabBars.GetMapSize(); ++b)
    if (const ImGuiTabBar* bar = GImGui->TabBars.TryGetMapData(b))
      for (const ImGuiTabItem& t : bar->Tabs) {
        any = true;
        whole &= t.Width + 0.5f >= t.ContentWidth;
      }
  return any && whole;
}

// The panel's sections open: only these.
void open_only(std::initializer_list<int> which) {
  std::fill(std::begin(ov::g_open), std::end(ov::g_open), false);
  for (const int f : which) ov::g_open[f] = true;
  frames(3);
}

// --- pictures of the panel (shots): ImGui's triangles filled in, the font's alpha from its atlas -----
void picture(const char* name) {
  if (g_shots.empty() || !g_shown) return;
  const ImDrawData* dd = ImGui::GetDrawData();
  std::vector<float> px(static_cast<size_t>(kW) * kH * 3, 0.10f);
  for (const ImDrawList* dl : dd->CmdLists) {
    for (const ImDrawCmd& c : dl->CmdBuffer) {
      if (c.UserCallback) continue;
      const ImTextureData* tex = c.TexRef._TexData;
      const int cx0 = std::max(0, static_cast<int>(c.ClipRect.x)), cy0 = std::max(0, static_cast<int>(c.ClipRect.y));
      const int cx1 = std::min(kW, static_cast<int>(c.ClipRect.z)), cy1 = std::min(kH, static_cast<int>(c.ClipRect.w));
      for (unsigned i = 0; i + 2 < c.ElemCount; i += 3) {
        const ImDrawVert* v[3];
        for (unsigned k = 0; k < 3; ++k) v[k] = &dl->VtxBuffer[static_cast<int>(c.VtxOffset + dl->IdxBuffer[static_cast<int>(c.IdxOffset + i + k)])];
        const float x0 = v[0]->pos.x, y0 = v[0]->pos.y, x1 = v[1]->pos.x, y1 = v[1]->pos.y, x2 = v[2]->pos.x, y2 = v[2]->pos.y;
        const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        if (std::fabs(area) < 1e-6f) continue;
        const int bx0 = std::max(cx0, static_cast<int>(std::floor(std::min({x0, x1, x2}))));
        const int by0 = std::max(cy0, static_cast<int>(std::floor(std::min({y0, y1, y2}))));
        const int bx1 = std::min(cx1, static_cast<int>(std::ceil(std::max({x0, x1, x2}))));
        const int by1 = std::min(cy1, static_cast<int>(std::ceil(std::max({y0, y1, y2}))));
        for (int y = by0; y < by1; ++y)
          for (int x = bx0; x < bx1; ++x) {
            const float fx = static_cast<float>(x) + 0.5f, fy = static_cast<float>(y) + 0.5f;
            const float w0 = ((x1 - fx) * (y2 - fy) - (x2 - fx) * (y1 - fy)) / area;
            const float w1 = ((x2 - fx) * (y0 - fy) - (x0 - fx) * (y2 - fy)) / area;
            const float w2 = 1.0f - w0 - w1;
            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
            float col[4];
            for (int k = 0; k < 4; ++k) {
              const auto part = [k](const ImDrawVert* p) { return static_cast<float>((p->col >> (8 * k)) & 0xFF) / 255.0f; };
              col[k] = part(v[0]) * w0 + part(v[1]) * w1 + part(v[2]) * w2;
            }
            float ta = 1.0f, tc[3] = {1, 1, 1};
            if (tex && tex->Pixels) {
              const float u = v[0]->uv.x * w0 + v[1]->uv.x * w1 + v[2]->uv.x * w2;
              const float t = v[0]->uv.y * w0 + v[1]->uv.y * w1 + v[2]->uv.y * w2;
              const int tx = std::clamp(static_cast<int>(u * static_cast<float>(tex->Width)), 0, tex->Width - 1);
              const int ty = std::clamp(static_cast<int>(t * static_cast<float>(tex->Height)), 0, tex->Height - 1);
              const unsigned char* p = tex->Pixels + (static_cast<size_t>(ty) * tex->Width + tx) * tex->BytesPerPixel;
              if (tex->Format == ImTextureFormat_Alpha8) {
                ta = p[0] / 255.0f;
              } else {
                for (int k = 0; k < 3; ++k) tc[k] = p[k] / 255.0f;
                ta = p[3] / 255.0f;
              }
            }
            const float a = col[3] * ta;
            float* o = &px[(static_cast<size_t>(y) * kW + x) * 3];
            for (int k = 0; k < 3; ++k) o[k] = o[k] * (1.0f - a) + col[k] * tc[k] * a;
          }
      }
    }
  }
  char path[600];
  std::snprintf(path, sizeof(path), "%s\\%02d-%s.ppm", g_shots.c_str(), ++g_shot, name);
  if (FILE* f = std::fopen(path, "wb")) {
    std::fprintf(f, "P6\n%d %d\n255\n", kW, kH);
    for (const float c : px) std::fputc(static_cast<int>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f), f);
    std::fclose(f);
  }
}

// --- the requests the panel made ----------------------------------------------------------------
std::vector<inv::Pending> take_adds() {
  inv::Hold hold;
  std::vector<inv::Pending> q(inv::g_adding.begin(), inv::g_adding.end());
  inv::g_adding.clear();
  return q;
}
std::vector<jn::Request> take_journal() {
  jn::Hold hold;
  std::vector<jn::Request> q;
  q.swap(jn::g_requests);
  return q;
}
std::vector<pl::Request> take_pillars() {
  pl::Hold hold;
  std::vector<pl::Request> q;
  q.swap(pl::g_requests);
  return q;
}
bool asking() { return GImGui->OpenPopupStack.Size > 0; }

// The journal's requests, done as the tick would.
void do_journal() {
  for (const jn::Request& r : take_journal()) {
    jn::Collection& c = jn::g_view.collections[static_cast<size_t>(r.collection)];
    jn::Entry& e = c.entries[static_cast<size_t>(r.entry)];
    if (e.found == r.found) continue;
    e.found = r.found;
    c.found += r.found ? 1 : -1;
    jn::g_view.found += r.found ? 1 : -1;
  }
  ++jn::g_view.serial;
  frames(2);
}

// --- the checks ------------------------------------------------------------------------------------
void check_where() {
  go(At::Pause);
  frames(3);
  check(g_shown, "where: at the pause menu the panel is there by itself");
  check(find("God mode") && starts("Cheats  (0 on)") && starts("Health & suffering  (3 of 10 pillars)") && starts("Storage & merchant") &&
            starts("Inventory size  (5 x 8)") && starts("Add items"),
        "where: with its sections");
  key(VK_F7);
  check(!g_shown, "where: F7 hides it");
  key(VK_F7);
  frames(2);
  check(g_shown, "where: F7 shows it again");
  key(VK_F7);
  go(At::Play);
  frames(2);
  check(!g_shown, "where: in play it is not there");
  go(At::Pause);
  frames(2);
  check(g_shown, "where: hidden at one pause menu, it is back at the next");
  go(At::Play);
  frames(2);
  key(VK_F7);
  frames(2);
  check(g_shown && find("God mode"), "where: in play F7 opens it");
  key(VK_F7);
  check(!g_shown, "where: and closes it");
  go(At::Menu);
  frames(2);
  key(VK_F7);
  check(!g_shown, "where: out of a game F7 does nothing");
  go(At::NoTick);
  frames(2);
  check(!g_shown, "where: without a tick it is not there");
  key(VK_F7);
  frames(2);
  check(g_shown && !find("God mode"), "where: but F7 opens it, to say why");
  picture("no-tick");
  key(VK_F7);
  go(At::Stale);
  frames(2);
  check(!g_shown, "where: a pause menu not heard of for 5 s is none");
  go(At::Pause);
  frames(3);
  check(g_game_got[WM_KEYDOWN] == 0, "where: the toggle key never reaches the game");
}

void check_messages() {
  open_only({ov::kCheatsFold, ov::kItemsFold});
  const ImVec2 beside_it(100, 900);
  g_game_got.clear();
  point(beside_it);
  SendMessageW(g_window, WM_LBUTTONDOWN, MK_LBUTTON, at(beside_it));
  frame();
  SendMessageW(g_window, WM_LBUTTONUP, 0, at(beside_it));
  frame();
  check(g_game_got[WM_LBUTTONDOWN] == 1 && g_game_got[WM_LBUTTONUP] == 1 && g_game_got[WM_MOUSEMOVE] == 1,
        "messages: beside the panel the mouse is the game's");
  frame();
  check(!ov::capturing_mouse(), "messages: ...and the panel takes nothing");
  const Drawn* title = find("Infinite ammo");
  check(title != nullptr, "messages: (Infinite ammo is on the panel)");
  if (!title) return;
  const ImVec2 on_it(title->bb.Max.x + 300, title->bb.Min.y + 5);
  point(on_it);
  frame();
  g_game_got.clear();
  SendMessageW(g_window, WM_LBUTTONDOWN, MK_LBUTTON, at(on_it));
  frame();
  SendMessageW(g_window, WM_LBUTTONUP, 0, at(on_it));
  SendMessageW(g_window, WM_MOUSEWHEEL, static_cast<WPARAM>(WHEEL_DELTA) << 16, at(on_it));
  frame();
  check(g_game_got[WM_LBUTTONDOWN] == 0 && g_game_got[WM_LBUTTONUP] == 0 && g_game_got[WM_MOUSEWHEEL] == 0 && ov::capturing_mouse(),
        "messages: on the panel it is the panel's");
  // Typing.
  g_game_got.clear();
  key('A');
  check(g_game_got[WM_KEYDOWN] == 1 && g_game_got[WM_KEYUP] == 1, "messages: a key with no field active is the game's");
  click("##search");
  frame();
  check(ov::capturing_keyboard(), "messages: a click into the search box takes the keyboard");
  g_game_got.clear();
  key('A');
  type("a");
  check(g_game_got[WM_KEYDOWN] == 0 && g_game_got[WM_CHAR] == 0, "messages: what is typed there is not the game's");
  check(g_game_got[WM_KEYUP] == 1, "messages: but a key let go is, always");
  g_game_got.clear();
  key(VK_ESCAPE);
  check(g_game_got[WM_KEYDOWN] == 1 && g_game_key == VK_ESCAPE, "messages: and so is Escape");
  frames(2);
  check(!ov::capturing_keyboard(), "messages: Escape leaves the field");
}

void check_cheats() {
  open_only({ov::kCheatsFold});
  picture("cheats");
  click("God mode");
  click("Infinite ammo");
  check(cheats::on(cheats::Kind::God) && cheats::on(cheats::Kind::Ammo) && !cheats::on(cheats::Kind::Supplies) &&
            starts("Cheats  (2 on)"),
        "cheats: two clicks switch two of them on, and the heading counts them");
  click("God mode");
  check(!cheats::on(cheats::Kind::God) && starts("Cheats  (1 on)"), "cheats: another click switches one off");
  click("Infinite ammo");
  click("Infinite suffering");
  check(cheats::on(cheats::Kind::Suffering) && starts("Cheats  (1 on)"), "cheats: Infinite suffering has a switch of its own");
  click("Infinite suffering");
  click("No durability loss");
  check(cheats::on(cheats::Kind::Durability) && starts("Cheats  (1 on)"), "cheats: so has No durability loss");
  click("No durability loss");
  click("Infinite lockpick durability");
  check(cheats::on(cheats::Kind::Lockpicks) && starts("Cheats  (1 on)"), "cheats: and Infinite lockpick durability");
  click("Infinite lockpick durability");
  // The editors under Infinite crafting supplies.
  check(find("Set", 5) && !find("Set", 6), "cheats: a Set for each of the six supplies");
  type_number(find("##n", 0), "7");  // Chemicals
  click("Set", 0);
  check(inv::g_set_supply[0] == 7, "cheats: 7 typed for the first and Set: one request");
  type_number(find("##n", 2), "99");  // Coils
  click("Set", 2);
  check(inv::g_set_supply[2] == kSupplyStack, "cheats: 99 is brought down to 10");
  std::fill(std::begin(inv::g_set_supply), std::end(inv::g_set_supply), -1);
  click("Infinite crafting supplies");
  check(cheats::on(cheats::Kind::Supplies) && !find("Set"), "cheats: with Infinite crafting supplies on there is nothing to set");
  picture("cheats-supplies-on");
  click("Infinite crafting supplies");
  // The difficulty.
  click(by_id("##difficulty"), "difficulty list");
  check(find("Easy") && find("Normal") && find("Hard") && find("Hellraiser"), "cheats: the difficulties under their names");
  picture("difficulty");
  click("Hard");
  check(cheats::g_set_difficulty == 2, "cheats: a click on one asks for it");
  cheats::g_set_difficulty = -1;
  click(by_id("##difficulty"), "difficulty list");
  click("Normal");
  check(cheats::g_set_difficulty == -1, "cheats: the one it is already asks for nothing");
}

void check_pillars() {
  open_only({ov::kPillarsFold});
  picture("pillars");
  check(starts("Health & suffering  (3 of 10 pillars)") && starts("Maximum health: 110###") && starts("Maximum suffering: 60###"),
        "pillars: the heading counts them, the columns say what the maximums are");
  // Down each column: the game's order. (Two of the places have a pillar of each.)
  bool order = true, ticks = true;
  float x[pl::kGauges] = {};
  for (int g = 0; g < pl::kGauges; ++g) {
    float y = 0.0f;
    for (int i = 0; i < pl::kEach; ++i) {
      const char* where = pl::place(g, i).where;
      const Drawn* d = nullptr;
      for (int n = 0; const Drawn* o = find(where, n); ++n)
        if (!d || (g ? o->bb.Min.x > d->bb.Min.x : o->bb.Min.x < d->bb.Min.x)) d = o;
      if (!d) {
        order = false;
        continue;
      }
      order &= d->bb.Min.y > y && (!i || d->bb.Min.x == x[g]);
      ticks &= d->ticked() == pl::g_view.used[g][i];
      y = d->bb.Min.y;
      x[g] = d->bb.Min.x;
    }
  }
  check(order && x[0] < x[1], "pillars: ten of them in two columns, each from the first to the last");
  check(ticks, "pillars: the used ones are ticked");
  click("Charlotte's labyrinth", 0);
  std::vector<pl::Request> q = take_pillars();
  check(q.size() == 1 && q[0].gauge == pl::kHealth && q[0].i == 1 && q[0].used, "pillars: a tick is that one, used");
  check(find("Charlotte's labyrinth", 0)->ticked(), "pillars: and it shows as asked for");
  ++pl::g_view.serial;  // the next view: the game did not take it
  frames(2);
  check(!find("Charlotte's labyrinth", 0)->ticked(), "pillars: until the game says how it is");
  click("Before the jail");
  q = take_pillars();
  check(q.size() == 1 && q[0].gauge == pl::kSuffering && q[0].i == 1 && !q[0].used, "pillars: a tick taken away gives it back");
  // All of a kind.
  click(starts("Maximum suffering: "), "the suffering's tick");
  q = take_pillars();
  check(q.size() == 5 && q[4].gauge == pl::kSuffering && q[4].i == 4 && q[4].used && !asking(), "pillars: a column's tick is all five");
  click(starts("Maximum suffering: "), "the suffering's tick");
  q = take_pillars();
  check(q.size() == 5 && !q[0].used, "pillars: and once more, none");
  // With the powers learnt the first ones no longer count.
  const pl::View was = pl::g_view;
  pl::g_view.idle = 2;
  pl::g_view.floor = 70;
  pl::g_view.power = "Pyrokinesis";
  pl::g_view.most[pl::kSuffering] = 70;
  ++pl::g_view.serial;
  std::snprintf(pl::g_note.text, sizeof(pl::g_note.text), "The game did not take all of it (the log says what).");
  pl::g_note.bad = true;
  frames(2);
  picture("pillars-idle");
  pl::g_note = pl::Note{};
  pl::g_view = pl::View{};
  pl::g_view.serial = was.serial + 2;
  frames(2);
  check(!starts("Health & suffering"), "pillars: no section while they are not known");
  pl::g_view = was;
  pl::g_view.serial = was.serial + 3;
  frames(2);
}

void check_places() {
  open_only({ov::kPlacesFold, ov::kSizeFold});
  picture("places-size");
  click("Open the storage");
  check(screens::g_want == static_cast<int>(screens::Screen::Storage), "places: the storage is asked for");
  screens::g_want = -1;
  click("Open the merchant");
  check(screens::g_want == static_cast<int>(screens::Screen::Merchant), "places: the merchant is asked for");
  screens::give_up("not during a cutscene");
  frames(2);
  picture("place-refused");
  screens::g_note = "";
  // Opened over play, the panel makes room for the game's screen.
  go(At::Play);
  frames(2);
  key(VK_F7);
  frames(2);
  click("Open the storage");
  frames(2);
  check(screens::g_want == static_cast<int>(screens::Screen::Storage) && !g_shown, "places: over play the panel closes for it");
  screens::g_want = -1;
  go(At::Pause);
  frames(3);
}

void check_size() {
  open_only({ov::kSizeFold});
  click(by_id("##size"), "size list");
  picture("size-list");
  const Drawn* none = starts("4 x 8");
  const Drawn* most = starts("10 x 8");
  check(none && most && none->off() && !most->off(), "size: 4 x 8 cannot be had while something lies in column 5; 10 x 8 can");
  click(none, "4 x 8");
  check(inv::g_set_upgrades == -1, "size: a click on what cannot be asks for nothing");
  click(starts("8 x 8"), "8 x 8");
  check(inv::g_set_upgrades == 4, "size: 8 x 8 is four upgrades");
  inv::g_set_upgrades = -1;
}

void check_add() {
  open_only({ov::kItemsFold});
  picture("add");
  // The tabs: a count each, and room for all of them.
  int tabs = 0;
  for (const Drawn& d : g_drawn)
    if (d.label.find("###kind") != std::string::npos) ++tabs;
  check(tabs == 1 + kCats, "add: a tab for each kind, and one for all");
  check(tabs_whole(), "add: none of their names is cut short");
  // The wheel, over the list.
  const ImGuiWindow* list = nullptr;
  for (const ImGuiWindow* w : GImGui->Windows)
    if (std::strstr(w->Name, "##items")) list = w;
  wheel(find("Pistol Ammo"), -3);
  check(list && list->Scroll.y > 0, "add: the wheel scrolls the list");
  wheel(starts("All 80"), 0);
  SendMessageW(g_window, WM_MOUSEWHEEL, static_cast<WPARAM>(0), 0);
  if (list) ImGui::SetScrollY(const_cast<ImGuiWindow*>(list), 0.0f);
  frames(3);
  check(starts("All 80") && starts("Ammo 5###") && starts("Guns 5###") && starts("Upgrades 29###") && starts("Recipes 12###"),
        "add: with how many are in it, those one has too");
  // Ticks, a count, across tabs.
  click("Pistol Ammo");
  check(ov::g_add.num[item("Pistol Ammo")] == 1, "add: a tick is one");
  type_number(beside("##num", find("Pistol Ammo")), "45");
  check(ov::g_add.num[item("Pistol Ammo")] == 45, "add: 45 typed beside it");
  click(starts("Guns 5###"), "Guns tab");
  check(find("SMG") && !find("Pistol Ammo"), "add: a tab shows its kind only");
  // What one can have one of and has: there, and not to be ticked.
  check(find("Pistol") && find("Pistol")->off() && find("Shotgun") && find("Shotgun")->off() && !find("SMG")->off(),
        "add: a gun one has, or has in the storage, is greyed out");
  click("Pistol");
  check(ov::g_add.num[item("Pistol")] == 0, "add: and a click does not tick it");
  click(starts("Tick all 3###"), "Tick all");
  check(ov::g_add.num[item("SMG")] == 1 && ov::g_add.num[item("Pistol")] == 0 && ov::g_add.num[item("Shotgun")] == 0,
        "add: nor does Tick all, which takes the other three");
  inv::g_view.held[item("Revolver")] = 1;
  frames(2);
  check(find("Revolver")->off() && ov::g_add.num[item("Revolver")] == 0 && ov::g_add.num[item("SMG")] == 1,
        "add: one that is had from now on loses its tick");
  inv::g_view.held[item("Revolver")] = 0;
  frames(2);
  click("Assault Rifle");
  check(ov::g_add.num[item("Assault Rifle")] == 0, "add: (a click takes a tick away)");
  point(ImVec2(find("Pistol")->bb.Min.x + 40.0f, find("Pistol")->bb.Min.y + 5.0f));
  Sleep(20);
  frames(3);
  picture("add-guns");
  click(starts("All 80"), "All tab");
  check(starts("Add 2###add") != nullptr, "add: ticks are kept across the tabs: Add 2");
  // The question.
  click(starts("Add 2###add"), "Add");
  check(asking() && take_adds().empty(), "add: Add asks first");
  picture("add-question");
  click("Cancel");
  check(!asking() && ov::g_add.num[item("SMG")] == 1, "add: Cancel leaves the ticks");
  click(starts("Add 2###add"), "Add");
  click("Add 2");
  std::vector<inv::Pending> q = take_adds();
  check(q.size() == 2 && q[0].item == item("Pistol Ammo") && q[0].left == 45 && q[1].item == item("SMG") && q[1].left == 1,
        "add: one answer, both asked for: 45 rounds and the SMG");
  frames(2);
  check(!starts("Add 2###add") && ov::g_add.num[item("SMG")] == 0, "add: and nothing is ticked any more");
  // The search.
  click("##search");
  type("revolver hammer");
  frames(2);
  check(find("Revolver: Snap Hammer") && !find("Revolver"), "add: every word typed has to be in the name");
  key(VK_RETURN);
  frames(2);
  check(ov::g_add.num[item("Revolver: Snap Hammer")] == 1, "add: Enter ticks the first match");
  picture("add-search");
  click(starts("Healing 0###"), "Healing tab");
  picture("add-search-elsewhere");
  check(starts("Show all 1") != nullptr, "add: a tab with no match says where there is one");
  click(starts("Show all 1"), "Show all");
  frames(2);
  check(find("Revolver: Snap Hammer") != nullptr, "add: and leads there");
  click("Clear");
  click("Untick all");
  check(ov::g_add.num[item("Revolver: Snap Hammer")] == 0, "add: Untick all");
  // Upgrades and recipes one has; Enter goes past them.
  click("##search");
  type("hair");
  frames(2);
  check(find("Pistol: Hair Trigger") && find("Pistol: Hair Trigger")->off(), "add: an upgrade one has is greyed out");
  key(VK_RETURN);
  frames(2);
  check(ov::g_add.num[item("Pistol: Hair Trigger")] == 0 && !starts("Untick all"), "add: Enter leaves it");
  click("Clear");
  click("##search");
  type("recipe: b");
  frames(2);
  check(find("Recipe: Bandage") && find("Recipe: Bandage")->off(), "add: and so is a recipe");
  key(VK_RETURN);
  frames(2);
  check(ov::g_add.num[item("Recipe: Bandage")] == 0 && ov::g_add.num[item("Recipe: Basic Repair Kit")] == 1,
        "add: Enter ticks the first match that can be added");
  picture("add-recipes");
  click("Clear");
  click("Untick all");
  // Everything of a kind.
  click(starts("Melee"), "Melee tab");
  click(starts("Tick all 9###"), "Tick all");
  check(starts("Add 9###add") != nullptr, "add: Tick all takes the tab's nine");
  picture("add-too-many");
  click("Untick all");
  click(starts("All 80"), "All tab");
  // Save Tokens are for Hellraiser.
  click(starts("Tools"), "Tools tab");
  check(find("Save Token") && find("Save Token")->off(), "add: Save Tokens are greyed out off Hellraiser");
  picture("add-tools");
  dispatch::g_now.run.difficulty = game::kHellraiser;
  frames(2);
  check(!find("Save Token")->off(), "add: and not on it");
  click("Save Token");
  check(ov::g_add.num[item("Save Token")] == 1, "add: there they can be ticked");
  dispatch::g_now.run.difficulty = 1;
  frames(2);
  check(find("Save Token")->off() && ov::g_add.num[item("Save Token")] == 0, "add: off it again the tick is gone");
  // The Deluxe Edition has a weapon of its own.
  click(starts("Melee 9###"), "Melee tab");
  check(!find("The Nailer"), "add: The Nailer is not offered in the standard edition");
  inv::g_view.deluxe = true;
  frames(2);
  check(starts("Melee 10###") && find("The Nailer"), "add: and is in the Deluxe Edition");
  inv::g_view.deluxe = false;
  frames(2);
  // What came of an Add that did not all fit.
  std::snprintf(inv::g_notes[0].text, sizeof(inv::g_notes[0].text), "Added 2 kinds of items. Not added - Fuel Canister: no room for 1 more.");
  inv::g_notes[0].bad = true;
  frames(2);
  picture("add-refused");
  inv::g_notes[0] = inv::Note{};
  click(starts("All 80"), "All tab");
}

void check_journal() {
  open_only({ov::kJournalFold});
  picture("journal");
  check(starts("Surveillance Reports  (5 of 5)") && starts("Ramblings of an Artist  (3 of 11)"), "journal: the collections, with how much of each is found");
  click(starts("Ramblings of an Artist"), "Ramblings of an Artist");
  const char* fourth = jn::g_view.collections[4].entries[3].title;
  check(find(fourth) != nullptr, "journal: a click opens one");
  picture("journal-open");
  click(fourth);
  std::vector<jn::Request> q = take_journal();
  check(q.size() == 1 && q[0].collection == 4 && q[0].entry == 3 && q[0].found, "journal: a tick is that entry, found");
  ++jn::g_view.serial;
  frames(2);
  // A collection.
  click(beside("##all", starts("Ramblings of an Artist")), "the collection's tick");
  q = take_journal();
  check(q.size() == 11 && q[0].found && !asking(), "journal: a collection's tick finds all of it");
  click(beside("##all", starts("Surveillance Reports")), "the collection's tick");
  check(asking() && take_journal().empty(), "journal: unticking a whole one asks first");
  picture("journal-question");
  click("Cancel");
  click(beside("##all", starts("Surveillance Reports")), "the collection's tick");
  click("Take out");
  q = take_journal();
  check(q.size() == 5 && !q[0].found && q[0].collection == 0, "journal: Take out does it");
  // All of it, and none.
  click("All entries");
  q = take_journal();
  check(q.size() == 80 && q[0].found && !asking(), "journal: All entries finds the 80 that are not");
  jn::set_all(true);
  do_journal();
  check(starts("Journal  (89 of 89)") && find("All entries")->ticked(), "journal: then all are");
  click("All entries");
  check(asking(), "journal: and unticking them asks");
  click("Take out");
  do_journal();
  check(starts("Journal  (0 of 89)") != nullptr, "journal: none left");
  // The search opens what has a match, and leaves the folds alone.
  click("##search");
  type("daddy");
  frames(2);
  picture("journal-search");
  check(starts("For You, Daddy-O") && !starts("Surveillance"), "journal: the search shows the collections with a match only");
  click("Clear");
  frames(2);
  check(starts("Surveillance") && find(fourth), "journal: cleared, everything is as it was, the open one open");
}

void check_layout() {
  // The panel as it first comes up, all of it open.
  std::fill(std::begin(ov::g_open), std::end(ov::g_open), true);
  frames(3);
  check(tabs_whole(), "layout: with everything open (and a scroll bar) the tabs still fit");
  picture("everything");
  open_only({ov::kCheatsFold, ov::kJournalFold});
  click(starts("Cheats"), "Cheats heading");
  check(!ov::g_open[ov::kCheatsFold] && !find("God mode"), "folds: a click on a heading folds it");
  size_t n = 0;
  const std::string ini(ImGui::SaveIniSettingsToMemory(&n));
  check(ini.find("CheatsOpen=0") != std::string::npos && ini.find("JournalOpen=1") != std::string::npos,
        "folds: the layout file says so");
  check(ini.find("Collection=Ramblings of an Artist") != std::string::npos, "folds: and which collections are open");
  check(ini.find("[Window][Hellraiser: Revival - Cabby Codes") != std::string::npos ||
            ini.find("###HRCC panel") != std::string::npos,
        "folds: and where the panel is");
  // Closed with a change just made: written at once.
  char path[MAX_PATH + 32];
  std::snprintf(path, sizeof(path), "%sHRCabbyCodes.imgui.ini", config::dir());
  DeleteFileA(path);
  click(starts("Cheats"), "Cheats heading");
  go(At::Play);
  frames(2);
  check(GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES, "folds: the file is written as the panel goes away");
  go(At::Pause);
  frames(3);
}

void check_key_name() {
  config::Settings& set = const_cast<config::Settings&>(config::get());
  const int was = set.toggle_key;
  check(ov::toggle_key_name() == "F7", "toggle key: F7 by its name");
  std::string names;
  for (const int vk : {VK_F1, VK_F12, VK_INSERT, VK_HOME, VK_OEM_3, static_cast<int>('P')}) {
    set.toggle_key = vk;
    names += (names.empty() ? "" : ", ") + ov::toggle_key_name();
  }
  set.toggle_key = was;
  std::printf("      (F1, F12, Insert, Home, the key above Tab, P: %s)\n", names.c_str());
  check(names.compare(0, 9, "F1, F12, ") == 0 && names.find("Key 0x") == std::string::npos, "toggle key: others by theirs");
}

void check_small() {
  // A game window smaller than the panel: it stays inside.
  SetWindowPos(g_window, nullptr, 0, 0, 1280, 720, SWP_NOZORDER | SWP_NOACTIVATE);
  frames(4);
  const ImGuiWindow* w = ImGui::FindWindowByName(ov::kPanelWindow);
  check(w && w->Pos.x >= 0 && w->Pos.y >= 0 && w->Pos.x + w->Size.x <= 1280 && w->Pos.y + w->Size.y <= 720,
        "window: in a 1280 x 720 one the panel is inside it");
  picture("small");
  SetWindowPos(g_window, nullptr, 0, 0, kW, kH, SWP_NOZORDER | SWP_NOACTIVATE);
  frames(3);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: test_panel.exe <scratch dir> [shots]\n");
    return 2;
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 2 && std::strcmp(argv[2], "shots") == 0) g_shots = argv[1];
  const std::string dir = std::string(argv[1]) + "\\";
  DeleteFileA((dir + "HRCabbyCodes.imgui.ini").c_str());
  DeleteFileA((dir + "HRCabbyCodes.ini").c_str());
  log_init(dir.c_str());
  config::load(dir.c_str(), cheats::config_keys(), cheats::kCount);
  cheats::init();
  ov::install_early();

  WNDCLASSW wc{};
  wc.lpfnWndProc = game_proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"UnrealWindow";
  RegisterClassW(&wc);
  g_window = CreateWindowExW(0, L"UnrealWindow", L"test_panel", WS_POPUP | WS_VISIBLE, 0, 0, kW, kH, nullptr, nullptr, wc.hInstance, nullptr);
  check(g_window && ov::ensure_context(g_window), "a window, and the panel's context for it");
  if (!g_window) return 1;
  GImGui->TestEngineHookItems = true;
  ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
  make_game();

  check_where();
  check_messages();
  check_cheats();
  check_pillars();
  check_places();
  check_size();
  check_add();
  check_journal();
  check_layout();
  check_key_name();
  check_small();

  std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "all passed", g_fail);
  std::fflush(stdout);
  TerminateProcess(GetCurrentProcess(), g_fail ? 1u : 0u);
}
