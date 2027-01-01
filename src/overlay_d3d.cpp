// The swap chain hooks and the two renderers.
//
// The game's swap chains are taken as they are made. The exe's ways to a DXGI
// factory - its CreateDXGIFactory imports, and the CreateDXGIFactory2 it asks
// GetProcAddress for - are hooked from DllMain; the factory class's creation
// calls are hooked in turn; and a swap chain made for the engine's window is
// given a vtable of its own with the mod's Present in it. Frame generation and
// upscaler layers (Streamline, FSR, XeSS) sit between the game and DXGI and
// make the real swap chain through the same factory, so what is adopted is
// always the one that puts frames on screen. When the game makes a new one for
// its window (frame generation switched, a new display mode), the panel moves
// to it.
//
// Each Present draws the panel with the DX11 or the DX12 backend, into the back
// buffer about to be shown, on the thread that presents. A D3D12 swap chain
// comes with the command queue it was made with; that is the queue the panel's
// commands go to.
//
// Should no adopted swap chain present the game's window, a throwaway D3D11
// swap chain gives the class's vtable and that is hooked instead (install()).
// The queue is then found where a swap chain keeps it: a throwaway D3D12 swap
// chain shows the place, directly or one pointer deeper (a wrapped swap chain,
// as DXVK's around vkd3d-proton's).
//
// d3d11, d3d12, dxgi and d3dcompiler are all loaded at run time: the proxy
// imports none of them, so a system without one still starts the game.

#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vector>

#include "overlay.h"

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_dx12.h"
#include "backends/imgui_impl_win32.h"
#include "config.h"
#include "crash.h"
#include "dispatch.h"
#include "log.h"
#include "mem.h"
#include "stamp.h"

// The ImGui backends compile their two shaders with D3DCompile. This stands in
// for d3dcompiler's export so the proxy does not import the DLL: it is loaded
// the first time a backend asks, and a system without it only loses the panel.
extern "C" HRESULT WINAPI D3DCompile(const void* data, SIZE_T data_size, const char* filename,
                                     const D3D_SHADER_MACRO* defines, ID3DInclude* include, const char* entrypoint,
                                     const char* target, UINT sflags, UINT eflags, ID3DBlob** shader,
                                     ID3DBlob** error_messages) {
  static pD3DCompile fn = nullptr;
  static bool tried = false;
  if (!tried) {
    tried = true;
    for (const char* name : {"d3dcompiler_47.dll", "d3dcompiler_46.dll", "d3dcompiler_43.dll"}) {
      HMODULE m = LoadLibraryA(name);
      if (!m) continue;
      fn = reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile"));
      if (fn) {
        hrcc::logf("overlay: shaders compiled with %s", name);
        break;
      }
    }
    if (!fn) hrcc::logf("ERROR: overlay: no d3dcompiler_4x.dll - the panel cannot be drawn");
  }
  return fn ? fn(data, data_size, filename, defines, include, entrypoint, target, sflags, eflags, shader, error_messages)
            : E_FAIL;
}

// The DX12 backend asks DXGI whether tearing is supported; the same stand-in
// keeps dxgi.dll out of the proxy's import table (the game has it loaded anyway).
extern "C" HRESULT WINAPI CreateDXGIFactory1(REFIID riid, void** factory) {
  using Fn = HRESULT(WINAPI*)(REFIID, void**);
  static Fn fn = []() -> Fn {
    HMODULE m = LoadLibraryA("dxgi.dll");
    return m ? reinterpret_cast<Fn>(GetProcAddress(m, "CreateDXGIFactory1")) : nullptr;
  }();
  return fn ? fn(riid, factory) : E_FAIL;
}

// What the class's vtable slots point at when the fallback hooks them: an entry
// that opens the way Windows' own code does, then jumps to the hook with every
// register and the stack untouched. The Steam overlay hooks a swap chain on
// Windows by patching the start of the function each slot points to - ours, once
// the class is hooked - and its decoder does not know everything mingw emits: a
// function it cannot decode is hooked anyway, with a null original, and the next
// frame calls address 0. dxgi's own Present opens with `mov [rsp+10h],rbx;
// mov [rsp+18h],rsi`, stores into the home space the callee owns; three of those
// make 15 bytes it can move, enough for any detour, and the jump after them is
// never decoded.
#define HRCC_DETOURABLE(name)                                            \
  extern "C" {                                                           \
  void* hrcc_##name##_target = nullptr;                                 \
  void hrcc_##name##_entry();                                           \
  }                                                                      \
  asm(".text\n"                                                          \
      ".p2align 4\n"                                                     \
      ".globl hrcc_" #name "_entry\n"                                   \
      "hrcc_" #name "_entry:\n"                                         \
      "\tmovq %rbx, 16(%rsp)\n"                                          \
      "\tmovq %rsi, 24(%rsp)\n"                                          \
      "\tmovq %rdi, 32(%rsp)\n"                                          \
      "\tjmp *hrcc_" #name "_target(%rip)\n");
HRCC_DETOURABLE(present)
HRCC_DETOURABLE(resize)
HRCC_DETOURABLE(present1)
HRCC_DETOURABLE(resize1)
#undef HRCC_DETOURABLE

namespace hrcc::overlay::d3d {
namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*,
                                                     IUnknown* const*);
using SetColorSpace1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE);

PresentFn g_orig_present = nullptr;
Present1Fn g_orig_present1 = nullptr;
ResizeBuffersFn g_orig_resize = nullptr;
ResizeBuffers1Fn g_orig_resize1 = nullptr;
uintptr_t g_vt = 0;  // the swap chain class's vtable, patched

enum class Api { Unknown, D3D11, D3D12, Other };
IDXGISwapChain* g_sc = nullptr;  // the swap chain the panel is drawn into
HWND g_sc_window = nullptr;      // its window
DWORD g_sc_at = 0;               // when it last presented (stamp.h)
Api g_api = Api::Unknown;
thread_local int t_depth = 0;
thread_local int t_calls = 0;  // calls on to a swap chain's own function under way on this thread (see original())

mem::Range g_self{};      // the mod's own image

volatile LONG g_presents = 0;
int g_rate_logs = 0;

// --- DX12 queue discovery (mod thread) ------------------------------------------------------
volatile LONG g_need_queue = 0;      // Present saw a D3D12 swap chain
volatile LONG g_queue_known = 0;     // the offsets below are set
volatile LONG g_queue_failed = 0;
int g_q_outer = -1;                  // -1: the queue pointer is in the swap chain itself
int g_q_inner = -1;
uintptr_t g_queue_vt = 0;            // what a real ID3D12CommandQueue's vtable is

// --- the game's own objects, each given a vtable of its own ------------------------------------
// The panel needs the game's Present. A function of the mod's in DXGI's class
// vtable would sit where the Steam overlay looks: on Windows the overlay hooks
// every new swap chain by writing a jump into whatever function each vtable
// slot points to, and keeps ONE saved original for its Present hook. With the
// first swap chain's slot on Windows' own Present and the second's on the mod's
// function, its saved original leads into the mod, whose own way on is Windows'
// Present - by then the overlay's hook: a circle, and a stack overflow within a
// second. So the class vtable is left alone (but for the fallback): each swap
// chain of the game's gets a private copy of its vtable with the mod's functions
// in it, and its own vtable pointer moved to the copy. No vtable another hooker
// reads ever holds a function of the mod's, and the mod calls on to the class's
// own functions, hooked in place by the overlay or not.
//
// The factory is not given a copy: an implementation that checks an object's
// vtable pointer against its own (Wine's dxgi asserts on it as the factory makes
// a swap chain) would refuse it. Its class vtable is hooked in place, which the
// overlay never does to a factory.
//
// Only the game's swap chains. A tool that finds the game's Present through a
// throwaway swap chain of its own makes it with a factory of the same class - so
// through the calls hooked here - and expects DXGI's class vtable in it, which
// the game's swap chain shares. Adopted, the throwaway would have a copy of its
// own, the tool's hook would go into the copy, and the game's frames would never
// reach it. So a swap chain made for no window, or for one that is not the
// engine's, keeps its class's vtable (game_window), and the hooks call on through
// the class's vtable as it is at the time (original()).
//
// A tool can also be in the class's vtable BEFORE the game's swap chain is
// adopted, and find its own originals by the vtable an object has. From the copy
// it would find nothing and call address 0. So a call on to a function another
// tool had in the class's vtable when the swap chain was adopted goes with the
// object back on the class's vtable (AsGiven), and the copy's other slots that
// hold such functions get one of the mod's that does the same (hk_foreign).
// Anything else - DXGI's own functions, a wrapper's, a hook put into the class
// after the adoption - is called with the object as it is.
//
// The slots of IDXGISwapChain3's vtable an adopted swap chain's copy has the
// mod's functions in.
constexpr int kPresent = 8, kResizeBuffers = 13, kPresent1 = 22, kSetColorSpace1 = 38, kResizeBuffers1 = 39;
constexpr int kHookedSlots[] = {kPresent, kResizeBuffers, kPresent1, kSetColorSpace1, kResizeBuffers1};
constexpr int kHooked = sizeof(kHookedSlots) / sizeof(kHookedSlots[0]);
constexpr int kSwapChain4Slots = 41;  // IDXGISwapChain4's: the most an adopted swap chain is taken as
int hooked_index(int slot) {
  for (int i = 0; i < kHooked; ++i)
    if (kHookedSlots[i] == slot) return i;
  return -1;
}
struct Owned {
  void* obj = nullptr;                  // the object; stale once the game frees it (a new one at the address is adopted afresh)
  void** orig = nullptr;                // the class's vtable: what the hooks call on to
  void** copy = nullptr;                // the object's own; never freed (the object may outlive what the mod knows)
  int slots = 0;                        // copied - more than the interface has, see adopt_chain
  int iface = 0;                        // what the object is known to be: 18, 29, 40 or 41 (IDXGISwapChain..4)
  ID3D12CommandQueue* queue = nullptr;  // a D3D12 swap chain's, as the game made it (no reference held)
  int color_space = -1;                 // the last SetColorSpace1 that took (DXGI_COLOR_SPACE_TYPE), -1 none yet
  void* given[kSwapChain4Slots] = {};   // what the class had in each slot when the swap chain was adopted
  unsigned long long foreign = 0;       // by slot: another tool's function there then (see above)
  int lent = 0;                         // AsGivens under way: the object on the class's vtable for a call on
};
// A factory class's vtable, hooked in place: what its slots held.
struct FactoryVtable {
  void** vt = nullptr;
  int slots = 0;
  void* orig[32] = {};  // by slot, for the slots hooked
};
constexpr int kChainsMax = 64, kFactoriesMax = 16;
Owned g_chains[kChainsMax];
FactoryVtable g_factories[kFactoriesMax];
int g_n_factories = 0, g_n_chains = 0;
CRITICAL_SECTION g_owned_cs;
bool g_owned_cs_ready = false;
bool g_adopting = false;  // the import hooks are in

