// src/input.cpp's guard, on this program's own imports: input::install() hooks
// the main module's GetCursorPos, SetCursorPos, GetAsyncKeyState and GetKeyState -
// the game's in the game, this test's here - so the calls below read and move what
// the game would. The player moves the pointer with user32's own SetCursorPos
// (past this program's import), which the window procedure would report
// (pointer_seen), and presses the buttons and keys with SendInput; the game moves
// it through the import. "The panel is up at the pause menu", "the panel has the
// mouse" and "has the keyboard" are this test's own switches
// (overlay::beside_screen/capturing_mouse/capturing_keyboard).
//
//   x86_64-w64-mingw32-g++ -std=c++20 -O2 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -static
//       tests/test_input.cpp src/input.cpp src/log.cpp src/mem.cpp src/config.cpp
//       -luser32 -o tests/build/test_input.exe
//   WINEPREFIX=<scratch> wine tests/build/test_input.exe
// Headless: set the scratch prefix's graphics driver to "null"
// (HKCU\Software\Wine\Drivers, Graphics = null).
#include <windows.h>

#include <cstdio>

#include "../src/input.h"
#include "../src/log.h"
#include "../src/mem.h"

namespace hrcc::overlay {
bool g_test_mouse = false, g_test_typing = false, g_test_beside = false;
bool capturing_mouse() { return g_test_mouse; }
bool capturing_keyboard() { return g_test_typing; }
bool beside_screen() { return g_test_beside; }
}  // namespace hrcc::overlay

namespace {

using hrcc::overlay::g_test_mouse;
using hrcc::overlay::g_test_typing;
using hrcc::overlay::g_test_beside;

int g_fail = 0;
void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok   " : "FAIL ", what);
  if (!ok) ++g_fail;
}

// Where the game reads the pointer (this program's import, hooked as the game's is).
bool at(int x, int y) {
  POINT p{-1, -1};
  return GetCursorPos(&p) && p.x == x && p.y == y;
}

// user32's own functions, past this program's imports: the player's hand on the
// mouse, and where the pointer really is.
using SetPosFn = BOOL(WINAPI*)(int, int);
using GetPosFn = BOOL(WINAPI*)(LPPOINT);
SetPosFn g_user_set = nullptr;
GetPosFn g_user_get = nullptr;

void user_moves(int x, int y) {
  g_user_set(x, y);
  hrcc::input::pointer_seen(x, y);  // (WM_MOUSEMOVE)
}

bool really_at(int x, int y) {
  POINT p{-1, -1};
  return g_user_get(&p) && p.x == x && p.y == y;
}

// The game moving the pointer: through this program's import slot, hooked as
// the game's is, read at each call as the game's code reads its own (the compiler
// keeps the slot it read before the guard went in, in a register, for its calls).
bool game_moves(int x, int y) {
  static const uintptr_t slot = hrcc::mem::iat_slot(GetModuleHandleA(nullptr), "USER32.dll", "SetCursorPos");
  const SetPosFn fn = slot ? *reinterpret_cast<SetPosFn volatile*>(slot) : nullptr;
  return fn && fn(x, y) != FALSE;
}

void mouse(DWORD flags) {
  INPUT in{};
  in.type = INPUT_MOUSE;
  in.mi.dwFlags = flags;
  SendInput(1, &in, sizeof(in));
  Sleep(30);
}

void key(WORD vk, bool down) {
  INPUT in{};
  in.type = INPUT_KEYBOARD;
  in.ki.wVk = vk;
  in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
  SendInput(1, &in, sizeof(in));
  Sleep(30);
}

bool async_down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

}  // namespace

