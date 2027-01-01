#pragma once

namespace hrcc {

// Install a last-resort exception filter that records where a fatal fault
// happened, and in which module. Injected mods are the usual suspect for
// crashes, so it needs to be possible to tell from the log whether the fault
// is in this DLL or somewhere else entirely.
void install_crash_logger();

// The game's own SetUnhandledExceptionFilter import is pointed at this (from
// DllMain): the game then sets the filter we chain to, and ours stays on top.
void* crash_filter_hook();
void* crash_real_set_filter();  // what that import held before

// Main thread, about once a second: put our filter back on top if something
// replaced it without going through the game's import.
void reassert_crash_filter();

// The game's thread goes into the mod's tick, and out of it. The engine's threads
// catch what crashes them themselves, before any top-level filter is asked; so a
// hard fault in the tick is written out as it happens, with the call into the game
// under way (watch_call: its class and name, and null once it is back).
void watch_tick(bool on);
void watch_call(const char* cls, const char* name);

// "module+0xRVA" for an address, for log lines.
void describe_address(const void* addr, char* out, unsigned n);

}  // namespace hrcc