// The DXGI wrappers a player may have beside the exe - ReShade, Special K,
// OptiScaler, each a dxgi.dll in the game's folder - hand the game proxy
// objects of their own around DXGI's: a whole IDXGISwapChain4 in all three
// (41 slots), and each answers QueryInterface with an IID of its own (ReShade's
// IID_UnwrappedObject and Special K's IID_IUnwrappedDXGISwapChain for the
// object inside, OptiScaler's __uuidof(WrappedIDXGISwapChain4) for itself; all
// add the reference they should). Two rules follow:
//  - Never ask a proxy which swap chain interfaces it has. Special K's
//    QueryInterface for a higher one than the proxy was made with promotes the
//    inner object and hands the proxy back WITHOUT adding a reference
//    (IWrapDXGISwapChain::QueryInterface), so the Release that pairs with it
//    destroys the proxy and the swap chain under the game. A proxy is known by
//    its IID and taken as IDXGISwapChain4; DXGI's own object may be asked
//    (dxgi.dll counts right); anything else is sized by what made it and what
//    it is for (a D3D12 swap chain is IDXGISwapChain3 or the game could not use
//    it), and never asked.
//  - Copy more of the vtable than the interface has. OptiScaler's proxy has a
//    virtual destructor, which MSVC puts in the slot after the interface's 41;
//    its Release at zero does `delete this` through the object's vtable
//    pointer - the copy - and a copy of 41 slots would end in whatever the heap
//    holds next. So the copy is 64 slots (what the read allows), the extra ones
//    the class's own bytes, for its own use; the mod touches only those it hooks.
constexpr GUID kUnwrappedReShade = {0x7f2c9a11, 0x3b4e, 0x4d6a, {0x81, 0x2f, 0x5e, 0x9c, 0xd3, 0x7a, 0x1b, 0x42}};
constexpr GUID kUnwrappedSpecialK = {0xe8a33b4a, 0x1405, 0x424c, {0xae, 0x88, 0x0d, 0x3e, 0x9d, 0x46, 0xc9, 0x14}};
constexpr GUID kOptiScalerSwapChain = {0x3af622a3, 0x82d0, 0x49cd, {0x99, 0x4f, 0xcc, 0xe0, 0x51, 0x22, 0xc2, 0x22}};
constexpr int kCopySlots = 64;

// The wrapper an object is a proxy of, or null for none known. (Special K's
// proxy forwards an IID it does not know to the object inside, so its IID is
// tried first: a ReShade proxy inside one would answer ReShade's.)
const char* wrapper_of(IUnknown* obj) {
  struct {
    const GUID* iid;
    const char* name;
  } const known[] = {{&kUnwrappedSpecialK, "Special K"}, {&kUnwrappedReShade, "ReShade"}, {&kOptiScalerSwapChain, "OptiScaler"}};
  for (const auto& k : known) {
    IUnknown* inner = nullptr;
    if (SUCCEEDED(obj->QueryInterface(*k.iid, reinterpret_cast<void**>(&inner))) && inner) {
      inner->Release();
      return k.name;
    }
  }
  return nullptr;
}

HMODULE module_of(const void* p) {
  HMODULE m = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     static_cast<LPCSTR>(p), &m);
  return m;
}

// Whether a module is Windows' own dxgi.dll (or Proton's, in the same place) -
// told by its file, not by loading it: OptiScaler, loaded as the game's
// dxgi.dll, answers every LoadLibrary of a dxgi.dll - System32's by its full
// path included - with itself.
bool is_windows_dxgi(HMODULE m) {
  wchar_t path[MAX_PATH], own[MAX_PATH];
  const UINT n = GetSystemDirectoryW(own, MAX_PATH);
  if (!m || !n || n + 10 >= MAX_PATH || !GetModuleFileNameW(m, path, MAX_PATH)) return false;
  lstrcatW(own, L"\\dxgi.dll");
  return lstrcmpiW(path, own) == 0;
}

// Whether a swap chain made for this window is the game's: one of the engine's
// own windows in this process (its class is "UnrealWindow"). Not the throwaway
// ones of other tools, made for composition - no window at all -, for a hidden
// window of their own or for the desktop's.
bool game_window(HWND w) {
  DWORD pid = 0;
  char cls[32] = {};
  return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId() && GetClassNameA(w, cls, sizeof(cls)) &&
         std::strcmp(cls, "UnrealWindow") == 0;
}
struct OwnedLock {
  OwnedLock() { EnterCriticalSection(&g_owned_cs); }
  ~OwnedLock() { LeaveCriticalSection(&g_owned_cs); }
};

Owned* find_owned(Owned* list, int n, const void* obj) {  // under g_owned_cs
  for (int i = 0; i < n; ++i)
    if (list[i].obj == obj) return &list[i];
  return nullptr;
}

// The swap chain's entry, by value (the render thread reads it every frame).
Owned chain_of(const void* sc) {
  Owned none;
  if (!g_owned_cs_ready) return none;
  OwnedLock lock;
  const Owned* o = find_owned(g_chains, g_n_chains, sc);
  return o ? *o : none;
}

HWND make_dummy_window() {
  return CreateWindowExA(0, "STATIC", "HRCabbyCodes dummy", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
                         GetModuleHandleA(nullptr), nullptr);
}

void find_queue_offsets() {
  HMODULE d3d12 = LoadLibraryA("d3d12.dll");
  HMODULE dxgi = LoadLibraryA("dxgi.dll");
  auto create_device = d3d12 ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
  using CreateFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);
  auto create_factory = dxgi ? reinterpret_cast<CreateFactory1Fn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
  if (!create_device || !create_factory) {
    logf("ERROR: dx12: D3D12CreateDevice/CreateDXGIFactory1 not found - no panel under DX12");
    InterlockedExchange(&g_queue_failed, 1);
    return;
  }
  ID3D12Device* dev = nullptr;
  ID3D12CommandQueue* queue = nullptr;
  IDXGIFactory2* factory = nullptr;
  IDXGISwapChain1* sc = nullptr;
  HWND wnd = make_dummy_window();
  D3D12_COMMAND_QUEUE_DESC qd{};
  qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  DXGI_SWAP_CHAIN_DESC1 sd{};
  sd.Width = 64;
  sd.Height = 64;
  sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sd.SampleDesc.Count = 1;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.BufferCount = 2;
  sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  bool ok = wnd && SUCCEEDED(create_device(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev))) &&
            SUCCEEDED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) &&
            SUCCEEDED(create_factory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory))) &&
            SUCCEEDED(factory->CreateSwapChainForHwnd(queue, wnd, &sd, nullptr, nullptr, &sc));
  if (ok) {
    const uintptr_t q = reinterpret_cast<uintptr_t>(queue);
    const uintptr_t s = reinterpret_cast<uintptr_t>(sc);
    for (int i = 0; i < 512 * 8 && g_q_inner < 0; i += 8)
      if (mem::readable(s + i, 8) && mem::read<uintptr_t>(s + i) == q) g_q_inner = i;
    for (int base = 0; base < 512 * 8 && g_q_inner < 0; base += 8) {
      const uintptr_t inner = mem::readable(s + base, 8) ? mem::read<uintptr_t>(s + base) : 0;
      if (!mem::plausible(inner) || !mem::readable(inner, 8)) continue;
      for (int i = 0; i < 512 * 8; i += 8) {
        if (!mem::readable(inner + i, 8)) break;
        if (mem::read<uintptr_t>(inner + i) == q) {
          g_q_outer = base;
          g_q_inner = i;
          break;
        }
      }
    }
    g_queue_vt = mem::read<uintptr_t>(q);
  }
  if (sc) sc->Release();
  if (factory) factory->Release();
  if (queue) queue->Release();
  if (dev) dev->Release();
  if (wnd) DestroyWindow(wnd);
  if (!ok || g_q_inner < 0) {
    logf("ERROR: dx12: %s - no panel under DX12", ok ? "the queue pointer was not found in a swap chain" : "the dummy D3D12 swap chain could not be made");
    InterlockedExchange(&g_queue_failed, 1);
    return;
  }
  if (g_q_outer < 0) logf("dx12: a swap chain keeps its command queue at +0x%X", g_q_inner);
  else logf("dx12: a swap chain keeps its command queue at [+0x%X]+0x%X (a wrapped swap chain - Proton)", g_q_outer, g_q_inner);
  InterlockedExchange(&g_queue_known, 1);
}

ID3D12CommandQueue* queue_of(IDXGISwapChain* sc) {
  if (ID3D12CommandQueue* q = chain_of(sc).queue) return q;  // the game handed it over as it made the swap chain
  if (!g_queue_known) {
    if (!g_queue_failed && !InterlockedExchange(&g_need_queue, 1))
      logf("dx12: the game presents through Direct3D 12 - looking for its command queue");
    return nullptr;
  }
  uintptr_t base = reinterpret_cast<uintptr_t>(sc);
  if (g_q_outer >= 0) base = mem::read_ptr(base + g_q_outer);
  const uintptr_t q = base ? mem::read_ptr(base + g_q_inner) : 0;
  if (!q || mem::read_ptr(q) != g_queue_vt) return nullptr;
  return reinterpret_cast<ID3D12CommandQueue*>(q);
}

// --- the panel's colours on an HDR swap chain -------------------------------------------------------
// ImGui's colours are sRGB, which is what an SDR back buffer takes as it is. An
// HDR one takes absolute light: PQ-coded BT.2020 (HDR10), or linear light with
// 1.0 at 80 nits (scRGB, a float back buffer). Written there unchanged, the
// panel would glare or wash out, so the vertices' colours are converted first,
// white at a comfortable brightness. (The font's texture is white with alpha:
// the vertex colour is the whole colour.)
enum class Output { Sdr, Hdr10, ScRgb };
constexpr double kPaperWhiteNits = 200.0;

Output output_of(DXGI_FORMAT format, int color_space) {
  if (color_space == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) return Output::Hdr10;
  if (format == DXGI_FORMAT_R16G16B16A16_FLOAT &&
      (color_space < 0 || color_space == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))
    return Output::ScRgb;
  return Output::Sdr;
}

