#pragma once

#include <windows.h>

#include "game.h"

// The game tick. Everything of the mod's that touches the game runs on the
// game's own thread, the one its window belongs to: each presented frame asks
// for a tick, which is one message posted to the window, and the mod's window
// procedure runs it when the game reads its messages - at the start of a frame,
// where the game itself answers a click. No function of the game's is hooked
// for it. The panel (drawn on the render thread) only flips atomics and posts
// requests; the tick applies them.
namespace hrcc::dispatch {

void init();                      // from DllMain: the lock
void start();                     // from the mod thread: the game's side is all looked up, the ticks may use it
void request_tick();              // from Present: one tick, unless one is on its way to the window already
bool message(HWND hwnd, UINT msg);  // from the window procedure: true when it was the tick's message
void set_game_window(HWND hwnd);  // the swap chain's window (overlay), or found by the mod thread
HWND game_window();

struct Snapshot {
  bool ticking = false;     // the game's thread runs the mod's tick
  bool game_ready = false;  // the engine's objects and the game's classes are known (start())
  game::Run run;            // where the game is (game.h)
  bool show_panel = false;  // the visibility rule, evaluated in the tick
  unsigned long thread = 0; // the thread the last tick ran on
  unsigned long long ticks = 0;
  unsigned long age_ms = 0; // since the last tick (filled in by snapshot())
};
Snapshot snapshot();
bool in_tick();  // the calling thread is inside the tick

}  // namespace hrcc::dispatch
