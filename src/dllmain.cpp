// HRCabbyCodes - proxy entry point.
//
// We ship as steam_api64.dll (see proxy.cpp for why). The engine loads it by its
// full path from the game's start-up code, long before it makes a graphics
// device. DllMain only loads the original, re-points a few of the exe's import
// slots (the DXGI factories for the panel, the key-state and pointer imports for
// its input, the crash filter) and starts a thread; that thread waits for the
// engine's objects to be there and finds the game's classes and functions by
// their names. Everything that touches the game runs on the game's own thread
// (dispatch.h).
//
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

#include "cheats.h"
#include "config.h"
#include "crash.h"
#include "dispatch.h"
#include "game.h"
#include "gauges.h"
#include "input.h"
#include "inventory.h"
#include "journal.h"
#include "log.h"
#include "mem.h"
#include "overlay.h"
#include "pillars.h"
#include "proxy.h"
#include "ue.h"
#include "version.h"

namespace {

HMODULE g_self = nullptr;
char g_dir[MAX_PATH] = {};
uintptr_t g_filter_slot = 0;

// Directory this DLL was loaded from, with a trailing separator.
void resolve_own_dir() {
  char path[MAX_PATH] = {};
  GetModuleFileNameA(g_self, path, MAX_PATH);
  char* slash = std::strrchr(path, '\\');
  if (!slash) slash = std::strrchr(path, '/');
  if (slash) {
    const size_t len = static_cast<size_t>(slash - path) + 1;
    if (len < sizeof(g_dir)) {
      std::memcpy(g_dir, path, len);
      g_dir[len] = '\0';
    }
  }
}

// The DLLs in the game that are not Windows' own - another mod loader, a DXGI
// wrapper, the Steam overlay -, logged once the panel's way onto
// the screen is settled: what a report of a clash with another mod needs first.
void log_other_modules() {
  using namespace hrcc;
  wchar_t windir[MAX_PATH] = L"", gamedir[MAX_PATH] = L"";
  const UINT wn = GetWindowsDirectoryW(windir, MAX_PATH);
  GetModuleFileNameW(nullptr, gamedir, MAX_PATH);
  if (wchar_t* slash = std::wcsrchr(gamedir, L'\\')) slash[1] = L'\0';
  const size_t gn = std::wcslen(gamedir);
  HANDLE snap = INVALID_HANDLE_VALUE;
  for (int tries = 0; tries < 5 && snap == INVALID_HANDLE_VALUE; ++tries) {
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    if (snap == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) break;  // (a DLL loading meanwhile: again)
  }
  if (snap == INVALID_HANDLE_VALUE) {
    logf("modules: the list could not be read (error %lu)", GetLastError());
    return;
  }
  std::string list;
  int count = 0;
  MODULEENTRY32W me{};
  me.dwSize = sizeof(me);
  for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
    if (me.hModule == GetModuleHandleW(nullptr) || me.hModule == g_self) continue;
    if (wn && _wcsnicmp(me.szExePath, windir, wn) == 0) continue;  // Windows' own (System32, WinSxS, drivers)
    const wchar_t* shown = me.szExePath;
    if (gn && _wcsnicmp(shown, gamedir, gn) == 0) shown += gn;  // the game's folder, relative
    char name[MAX_PATH * 3];
    if (!WideCharToMultiByte(CP_UTF8, 0, shown, -1, name, sizeof(name), nullptr, nullptr)) continue;
    char item[sizeof(name) + 32];
    std::snprintf(item, sizeof(item), "%s%s (%.1f MB)", count ? ", " : "", name, me.modBaseSize / 1048576.0);
    list += item;
    ++count;
  }
  CloseHandle(snap);
  logf("modules: %d in the game besides its own and Windows': %s", count, count ? list.c_str() : "none");
}

// The game's own window, once it is up (the engine's class for it), visible, this process.
BOOL CALLBACK find_game_window(HWND hwnd, LPARAM lp) {
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  char cls[32] = {};
  if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd) || !GetClassNameA(hwnd, cls, sizeof(cls)) ||
      std::strcmp(cls, "UnrealWindow") != 0)
    return TRUE;
  *reinterpret_cast<HWND*>(lp) = hwnd;
  return FALSE;
}