ImU32 convert_color(ImU32 c, Output out) {
  const auto linear = [](unsigned v) {
    const double x = v / 255.0;
    return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
  };
  const double r = linear((c >> IM_COL32_R_SHIFT) & 0xFF), g = linear((c >> IM_COL32_G_SHIFT) & 0xFF),
               b = linear((c >> IM_COL32_B_SHIFT) & 0xFF);
  double o[3];
  if (out == Output::ScRgb) {
    o[0] = r, o[1] = g, o[2] = b;  // (an 8-bit vertex colour ends at 1.0: 80 nits)
  } else {
    // BT.709 to BT.2020, then the PQ curve (SMPTE ST 2084).
    const double w[3] = {0.627404 * r + 0.329283 * g + 0.043313 * b, 0.069097 * r + 0.919540 * g + 0.011362 * b,
                         0.016391 * r + 0.088013 * g + 0.895595 * b};
    for (int i = 0; i < 3; ++i) {
      const double y = std::pow(w[i] * kPaperWhiteNits / 10000.0, 0.1593017578125);
      o[i] = std::pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
    }
  }
  const auto byte = [](double v) { return static_cast<ImU32>(v <= 0.0 ? 0 : v >= 1.0 ? 255 : v * 255.0 + 0.5); };
  return (c & IM_COL32_A_MASK) | byte(o[0]) << IM_COL32_R_SHIFT | byte(o[1]) << IM_COL32_G_SHIFT |
         byte(o[2]) << IM_COL32_B_SHIFT;
}

void convert_colors(ImDrawData* data, Output out) {
  if (out == Output::Sdr || !data) return;
  // A panel has a few dozen colours over thousands of vertices.
  struct Seen {
    ImU32 from = 0, to = 0;
    bool set = false;
  };
  static Seen seen[256];
  static Output seen_for = Output::Sdr;
  if (seen_for != out) {
    std::fill(std::begin(seen), std::end(seen), Seen{});
    seen_for = out;
  }
  for (ImDrawList* list : data->CmdLists)
    for (ImDrawVert& v : list->VtxBuffer) {
      Seen& s = seen[(v.col * 2654435761u) >> 24];
      if (!s.set || s.from != v.col) s = Seen{v.col, convert_color(v.col, out), true};
      v.col = s.to;
    }
}

void log_output(Output out, DXGI_FORMAT format, int color_space) {
  static int last = -1;
  if (last == static_cast<int>(out)) return;
  last = static_cast<int>(out);
  logf("overlay: the panel is drawn for %s (format %d, colour space %d)",
       out == Output::Hdr10 ? "HDR10" : out == Output::ScRgb ? "scRGB (HDR)" : "SDR", format, color_space);
}

// The panel is laid out in the window's pixels, where the pointer is. A back
// buffer of another size is stretched over the window as it is shown, so what is
// drawn into it is drawn to that scale.
void new_frame(const DXGI_SWAP_CHAIN_DESC& sd) {
  ImGui_ImplWin32_NewFrame();
  ImGuiIO& io = ImGui::GetIO();
  const float w = static_cast<float>(sd.BufferDesc.Width), h = static_cast<float>(sd.BufferDesc.Height);
  const bool known = w > 0 && h > 0 && io.DisplaySize.x > 0 && io.DisplaySize.y > 0;
  io.DisplayFramebufferScale = known ? ImVec2(w / io.DisplaySize.x, h / io.DisplaySize.y) : ImVec2(1.0f, 1.0f);
  ImGui::NewFrame();
}

// --- DX11 -----------------------------------------------------------------------------------------
struct Dx11 {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  bool init = false;
} g11;
int g_renderer_failures = 0;  // starts that failed: after a few the panel is given up
constexpr int kMaxFailures = 5;

void dx11_shutdown() {
  if (g11.init) ImGui_ImplDX11_Shutdown();
  if (g11.ctx) g11.ctx->Release();
  if (g11.dev) g11.dev->Release();
  g11 = Dx11{};
}

bool dx11_ready(IDXGISwapChain* sc) {
  ID3D11Device* dev = nullptr;
  if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev) return false;
  if (g11.init && g11.dev == dev) {
    dev->Release();
    return true;
  }
  dx11_shutdown();
  g11.dev = dev;  // the reference GetDevice gave
  dev->GetImmediateContext(&g11.ctx);
  if (!ImGui_ImplDX11_Init(g11.dev, g11.ctx)) {
    logf("ERROR: dx11: ImGui's DX11 backend did not start");
    ++g_renderer_failures;
    dx11_shutdown();
    return false;
  }
  g11.init = true;
  logf("dx11: panel renderer ready (device %p)", static_cast<void*>(g11.dev));
  return true;
}

void dx11_frame(IDXGISwapChain* sc, const DXGI_SWAP_CHAIN_DESC& sd) {
  if (g_renderer_failures >= kMaxFailures || !dx11_ready(sc)) return;
  // The back buffer's view lives for this frame only: a reference kept on it
  // would hold up a resize, or the next swap chain for the window.
  ID3D11Texture2D* back = nullptr;
  if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back) return;
  D3D11_TEXTURE2D_DESC td{};
  back->GetDesc(&td);
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rd.Format = td.Format;
  rd.ViewDimension = td.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
  ID3D11RenderTargetView* rtv = nullptr;
  const HRESULT hr = g11.dev->CreateRenderTargetView(back, &rd, &rtv);
  back->Release();
  if (FAILED(hr) || !rtv) {
    if (++g_renderer_failures == kMaxFailures)
      logf("ERROR: dx11: no render target for the back buffer (format %d, hr 0x%08lX) - no panel", td.Format,
           static_cast<unsigned long>(hr));
    return;
  }
  const int color_space = chain_of(sc).color_space;
  const Output out = output_of(td.Format, color_space);
  log_output(out, td.Format, color_space);
  ImGui_ImplDX11_NewFrame();
  new_frame(sd);
  draw_panel();
  ImGui::Render();
  convert_colors(ImGui::GetDrawData(), out);
  ID3D11RenderTargetView* old_rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
  ID3D11DepthStencilView* old_dsv = nullptr;
  g11.ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtv, &old_dsv);
  g11.ctx->OMSetRenderTargets(1, &rtv, nullptr);
  ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
  g11.ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtv, old_dsv);
  for (auto* r : old_rtv)
    if (r) r->Release();
  if (old_dsv) old_dsv->Release();
  rtv->Release();
}

// --- DX12 -----------------------------------------------------------------------------------------
struct Frame {
  ID3D12CommandAllocator* alloc = nullptr;
  D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
  UINT64 fence = 0;
};
struct Dx12 {
  ID3D12Device* dev = nullptr;
  ID3D12CommandQueue* queue = nullptr;  // referenced while the renderer lives on it
  ID3D12DescriptorHeap* rtv_heap = nullptr;
  ID3D12DescriptorHeap* srv_heap = nullptr;
  ID3D12GraphicsCommandList* list = nullptr;
  ID3D12Fence* fence = nullptr;
  HANDLE event = nullptr;
  UINT64 fence_value = 0;
  std::vector<Frame> frames;  // one per back buffer
  UINT srv_step = 0;
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  bool init = false;  // ImGui's backend is up
  std::vector<int> srv_free;
} g12;
constexpr int kSrvDescriptors = 64;

void srv_alloc(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
  if (g12.srv_free.empty()) {
    logf("ERROR: dx12: the panel ran out of texture descriptors");
    cpu->ptr = 0;
    gpu->ptr = 0;
    return;
  }
  const int i = g12.srv_free.back();
  g12.srv_free.pop_back();
  cpu->ptr = g12.srv_heap->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(i) * g12.srv_step;
  gpu->ptr = g12.srv_heap->GetGPUDescriptorHandleForHeapStart().ptr + static_cast<UINT64>(i) * g12.srv_step;
}

void srv_free(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
  const SIZE_T start = g12.srv_heap->GetCPUDescriptorHandleForHeapStart().ptr;
  if (cpu.ptr >= start && g12.srv_step) g12.srv_free.push_back(static_cast<int>((cpu.ptr - start) / g12.srv_step));
}

// Until the GPU is done with everything the panel gave it.
void dx12_wait_idle() {
  if (!g12.queue || !g12.fence) return;
  const UINT64 v = ++g12.fence_value;
  if (FAILED(g12.queue->Signal(g12.fence, v))) return;
  if (g12.fence->GetCompletedValue() < v && SUCCEEDED(g12.fence->SetEventOnCompletion(v, g12.event)))
    WaitForSingleObject(g12.event, 2000);
}

void dx12_shutdown() {
  dx12_wait_idle();
  if (g12.init) ImGui_ImplDX12_Shutdown();
  for (Frame& f : g12.frames)
    if (f.alloc) f.alloc->Release();
  if (g12.list) g12.list->Release();
  if (g12.fence) g12.fence->Release();
  if (g12.rtv_heap) g12.rtv_heap->Release();
  if (g12.srv_heap) g12.srv_heap->Release();
  if (g12.queue) g12.queue->Release();
  if (g12.dev) g12.dev->Release();
  if (g12.event) CloseHandle(g12.event);
  g12 = Dx12{};
}

bool dx12_start(ID3D12Device* dev, ID3D12CommandQueue* queue, UINT buffers, DXGI_FORMAT format) {
  g12.dev = dev;  // the reference GetDevice gave
  g12.queue = queue;
  queue->AddRef();
  g12.format = format;
  D3D12_DESCRIPTOR_HEAP_DESC rh{};
  rh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
  rh.NumDescriptors = buffers;
  D3D12_DESCRIPTOR_HEAP_DESC sh{};
  sh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  sh.NumDescriptors = kSrvDescriptors;
  sh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  bool ok = SUCCEEDED(dev->CreateDescriptorHeap(&rh, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g12.rtv_heap))) &&
            SUCCEEDED(dev->CreateDescriptorHeap(&sh, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g12.srv_heap))) &&
            SUCCEEDED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&g12.fence)));
  g12.frames.assign(buffers, Frame{});
  const UINT rtv_step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  for (UINT i = 0; ok && i < buffers; ++i) {
    ok = SUCCEEDED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                               reinterpret_cast<void**>(&g12.frames[i].alloc)));
    g12.frames[i].rtv.ptr = g12.rtv_heap->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(i) * rtv_step;
  }
  ok = ok && SUCCEEDED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g12.frames[0].alloc, nullptr,
                                              __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&g12.list)));
  if (ok) g12.list->Close();
  g12.event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  if (!ok || !g12.event) {
    logf("ERROR: dx12: the panel's device objects could not be made");
    return false;
  }
  g12.srv_step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  for (int i = kSrvDescriptors - 1; i >= 0; --i) g12.srv_free.push_back(i);
  ImGui_ImplDX12_InitInfo ii;
  ii.Device = dev;
  ii.CommandQueue = queue;
  ii.NumFramesInFlight = static_cast<int>(buffers);
  ii.RTVFormat = format;
  ii.DSVFormat = DXGI_FORMAT_UNKNOWN;
  ii.SrvDescriptorHeap = g12.srv_heap;
  ii.SrvDescriptorAllocFn = &srv_alloc;
  ii.SrvDescriptorFreeFn = &srv_free;
  if (!ImGui_ImplDX12_Init(&ii)) {
    logf("ERROR: dx12: ImGui's DX12 backend did not start");
    return false;
  }
  g12.init = true;
  logf("dx12: panel renderer ready (device %p, queue %p, %u back buffers, format %d)", static_cast<void*>(dev),
       static_cast<void*>(queue), buffers, format);
  return true;
}

