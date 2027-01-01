#include "dispatch.h"

#include <atomic>
#include <cstdio>

#include "cheats.h"
#include "config.h"
#include "crash.h"
#include "game.h"
#include "inventory.h"
#include "journal.h"
#include "log.h"
#include "overlay.h"
#include "pillars.h"
#include "screens.h"
#include "ue.h"

namespace hrcc::dispatch {
namespace {

volatile HWND g_window = nullptr;
UINT g_tick_msg = 0;            // the tick's message, registered so it is nobody else's
volatile LONG g_tick_sent = 0;  // one is on its way to the window
volatile LONG g_tick_at = 0;    // when it was posted (GetTickCount)
std::atomic<bool> g_started{false};  // the mod thread has looked everything up
Snapshot g_snap;                // the tick's own (the game's thread)
Snapshot g_published;           // what the panel reads (under g_snap_cs)
DWORD g_published_time = 0;
CRITICAL_SECTION g_snap_cs;
thread_local bool t_in_tick = false;
DWORD g_last_second = 0;
DWORD g_pointer_due = 0;  // when the next "into play" pointer line is due (0: none)
int g_pointer_lines = 0;

// One line of what the pointer is (overlay.h), at the pause menu's open and
// close and a moment into play: what a report of a mouse that stopped working
// in play needs first.
void log_pointer(const char* when) {
  if (g_pointer_lines >= 100) return;
  ++g_pointer_lines;
  char ptr[512];
  overlay::pointer_report(ptr, sizeof(ptr));
  if (!ptr[0]) std::snprintf(ptr, sizeof(ptr), "the game's window is not known (the overlay is off or not up yet)");
  logf("pointer, %s: %s", when, ptr);
}

void tick() {
  const DWORD now = GetTickCount();
  const unsigned long me = GetCurrentThreadId();
  if (!g_snap.ticks) logf("dispatch: the game's window ticks the mod (thread %lu)", me);
  if (now - g_last_second >= 1000) {
    g_last_second = now;
    reassert_crash_filter();
  }

  Snapshot s;
  s.ticking = true;
  s.thread = me;
  s.ticks = g_snap.ticks + 1;
  s.game_ready = g_started;
  if (s.game_ready) {
    s.run = game::run();
    s.run.watched = overlay::visible();
    const game::Run& was = g_snap.run;
    if (s.run.in_game != was.in_game) {
      logf("game: %s", s.run.in_game ? "playing" : "not playing");
      g_pointer_due = s.run.in_game ? (now + 2000) | 1 : 0;
    }
    if (s.run.paused != was.paused) {
      logf("pause menu %s", s.run.paused ? "opened" : "closed");
      log_pointer(s.run.paused ? "the pause menu opened" : "the pause menu closed");
      g_pointer_due = s.run.paused ? 0 : (now + 2000) | 1;
    }
    if (g_pointer_due && s.run.in_game && !s.run.paused && now - g_pointer_due < 0x80000000u) {
      g_pointer_due = 0;
      log_pointer("2 s into play");
    }
    // The panel's requests, what the cheats keep up, and the panel's figures while it is shown.
    screens::tick(s.run);
    cheats::tick(s.run);
    inventory::tick(s.run);
    journal::tick(s.run);
    pillars::tick(s.run);
  }
  s.show_panel = s.run.paused;
  g_snap = s;
  EnterCriticalSection(&g_snap_cs);
  g_published = s;
  g_published_time = now;
  LeaveCriticalSection(&g_snap_cs);
}

}  // namespace

void init() {
  InitializeCriticalSection(&g_snap_cs);
  g_tick_msg = RegisterWindowMessageA("HRCabbyCodes.Tick");
}

void start() { g_started = true; }

void request_tick() {
  if (!g_window || !g_tick_msg || config::get().disable_dispatch || config::get().disable_game) return;
  // One at a time: the game reads its messages once a frame, however many
  // frames are presented (frame generation). One that never arrived - its window
  // went away with it - is given up after a second.
  const LONG now = static_cast<LONG>(GetTickCount());
  if (InterlockedCompareExchange(&g_tick_sent, 1, 0) != 0) {
    if (static_cast<DWORD>(now - g_tick_at) < 1000) return;
  }
  g_tick_at = now;
  if (!PostMessageW(g_window, g_tick_msg, 0, 0)) InterlockedExchange(&g_tick_sent, 0);
}

bool message(HWND hwnd, UINT msg) {
  if (!g_tick_msg || msg != g_tick_msg) return false;
  InterlockedExchange(&g_tick_sent, 0);
  // Only on the window's own thread, and never inside another tick (a call into
  // the game that reads messages of its own).
  if (t_in_tick || GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId()) return true;
  t_in_tick = true;
  watch_tick(true);
  tick();
  watch_tick(false);
  t_in_tick = false;
  return true;
}

void set_game_window(HWND hwnd) {
  if (!hwnd || hwnd == g_window) return;
  g_window = hwnd;
  char cls[64] = "?";
  GetClassNameA(hwnd, cls, sizeof(cls));
  logf("dispatch: the game window is %p (class '%s', thread %lu)", static_cast<void*>(hwnd), cls,
       GetWindowThreadProcessId(hwnd, nullptr));
}

HWND game_window() { return g_window; }

Snapshot snapshot() {
  EnterCriticalSection(&g_snap_cs);
  Snapshot s = g_published;
  const DWORD at = g_published_time;
  LeaveCriticalSection(&g_snap_cs);
  s.age_ms = s.ticks ? GetTickCount() - at : 0;
  return s;
}

bool in_tick() { return t_in_tick; }

}  // namespace hrcc::dispatch