DWORD WINAPI mod_thread(LPVOID) {
  using namespace hrcc;
  logf("mod thread started (thread %lu)", GetCurrentThreadId());
  // The game's swap chains are adopted as its factory makes them (overlay_d3d.cpp,
  // hooks in since DllMain); the mod thread only watches that one of them
  // presents the game's window. Should none within 10 s of the window, or the
  // import hooks not be in, the fallback goes in instead - the class's vtable
  // through a throwaway swap chain, once the window has been up 2 s (made while
  // the game is still making its own devices, a throwaway can crash inside a
  // graphics driver).
  bool overlay_pending = !config::get().disable_overlay;
  bool window_up = false;
  DWORD window_since = 0;
  if (config::get().disable_game) logf("the game's side is disabled by config");
  else if (config::get().disable_dispatch) logf("the game tick is disabled by config");
  // One loop for everything that comes up while the game starts: the panel's own
  // work every 100 ms, the engine's objects until they are there, and the game's
  // classes after the next tick. Those are looked for once, so they have to be all
  // there; the game's thread makes them in one go, and reads no messages meanwhile.
  enum class Game { Engine, Classes, Done } waiting = config::get().disable_game ? Game::Done : Game::Engine;
  unsigned long long ticks = 0;  // as the engine was found
  bool modules_logged = false;
  char last[320] = "";
  const DWORD start = GetTickCount();
  for (int n = 0;; ++n) {
    if (!modules_logged && (!overlay_pending || n >= 600)) {
      modules_logged = true;
      log_other_modules();
    }
    if (overlay_pending && n % 5 == 0) {
      HWND window = nullptr;
      EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&window));
      if (!window) {
        window_up = false;
      } else if (!window_up) {
        window_up = true;
        window_since = GetTickCount();
      }
      const DWORD up = window_up ? GetTickCount() - window_since : 0;
      if (overlay::d3d::adopting() && overlay::d3d::presenting()) {
        overlay_pending = false;
      } else if (window_up && up >= (overlay::d3d::adopting() ? 10000u : 2000u)) {
        overlay_pending = false;
        if (overlay::d3d::adopting())
          logf("overlay: no swap chain of the game's presented its window in 10 s - hooking the swap chain class's vtable instead");
        if (overlay::install()) logf("overlay: waiting for the game's next frame");
        else logf("ERROR: overlay: not installed - no panel, and no cheats: the game's frames are what the mod runs by");
      }
    }
    overlay::service();
    cheats::service();  // the panel's switches into the ini
    // With the overlay off no swap chain names the window and no frame asks for
    // the tick: this thread does both.
    if (config::get().disable_overlay) {
      HWND window = dispatch::game_window();
      if (!window && n % 10 == 0) {
        EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&window));
        if (window && overlay::watch_window(window)) dispatch::set_game_window(window);
      }
      dispatch::request_tick();
    }
    if (waiting == Game::Engine && n % 3 == 0) {
      if (ue::init()) {
        waiting = Game::Classes;
        ticks = dispatch::snapshot().ticks;
      } else if (ue::unsupported()) {
        logf("ERROR: %s - the mod leaves the game alone", ue::status());
        waiting = Game::Done;
      } else if (std::strcmp(ue::status(), last) != 0) {
        std::snprintf(last, sizeof(last), "%s", ue::status());
        logf("ue: %s", last);
      } else if (GetTickCount() - start > 10u * 60u * 1000u) {
        logf("ERROR: ue: gave up after 10 minutes: %s", ue::status());
        waiting = Game::Done;
      }
    } else if (waiting == Game::Classes && n % 5 == 0 && dispatch::snapshot().ticks != ticks && game::discover()) {
      // Each part stays off on its own, with a line in the log, when the game has
      // not what it needs.
      gauges::discover();
      cheats::discover();
      inventory::discover();
      journal::discover();
      pillars::discover();
      dispatch::start();
      waiting = Game::Done;
    }
    Sleep(100);
  }
  return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
  using namespace hrcc;
  switch (reason) {
    case DLL_PROCESS_ATTACH: {
      g_self = module;
      DisableThreadLibraryCalls(module);
      // The mod thread runs for the life of the process: the DLL must never be
      // unmapped under it, whatever calls FreeLibrary.
      {
        HMODULE pinned = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCSTR>(&mod_thread), &pinned);
      }
      resolve_own_dir();
      log_init(g_dir);
      logf("HRCabbyCodes " HRCC_VERSION " loaded (steam_api64.dll proxy), dir=%s pid=%lu thread=%lu", g_dir,
           GetCurrentProcessId(), GetCurrentThreadId());

      // Before the first guarded read (the proxy reads the exe's import tables
      // through it, and the import slots below are read through it).
      if (!mem::guard_install())
        logf("ERROR: memory: the fault handler could not be installed - guarded reads will all fail");
      if (!proxy::load_original(g_dir)) {
        MessageBoxA(nullptr, proxy::failure(), "HRCabbyCodes", MB_OK | MB_ICONERROR);
        return FALSE;
      }

      install_crash_logger();
      if (!mem::iat_hook(GetModuleHandleA(nullptr), "KERNEL32.dll", "SetUnhandledExceptionFilter", crash_filter_hook(),
                         &g_filter_slot))
        logf("crash: the exe's SetUnhandledExceptionFilter import not found - the filter is re-asserted instead");
      config::load(g_dir, cheats::config_keys(), cheats::kCount);
      cheats::init();
      overlay::install_early();
      dispatch::init();
      input::install();

      if (HANDLE t = CreateThread(nullptr, 0, mod_thread, nullptr, 0, nullptr)) CloseHandle(t);
      break;
    }
    case DLL_PROCESS_DETACH:
      // The DLL is pinned, so this only ever runs as the process exits: every
      // other thread is gone and the graphics runtime may already be torn down,
      // so nothing is released - touching a dead device would be the crash.
      if (reserved) {
        logf("the process is exiting");
        log_shutdown();
        break;
      }
      // (An unload that is not the process exiting: undo every patch before this
      // image goes away.)
      logf("unloading - removing hooks");
      input::uninstall();
      overlay::uninstall();
      mem::iat_restore(g_filter_slot, crash_filter_hook(), crash_real_set_filter());
      logf("hooks removed cleanly");
      log_shutdown();
      break;
    default:
      break;
  }
  return TRUE;
}