// The renderer for this swap chain: made on the first frame, and again whenever
// the device, the queue, the number of back buffers or their format is another
// (a new swap chain, a display mode, HDR switched).
bool dx12_ready(IDXGISwapChain* sc, ID3D12CommandQueue* queue) {
  DXGI_SWAP_CHAIN_DESC sd{};
  ID3D12Device* dev = nullptr;
  if (FAILED(sc->GetDesc(&sd)) || !sd.BufferCount ||
      FAILED(sc->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dev))) || !dev)
    return false;
  if (g12.init && g12.dev == dev && g12.queue == queue && g12.format == sd.BufferDesc.Format &&
      g12.frames.size() == sd.BufferCount) {
    dev->Release();
    return true;
  }
  dx12_shutdown();
  if (dx12_start(dev, queue, sd.BufferCount, sd.BufferDesc.Format)) return true;
  ++g_renderer_failures;
  dx12_shutdown();
  return false;
}

void barrier(ID3D12Resource* res, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = res;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = from;
  b.Transition.StateAfter = to;
  g12.list->ResourceBarrier(1, &b);
}

void dx12_frame(IDXGISwapChain* sc, const DXGI_SWAP_CHAIN_DESC& sd) {
  if (g_renderer_failures >= kMaxFailures) return;
  ID3D12CommandQueue* queue = queue_of(sc);
  if (!queue || !dx12_ready(sc, queue)) return;
  // The back buffer index. An adopted swap chain is known to have the slot
  // (40 or more): a straight call, no QueryInterface - on a Special K proxy
  // the QueryInterface for IDXGISwapChain3 would not count the reference the
  // Release then takes away (see wrapper_of).
  UINT bi = 0;
  const Owned own = chain_of(sc);
  if (own.orig && own.iface >= 40) {
    bi = static_cast<IDXGISwapChain3*>(sc)->GetCurrentBackBufferIndex();
  } else {
    IDXGISwapChain3* sc3 = nullptr;
    if (FAILED(sc->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&sc3))) || !sc3) return;
    bi = sc3->GetCurrentBackBufferIndex();
    sc3->Release();
  }
  if (bi >= g12.frames.size()) return;
  Frame& fr = g12.frames[bi];
  if (g12.fence->GetCompletedValue() < fr.fence && SUCCEEDED(g12.fence->SetEventOnCompletion(fr.fence, g12.event))) {
    // The GPU still has this buffer's last panel: waited for without the ImGui
    // lock, so the window's messages are not held up meanwhile (the frame's own
    // resources are only touched in the swap chain's Present and ResizeBuffers,
    // which are never called at once).
    unlock_imgui();
    WaitForSingleObject(g12.event, 2000);
    lock_imgui();
  }
  // The back buffer is asked for each frame and let go once the commands are
  // in: a reference kept on it would hold up a resize, or the next swap chain
  // for the window. The swap chain itself keeps it until the GPU is done.
  ID3D12Resource* back = nullptr;
  if (FAILED(sc->GetBuffer(bi, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&back))) || !back) return;
  if (FAILED(fr.alloc->Reset()) || FAILED(g12.list->Reset(fr.alloc, nullptr))) {
    back->Release();
    return;
  }
  g12.dev->CreateRenderTargetView(back, nullptr, fr.rtv);
  const Output out = output_of(g12.format, own.color_space);
  log_output(out, g12.format, own.color_space);
  ImGui_ImplDX12_NewFrame();
  new_frame(sd);
  draw_panel();
  ImGui::Render();
  convert_colors(ImGui::GetDrawData(), out);
  barrier(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
  g12.list->OMSetRenderTargets(1, &fr.rtv, FALSE, nullptr);
  ID3D12DescriptorHeap* heaps[] = {g12.srv_heap};
  g12.list->SetDescriptorHeaps(1, heaps);
  ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g12.list);
  barrier(back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
  if (SUCCEEDED(g12.list->Close())) {
    ID3D12CommandList* lists[] = {g12.list};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(g12.fence, ++g12.fence_value);
    fr.fence = g12.fence_value;
  }
  back->Release();
}

// --- the hooks ------------------------------------------------------------------------------------
Api api_of(IDXGISwapChain* sc) {
  IUnknown* dev = nullptr;
  if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dev))) && dev) {
    dev->Release();
    return Api::D3D12;
  }
  if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) && dev) {
    dev->Release();
    return Api::D3D11;
  }
  return Api::Other;
}

// The game's window as it is, for the log: its place and size, and the
// monitor's - in the game's view of the desktop (the mod's threads are as
// DPI aware as the game's).
void window_note(HWND w, char* out, size_t n) {
  RECT wr{}, cr{};
  if (!w || !GetWindowRect(w, &wr) || !GetClientRect(w, &cr)) {
    std::snprintf(out, n, "its window unknown");
    return;
  }
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  const HMONITOR m = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
  if (m && GetMonitorInfoW(m, &mi))
    std::snprintf(out, n, "its window %ldx%ld at %ld,%ld (inside %ldx%ld), its monitor %ldx%ld at %ld,%ld",
                  wr.right - wr.left, wr.bottom - wr.top, wr.left, wr.top, cr.right, cr.bottom,
                  mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, mi.rcMonitor.left,
                  mi.rcMonitor.top);
  else
    std::snprintf(out, n, "its window %ldx%ld at %ld,%ld (inside %ldx%ld)", wr.right - wr.left, wr.bottom - wr.top, wr.left,
                  wr.top, cr.right, cr.bottom);
}

