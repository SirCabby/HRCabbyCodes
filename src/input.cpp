#include "input.h"

#include <atomic>
#include <cstdint>

#include "config.h"
#include "log.h"
#include "mem.h"
#include "overlay.h"
#include "stamp.h"

namespace hrcc::input {
namespace {

using KeyStateFn = SHORT(WINAPI*)(int);
KeyStateFn g_real_async = nullptr, g_real_state = nullptr;
uintptr_t g_async_slot = 0, g_state_slot = 0;
using CursorPosFn = BOOL(WINAPI*)(LPPOINT);
CursorPosFn g_real_cursor_pos = nullptr;
uintptr_t g_cursor_pos_slot = 0;
using SetCursorPosFn = BOOL(WINAPI*)(int, int);
SetCursorPosFn g_real_set_cursor_pos = nullptr;
uintptr_t g_set_cursor_pos_slot = 0;
std::atomic<long> g_moves{0}, g_moves_held{0};  // since the last take_moves

// The pointer where the game last read it: held for it while the panel has the
// mouse. x in the low half, y in the high one; kNoPos until the first read.
constexpr uint64_t kNoPos = 0x8000000080000000ull;
std::atomic<uint64_t> g_game_pos{kNoPos};

std::atomic<uint64_t> g_put{kNoPos};  // where the game last put the pointer
std::atomic<DWORD> g_hand_at{0};      // when the mouse was last seen moving it (stamp.h, 0: never)

uint64_t packed(int x, int y) { return static_cast<uint32_t>(x) | static_cast<uint64_t>(static_cast<uint32_t>(y)) << 32; }

bool mouse_button(int vk) {
  return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
}

// A key or button the game must read as up: the mouse's buttons while the panel
// has the mouse, every key while a panel field has the keyboard - but Escape,
// which stays the game's: it is how the pause menu is left.
bool kept_from_game(int vk) {
  return (mouse_button(vk) && overlay::capturing_mouse()) || (vk != VK_ESCAPE && overlay::capturing_keyboard());
}

SHORT WINAPI hk_get_async_key_state(int vk) {
  if (kept_from_game(vk)) return 0;
  return g_real_async ? g_real_async(vk) : 0;
}

SHORT WINAPI hk_get_key_state(int vk) {
  if (kept_from_game(vk)) return 0;
  return g_real_state ? g_real_state(vk) : 0;
}

// The game's menus hover by where the pointer is, read here every frame: while
// the panel has the mouse the game is told it has not moved, and it sees it again
// where it is once the panel lets go of it.
BOOL WINAPI hk_get_cursor_pos(LPPOINT pt) {
  if (pt && overlay::capturing_mouse()) {
    const uint64_t held = g_game_pos.load(std::memory_order_relaxed);
    if (held != kNoPos) {
      pt->x = static_cast<LONG>(static_cast<uint32_t>(held));
      pt->y = static_cast<LONG>(static_cast<uint32_t>(held >> 32));
      return TRUE;
    }
  }
  const BOOL ok = g_real_cursor_pos ? g_real_cursor_pos(pt) : FALSE;
  if (ok && pt)
    g_game_pos.store(packed(pt->x, pt->y), std::memory_order_relaxed);
  return ok;
}

// A hand on the mouse, on its way to the panel or over it, keeps the pointer: the
// game's move is answered as done. A moment after the mouse has come to rest the
// pointer is the game's again (a gamepad's menu puts it on what is selected).
constexpr DWORD kHandMs = 1500;

bool mouse_in_hand() { return stamp::within(g_hand_at.load(std::memory_order_relaxed), kHandMs); }

BOOL WINAPI hk_set_cursor_pos(int x, int y) {
  g_moves.fetch_add(1, std::memory_order_relaxed);
  if (overlay::beside_screen() && mouse_in_hand()) {
    g_moves_held.fetch_add(1, std::memory_order_relaxed);
    return TRUE;
  }
  const BOOL ok = g_real_set_cursor_pos ? g_real_set_cursor_pos(x, y) : FALSE;
  if (ok) g_put.store(packed(x, y), std::memory_order_relaxed);
  return ok;
}

}  // namespace

void install() {
  if (config::get().disable_input) {
    logf("input: disabled by config - the game sees what is typed and clicked in the panel");
    return;
  }
  HMODULE exe = GetModuleHandleA(nullptr);
  if (void* p = mem::iat_hook(exe, "USER32.dll", "GetAsyncKeyState", reinterpret_cast<void*>(&hk_get_async_key_state),
                              &g_async_slot))
    g_real_async = reinterpret_cast<KeyStateFn>(p);
  if (void* p = mem::iat_hook(exe, "USER32.dll", "GetKeyState", reinterpret_cast<void*>(&hk_get_key_state), &g_state_slot))
    g_real_state = reinterpret_cast<KeyStateFn>(p);
  if (void* p = mem::iat_hook(exe, "USER32.dll", "GetCursorPos", reinterpret_cast<void*>(&hk_get_cursor_pos),
                              &g_cursor_pos_slot))
    g_real_cursor_pos = reinterpret_cast<CursorPosFn>(p);
  if (void* p = mem::iat_hook(exe, "USER32.dll", "SetCursorPos", reinterpret_cast<void*>(&hk_set_cursor_pos),
                              &g_set_cursor_pos_slot))
    g_real_set_cursor_pos = reinterpret_cast<SetCursorPosFn>(p);
  logf("input: the game's GetAsyncKeyState %s, GetKeyState %s, GetCursorPos %s, SetCursorPos %s",
       g_real_async ? "hooked" : "NOT FOUND", g_real_state ? "hooked" : "NOT FOUND",
       g_real_cursor_pos ? "hooked" : "NOT FOUND", g_real_set_cursor_pos ? "hooked" : "NOT FOUND");
}

void uninstall() {
  mem::iat_restore(g_async_slot, reinterpret_cast<void*>(&hk_get_async_key_state), reinterpret_cast<void*>(g_real_async));
  mem::iat_restore(g_state_slot, reinterpret_cast<void*>(&hk_get_key_state), reinterpret_cast<void*>(g_real_state));
  mem::iat_restore(g_cursor_pos_slot, reinterpret_cast<void*>(&hk_get_cursor_pos),
                   reinterpret_cast<void*>(g_real_cursor_pos));
  mem::iat_restore(g_set_cursor_pos_slot, reinterpret_cast<void*>(&hk_set_cursor_pos),
                   reinterpret_cast<void*>(g_real_set_cursor_pos));
}

void pointer_seen(int x, int y) {
  const uint64_t put = g_put.load(std::memory_order_relaxed);
  const int px = static_cast<int>(static_cast<uint32_t>(put)), py = static_cast<int>(static_cast<uint32_t>(put >> 32));
  if (put != kNoPos && x - px <= 2 && px - x <= 2 && y - py <= 2 && py - y <= 2) return;  // the game's own move
  g_hand_at.store(stamp::now(), std::memory_order_relaxed);
}

void take_moves(long* moved, long* held) {
  if (moved) *moved = g_moves.exchange(0, std::memory_order_relaxed);
  if (held) *held = g_moves_held.exchange(0, std::memory_order_relaxed);
}

int raw_input_type(LPARAM lp) {
  RAWINPUTHEADER h{};
  UINT size = sizeof(h);
  // RID_HEADER only reads the header; the game's own read of the full packet
  // is unaffected (GetRawInputData does not consume anything).
  if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_HEADER, &h, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1))
    return -1;
  return static_cast<int>(h.dwType);
}

}  // namespace hrcc::input
