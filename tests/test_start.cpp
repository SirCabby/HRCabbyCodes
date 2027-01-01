// The built DLL while the game starts, under Wine, outside the game:
//
//   x86_64-w64-mingw32-g++ -std=c++20 -O2 -static tests/test_start.cpp -luser32 -o test_start.exe
//   cp build/steam_api64.dll <dir>/; cp "$GAME_DIR/steam_api64.dll" <dir>/steam_api64_orig.dll
//   wine test_start.exe <dir>
//
// The engine sets its classes up in steps, on the game's thread: every class is
// registered, then each is given its functions and fields, then the default
// objects are made. The mod looks on from a thread of its own, at whatever step
// the engine happens to be. This program holds a small engine of the same shape
// and stops at each step for longer than the mod takes between two looks: it
// must never take a half-made engine for an unknown one (it did once, and stayed
// off until the game was started again), nor look for the game's classes before
// the game's thread is past making them.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>

namespace {

int g_failures = 0;
void check(bool ok, const char* what) {
  std::printf("%s    %s\n", ok ? "ok" : "FAIL", what);
  std::fflush(stdout);
  g_failures += !ok;
}

// --- the engine (its layout: src/ue.cpp) -----------------------------------------------
// The two globals the mod looks for are found in the exe's .data: not zero, or
// the compiler would put them elsewhere.
alignas(16) volatile uint64_t g_pool[8] = {1};
alignas(16) volatile uint64_t g_objects[8] = {1};

using Addr = uint8_t*;
template <typename T>
void put(Addr at, int offset, T v) { std::memcpy(at + offset, &v, sizeof(v)); }

Addr memory(size_t n) { return static_cast<Addr>(VirtualAlloc(nullptr, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); }
Addr g_heap = nullptr;
Addr take(size_t n) {
  const Addr at = g_heap;
  g_heap += (n + 15) & ~size_t{15};
  return at;
}

// Names: one block, its first two entries the engine's own first two.
Addr g_block = nullptr;
uint32_t g_used = 0;
std::map<std::string, uint32_t> g_names;
uint32_t name(const std::string& text) {
  if (const auto it = g_names.find(text); it != g_names.end()) return it->second;
  const uint32_t id = g_used / 2;
  put(g_block, static_cast<int>(g_used), static_cast<uint16_t>(text.size() << 6));
  std::memcpy(g_block + g_used + 2, text.data(), text.size());
  g_used = (g_used + 2 + static_cast<uint32_t>(text.size()) + 1) & ~1u;
  return g_names[text] = id;
}

// Objects: what is made is seen by the mod once `publish` has counted it in.
Addr g_chunk = nullptr;
int g_made = 0;
void* g_table[3] = {};  // every object's functions: a plain one, ProcessEvent
Addr object(Addr cls, const std::string& text, Addr outer, uint32_t flags = 0) {
  const Addr o = take(0x200);
  put(o, 0x0, reinterpret_cast<uint64_t>(g_table));
  put(o, 0x8, flags);
  put(o, 0xC, g_made);
  put(o, 0x10, cls);
  put(o, 0x18, name(text));
  put(o, 0x20, outer);
  put(g_chunk, g_made * 24, o);
  ++g_made;
  return o;
}
void publish() {
  MemoryBarrier();
  g_objects[4] = 131072u | static_cast<uint64_t>(g_made) << 32;  // room for so many, so many there
  g_objects[5] = 2u | uint64_t{1} << 32;                         // in chunks of 65,536
}

void field(Addr strukt, const char* text, const char* kind, int offset, int size) {
  const Addr f = take(0x100), type = take(16);
  put(type, 0, name(kind));
  put(f, 0x8, type);
  put(f, 0x18, *reinterpret_cast<Addr*>(strukt + 0x50));
  put(f, 0x20, name(text));
  put(f, 0x30, 1);
  put(f, 0x34, size);
  put(f, 0x38, uint64_t{0x80});
  put(f, 0x44, offset);
  put(strukt, 0x50, f);
}

Addr g_class = nullptr;  // the class of classes
std::map<std::string, Addr> g_packages, g_classes;
Addr package(const std::string& path) {
  Addr& p = g_packages[path];
  return p ? p : p = object(g_class, path, nullptr);
}
Addr make_class(const char* pack, const char* text, Addr super = nullptr, int size = 0x400) {
  const Addr c = object(g_class, text, package(pack));
  put(c, 0x40, super);
  put(c, 0x58, size);
  return g_classes[text] = c;
}
Addr function(Addr cls, const char* text, uint32_t flags, uint16_t params, void* body = nullptr) {
  const Addr f = object(g_class, text, cls);
  put(f, 0x28, *reinterpret_cast<Addr*>(cls + 0x48));
  put(f, 0xB0, flags);
  put(f, 0xB6, params);
  put(f, 0xD8, body);
  put(cls, 0x48, f);
  return f;
}

extern "C" void fake_process_event();
extern "C" void fake_is_open();
extern "C" void fake_plain();
asm(".text\n"
    "fake_process_event:\n testl $0x400, 0xB0(%rdx)\n testl $0x400000, 0xB0(%rdx)\n ret\n .fill 0x600, 1, 0xCC\n"
    "fake_is_open:\n movzbl 0x371(%rcx), %eax\n ret\n .fill 0x40, 1, 0xCC\n"
    "fake_plain:\n ret\n .fill 0x600, 1, 0xCC\n");

constexpr const char* kCore = "/Script/CoreUObject";
constexpr const char* kEngine = "/Script/Engine";
constexpr const char* kGame = "/Script/Project";

// Step 1: every class there is, by name only. (The core's own are whole.)
void register_classes() {
  g_heap = memory(4 << 20);
  g_block = memory(128 << 10);
  g_chunk = memory(65536 * 24);
  const Addr chunks = take(16);
  put(chunks, 0, g_chunk);
  g_table[0] = reinterpret_cast<void*>(&fake_plain);
  g_table[1] = reinterpret_cast<void*>(&fake_process_event);
  name("None");
  name("ByteProperty");

  g_class = object(nullptr, "Class", nullptr);
  put(g_class, 0x10, g_class);
  const Addr core = package(kCore);
  put(g_class, 0x20, core);
  const Addr root = make_class(kCore, "Object"), base = make_class(kCore, "Field", root), strukt = make_class(kCore, "Struct", base);
  put(g_class, 0x40, strukt);
  object(root, "Default__Object", core, 0x10);
  const Addr vector = make_class(kCore, "Vector", nullptr, 24), guid = make_class(kCore, "Guid", nullptr, 16);
  for (int i = 0; i < 3; ++i) field(vector, i == 0 ? "X" : i == 1 ? "Y" : "Z", "DoubleProperty", i * 8, 8);
  for (int i = 0; i < 4; ++i) field(guid, i == 0 ? "A" : i == 1 ? "B" : i == 2 ? "C" : "D", "IntProperty", i * 4, 4);
  for (const char* c : {"KismetMathLibrary", "GameEngine", "GameInstance", "LocalPlayer", "PlayerController", "GameViewportClient", "World"})
    make_class(kEngine, c, root);
  for (const char* c : {"CoreGameState", "DifficultySubsystem", "PlayerCharacter", "InfernoHUD", "HostWidget", "ItemManager", "Item", "ItemInfoBase"})
    make_class(kGame, c, root);
  while (g_made < 1200) object(root, "Filler", core);

  g_pool[1] = static_cast<uint64_t>(g_used) << 32;  // the block in use, and how much of it
  g_pool[2] = reinterpret_cast<uint64_t>(g_block);
  g_objects[2] = reinterpret_cast<uint64_t>(chunks);
  publish();
}

// Step 2: their functions and fields.
void build_classes() {
  const Addr add = function(g_classes["KismetMathLibrary"], "Add_IntInt", 0x2000 | 0x400, 12);
  field(add, "A", "IntProperty", 0, 4);
  field(add, "B", "IntProperty", 4, 4);
  field(add, "ReturnValue", "IntProperty", 8, 4);
  const auto objects = [](const char* cls, std::initializer_list<const char*> fields) {
    int at = 0x100;
    for (const char* f : fields) field(g_classes[cls], f, "ObjectProperty", at += 8, 8);
  };
  objects("GameEngine", {"GameInstance", "GameViewport"});
  objects("LocalPlayer", {"PlayerController"});
  objects("PlayerController", {"AcknowledgedPawn", "MyHUD"});
  objects("GameViewportClient", {"World"});
  objects("World", {"GameState"});
  objects("CoreGameState", {"ItemManagerReference"});
  objects("InfernoHUD", {"MainMenuScreenWidget", "PauseMenuScreenWidget"});
  field(g_classes["GameInstance"], "LocalPlayers", "ArrayProperty", 0x100, 16);
  field(g_classes["DifficultySubsystem"], "CurrentDifficulty", "ByteProperty", 0x100, 1);
  function(g_classes["HostWidget"], "IsOpen", 0x400, 1, reinterpret_cast<void*>(&fake_is_open));
  publish();
}

// Step 3: the default objects, the engine's own first.
void make_defaults() {
  object(g_classes["KismetMathLibrary"], "Default__KismetMathLibrary", package(kEngine), 0x10);
  publish();
}

// --- the mod's log ----------------------------------------------------------------------
std::string g_log;  // its path
std::string log_text() {
  std::string text;
  const HANDLE f = CreateFileA(g_log.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return text;
  char buf[4096];
  for (DWORD n = 0; ReadFile(f, buf, sizeof(buf), &n, nullptr) && n;) text.append(buf, n);
  CloseHandle(f);
  return text;
}
bool logged(const char* what) { return log_text().find(what) != std::string::npos; }
bool before(const char* a, const char* b) {
  const std::string text = log_text();
  return text.find(a) < text.find(b) && text.find(b) != std::string::npos;
}

constexpr const char* kFound = "ue: names at";
constexpr const char* kTicks = "the game's window ticks the mod";
constexpr const char* kKnown = "game: its classes are known";
constexpr DWORD kLooks = 1300;  // several of the mod's (every 300 and 500 ms)

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: test_start.exe <dir with steam_api64.dll and steam_api64_orig.dll>\n");
    return 2;
  }
  const std::string dir = argv[1];
  g_log = dir + "\\HRCabbyCodes.log";
  DeleteFileA(g_log.c_str());
  // No panel here: the mod asks for its ticks itself.
  if (FILE* ini = std::fopen((dir + "\\HRCabbyCodes.ini").c_str(), "w")) {
    std::fputs("Disable = overlay\n", ini);
    std::fclose(ini);
  }
  WNDCLASSA wc{};
  wc.lpfnWndProc = DefWindowProcA;
  wc.hInstance = GetModuleHandleA(nullptr);
  wc.lpszClassName = "UnrealWindow";
  RegisterClassA(&wc);
  const HWND window = CreateWindowA("UnrealWindow", "start", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 640, 360, nullptr, nullptr,
                                    wc.hInstance, nullptr);
  SetCurrentDirectoryA(dir.c_str());
  if (!window || !LoadLibraryA((dir + "\\steam_api64.dll").c_str())) {
    std::printf("the window or the DLL is not there (error %lu)\n", GetLastError());
    return 1;
  }

  // From here on this thread is the game's: it reads no messages until it is told to.
  Sleep(700);
  check(logged("waiting for the engine") && !logged("ERROR"), "no engine yet: it waits");
  register_classes();
  Sleep(kLooks);
  check(!logged("ERROR") && !logged(kFound), "the classes are registered, their functions not made: it goes on waiting");
  build_classes();
  Sleep(kLooks);
  check(!logged("ERROR") && !logged(kFound), "the functions and fields are made, the default objects not: it goes on waiting");
  make_defaults();
  Sleep(kLooks);
  check(!logged("ERROR") && logged(kFound), "the default objects are being made: the engine is known");
  check(!logged(kKnown), "the game's thread is still at it: the game's classes are not looked for");
  const DWORD start = GetTickCount();
  while (GetTickCount() - start < 1500) {
    MSG msg;
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
    Sleep(5);
  }
  check(logged(kTicks), "the game's thread reads its messages: it ticks the mod");
  check(before(kTicks, kKnown), "after a tick, and not before, the game's classes are looked for, and found");
  if (g_failures) std::printf("--- the mod's log\n%s", log_text().c_str());
  std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "passed", g_failures);
  std::fflush(stdout);
  TerminateProcess(GetCurrentProcess(), g_failures ? 1 : 0);  // (the mod's thread runs for as long as the process does)
}