// The window's DPI and its DPI awareness (Windows 10 1607 and later), for the log.
void dpi_note(HWND w, char* out, size_t n) {
  using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
  using GetWindowContextFn = void*(WINAPI*)(HWND);
  using GetAwarenessFn = int(WINAPI*)(void*);
  const HMODULE user32 = GetModuleHandleA("user32.dll");
  const auto dpi = user32 ? reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow")) : nullptr;
  const auto ctx = user32 ? reinterpret_cast<GetWindowContextFn>(GetProcAddress(user32, "GetWindowDpiAwarenessContext")) : nullptr;
  const auto aware = user32 ? reinterpret_cast<GetAwarenessFn>(GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext")) : nullptr;
  if (!dpi || !ctx || !aware) {
    std::snprintf(out, n, "DPI not known");
    return;
  }
  const int a = aware(ctx(w));
  std::snprintf(out, n, "%u DPI, %s", dpi(w),
                a == 0 ? "not DPI aware" : a == 1 ? "system DPI aware" : a == 2 ? "per-monitor DPI aware" : "DPI awareness unknown");
}

HWND window_of(IDXGISwapChain* sc) {
  DXGI_SWAP_CHAIN_DESC sd{};
  return SUCCEEDED(sc->GetDesc(&sd)) ? sd.OutputWindow : nullptr;
}

// Whether this swap chain is the one the panel goes into. The first of the
// game's that presents a visible window is; another one takes its place when it
// is for the same window (the game made a new one: frame generation switched, a
// new display mode) or when the one before is gone or has stopped presenting.
bool take_chain(IDXGISwapChain* sc, const DXGI_SWAP_CHAIN_DESC& sd) {
  if (sc == g_sc && sd.OutputWindow == g_sc_window) {
    g_sc_at = stamp::now();
    return true;
  }
  if (!game_window(sd.OutputWindow) || !IsWindowVisible(sd.OutputWindow)) return false;
  if (g_sc && sd.OutputWindow != g_sc_window && IsWindow(g_sc_window) && stamp::within(g_sc_at, 1000)) return false;
  const bool first = !g_sc;
  g_sc = sc;
  g_sc_window = sd.OutputWindow;
  g_sc_at = stamp::now();
  g_api = api_of(sc);
  static int logged = 0;
  if (logged++ < 20) {
    char where[200], dpi[64];
    window_note(sd.OutputWindow, where, sizeof(where));
    dpi_note(sd.OutputWindow, dpi, sizeof(dpi));
    logf("overlay: the game presents through %s%s (swap chain %p%s, %ux%u, %u buffers, format %d, window %p) - %s, %s",
         first ? "" : "a new swap chain, ",
         g_api == Api::D3D12 ? "Direct3D 12" : g_api == Api::D3D11 ? "Direct3D 11" : "an unknown device",
         static_cast<void*>(sc), chain_of(sc).copy ? " - adopted as it was made" : " - the class hook", sd.BufferDesc.Width,
         sd.BufferDesc.Height, sd.BufferCount, sd.BufferDesc.Format, static_cast<void*>(sd.OutputWindow), where, dpi);
  }
  return true;
}

void on_present(IDXGISwapChain* sc) {
  DXGI_SWAP_CHAIN_DESC sd{};
  if (FAILED(sc->GetDesc(&sd)) || !sd.OutputWindow || !take_chain(sc, sd)) return;
  if (!watch_window(sd.OutputWindow)) return;  // (first: the tick's message is for the mod's window procedure)
  dispatch::set_game_window(sd.OutputWindow);
  dispatch::request_tick();
  if (g_api != Api::D3D11 && g_api != Api::D3D12) return;
  ImGuiLock guard;
  if (!ensure_context(sd.OutputWindow) || !wants_draw()) return;
  if (g_api == Api::D3D11) dx11_frame(sc, sd);
  else dx12_frame(sc, sd);
}

// What a hook calls on to. For an adopted swap chain, the class's function as
// the class's vtable has it NOW: a tool that hooks DXGI by writing its own
// function into the class's vtable after the game's swap chain was adopted
// must still get the game's frames (see Owned). What the class had then is called
// instead when the slot holds a function of the mod's own (the class hook, the
// fallback, is in as well) and while a call on to the swap chain's own
// function is already under way on this thread - a hook in the class's vtable
// that calls the object's vtable again must not come back into itself.
// `as_given` says whether the call goes with the object on the class's vtable
// (AsGiven): a function of another tool's that was in the class's vtable when
// the object was adopted.
template <typename Fn>
Fn original(const void* sc, int slot, Fn fallback, bool* as_given) {
  *as_given = false;
  if (!g_owned_cs_ready) return fallback;
  OwnedLock lock;
  const Owned* o = find_owned(g_chains, g_n_chains, sc);
  if (!o || !o->orig || slot < 0 || slot >= o->iface) return fallback;
  void* fn = o->given[slot];
  void* now = nullptr;
  if (t_calls == 0 && mem::read_safe(reinterpret_cast<uintptr_t>(&o->orig[slot]), &now) && now &&
      !g_self.contains(reinterpret_cast<uintptr_t>(now)))
    fn = now;
  *as_given = fn && fn == o->given[slot] && ((o->foreign >> slot) & 1);
  return fn ? reinterpret_cast<Fn>(fn) : fallback;
}

// Around a call on to a swap chain's own function (see original()).
struct CallingOn {
  CallingOn() { ++t_calls; }
  ~CallingOn() { --t_calls; }
  CallingOn(const CallingOn&) = delete;
  CallingOn& operator=(const CallingOn&) = delete;
};

// While one lives, an adopted swap chain is on its class's vtable, as the tool
// whose function is called expects (see Owned); then on its copy again. It
// moves only from its copy, and back only from the class's vtable: one that
// another tool has given a vtable of its own (a copy of the copy)
// is left on it - that tool may free it, and the mod never puts it back - and
// one another tool moves meanwhile stays where that tool put it. Calls on that
// overlap, on one thread or several, share one lending: the last one back puts
// the copy back, so none finds the object moved from under it. (A call another
// thread makes through the object while it is lent reaches the class's
// function directly, without the mod's hooks - as if the mod were not there -
// and one of those that looked itself up only after the lending ended would
// find the copy. A swap chain's calls all come from one thread at a time.)
class AsGiven {
 public:
  explicit AsGiven(void* obj) {
    if (!obj || !g_owned_cs_ready) return;
    void* other = nullptr;  // the vtable another tool gave it
    {
      OwnedLock lock;
      Owned* o = find_owned(g_chains, g_n_chains, obj);
      if (!o || !o->orig || !o->copy) return;
      if (o->lent == 0) {
        void* const was = InterlockedCompareExchangePointer(static_cast<void* volatile*>(obj), o->orig, o->copy);
        if (was == o->orig) return;  // there already: nothing to put back
        if (was != o->copy) other = was;
      }
      if (!other) {
        ++o->lent;
        obj_ = obj;
        return;
      }
    }
    static volatile LONG logged = 0;
    if (InterlockedIncrement(&logged) == 1) {
      char where[MAX_PATH + 32];
      describe_address(other, where, sizeof(where));
      logf("overlay: a call on to another tool's function from the swap chain's class went with the swap chain (%p) on a "
           "vtable another tool gave it (%s), not the class's (logged once)",
           obj, where);
    }
  }
  ~AsGiven() {
    if (!obj_) return;
    void* now = nullptr;
    void** orig = nullptr;
    {
      OwnedLock lock;
      Owned* o = find_owned(g_chains, g_n_chains, obj_);
      if (!o || o->lent <= 0 || --o->lent > 0) return;
      orig = o->orig;
      now = InterlockedCompareExchangePointer(static_cast<void* volatile*>(obj_), o->copy, o->orig);
    }
    static volatile LONG logged = 0;
    if (now != orig && InterlockedIncrement(&logged) <= 4) {
      char where[MAX_PATH + 32];
      describe_address(now, where, sizeof(where));
      logf("overlay: the game's swap chain %p was given another vtable (%s) while a call went on with it on its class's - "
           "left on it, without the panel's hooks",
           obj_, where);
    }
  }
  AsGiven(const AsGiven&) = delete;
  AsGiven& operator=(const AsGiven&) = delete;

 private:
  void* obj_ = nullptr;  // lent: on its class's vtable for this call
};

// What a copy's slot holds when the class had another tool's function there
// and the mod hooks no call of its own in it (SetFullscreenState, say):
// the call goes on as original() says, AsGiven too. Every IDXGISwapChain4
// method takes at most seven arguments after the object, none of them a float
// or a structure by value, and returns its answer in rax, so one shape passes
// any of them on: what a caller did not pass is passed on unread.
using AnyFn = uintptr_t(STDMETHODCALLTYPE*)(void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

template <int Slot>
uintptr_t STDMETHODCALLTYPE hk_foreign(void* sc, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f,
                                       uintptr_t g) {
  bool as_given = false;
  const AnyFn fn = original(sc, Slot, static_cast<AnyFn>(nullptr), &as_given);
  CallingOn calling;
  AsGiven given(as_given ? sc : nullptr);
  return fn ? fn(sc, a, b, c, d, e, f, g) : 0;
}

template <int... Slots>
std::array<void*, sizeof...(Slots)> foreign_hooks(std::integer_sequence<int, Slots...>) {
  return {{reinterpret_cast<void*>(&hk_foreign<Slots>)...}};
}
const std::array<void*, kSwapChain4Slots> g_foreign_hooks = foreign_hooks(std::make_integer_sequence<int, kSwapChain4Slots>{});
// QueryInterface, AddRef and Release keep what the class had: a Release may
// free the object, and AsGiven would then write into it.
constexpr int kFirstForeignHook = 3;

// Whether `fn`, in a slot of a class's vtable in module `home`, is another
// tool's function, written into the class's vtable: in another module than
// the class's own (or in none), and not in Windows' own DLLs or the mod's.
bool foreign_to(HMODULE home, const void* fn) {
  if (!home || !fn || g_self.contains(reinterpret_cast<uintptr_t>(fn))) return false;
  const HMODULE m = module_of(fn);
  if (m == home) return false;
  if (!m) return true;
  wchar_t path[MAX_PATH], sys[MAX_PATH];
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH || !GetModuleFileNameW(m, path, MAX_PATH)) return true;
  return !(CompareStringOrdinal(path, static_cast<int>(n), sys, static_cast<int>(n), TRUE) == CSTR_EQUAL && path[n] == L'\\');
}

// A Present that comes back in while one is on its way on to the class (see
// original()) is the same frame: the panel is drawn the first time through.
HRESULT STDMETHODCALLTYPE hk_present(IDXGISwapChain* sc, UINT sync, UINT flags) {
  if (t_calls == 0) InterlockedIncrement(&g_presents);
  if (t_depth == 0 && t_calls == 0 && !(flags & DXGI_PRESENT_TEST)) {
    ++t_depth;
    on_present(sc);
    --t_depth;
  }
  bool as_given = false;
  const PresentFn orig = original(sc, kPresent, g_orig_present, &as_given);
  CallingOn calling;
  AsGiven given(as_given ? sc : nullptr);
  return orig ? orig(sc, sync, flags) : DXGI_ERROR_INVALID_CALL;
}

HRESULT STDMETHODCALLTYPE hk_present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
  if (t_calls == 0) InterlockedIncrement(&g_presents);
  if (t_depth == 0 && t_calls == 0 && !(flags & DXGI_PRESENT_TEST)) {
    ++t_depth;
    on_present(sc);
    --t_depth;
  }
  bool as_given = false;
  const Present1Fn orig = original(sc, kPresent1, g_orig_present1, &as_given);
  CallingOn calling;
  AsGiven given(as_given ? sc : nullptr);
  return orig ? orig(sc, sync, flags, p) : DXGI_ERROR_INVALID_CALL;
}

// The panel holds no back buffer between frames, but the GPU may still be
// drawing the last panels into them: that is waited for before they go.
void before_resize(IDXGISwapChain* sc) {
  if (sc != g_sc || g_api != Api::D3D12) return;
  ImGuiLock guard;
  dx12_wait_idle();
}

void log_resize(IDXGISwapChain* sc, UINT w, UINT h, HRESULT hr, const char* how) {
  char where[200];
  window_note(window_of(sc), where, sizeof(where));
  logf("overlay: the game resized its swap chain to %ux%u (%shr 0x%08lX) - %s", w, h, how, static_cast<unsigned long>(hr), where);
}

HRESULT STDMETHODCALLTYPE hk_resize(IDXGISwapChain* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT flags) {
  before_resize(sc);
  bool as_given = false;
  const ResizeBuffersFn orig = original(sc, kResizeBuffers, g_orig_resize, &as_given);
  HRESULT hr;
  {
    CallingOn calling;
    AsGiven given(as_given ? sc : nullptr);
    hr = orig ? orig(sc, n, w, h, f, flags) : DXGI_ERROR_INVALID_CALL;
  }
  if (sc == g_sc) log_resize(sc, w, h, hr, "");
  return hr;
}

HRESULT STDMETHODCALLTYPE hk_resize1(IDXGISwapChain3* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT flags,
                                     const UINT* masks, IUnknown* const* queues) {
  before_resize(sc);
  bool as_given = false;
  const ResizeBuffers1Fn orig = original(sc, kResizeBuffers1, g_orig_resize1, &as_given);
  HRESULT hr;
  {
    CallingOn calling;
    AsGiven given(as_given ? sc : nullptr);
    hr = orig ? orig(sc, n, w, h, f, flags, masks, queues) : DXGI_ERROR_INVALID_CALL;
  }
  if (sc == g_sc) log_resize(sc, w, h, hr, "ResizeBuffers1, ");
  return hr;
}

// The colour space the game gives its swap chain says whether the back buffer is
// SDR or HDR (output_of): a 10-bit format alone does not.
HRESULT STDMETHODCALLTYPE hk_set_color_space(IDXGISwapChain3* sc, DXGI_COLOR_SPACE_TYPE space) {
  bool as_given = false;
  const SetColorSpace1Fn orig = original(sc, kSetColorSpace1, static_cast<SetColorSpace1Fn>(nullptr), &as_given);
  HRESULT hr;
  {
    CallingOn calling;
    AsGiven given(as_given ? sc : nullptr);
    hr = orig ? orig(sc, space) : DXGI_ERROR_INVALID_CALL;
  }
  if (SUCCEEDED(hr)) {
    OwnedLock lock;
    if (Owned* o = find_owned(g_chains, g_n_chains, sc)) o->color_space = static_cast<int>(space);
  }
  return hr;
}

// --- adopting ------------------------------------------------------------------------------------
struct Hook {
  int slot;
  void* fn;
};

// What the class hook (the fallback, in the class's vtable itself) replaced in
// one of the slots the mod hooks.
void* class_hook_original(int slot) {
  switch (slot) {
    case kPresent: return reinterpret_cast<void*>(g_orig_present);
    case kResizeBuffers: return reinterpret_cast<void*>(g_orig_resize);
    case kPresent1: return reinterpret_cast<void*>(g_orig_present1);
    case kResizeBuffers1: return reinterpret_cast<void*>(g_orig_resize1);
    default: return nullptr;
  }
}