int main() {
  char dir[MAX_PATH];
  const DWORD n = GetTempPathA(sizeof(dir), dir);
  if (n == 0 || n >= sizeof(dir)) dir[0] = '\0';
  hrcc::log_init(dir);

  const HMODULE user32 = GetModuleHandleA("user32.dll");
  g_user_set = user32 ? reinterpret_cast<SetPosFn>(GetProcAddress(user32, "SetCursorPos")) : nullptr;
  g_user_get = user32 ? reinterpret_cast<GetPosFn>(GetProcAddress(user32, "GetCursorPos")) : nullptr;
  // A real pointer to move: if Wine has none here, nothing below means anything.
  if (!g_user_set || !g_user_get || !SetCursorPos(100, 120) || !at(100, 120)) {
    std::printf("SKIP  SetCursorPos/GetCursorPos do not move a pointer here\n");
    return 2;
  }
  hrcc::input::install();
  long moved = -1, held = -1;
  hrcc::input::take_moves(&moved, &held);  // (none yet: the one above was before the hook)
  check(moved == 0 && held == 0, "installed: no game move counted yet");

  // The panel without the mouse: the game reads the pointer as it is.
  check(at(100, 120), "no capture: the pointer where it is (100,120)");
  user_moves(140, 160);
  check(at(140, 160), "no capture: the pointer moved (140,160)");

  // The panel takes the mouse: the game keeps the position it last read.
  g_test_mouse = true;
  user_moves(300, 320);
  check(at(140, 160), "capture: the pointer held where the game last read it (140,160)");
  user_moves(500, 520);
  check(at(140, 160), "capture: still held after another move");

  // The panel lets go: the game sees the pointer where it is now.
  g_test_mouse = false;
  check(at(500, 520), "no capture: the pointer where it is again (500,520)");

  // The game moving the pointer: done while the panel is not up at the pause menu - or only
  // opened over play (overlay.cpp tells them apart) -, whatever the hand on the mouse does.
  g_test_beside = false;
  check(game_moves(962, 542) && really_at(962, 542), "not at the pause menu: the game's move moves the pointer (962,542)");
  // At the pause menu it is answered as done and left undone while the mouse is being moved.
  g_test_beside = true;
  user_moves(700, 300);
  check(game_moves(962, 542), "at the pause menu, the mouse in hand: the game's move answered as done");
  check(really_at(700, 300), "the mouse in hand: the pointer left where the player has it (700,300)");
  check(at(700, 300), "the mouse in hand: the game reads it there too");
  // Over the panel: still left undone, and the game still reads where it last saw it.
  g_test_mouse = true;
  user_moves(900, 400);
  check(game_moves(962, 542) && really_at(900, 400), "over the panel: the game's move left undone (900,400)");
  check(at(700, 300), "over the panel: the game reads the pointer where it last saw it (700,300)");
  g_test_mouse = false;
  // The mouse at rest: a gamepad's menu puts the pointer on what is selected.
  Sleep(1700);
  check(game_moves(400, 500) && really_at(400, 500), "the mouse at rest: the game's move moves the pointer (400,500)");
  hrcc::input::pointer_seen(400, 500);  // the WM_MOUSEMOVE of that move is not a hand on the mouse
  check(game_moves(420, 540) && really_at(420, 540), "...and the next one (420,540): its own moves are not the player's");
  user_moves(430, 560);
  check(game_moves(420, 540) && really_at(430, 560), "the mouse moved again: left undone again (430,560)");
  g_test_beside = false;
  check(game_moves(962, 542) && really_at(962, 542), "the panel gone: the game's move moves the pointer again");
  hrcc::input::take_moves(&moved, &held);
  check(moved == 7 && held == 3, "the game's moves counted: 7, 3 of them left undone");
  hrcc::input::take_moves(&moved, &held);
  check(moved == 0 && held == 0, "the count starts again after it is taken");

  // The mouse's buttons: the game's while the panel has not the mouse, up while it has.
  mouse(MOUSEEVENTF_LEFTDOWN);
  check(async_down(VK_LBUTTON), "no capture: the left button reads down");
  check((GetKeyState(VK_LBUTTON) & 0x8000) != 0, "no capture: the left button reads down (GetKeyState)");
  g_test_mouse = true;
  check(!async_down(VK_LBUTTON), "capture: the left button reads up (GetAsyncKeyState)");
  check((GetKeyState(VK_LBUTTON) & 0x8000) == 0, "capture: the left button reads up (GetKeyState)");
  g_test_mouse = false;
  mouse(MOUSEEVENTF_LEFTUP);
  check(!async_down(VK_LBUTTON), "no capture: the left button reads up once released");

  // Keys: the game's while the panel has the mouse only; up while a panel field
  // has the keyboard, but Escape.
  key('A', true);
  g_test_mouse = true;
  check(async_down('A'), "capture of the mouse: a key still reads down");
  g_test_mouse = false;
  g_test_typing = true;
  check(!async_down('A'), "typing: a key reads up");
  key('A', false);
  key(VK_ESCAPE, true);
  check(async_down(VK_ESCAPE), "typing: Escape still reads down");
  key(VK_ESCAPE, false);
  mouse(MOUSEEVENTF_LEFTDOWN);
  check(!async_down(VK_LBUTTON), "typing: the left button reads up");
  mouse(MOUSEEVENTF_LEFTUP);
  g_test_typing = false;

  // Taken out: the real functions again.
  hrcc::input::uninstall();
  g_test_beside = g_test_mouse = true;
  check(game_moves(200, 220) && really_at(200, 220), "uninstalled: the game moves the pointer, whatever the panel");
  check(at(200, 220), "uninstalled: the pointer where it is, whatever the panel");
  g_test_beside = g_test_mouse = false;

  std::printf("%s (%d failure(s))\n", g_fail ? "FAILED" : "all passed", g_fail);
  return g_fail ? 1 : 0;
}