enum class Adopted { No, Already, Yes };

// Points the game's swap chain at a private copy of its vtable with `hooks` in
// it (the slots the copy has), and keeps its entry (*out, a copy of it). An
// object already ours is left as it is; one the game freed and made again at
// the same address is adopted afresh (its entry reused, the old copy left to
// the leak it is). The copy is ready - the mod's functions in it - before the
// object is pointed at it.
Adopted adopt(void* obj, int iface, const Hook* hooks, int nhooks, ID3D12CommandQueue* queue, Owned* out) {
  void** vt = nullptr;
  if (!mem::read_safe(reinterpret_cast<uintptr_t>(obj), &vt) || !vt || iface <= 0) return Adopted::No;
  // Ours already (DXGI's CreateSwapChain makes its swap chain through
  // CreateSwapChainForHwnd), or on its class's vtable for a call on (AsGiven).
  auto ours = [&](const Owned* o) { return o && (o->copy == vt || o->lent > 0); };
  {
    OwnedLock lock;
    const Owned* o = find_owned(g_chains, g_n_chains, obj);
    if (ours(o)) return Adopted::Already;
    if (!o && g_n_chains >= kChainsMax) return Adopted::No;
  }
  // As many slots as the read allows, the interface's at least (a vtable at
  // the very end of what is mapped) - and the ones before the first, where the
  // compiler keeps what typeid and dynamic_cast read through the object: MSVC
  // one pointer (the type information), GCC and Clang two (the offset to the top
  // of the object, then the type information - DXVK's and vkd3d's builds).
  constexpr int kBefore = 2;
  int slots = kCopySlots > iface ? kCopySlots : iface;
  void** block = new void*[slots + kBefore]();
  void** copy = block + kBefore;
  int before = kBefore;
  for (;;) {
    if (mem::copy_from(copy - before, reinterpret_cast<uintptr_t>(vt - before),
                       static_cast<size_t>(slots + before) * sizeof(void*)))
      break;
    if (before > 0) {
      --before;
      continue;
    }
    if (slots <= iface) {
      delete[] block;
      return Adopted::No;
    }
    slots = slots - 16 > iface ? slots - 16 : iface;
    before = kBefore;
  }
  for (int k = before; k < kBefore; ++k) block[kBefore - 1 - k] = nullptr;  // (what a read that failed left there)
  // What the class has in each slot: what the hooks call on to when the
  // class's slot will not do (original()). Should the class hook (the
  // fallback) be in as well, the class's slots hold the mod's own entries:
  // what those replaced then - never the entries, which would call the hooks
  // in a circle. And which of them another tool wrote into the class's vtable
  // (see Owned): those are called with the object back on it.
  Owned fresh{obj, vt, copy, slots, iface, queue, -1, {}, 0, 0};
  const HMODULE home = module_of(vt);
  for (int j = 0; j < iface && j < kSwapChain4Slots; ++j) {
    void* fn = copy[j];
    if (fn && g_self.contains(reinterpret_cast<uintptr_t>(fn))) fn = class_hook_original(j);
    fresh.given[j] = fn;
    if (foreign_to(home, fn)) fresh.foreign |= 1ULL << j;
  }
  for (int i = 0; i < nhooks; ++i)
    if (hooks[i].slot < iface) copy[hooks[i].slot] = hooks[i].fn;
  for (int j = kFirstForeignHook; j < iface && j < kSwapChain4Slots; ++j)
    if (((fresh.foreign >> j) & 1) && hooked_index(j) < 0) copy[j] = g_foreign_hooks[j];
  OwnedLock lock;
  Owned* o = find_owned(g_chains, g_n_chains, obj);
  if (ours(o)) {  // made ours on another thread meanwhile
    delete[] block;
    return Adopted::Already;
  }
  if (!o) {
    if (g_n_chains >= kChainsMax) {
      delete[] block;
      return Adopted::No;
    }
    o = &g_chains[g_n_chains++];
  }
  *o = fresh;
  *out = fresh;
  InterlockedExchangePointer(reinterpret_cast<void**>(obj), copy);
  return Adopted::Yes;
}

// How many slots an object's vtable has: the highest interface it answers
// with the same vtable (a QueryInterface that hands back another object with
// another vtable does not count).
struct Level {
  const IID* iid;
  int slots;
};
int slots_of(IUnknown* obj, void** vt, const Level* levels, int n, int least) {
  for (int i = 0; i < n; ++i) {
    IUnknown* p = nullptr;
    if (FAILED(obj->QueryInterface(*levels[i].iid, reinterpret_cast<void**>(&p))) || !p) continue;
    void** pvt = nullptr;
    const bool same = mem::read_safe(reinterpret_cast<uintptr_t>(p), &pvt) && pvt == vt;
    p->Release();
    if (same) return levels[i].slots;
  }
  return least;
}

// A swap chain made for no window or for another's (see Owned): left with its
// class's vtable. The first few are logged, with the code that asked for them.
void leave_alone(const char* how, HWND hwnd, void* caller) {
  static volatile LONG logged = 0;
  const LONG n = InterlockedIncrement(&logged);
  if (n > 8) return;
  char from[MAX_PATH + 32], what[160];
  describe_address(caller, from, sizeof(from));
  if (!hwnd) {
    std::snprintf(what, sizeof(what), "for no window");
  } else {
    char cls[64] = "?";
    DWORD pid = 0;
    GetClassNameA(hwnd, cls, sizeof(cls));
    const DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId())
      std::snprintf(what, sizeof(what), "for window %p (class '%s', thread %lu)", static_cast<void*>(hwnd), cls, tid);
    else
      std::snprintf(what, sizeof(what), "for window %p (class '%s', another program's)", static_cast<void*>(hwnd), cls);
  }
  logf("overlay: a swap chain made %s (%s, called from %s) is not the game's - it keeps its class's vtable, where a tool "
       "that hooks DXGI through a swap chain of its own must find the game's frames%s",
       what, how, from, n == 8 ? " (no more of these logged)" : "");
}

void adopt_chain(IUnknown* device, IUnknown* made, const char* how, HWND hwnd, void* caller) {
  if (!game_window(hwnd)) {
    leave_alone(how, hwnd, caller);
    return;
  }
  auto* sc = static_cast<IDXGISwapChain*>(made);
  void** vt = nullptr;
  if (!mem::read_safe(reinterpret_cast<uintptr_t>(sc), &vt) || !vt) return;
  {
    // Ours already: DXGI's CreateSwapChain makes its swap chain through
    // CreateSwapChainForHwnd, so the object comes by here twice.
    OwnedLock lock;
    const Owned* o = find_owned(g_chains, g_n_chains, sc);
    if (o && (o->copy == vt || o->lent > 0)) return;
  }
  ID3D12CommandQueue* queue = nullptr;
  if (device && SUCCEEDED(device->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) && queue)
    queue->Release();  // the game holds it; the pointer is only compared and used for this swap chain's frames
  const char* wrapper = wrapper_of(sc);
  const char* sized_by = "";
  int iface;
  if (wrapper) {
    iface = kSwapChain4Slots;
    sized_by = "a proxy of ";
  } else if (is_windows_dxgi(module_of(vt))) {
    static const Level levels[] = {{&__uuidof(IDXGISwapChain4), 41}, {&__uuidof(IDXGISwapChain3), 40},
                                   {&__uuidof(IDXGISwapChain1), 29}};
    iface = slots_of(sc, vt, levels, 3, 18);
    sized_by = "DXGI's own, asked";
  } else {
    // Not asked (see the wrappers above): D3D12 needs IDXGISwapChain3, and
    // the creation call promises IDXGISwapChain1 or IDXGISwapChain.
    iface = queue ? 40 : std::strcmp(how, "CreateSwapChain") == 0 ? 18 : 29;
    sized_by = queue ? "an object of another kind, taken as IDXGISwapChain3 (D3D12)" : "an object of another kind, taken as what made it";
  }
  static const Hook hooks[] = {{kPresent, reinterpret_cast<void*>(&hk_present)},
                               {kResizeBuffers, reinterpret_cast<void*>(&hk_resize)},
                               {kPresent1, reinterpret_cast<void*>(&hk_present1)},
                               {kResizeBuffers1, reinterpret_cast<void*>(&hk_resize1)},
                               {kSetColorSpace1, reinterpret_cast<void*>(&hk_set_color_space)}};
  Owned o;
  const Adopted adopted = adopt(sc, iface, hooks, kHooked, queue, &o);
  if (adopted == Adopted::Already) return;
  char where[MAX_PATH + 32];
  describe_address(vt, where, sizeof(where));
  if (adopted == Adopted::No) {
    logf("overlay: the game made a swap chain (%s; %s%s) that could not be adopted (%d slots, the class's vtable at %s)", how,
         sized_by, wrapper ? wrapper : "", iface, where);
    return;
  }
  logf("overlay: the game made a swap chain (%s, %s%p; %s%s) - it has a vtable of its own now (%d of its slots the "
       "interface's, %d copied; the class's at %s)",
       how, queue ? "D3D12 queue " : "device ", queue ? static_cast<void*>(queue) : static_cast<void*>(device), sized_by,
       wrapper ? wrapper : "", iface, o.slots, where);
  if (!o.foreign) return;
  // Another tool's functions in the class's vtable (see Owned).
  char tools[1024] = "";
  size_t used = 0;
  bool first3 = false;
  for (int j = 0; j < iface && j < kSwapChain4Slots; ++j) {
    if (!((o.foreign >> j) & 1)) continue;
    if (j < kFirstForeignHook) first3 = true;
    char at[MAX_PATH + 32];
    describe_address(o.given[j], at, sizeof(at));
    const int k = std::snprintf(tools + used, sizeof(tools) - used, "%s%d %s", used ? ", " : "", j, at);
    if (k < 0 || static_cast<size_t>(k) >= sizeof(tools) - used) break;
    used += static_cast<size_t>(k);
  }
  logf("overlay: another tool had its own functions in the swap chain's class vtable before the game got it (slot %s) - the "
       "mod calls them with the swap chain back on that vtable, where such a tool looks up what it replaced%s",
       tools, first3 ? "; QueryInterface, AddRef and Release go on from the copy as they are" : "");
}

using QueryInterfaceFn = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, REFIID, void**);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*,
                                                    IDXGISwapChain1**);
using CreateForCoreWindowFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*,
                                                          IDXGIOutput*, IDXGISwapChain1**);
using CreateForCompositionFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*,
                                                           IDXGIOutput*, IDXGISwapChain1**);
constexpr int kQueryInterface = 0, kCreateSwapChain = 10, kCreateForHwnd = 15, kCreateForCoreWindow = 16,
              kCreateForComposition = 24;  // IDXGIFactory2's vtable

void adopt_factory(IUnknown* factory, const char* how);

// A factory's class function, from its vtable's entry (a hook sits in a
// vtable the mod hooked, so the object's vtable pointer names the entry).
template <typename Fn>
Fn factory_original(void* self, int slot) {
  void** vt = nullptr;
  if (!g_owned_cs_ready || !mem::read_safe(reinterpret_cast<uintptr_t>(self), &vt) || !vt) return nullptr;
  OwnedLock lock;
  for (int i = 0; i < g_n_factories; ++i)
    if (g_factories[i].vt == vt && slot < g_factories[i].slots) return reinterpret_cast<Fn>(g_factories[i].orig[slot]);
  return nullptr;
}

bool is_factory(REFIID riid) {
  for (const IID* iid : {&__uuidof(IDXGIFactory), &__uuidof(IDXGIFactory1), &__uuidof(IDXGIFactory2), &__uuidof(IDXGIFactory3),
                         &__uuidof(IDXGIFactory4), &__uuidof(IDXGIFactory5), &__uuidof(IDXGIFactory6), &__uuidof(IDXGIFactory7)})
    if (IsEqualIID(riid, *iid)) return true;
  return false;
}

HRESULT STDMETHODCALLTYPE hk_factory_query_interface(IUnknown* self, REFIID riid, void** out) {
  const auto orig = factory_original<QueryInterfaceFn>(self, kQueryInterface);
  if (!orig) return E_NOINTERFACE;
  const HRESULT hr = orig(self, riid, out);
  if (SUCCEEDED(hr) && out && *out && is_factory(riid)) adopt_factory(static_cast<IUnknown*>(*out), "QueryInterface");
  return hr;
}

// The factory's calls: a swap chain for the game's window is adopted; one for
// a CoreWindow or for composition never is (the game makes neither).
HRESULT STDMETHODCALLTYPE hk_create_swap_chain(IDXGIFactory* self, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc,
                                               IDXGISwapChain** out) {
  const auto orig = factory_original<CreateSwapChainFn>(self, kCreateSwapChain);
  if (!orig) return DXGI_ERROR_INVALID_CALL;
  const HWND hwnd = desc ? desc->OutputWindow : nullptr;
  const HRESULT hr = orig(self, device, desc, out);
  if (SUCCEEDED(hr) && out && *out) adopt_chain(device, *out, "CreateSwapChain", hwnd, __builtin_return_address(0));
  return hr;
}

HRESULT STDMETHODCALLTYPE hk_create_for_hwnd(IDXGIFactory2* self, IUnknown* device, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
                                             const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs, IDXGIOutput* restrict_to,
                                             IDXGISwapChain1** out) {
  const auto orig = factory_original<CreateForHwndFn>(self, kCreateForHwnd);
  if (!orig) return DXGI_ERROR_INVALID_CALL;
  const HRESULT hr = orig(self, device, hwnd, desc, fs, restrict_to, out);
  if (SUCCEEDED(hr) && out && *out) adopt_chain(device, *out, "CreateSwapChainForHwnd", hwnd, __builtin_return_address(0));
  return hr;
}

HRESULT STDMETHODCALLTYPE hk_create_for_core_window(IDXGIFactory2* self, IUnknown* device, IUnknown* window,
                                                    const DXGI_SWAP_CHAIN_DESC1* desc, IDXGIOutput* restrict_to,
                                                    IDXGISwapChain1** out) {
  const auto orig = factory_original<CreateForCoreWindowFn>(self, kCreateForCoreWindow);
  if (!orig) return DXGI_ERROR_INVALID_CALL;
  const HRESULT hr = orig(self, device, window, desc, restrict_to, out);
  if (SUCCEEDED(hr) && out && *out) adopt_chain(device, *out, "CreateSwapChainForCoreWindow", nullptr, __builtin_return_address(0));
  return hr;
}

HRESULT STDMETHODCALLTYPE hk_create_for_composition(IDXGIFactory2* self, IUnknown* device, const DXGI_SWAP_CHAIN_DESC1* desc,
                                                    IDXGIOutput* restrict_to, IDXGISwapChain1** out) {
  const auto orig = factory_original<CreateForCompositionFn>(self, kCreateForComposition);
  if (!orig) return DXGI_ERROR_INVALID_CALL;
  const HRESULT hr = orig(self, device, desc, restrict_to, out);
  if (SUCCEEDED(hr) && out && *out) adopt_chain(device, *out, "CreateSwapChainForComposition", nullptr, __builtin_return_address(0));
  return hr;
}

void adopt_factory(IUnknown* factory, const char* how) {
  void** vt = nullptr;
  if (!mem::read_safe(reinterpret_cast<uintptr_t>(factory), &vt) || !vt) return;
  {
    OwnedLock lock;
    for (int i = 0; i < g_n_factories; ++i)
      if (g_factories[i].vt == vt) return;  // this class's vtable is hooked already
  }
  static const Level levels[] = {{&__uuidof(IDXGIFactory7), 32}, {&__uuidof(IDXGIFactory6), 30}, {&__uuidof(IDXGIFactory5), 29},
                                 {&__uuidof(IDXGIFactory4), 28}, {&__uuidof(IDXGIFactory3), 26}, {&__uuidof(IDXGIFactory2), 25},
                                 {&__uuidof(IDXGIFactory1), 14}};
  const int slots = slots_of(factory, vt, levels, 7, 12);
  static const Hook hooks[] = {{kQueryInterface, reinterpret_cast<void*>(&hk_factory_query_interface)},
                               {kCreateSwapChain, reinterpret_cast<void*>(&hk_create_swap_chain)},
                               {kCreateForHwnd, reinterpret_cast<void*>(&hk_create_for_hwnd)},
                               {kCreateForCoreWindow, reinterpret_cast<void*>(&hk_create_for_core_window)},
                               {kCreateForComposition, reinterpret_cast<void*>(&hk_create_for_composition)}};
  char where[MAX_PATH + 32];
  describe_address(vt[kCreateSwapChain], where, sizeof(where));
  OwnedLock lock;
  if (g_n_factories >= kFactoriesMax) return;
  FactoryVtable& f = g_factories[g_n_factories];
  f = FactoryVtable{vt, slots, {}};
  if (!mem::copy_from(f.orig, reinterpret_cast<uintptr_t>(vt), static_cast<size_t>(slots) * sizeof(void*))) return;
  ++g_n_factories;  // registered before the first slot is written: a call through a hooked slot finds its original
  int hooked = 0;
  for (const Hook& h : hooks)
    if (h.slot < slots && mem::write<void*>(reinterpret_cast<uintptr_t>(&vt[h.slot]), h.fn)) ++hooked;
  logf("overlay: the game's DXGI factory (from %s; %d slots, CreateSwapChain %s): %d slot(s) of its class vtable hooked in place",
       how, slots, where, hooked);
}

using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
using CreateFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
CreateFactoryFn g_real_create_factory = nullptr, g_real_create_factory1 = nullptr;
CreateFactory2Fn g_real_create_factory2 = nullptr;
uintptr_t g_slot_create_factory = 0, g_slot_create_factory1 = 0, g_slot_create_factory2 = 0;

HRESULT WINAPI hk_create_factory(REFIID riid, void** out) {
  const HRESULT hr = g_real_create_factory ? g_real_create_factory(riid, out) : E_FAIL;
  if (SUCCEEDED(hr) && out && *out) adopt_factory(static_cast<IUnknown*>(*out), "CreateDXGIFactory");
  return hr;
}
HRESULT WINAPI hk_create_factory1(REFIID riid, void** out) {
  const HRESULT hr = g_real_create_factory1 ? g_real_create_factory1(riid, out) : E_FAIL;
  if (SUCCEEDED(hr) && out && *out) adopt_factory(static_cast<IUnknown*>(*out), "CreateDXGIFactory1");
  return hr;
}
HRESULT WINAPI hk_create_factory2(UINT flags, REFIID riid, void** out) {
  const HRESULT hr = g_real_create_factory2 ? g_real_create_factory2(flags, riid, out) : E_FAIL;
  if (SUCCEEDED(hr) && out && *out) adopt_factory(static_cast<IUnknown*>(*out), "CreateDXGIFactory2");
  return hr;
}

// The engine makes its factory with CreateDXGIFactory2 where there is one, and
// gets that from GetProcAddress. So the exe's GetProcAddress import answers for
// a CreateDXGIFactory function of a dxgi.dll with the mod's, and passes
// everything else on untouched: the real answer is asked for first, and only a
// name that starts the right way is looked at twice.
using GetProcAddressFn = FARPROC(WINAPI*)(HMODULE, LPCSTR);
GetProcAddressFn g_real_get_proc_address = nullptr;
uintptr_t g_slot_get_proc_address = 0;

FARPROC WINAPI hk_get_proc_address(HMODULE module, LPCSTR name) {
  const FARPROC real = g_real_get_proc_address(module, name);
  if (!real || IS_INTRESOURCE(name) || std::strncmp(name, "CreateDXGIFactory", 17) != 0) return real;
  const DWORD error = GetLastError();
  char path[MAX_PATH] = "";
  GetModuleFileNameA(module, path, MAX_PATH);
  const char* file = std::strrchr(path, '\\');
  const char kind = name[17];
  FARPROC given = real;
  if (file && !_stricmp(file + 1, "dxgi.dll") && (!kind || !name[18])) {
    if (!kind) {
      if (!g_real_create_factory) g_real_create_factory = reinterpret_cast<CreateFactoryFn>(real);
      if (reinterpret_cast<FARPROC>(g_real_create_factory) == real) given = reinterpret_cast<FARPROC>(&hk_create_factory);
    } else if (kind == '1') {
      if (!g_real_create_factory1) g_real_create_factory1 = reinterpret_cast<CreateFactoryFn>(real);
      if (reinterpret_cast<FARPROC>(g_real_create_factory1) == real) given = reinterpret_cast<FARPROC>(&hk_create_factory1);
    } else if (kind == '2') {
      if (!g_real_create_factory2) g_real_create_factory2 = reinterpret_cast<CreateFactory2Fn>(real);
      if (reinterpret_cast<FARPROC>(g_real_create_factory2) == real) given = reinterpret_cast<FARPROC>(&hk_create_factory2);
    }
    static volatile LONG logged = 0;
    if (InterlockedIncrement(&logged) <= 4)
      logf("overlay: the game asks GetProcAddress for %s of %s%s", name, path,
           given == real ? " - another one than before, left as it is" : "");
  }
  SetLastError(error);
  return given;
}

}  // namespace

// From DllMain: the engine loads the mod's DLL before it makes a factory.
void install_early() {
  if (!g_owned_cs_ready) {
    InitializeCriticalSection(&g_owned_cs);
    g_owned_cs_ready = true;
  }
  g_self = mem::module_range(module_of(reinterpret_cast<const void*>(&install_early)));
  // Which DXGI the game has: the system's own, or a wrapper beside the exe
  // (OptiScaler, ReShade, Special K - a dxgi.dll in its folder, which loads the
  // system's itself: the module DXGI's own objects have their vtables in,
  // is_windows_dxgi).
  {
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    char path[MAX_PATH] = "";
    if (dxgi) GetModuleFileNameA(dxgi, path, MAX_PATH);
    WIN32_FILE_ATTRIBUTE_DATA file{};
    const unsigned long long size = path[0] && GetFileAttributesExA(path, GetFileExInfoStandard, &file)
                                        ? (static_cast<unsigned long long>(file.nFileSizeHigh) << 32) | file.nFileSizeLow
                                        : 0;
    logf("overlay: the game's DXGI is %s (%llu bytes)%s", path[0] ? path : "not loaded", size,
         dxgi && !is_windows_dxgi(dxgi) ? " - not the system's own: a wrapper (OptiScaler, ReShade, Special K, ...) sits beside the exe"
                                        : "");
  }
  HMODULE exe = GetModuleHandleA(nullptr);
  int n = 0;
  // Each real function is known before its slot is hooked: another thread of the
  // game's may call through the slot the moment it changes.
  auto hook = [&](const char* dll, const char* fn, void* mine, auto* real, uintptr_t* slot_out) {
    const uintptr_t slot = mem::iat_slot(exe, dll, fn);
    if (!slot) return false;
    *real = reinterpret_cast<std::remove_pointer_t<decltype(real)>>(mem::read<void*>(slot));
    if (!*real || !mem::write<void*>(slot, mine)) return false;
    *slot_out = slot;
    return true;
  };
  n += hook("dxgi.dll", "CreateDXGIFactory", reinterpret_cast<void*>(&hk_create_factory), &g_real_create_factory,
            &g_slot_create_factory);
  n += hook("dxgi.dll", "CreateDXGIFactory1", reinterpret_cast<void*>(&hk_create_factory1), &g_real_create_factory1,
            &g_slot_create_factory1);
  n += hook("dxgi.dll", "CreateDXGIFactory2", reinterpret_cast<void*>(&hk_create_factory2), &g_real_create_factory2,
            &g_slot_create_factory2);
  const bool by_name = hook("KERNEL32.dll", "GetProcAddress", reinterpret_cast<void*>(&hk_get_proc_address),
                            &g_real_get_proc_address, &g_slot_get_proc_address);
  g_adopting = n > 0 || by_name;
  if (g_adopting)
    logf("overlay: %d CreateDXGIFactory import(s) of the game's hooked, GetProcAddress %s - its swap chains get vtables of "
         "their own as they are made",
         n, by_name ? "too" : "NOT FOUND");
  else
    logf("overlay: the game imports neither CreateDXGIFactory nor GetProcAddress - the swap chain class's vtable will be "
         "hooked instead");
}

bool adopting() { return g_adopting; }
bool presenting() { return g_sc != nullptr; }

// The fallback: the class's vtable, found through a throwaway swap chain. Not
// first choice on a machine with the Steam overlay (above).
bool install() {
  if (g_owned_cs_ready) {
    OwnedLock lock;
    if (g_n_chains) {
      logf("overlay: a swap chain of the game's is adopted already - the class's vtable is left alone");
      return true;
    }
  }
  HMODULE d3d11 = LoadLibraryA("d3d11.dll");
  auto create = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"))
                      : nullptr;
  if (!create) {
    logf("ERROR: overlay: d3d11.dll has no D3D11CreateDeviceAndSwapChain - no panel");
    return false;
  }
  HWND wnd = make_dummy_window();
  IDXGISwapChain* sc = nullptr;
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  HRESULT hr = E_FAIL;
  const DXGI_SWAP_EFFECT effects[] = {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_DISCARD};
  // WARP first: every DXGI swap chain is dxgi's own class whatever device made
  // it, so the software device gives the same vtable without touching the GPU
  // driver - a hardware one, made while the game makes its own, can crash inside
  // the driver. DXVK (Proton) either takes WARP as the GPU or fails it and gets
  // the hardware device.
  const D3D_DRIVER_TYPE drivers[] = {D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_HARDWARE};
  for (D3D_DRIVER_TYPE drv : drivers) {
    for (DXGI_SWAP_EFFECT fx : effects) {
      DXGI_SWAP_CHAIN_DESC sd{};
      sd.BufferCount = fx == DXGI_SWAP_EFFECT_DISCARD ? 1 : 2;
      sd.BufferDesc.Width = 64;
      sd.BufferDesc.Height = 64;
      sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      sd.OutputWindow = wnd;
      sd.SampleDesc.Count = 1;
      sd.Windowed = TRUE;
      sd.SwapEffect = fx;
      D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
      hr = create(nullptr, drv, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
      if (SUCCEEDED(hr)) break;
    }
    if (SUCCEEDED(hr)) break;
  }
  if (FAILED(hr) || !sc) {
    logf("ERROR: overlay: the dummy D3D11 swap chain could not be made (hr 0x%08lX) - no panel", static_cast<unsigned long>(hr));
    if (wnd) DestroyWindow(wnd);
    return false;
  }
  g_vt = mem::read<uintptr_t>(reinterpret_cast<uintptr_t>(sc));
  // Present1 and ResizeBuffers1 live further down the same vtable only if the
  // class implements IDXGISwapChain3 on one interface chain.
  IDXGISwapChain3* sc3 = nullptr;
  const bool has3 = SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&sc3))) && sc3 &&
                    mem::read<uintptr_t>(reinterpret_cast<uintptr_t>(sc3)) == g_vt;
  if (sc3) sc3->Release();
  // The slots get the entries above, which another hooker can patch in turn.
  hrcc_present_target = reinterpret_cast<void*>(&hk_present);
  hrcc_resize_target = reinterpret_cast<void*>(&hk_resize);
  hrcc_present1_target = reinterpret_cast<void*>(&hk_present1);
  hrcc_resize1_target = reinterpret_cast<void*>(&hk_resize1);
  g_orig_present = reinterpret_cast<PresentFn>(mem::hook_vtable(g_vt, 8, reinterpret_cast<void*>(&hrcc_present_entry)));
  g_orig_resize = reinterpret_cast<ResizeBuffersFn>(mem::hook_vtable(g_vt, 13, reinterpret_cast<void*>(&hrcc_resize_entry)));
  if (has3) {
    g_orig_present1 =
        reinterpret_cast<Present1Fn>(mem::hook_vtable(g_vt, 22, reinterpret_cast<void*>(&hrcc_present1_entry)));
    g_orig_resize1 =
        reinterpret_cast<ResizeBuffers1Fn>(mem::hook_vtable(g_vt, 39, reinterpret_cast<void*>(&hrcc_resize1_entry)));
  }
  char where[MAX_PATH + 32];
  describe_address(reinterpret_cast<void*>(g_orig_present), where, sizeof(where));
  logf("overlay: swap chain class hooked: Present, ResizeBuffers%s (Present was %s)", has3 ? ", Present1, ResizeBuffers1" : "",
       where);
  ctx->Release();
  dev->Release();
  sc->Release();
  DestroyWindow(wnd);
  return g_orig_present != nullptr;
}

void service() {
  if (g_need_queue && !g_queue_known && !g_queue_failed) {
    find_queue_offsets();
    InterlockedExchange(&g_need_queue, 0);
  }
}

void log_rates() {
  const unsigned p = static_cast<unsigned>(InterlockedExchange(&g_presents, 0));
  if (g_rate_logs < 5 && p) {
    ++g_rate_logs;
    logf("overlay: %u presents in the last second", p);
  }
}

void uninstall() {
  // The import slots back. Adopted objects keep their copies: the mod cannot
  // tell which of them the game still has, and the copies are never freed.
  mem::iat_restore(g_slot_create_factory, reinterpret_cast<void*>(&hk_create_factory),
                   reinterpret_cast<void*>(g_real_create_factory));
  mem::iat_restore(g_slot_create_factory1, reinterpret_cast<void*>(&hk_create_factory1),
                   reinterpret_cast<void*>(g_real_create_factory1));
  mem::iat_restore(g_slot_create_factory2, reinterpret_cast<void*>(&hk_create_factory2),
                   reinterpret_cast<void*>(g_real_create_factory2));
  mem::iat_restore(g_slot_get_proc_address, reinterpret_cast<void*>(&hk_get_proc_address),
                   reinterpret_cast<void*>(g_real_get_proc_address));
  // A slot is given back only while it still holds the mod's function: a tool
  // that hooked the same slot since keeps its hook, and the mod's function it
  // calls on to stays in the image until the process is gone.
  auto give_back = [](void** slot, void* orig) {
    void* now = nullptr;
    if (orig && mem::read_safe(reinterpret_cast<uintptr_t>(slot), &now) && g_self.contains(reinterpret_cast<uintptr_t>(now)))
      mem::write<void*>(reinterpret_cast<uintptr_t>(slot), orig);
  };
  if (g_owned_cs_ready) {
    OwnedLock lock;
    for (int i = 0; i < g_n_factories; ++i)
      for (int slot : {kQueryInterface, kCreateSwapChain, kCreateForHwnd, kCreateForCoreWindow, kCreateForComposition})
        if (slot < g_factories[i].slots) give_back(&g_factories[i].vt[slot], g_factories[i].orig[slot]);
    g_n_factories = 0;
  }
  if (g_vt) {
    void** vt = reinterpret_cast<void**>(g_vt);
    give_back(&vt[kPresent], reinterpret_cast<void*>(g_orig_present));
    give_back(&vt[kResizeBuffers], reinterpret_cast<void*>(g_orig_resize));
    give_back(&vt[kPresent1], reinterpret_cast<void*>(g_orig_present1));
    give_back(&vt[kResizeBuffers1], reinterpret_cast<void*>(g_orig_resize1));
  }
  g_orig_present = nullptr;
  g_orig_present1 = nullptr;
  g_orig_resize = nullptr;
  g_orig_resize1 = nullptr;
  dx11_shutdown();
  dx12_shutdown();
}

}  // namespace hrcc::overlay::d3d
