// The overlay's adoption of the game's DXGI objects (src/overlay_d3d.cpp), outside the game:
//
//   x86_64-w64-mingw32-g++ -std=c++20 -O2 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -static tests/test_adopt.cpp src/mem.cpp
//       -ldxgi -ld3d11 -ldxguid -luser32 -o tests/build/test_adopt.exe
//   cp build/steam_api64.dll <dir>/; cp "$GAME_DIR/steam_api64_orig.dll" <dir>/
//   wine tests/build/test_adopt.exe <dir>
//
// This exe reaches DXGI the way the game's does: it imports CreateDXGIFactory1
// from dxgi.dll, and asks GetProcAddress for CreateDXGIFactory2; the mod's DLL,
// loaded by its full path as the engine loads it, hooks both. A factory made
// after that must have the mod's creation calls in its class vtable (hooked in
// place), and so must what QueryInterface hands out for another factory
// interface.
//
// Then, wherever a device can be made at all (a scratch Wine prefix without a
// display does with Mesa's software Vulkan driver, VK_DRIVER_FILES):
//  - A D3D12 swap chain made the engine's way (CreateSwapChainForHwnd with the
//    command queue, for a window of the class UnrealWindow) must come back with
//    the mod's Present, know its queue, present frames, resize, and go on when
//    the game makes a second one for the same window.
//  - The same for a D3D11 one made with the old CreateSwapChain.
//  - A swap chain for any other window (another tool's throwaway) must keep its
//    class's vtable, and a hook put into that class's vtable afterwards - UEVR's
//    way, moving into the object on the first frame it gets - must get the
//    game's frames through the mod's hook; so must a class hook that calls the
//    object's vtable again, once, without coming back into itself.
//  - A wrapper the way Special K wraps (the exe's own CreateDXGIFactory1 import
//    slot is pointed at a stand-in first, so the mod takes the stand-in for the
//    original): a factory and a swap chain proxy of the test's own, the swap
//    chain one answering Special K's unwrap IID and, as Special K's does,
//    handing itself back from a QueryInterface for a higher interface WITHOUT a
//    reference. The mod must adopt it without asking it any such thing (or the
//    wrapper is destroyed under the game). It has a virtual destructor, as
//    OptiScaler's does, in the vtable slot after the interface's: the game's
//    Release must still reach it through the copy, and a Present through it must
//    reach the real swap chain.
//  - A tool that hooks that wrapper's class vtable in place as the swap chain is
//    made, and finds what it replaced by the vtable the object has at the call:
//    with the object on the mod's copy it would find nothing. Its Present,
//    ResizeBuffers, Present1, SetColorSpace1 and ResizeBuffers1 must each find
//    their original, the swap chain must be on its copy again after each call,
//    and a vtable another tool gives it during such a call must be left as it is.
// The log the mod writes into <dir> says the same.
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "../src/mem.h"

namespace {

int g_failures = 0;
HMODULE g_proxy = nullptr;

void check(bool ok, const char* what) {
  std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_failures;
}

bool in_proxy(const void* fn) {
  HMODULE owner = nullptr;
  return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCSTR>(fn), &owner) &&
         owner == g_proxy;
}

void** vtable_of(const void* obj) { return *static_cast<void** const*>(obj); }

// --- a wrapper the way Special K wraps ---------------------------------------------------------
constexpr GUID kUnwrappedSpecialK = {0xe8a33b4a, 0x1405, 0x424c, {0xae, 0x88, 0x0d, 0x3e, 0x9d, 0x46, 0xc9, 0x14}};

struct FakeSwapChain final : IDXGISwapChain4 {
  IDXGISwapChain4* real;
  LONG refs = 1;
  UINT ver = 1;  // made through CreateSwapChain: IDXGISwapChain1, as Special K's constructor has it
  static inline void** class_vt = nullptr;
  static inline bool destroyed = false;
  static inline int promotions = 0;  // QueryInterfaces for a higher version: the ones that must not happen
  static inline int presents = 0;

  explicit FakeSwapChain(IDXGISwapChain4* r) : real(r) { class_vt = vtable_of(this); }
  // OptiScaler's proxy has one: the slot after the interface's 41, reached
  // through the object's vtable pointer by `delete this` - the copy must hold it.
  virtual ~FakeSwapChain() { destroyed = true; }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, kUnwrappedSpecialK)) {
      real->AddRef();
      *out = real;
      return S_OK;
    }
    UINT want = 99;
    if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(IDXGIObject)) ||
        IsEqualIID(riid, __uuidof(IDXGIDeviceSubObject)) || IsEqualIID(riid, __uuidof(IDXGISwapChain)))
      want = 0;
    else if (IsEqualIID(riid, __uuidof(IDXGISwapChain1))) want = 1;
    else if (IsEqualIID(riid, __uuidof(IDXGISwapChain2))) want = 2;
    else if (IsEqualIID(riid, __uuidof(IDXGISwapChain3))) want = 3;
    else if (IsEqualIID(riid, __uuidof(IDXGISwapChain4))) want = 4;
    if (want == 99) return real->QueryInterface(riid, out);
    if (want > ver) {
      ++promotions;
      ver = want;  // Special K: the inner object promoted, itself handed back - and no AddRef
    } else {
      AddRef();
    }
    *out = this;
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs)); }
  ULONG STDMETHODCALLTYPE Release() override {
    const LONG n = InterlockedDecrement(&refs);
    if (n == 0) {
      real->Release();
      delete this;  // the virtual destructor: through the vtable pointer, past the interface's slots
    }
    return static_cast<ULONG>(n);
  }
  // IDXGIObject
  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, UINT n, const void* d) override { return real->SetPrivateData(g, n, d); }
  HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID g, const IUnknown* u) override { return real->SetPrivateDataInterface(g, u); }
  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, UINT* n, void* d) override { return real->GetPrivateData(g, n, d); }
  HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** p) override { return real->GetParent(riid, p); }
  // IDXGIDeviceSubObject
  HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** p) override { return real->GetDevice(riid, p); }
  // IDXGISwapChain
  HRESULT STDMETHODCALLTYPE Present(UINT s, UINT f) override {
    ++presents;
    return real->Present(s, f);
  }
  HRESULT STDMETHODCALLTYPE GetBuffer(UINT i, REFIID riid, void** p) override { return real->GetBuffer(i, riid, p); }
  HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL f, IDXGIOutput* o) override { return real->SetFullscreenState(f, o); }
  HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* f, IDXGIOutput** o) override { return real->GetFullscreenState(f, o); }
  HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* d) override { return real->GetDesc(d); }
  HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl) override { return real->ResizeBuffers(n, w, h, f, fl); }
  HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* m) override { return real->ResizeTarget(m); }
  HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** o) override { return real->GetContainingOutput(o); }
  HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* s) override { return real->GetFrameStatistics(s); }
  HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* n) override { return real->GetLastPresentCount(n); }
  // IDXGISwapChain1
  HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* d) override { return real->GetDesc1(d); }
  HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* d) override { return real->GetFullscreenDesc(d); }
  HRESULT STDMETHODCALLTYPE GetHwnd(HWND* h) override { return real->GetHwnd(h); }
  HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID riid, void** p) override { return real->GetCoreWindow(riid, p); }
  HRESULT STDMETHODCALLTYPE Present1(UINT s, UINT f, const DXGI_PRESENT_PARAMETERS* p) override { return real->Present1(s, f, p); }
  BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override { return real->IsTemporaryMonoSupported(); }
  HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** o) override { return real->GetRestrictToOutput(o); }
  HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA* c) override { return real->SetBackgroundColor(c); }
  HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA* c) override { return real->GetBackgroundColor(c); }
  HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION r) override { return real->SetRotation(r); }
  HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* r) override { return real->GetRotation(r); }
  // IDXGISwapChain2
  HRESULT STDMETHODCALLTYPE SetSourceSize(UINT w, UINT h) override { return real->SetSourceSize(w, h); }
  HRESULT STDMETHODCALLTYPE GetSourceSize(UINT* w, UINT* h) override { return real->GetSourceSize(w, h); }
  HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT n) override { return real->SetMaximumFrameLatency(n); }
  HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* n) override { return real->GetMaximumFrameLatency(n); }
  HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override { return real->GetFrameLatencyWaitableObject(); }
  HRESULT STDMETHODCALLTYPE SetMatrixTransform(const DXGI_MATRIX_3X2_F* m) override { return real->SetMatrixTransform(m); }
  HRESULT STDMETHODCALLTYPE GetMatrixTransform(DXGI_MATRIX_3X2_F* m) override { return real->GetMatrixTransform(m); }
  // IDXGISwapChain3
  UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override { return real->GetCurrentBackBufferIndex(); }
  HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE c, UINT* s) override { return real->CheckColorSpaceSupport(c, s); }
  HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE c) override { return real->SetColorSpace1(c); }
  HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl, const UINT* m, IUnknown* const* q) override {
    return real->ResizeBuffers1(n, w, h, f, fl, m, q);
  }
  // IDXGISwapChain4
  HRESULT STDMETHODCALLTYPE SetHDRMetaData(DXGI_HDR_METADATA_TYPE t, UINT n, void* d) override { return real->SetHDRMetaData(t, n, d); }
};

// Called on each swap chain proxy the wrapper's factory makes, before it is
// handed back: where a tool that hooks the factory's calls inside the mod's
// sees the new swap chain.
void (*g_after_create)(IDXGISwapChain*) = nullptr;

struct FakeFactory final : IDXGIFactory2 {
  IDXGIFactory2* real;
  LONG refs = 1;
  explicit FakeFactory(IDXGIFactory2* r) : real(r) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
    if (!out) return E_POINTER;
    for (const IID* iid : {&__uuidof(IUnknown), &__uuidof(IDXGIObject), &__uuidof(IDXGIFactory), &__uuidof(IDXGIFactory1),
                           &__uuidof(IDXGIFactory2)})
      if (IsEqualIID(riid, *iid)) {
        AddRef();
        *out = this;
        return S_OK;
      }
    return real->QueryInterface(riid, out);
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs)); }
  ULONG STDMETHODCALLTYPE Release() override {
    const LONG n = InterlockedDecrement(&refs);
    if (n == 0) {
      real->Release();
      delete this;
    }
    return static_cast<ULONG>(n);
  }
  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, UINT n, const void* d) override { return real->SetPrivateData(g, n, d); }
  HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID g, const IUnknown* u) override { return real->SetPrivateDataInterface(g, u); }
  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, UINT* n, void* d) override { return real->GetPrivateData(g, n, d); }
  HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** p) override { return real->GetParent(riid, p); }
  HRESULT STDMETHODCALLTYPE EnumAdapters(UINT i, IDXGIAdapter** a) override { return real->EnumAdapters(i, a); }
  HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND h, UINT f) override { return real->MakeWindowAssociation(h, f); }
  HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND* h) override { return real->GetWindowAssociation(h); }
  HRESULT STDMETHODCALLTYPE CreateSwapChain(IUnknown* dev, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out) override {
    IDXGISwapChain* sc = nullptr;
    const HRESULT hr = real->CreateSwapChain(dev, d, &sc);
    if (FAILED(hr) || !sc) return hr;
    IDXGISwapChain4* sc4 = nullptr;
    if (FAILED(sc->QueryInterface(__uuidof(IDXGISwapChain4), reinterpret_cast<void**>(&sc4))) || !sc4) {
      sc->Release();
      return E_NOINTERFACE;
    }
    sc->Release();
    *out = new FakeSwapChain(sc4);
    if (g_after_create) g_after_create(*out);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE m, IDXGIAdapter** a) override { return real->CreateSoftwareAdapter(m, a); }
  HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT i, IDXGIAdapter1** a) override { return real->EnumAdapters1(i, a); }
  BOOL STDMETHODCALLTYPE IsCurrent() override { return real->IsCurrent(); }
  BOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override { return real->IsWindowedStereoEnabled(); }
  HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IUnknown* dev, HWND h, const DXGI_SWAP_CHAIN_DESC1* d,
                                                   const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* f, IDXGIOutput* o,
                                                   IDXGISwapChain1** out) override {
    return real->CreateSwapChainForHwnd(dev, h, d, f, o, out);
  }
  HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(IUnknown* dev, IUnknown* w, const DXGI_SWAP_CHAIN_DESC1* d,
                                                         IDXGIOutput* o, IDXGISwapChain1** out) override {
    return real->CreateSwapChainForCoreWindow(dev, w, d, o, out);
  }
  HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE h, LUID* l) override { return real->GetSharedResourceAdapterLuid(h, l); }
  HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND h, UINT m, DWORD* c) override { return real->RegisterStereoStatusWindow(h, m, c); }
  HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE e, DWORD* c) override { return real->RegisterStereoStatusEvent(e, c); }
  void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD c) override { real->UnregisterStereoStatus(c); }
  HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(HWND h, UINT m, DWORD* c) override { return real->RegisterOcclusionStatusWindow(h, m, c); }
  HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE e, DWORD* c) override { return real->RegisterOcclusionStatusEvent(e, c); }
  void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD c) override { real->UnregisterOcclusionStatus(c); }
  HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(IUnknown* dev, const DXGI_SWAP_CHAIN_DESC1* d, IDXGIOutput* o,
                                                          IDXGISwapChain1** out) override {
    return real->CreateSwapChainForComposition(dev, d, o, out);
  }
};

// The stand-in for CreateDXGIFactory1 the mod takes for the original: DXGI's
// factory as it is, or - the wrapper part - a factory of the test's own around it.
using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
CreateFactoryFn g_real_create_factory1 = nullptr;
bool g_wrap = false;
HRESULT WINAPI standin_create_factory1(REFIID riid, void** out) {
  if (!g_wrap) return g_real_create_factory1(riid, out);
  IDXGIFactory2* real = nullptr;
  const HRESULT hr = g_real_create_factory1(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&real));
  if (FAILED(hr) || !real) return FAILED(hr) ? hr : E_FAIL;
  *out = new FakeFactory(real);
  return S_OK;
}

ID3D11Device* make_device() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  for (D3D_DRIVER_TYPE drv : {D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_HARDWARE}) {
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (SUCCEEDED(D3D11CreateDevice(nullptr, drv, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
      ctx->Release();
      return dev;
    }
  }
  return nullptr;
}

DXGI_SWAP_CHAIN_DESC chain_desc(HWND wnd) {
  DXGI_SWAP_CHAIN_DESC sd{};
  sd.BufferCount = 1;
  sd.BufferDesc.Width = 64;
  sd.BufferDesc.Height = 64;
  sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.OutputWindow = wnd;
  sd.SampleDesc.Count = 1;
  sd.Windowed = TRUE;
  sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
  return sd;
}

// The engine's window class and one of its windows, on screen.
LRESULT CALLBACK game_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
HWND make_game_window() {
  static const ATOM cls = [] {
    WNDCLASSW wc{};
    wc.lpfnWndProc = game_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UnrealWindow";
    return RegisterClassW(&wc);
  }();
  return cls ? CreateWindowExW(0, L"UnrealWindow", L"test_adopt", WS_POPUP | WS_VISIBLE, 0, 0, 320, 200, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr)
             : nullptr;
}
void pump() {
  MSG m;
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}
// Another tool's own window: of any other class.
HWND make_window() {
  return CreateWindowExA(0, "STATIC", "test_adopt", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
                         GetModuleHandleA(nullptr), nullptr);
}

// A window of another thread of the process - where another tool's throwaway
// swap chain goes.
struct OtherWindow {
  HWND hwnd = nullptr;
  HANDLE ready = CreateEventA(nullptr, TRUE, FALSE, nullptr);
  HANDLE done = CreateEventA(nullptr, TRUE, FALSE, nullptr);
  HANDLE thread = nullptr;
};
DWORD WINAPI other_window_thread(LPVOID p) {
  auto* w = static_cast<OtherWindow*>(p);
  w->hwnd = make_window();
  SetEvent(w->ready);
  WaitForSingleObject(w->done, INFINITE);
  if (w->hwnd) DestroyWindow(w->hwnd);
  return 0;
}

// UEVR, the way its D3D12 hook finds the game's frames: Present hooked in the
// class vtable of a throwaway swap chain of its own - the class the game's swap
// chain shares -; the first Present through it gives the class its slot back,
// copies the vtable the object has (the entry before it too), puts its own
// Present in the copy, points the object at the copy and calls on through the
// old vtable's slot - the mod's hook, for an adopted swap chain. Its later
// frames come in through the copy.
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
namespace moving {
void** class_vt = nullptr;
void* class_present = nullptr;  // what the class's slot held
void* object_present = nullptr; // what the object's own slot held: the mod's hook
void** old_vtable = nullptr;
int phase1 = 0, phase2 = 0, depth = 0, max_depth = 0;

HRESULT STDMETHODCALLTYPE present2(IDXGISwapChain* sc, UINT s, UINT f) {
  ++phase2;
  if (++depth > max_depth) max_depth = depth;
  const HRESULT hr = reinterpret_cast<PresentFn>(object_present)(sc, s, f);
  --depth;
  return hr;
}
HRESULT STDMETHODCALLTYPE present1(IDXGISwapChain* sc, UINT s, UINT f) {
  ++phase1;
  if (++depth > max_depth) max_depth = depth;
  hrcc::mem::write<void*>(reinterpret_cast<uintptr_t>(&class_vt[8]), class_present);
  old_vtable = vtable_of(sc);
  auto** copy = new void*[65];
  std::memcpy(copy, old_vtable - 1, 65 * sizeof(void*));
  object_present = old_vtable[8];
  copy[1 + 8] = reinterpret_cast<void*>(&present2);
  *reinterpret_cast<void***>(sc) = copy + 1;
  const HRESULT hr = reinterpret_cast<PresentFn>(object_present)(sc, s, f);
  --depth;
  return hr;
}
}  // namespace moving

// A hook in the class's vtable that calls the object's own vtable again: the
// mod's hook, called back while its first call is on its way on, must go on to
// DXGI and not back into the class's slot (it would never end).
namespace redispatch {
void** class_vt = nullptr;
void* class_present = nullptr;
int calls = 0;
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain* sc, UINT s, UINT f) {
  if (++calls > 3) return reinterpret_cast<PresentFn>(class_present)(sc, s, f);  // the test's own brake
  return sc->Present(s, f);
}
}  // namespace redispatch

// A tool that hooks a swap chain class's vtable in place and finds what it
// replaced by the vtable the object has at the time of the call. Its functions
// are reached through stubs in memory no module owns, as a hooking library's
// are: the mod tells another tool's function from the wrapper's own by where it
// is. A call that finds no original counts as lost (such a tool calls address 0).
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using SetColorSpace1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE);
using Resize1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
namespace keyed {
constexpr int kSlots[] = {8, 13, 22, 38, 39};
void** class_vt = nullptr;
void* orig[64] = {};
int calls[64] = {};
int lost = 0;
bool move_once = false;     // the next Present gives the object a vtable of its own, as UEVR does
void** moved_to = nullptr;  // that vtable

void* original_of(void* obj, int slot) {
  ++calls[slot];
  if (vtable_of(obj) == class_vt) return orig[slot];
  ++lost;
  return nullptr;
}
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain* sc, UINT s, UINT f) {
  const auto fn = reinterpret_cast<PresentFn>(original_of(sc, 8));
  if (!fn) return E_FAIL;
  if (move_once) {
    move_once = false;
    auto** copy = new void*[65];
    std::memcpy(copy, class_vt - 1, 65 * sizeof(void*));
    moved_to = copy + 1;
    *reinterpret_cast<void***>(sc) = moved_to;
  }
  return fn(sc, s, f);
}
HRESULT STDMETHODCALLTYPE resize(IDXGISwapChain* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl) {
  const auto fn = reinterpret_cast<ResizeFn>(original_of(sc, 13));
  return fn ? fn(sc, n, w, h, f, fl) : E_FAIL;
}
HRESULT STDMETHODCALLTYPE present1(IDXGISwapChain1* sc, UINT s, UINT f, const DXGI_PRESENT_PARAMETERS* p) {
  const auto fn = reinterpret_cast<Present1Fn>(original_of(sc, 22));
  return fn ? fn(sc, s, f, p) : E_FAIL;
}
HRESULT STDMETHODCALLTYPE set_color_space1(IDXGISwapChain3* sc, DXGI_COLOR_SPACE_TYPE c) {
  const auto fn = reinterpret_cast<SetColorSpace1Fn>(original_of(sc, 38));
  return fn ? fn(sc, c) : E_FAIL;
}
HRESULT STDMETHODCALLTYPE resize1(IDXGISwapChain3* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl, const UINT* m,
                                  IUnknown* const* q) {
  const auto fn = reinterpret_cast<Resize1Fn>(original_of(sc, 39));
  return fn ? fn(sc, n, w, h, f, fl, m, q) : E_FAIL;
}

// `mov rax, to; jmp rax`, in a page of its own.
void* stub_to(void* to) {
  auto* p = static_cast<unsigned char*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  if (!p) return nullptr;
  p[0] = 0x48;
  p[1] = 0xB8;
  std::memcpy(p + 2, &to, sizeof(to));
  p[10] = 0xFF;
  p[11] = 0xE0;
  FlushInstructionCache(GetCurrentProcess(), p, 16);
  return p;
}

void patch(IDXGISwapChain* sc) {
  if (class_vt) return;
  class_vt = vtable_of(sc);
  void* const fns[] = {reinterpret_cast<void*>(&present), reinterpret_cast<void*>(&resize), reinterpret_cast<void*>(&present1),
                       reinterpret_cast<void*>(&set_color_space1), reinterpret_cast<void*>(&resize1)};
  for (int i = 0; i < 5; ++i) {
    orig[kSlots[i]] = class_vt[kSlots[i]];
    hrcc::mem::write<void*>(reinterpret_cast<uintptr_t>(&class_vt[kSlots[i]]), stub_to(fns[i]));
  }
}
void unpatch() {
  if (!class_vt) return;
  for (int slot : kSlots) hrcc::mem::write<void*>(reinterpret_cast<uintptr_t>(&class_vt[slot]), orig[slot]);
  class_vt = nullptr;
}
}  // namespace keyed

// The game's own way: a D3D12 queue, the factory of CreateDXGIFactory2, a flip
// model swap chain for the engine's window.
struct Dx12Kit {
  ID3D12Device* dev = nullptr;
  ID3D12CommandQueue* queue = nullptr;
  ID3D12CommandAllocator* alloc = nullptr;
  ID3D12Fence* fence = nullptr;
  HANDLE event = nullptr;
  UINT64 value = 0;
  void idle() {
    queue->Signal(fence, ++value);
    fence->SetEventOnCompletion(value, event);
    WaitForSingleObject(event, 5000);
  }
};
bool make_dx12(Dx12Kit& k) {
  const HMODULE d3d12 = LoadLibraryA("d3d12.dll");
  const auto create = d3d12 ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
  if (!create || FAILED(create(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&k.dev)))) return false;
  D3D12_COMMAND_QUEUE_DESC qd{};
  k.event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  return SUCCEEDED(k.dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&k.queue))) &&
         SUCCEEDED(k.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&k.fence)));
}
DXGI_SWAP_CHAIN_DESC1 chain_desc1(DXGI_FORMAT format, UINT buffers) {
  DXGI_SWAP_CHAIN_DESC1 sd{};
  sd.Width = 320;
  sd.Height = 200;
  sd.Format = format;
  sd.SampleDesc.Count = 1;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.BufferCount = buffers;
  sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  return sd;
}
template <typename CreateFactory2>
void d3d12_part(CreateFactory2 create2) {
  IDXGIFactory2* f = nullptr;
  HRESULT hr = create2(0, __uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f));
  std::printf("  CreateDXGIFactory2 = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(f));
  check(SUCCEEDED(hr) && f, "a factory is made through it");
  if (FAILED(hr) || !f) return;
  check(in_proxy(vtable_of(f)[15]), "its CreateSwapChainForHwnd (slot 15) is the mod's");
  Dx12Kit k;
  if (!make_dx12(k)) {
    std::printf("  (no D3D12 device here - its swap chains are not tested)\n");
    f->Release();
    return;
  }
  HWND wnd = make_game_window();
  DXGI_SWAP_CHAIN_DESC1 sd = chain_desc1(DXGI_FORMAT_R10G10B10A2_UNORM, 3);
  IDXGISwapChain1* sc = nullptr;
  hr = f->CreateSwapChainForHwnd(k.queue, wnd, &sd, nullptr, nullptr, &sc);
  std::printf("  CreateSwapChainForHwnd (D3D12, three 10-bit buffers) = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(sc));
  check(SUCCEEDED(hr) && sc, "a D3D12 swap chain is made for the engine's window");
  if (SUCCEEDED(hr) && sc) {
    check(in_proxy(vtable_of(sc)[8]) && in_proxy(vtable_of(sc)[22]) && in_proxy(vtable_of(sc)[13]) && in_proxy(vtable_of(sc)[39]),
          "its Present, Present1, ResizeBuffers and ResizeBuffers1 are the mod's");
    IDXGISwapChain3* sc3 = nullptr;
    check(SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&sc3))) && sc3, "it is an IDXGISwapChain3");
    int good = 0;
    for (int i = 0; i < 30; ++i) {
      pump();
      if (sc->Present(0, 0) == S_OK) ++good;
    }
    check(good == 30, "thirty frames are presented through the mod's hook");
    if (sc3) {
      const UINT before = sc3->GetCurrentBackBufferIndex();
      sc->Present(0, 0);
      check(sc3->GetCurrentBackBufferIndex() == (before + 1) % 3, "each one once: the back buffer goes on by one");
    }
    k.idle();
    hr = sc->ResizeBuffers(3, 400, 240, DXGI_FORMAT_R10G10B10A2_UNORM, 0);
    std::printf("  ResizeBuffers = 0x%08lX\n", static_cast<unsigned long>(hr));
    check(SUCCEEDED(hr) && sc->Present(0, 0) == S_OK, "resized as nothing holds its buffers, and it presents again");
    if (sc3) sc3->Release();
    k.idle();
    const ULONG left = sc->Release();
    check(left == 0, "the game's Release ends it: the mod holds no reference");
    // Another for the same window: frame generation switched, a new display mode.
    sc = nullptr;
    sd = chain_desc1(DXGI_FORMAT_R8G8B8A8_UNORM, 2);
    hr = f->CreateSwapChainForHwnd(k.queue, wnd, &sd, nullptr, nullptr, &sc);
    std::printf("  a second CreateSwapChainForHwnd = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(sc));
    check(SUCCEEDED(hr) && sc && in_proxy(vtable_of(sc)[8]), "a second one for the same window is made and adopted too");
    if (SUCCEEDED(hr) && sc) {
      check(sc->Present(0, 0) == S_OK && sc->Present(0, 0) == S_OK, "and presents");
      k.idle();
      sc->Release();
    }
    IDXGISwapChain1* other = nullptr;
    HWND own = make_window();
    hr = f->CreateSwapChainForHwnd(k.queue, own, &sd, nullptr, nullptr, &other);
    check(SUCCEEDED(hr) && other && !in_proxy(vtable_of(other)[8]), "one for another tool's window keeps its class's vtable");
    if (other) other->Release();
    if (own) DestroyWindow(own);
  }
  f->Release();
  if (wnd) DestroyWindow(wnd);
}

int count_in_log(const char* path, const char* what) {
  int n = 0;
  if (FILE* f = std::fopen(path, "r")) {
    char line[2048];
    while (std::fgets(line, sizeof(line), f))
      if (std::strstr(line, what)) ++n;
    std::fclose(f);
  }
  return n;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: test_adopt.exe <dir with steam_api64.dll and steam_api64_orig.dll>\n");
    return 2;
  }
  SetCurrentDirectoryA(argv[1]);

  // This exe's own import slot for CreateDXGIFactory1, pointed at the stand-in
  // before the mod looks: the mod then calls the stand-in as the original.
  const uintptr_t slot = hrcc::mem::iat_slot(GetModuleHandleA(nullptr), "dxgi.dll", "CreateDXGIFactory1");
  check(slot != 0, "this exe imports CreateDXGIFactory1 from dxgi.dll");
  if (!slot) return 1;
  g_real_create_factory1 = hrcc::mem::read<CreateFactoryFn>(slot);
  hrcc::mem::write<void*>(slot, reinterpret_cast<void*>(&standin_create_factory1));

  char path[MAX_PATH];
  std::snprintf(path, sizeof(path), "%s\\steam_api64.dll", argv[1]);
  g_proxy = LoadLibraryA(path);
  std::printf("LoadLibrary(%s) = %p (error %lu)\n", path, static_cast<void*>(g_proxy), g_proxy ? 0 : GetLastError());
  if (!g_proxy) return 1;
  check(hrcc::mem::read<void*>(slot) != reinterpret_cast<void*>(&standin_create_factory1), "the mod hooked the import slot");

  std::printf("the engine's way to a factory: CreateDXGIFactory2, by name\n");
  using CreateFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
  const HMODULE dxgi = LoadLibraryA("dxgi.dll");
  const auto create2 = reinterpret_cast<CreateFactory2Fn>(GetProcAddress(dxgi, "CreateDXGIFactory2"));
  check(create2 && in_proxy(reinterpret_cast<void*>(create2)), "GetProcAddress answers for CreateDXGIFactory2 with the mod's");
  check(!in_proxy(reinterpret_cast<void*>(GetProcAddress(dxgi, "DXGIGetDebugInterface1"))) &&
            !in_proxy(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "Sleep"))),
        "and for every other name with the function asked for");
  SetLastError(0);
  check(!GetProcAddress(dxgi, "CreateDXGIFactoryNoSuch") && GetLastError() == ERROR_PROC_NOT_FOUND,
        "a name there is not: none, with the error set");
  if (create2) d3d12_part(create2);

  std::printf("DXGI's own factory\n");
  IDXGIFactory1* factory = nullptr;
  HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory));
  std::printf("  CreateDXGIFactory1 = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(factory));
  check(SUCCEEDED(hr) && factory, "a factory is made");
  if (FAILED(hr) || !factory) return 1;
  void** fvt = vtable_of(factory);
  check(in_proxy(fvt[10]), "its CreateSwapChain (slot 10) is the mod's");
  check(!in_proxy(fvt[7]), "its EnumAdapters (slot 7) is DXGI's");
  IDXGIFactory2* factory2 = nullptr;
  hr = factory->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2));
  std::printf("  QueryInterface(IDXGIFactory2) = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(factory2));
  if (SUCCEEDED(hr) && factory2) {
    void** f2vt = vtable_of(factory2);
    check(in_proxy(f2vt[15]), "what it hands out for IDXGIFactory2 has the mod's CreateSwapChainForHwnd (slot 15)");
    check(in_proxy(f2vt[0]), "and the mod's QueryInterface (slot 0)");
    IDXGIAdapter* adapter = nullptr;
    hr = factory2->EnumAdapters(0, &adapter);
    check(SUCCEEDED(hr) || hr == DXGI_ERROR_NOT_FOUND, "a call through the hooked vtable reaches DXGI (EnumAdapters)");
    if (adapter) adapter->Release();
  }

  std::printf("DXGI's own swap chain (needs a device)\n");
  ID3D11Device* dev = make_device();
  std::printf("  D3D11CreateDevice: %s\n", dev ? "a device" : "none");
  HWND wnd = dev ? make_game_window() : nullptr;
  if (dev) {
    DXGI_SWAP_CHAIN_DESC sd = chain_desc(wnd);
    IDXGISwapChain* sc = nullptr;
    hr = factory->CreateSwapChain(dev, &sd, &sc);
    std::printf("  CreateSwapChain = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(sc));
    check(SUCCEEDED(hr) && sc, "a swap chain is made through the hooked factory");
    if (SUCCEEDED(hr) && sc) {
      void** svt = vtable_of(sc);
      check(in_proxy(svt[8]), "its Present (slot 8) is the mod's");
      check(in_proxy(svt[13]), "its ResizeBuffers (slot 13) is the mod's");
      check(!in_proxy(svt[12]), "its GetDesc (slot 12) is DXGI's");
      DXGI_SWAP_CHAIN_DESC got{};
      check(SUCCEEDED(sc->GetDesc(&got)) && got.OutputWindow == wnd, "GetDesc through the copy answers");
      hr = sc->Present(0, DXGI_PRESENT_TEST);
      std::printf("  Present(DXGI_PRESENT_TEST) = 0x%08lX\n", static_cast<unsigned long>(hr));
      check(hr == S_OK || hr == DXGI_STATUS_OCCLUDED, "a Present through the mod's hook reaches DXGI's");
      check(!in_proxy(vtable_of(sc)[10]), "its SetFullscreenState (slot 10) is DXGI's");

      std::printf("another tool's swap chain in the game (UEVR's)\n");
      OtherWindow other;
      other.thread = CreateThread(nullptr, 0, other_window_thread, &other, 0, nullptr);
      WaitForSingleObject(other.ready, 5000);
      IDXGISwapChain* osc = nullptr;
      DXGI_SWAP_CHAIN_DESC od = chain_desc(other.hwnd);
      hr = other.hwnd ? factory->CreateSwapChain(dev, &od, &osc) : E_FAIL;
      std::printf("  CreateSwapChain for another thread's window = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(osc));
      check(SUCCEEDED(hr) && osc, "a swap chain for a window of another thread is made through the hooked factory");
      if (SUCCEEDED(hr) && osc) {
        void** cvt = vtable_of(osc);
        check(!in_proxy(cvt[8]), "it keeps its class's vtable - not the game's, so not adopted");
        check(cvt != vtable_of(sc) && vtable_of(sc)[-1] == cvt[-1],
              "the game's copy has the entry before the class's vtable too (where MSVC keeps type information)");

        // UEVR's hook, into the class's vtable after the game's swap chain was adopted.
        moving::class_vt = cvt;
        moving::class_present = cvt[8];
        hrcc::mem::write<void*>(reinterpret_cast<uintptr_t>(&cvt[8]), reinterpret_cast<void*>(&moving::present1));
        hr = sc->Present(0, DXGI_PRESENT_TEST);
        check(moving::phase1 == 1, "the game's Present reaches a hook put into the class's vtable after the adoption (UEVR)");
        check(cvt[8] == moving::class_present && moving::old_vtable && in_proxy(moving::object_present),
              "it gave the class its slot back and moved into the object, calling on to the mod's hook");
        check((hr == S_OK || hr == DXGI_STATUS_OCCLUDED) && moving::max_depth == 1,
              "and the mod's hook, called again from inside it, went on to DXGI (not back into the class)");
        hr = sc->Present(0, DXGI_PRESENT_TEST);
        check(moving::phase2 == 1 && moving::phase1 == 1 && (hr == S_OK || hr == DXGI_STATUS_OCCLUDED),
              "the next Present comes through its hook in the object and on through the mod's to DXGI");
        if (moving::old_vtable) *reinterpret_cast<void***>(sc) = moving::old_vtable;  // its unhook

        redispatch::class_vt = cvt;
        redispatch::class_present = cvt[8];
        hrcc::mem::write<void*>(reinterpret_cast<uintptr_t>(&cvt[8]), reinterpret_cast<void*>(&redispatch::present));
        hr = sc->Present(0, DXGI_PRESENT_TEST);
        hrcc::mem::write<void*>(reinterpret_cast<uintptr_t>(&cvt[8]), redispatch::class_present);
        check(redispatch::calls == 1 && (hr == S_OK || hr == DXGI_STATUS_OCCLUDED),
              "a class hook that calls the object's vtable again gets the frame once, and it reaches DXGI");
        osc->Release();
      }
      SetEvent(other.done);
      if (other.thread) {
        WaitForSingleObject(other.thread, 5000);
        CloseHandle(other.thread);
      }
      sc->Release();
    }
  } else {
    std::printf("  (no D3D11 device here - the swap chain parts are not tested)\n");
  }
  if (factory2) factory2->Release();
  factory->Release();

  std::printf("a wrapper's factory and swap chain (the way Special K wraps)\n");
  g_wrap = true;
  IDXGIFactory1* wf = nullptr;
  hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&wf));
  check(SUCCEEDED(hr) && wf, "the wrapper's factory comes back through the mod's import hook");
  if (SUCCEEDED(hr) && wf) {
    void** wvt = vtable_of(wf);
    check(in_proxy(wvt[10]), "its CreateSwapChain (slot 10) is the mod's, in the wrapper's own vtable");
    if (dev) {
      DXGI_SWAP_CHAIN_DESC sd = chain_desc(wnd);
      IDXGISwapChain* sc = nullptr;
      hr = wf->CreateSwapChain(dev, &sd, &sc);
      std::printf("  CreateSwapChain = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(sc));
      check(SUCCEEDED(hr) && sc, "a swap chain proxy is made through it");
      if (SUCCEEDED(hr) && sc) {
        auto* fake = static_cast<FakeSwapChain*>(sc);
        check(vtable_of(sc) != FakeSwapChain::class_vt, "the mod adopted it (its vtable is a copy)");
        check(in_proxy(vtable_of(sc)[8]), "its Present (slot 8) is the mod's");
        check(!in_proxy(vtable_of(sc)[12]), "its GetDesc (slot 12) is the wrapper's");
        check(FakeSwapChain::promotions == 0, "the mod asked it for no higher interface (Special K's reference bug)");
        check(!FakeSwapChain::destroyed && fake->refs == 1, "the wrapper is alive with its one reference");
        DXGI_SWAP_CHAIN_DESC got{};
        check(SUCCEEDED(sc->GetDesc(&got)) && got.OutputWindow == wnd, "GetDesc through the copy answers");
        hr = sc->Present(0, DXGI_PRESENT_TEST);
        check((hr == S_OK || hr == DXGI_STATUS_OCCLUDED) && FakeSwapChain::presents == 1,
              "a Present through the mod's hook reaches the wrapper's, and DXGI's under it");
        sc->Release();
        check(FakeSwapChain::destroyed,
              "the game's Release still destroys it through the copy - its virtual destructor, past the interface's slots");
      }
    }
    wf->Release();
  }

  std::printf("another tool's hooks in the wrapper's class vtable, keyed by the vtable an object has\n");
  g_after_create = [](IDXGISwapChain* sc) { keyed::patch(sc); };
  IDXGIFactory1* kf = nullptr;
  hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&kf));
  if (SUCCEEDED(hr) && kf && dev) {
    FakeSwapChain::destroyed = false;
    FakeSwapChain::presents = 0;
    DXGI_SWAP_CHAIN_DESC sd = chain_desc(wnd);
    IDXGISwapChain* sc = nullptr;
    hr = kf->CreateSwapChain(dev, &sd, &sc);
    std::printf("  CreateSwapChain = 0x%08lX, %p\n", static_cast<unsigned long>(hr), static_cast<void*>(sc));
    check(SUCCEEDED(hr) && sc && keyed::class_vt == FakeSwapChain::class_vt,
          "a swap chain proxy is made, the tool's hooks put into its class's vtable as it was made");
    if (SUCCEEDED(hr) && sc) {
      void** const copy = vtable_of(sc);
      check(copy != FakeSwapChain::class_vt && in_proxy(copy[8]), "the mod adopted it (its vtable is a copy, Present the mod's)");
      check(in_proxy(copy[38]), "its SetColorSpace1 (slot 38), the tool's in the class, is the mod's in the copy");
      check(!in_proxy(copy[12]) && copy[12] == FakeSwapChain::class_vt[12], "its GetDesc (slot 12) is still the wrapper's");
      hr = sc->Present(0, DXGI_PRESENT_TEST);
      check(keyed::calls[8] == 1 && keyed::lost == 0, "a Present reaches the tool's hook, which finds its original");
      check((hr == S_OK || hr == DXGI_STATUS_OCCLUDED) && FakeSwapChain::presents == 1,
            "and the frame reaches the wrapper's Present, and DXGI's under it");
      check(vtable_of(sc) == copy, "the swap chain is on its copy again after the call");
      auto* sc1 = static_cast<IDXGISwapChain1*>(static_cast<FakeSwapChain*>(sc));
      auto* sc3 = static_cast<IDXGISwapChain3*>(static_cast<FakeSwapChain*>(sc));
      DXGI_PRESENT_PARAMETERS pp{};
      hr = sc1->Present1(0, DXGI_PRESENT_TEST, &pp);
      check(keyed::calls[22] == 1 && keyed::lost == 0 && vtable_of(sc) == copy, "Present1 the same");
      hr = sc3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
      std::printf("  SetColorSpace1 = 0x%08lX\n", static_cast<unsigned long>(hr));
      check(keyed::calls[38] == 1 && keyed::lost == 0 && vtable_of(sc) == copy,
            "SetColorSpace1 the same");
      hr = sc->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
      std::printf("  ResizeBuffers = 0x%08lX\n", static_cast<unsigned long>(hr));
      check(keyed::calls[13] == 1 && keyed::lost == 0 && vtable_of(sc) == copy, "ResizeBuffers the same");
      hr = sc3->ResizeBuffers1(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0, nullptr, nullptr);
      std::printf("  ResizeBuffers1 = 0x%08lX\n", static_cast<unsigned long>(hr));
      check(keyed::calls[39] == 1 && keyed::lost == 0 && vtable_of(sc) == copy, "ResizeBuffers1 the same");
      DXGI_SWAP_CHAIN_DESC got{};
      check(SUCCEEDED(sc->GetDesc(&got)) && got.OutputWindow == wnd, "GetDesc through the copy answers");

      keyed::move_once = true;
      hr = sc->Present(0, DXGI_PRESENT_TEST);
      check(keyed::moved_to && vtable_of(sc) == keyed::moved_to && keyed::lost == 0 && FakeSwapChain::presents == 2,
            "a vtable the tool gives the swap chain during such a call is left as it is");
      *reinterpret_cast<void***>(sc) = copy;  // the test's own, to go on
      hr = sc->Present(0, DXGI_PRESENT_TEST);
      check(keyed::calls[8] == 3 && keyed::lost == 0 && FakeSwapChain::presents == 3 && vtable_of(sc) == copy,
            "back on its copy, the next Present goes through as before");
      sc->Release();
      check(FakeSwapChain::destroyed, "the game's Release still destroys it through the copy");
    }
  } else if (!dev) {
    std::printf("  (no D3D11 device here - not tested)\n");
  }
  if (kf) kf->Release();
  g_after_create = nullptr;
  keyed::unpatch();
  g_wrap = false;
  if (wnd) DestroyWindow(wnd);
  if (dev) dev->Release();

  std::snprintf(path, sizeof(path), "%s\\HRCabbyCodes.log", argv[1]);
  if (dev) {
    check(count_in_log(path, "is not the game's - it keeps its class's vtable") >= 1, "the log names the other tool's swap chain");
    check(count_in_log(path, "another tool had its own functions in the swap chain's class vtable") == 1,
          "the log names another tool's functions in a swap chain class once (the keyed tool's, not DXGI's or the wrapper's)");
    check(count_in_log(path, "was given another vtable") == 1, "and the vtable given during a call on, once");
  }
  std::printf("\nthe log (%s\\HRCabbyCodes.log), the overlay's lines:\n", argv[1]);
  if (FILE* f = std::fopen(path, "r")) {
    char line[1024];
    while (std::fgets(line, sizeof(line), f))
      if (std::strstr(line, "overlay:")) std::printf("  %s", line);
    std::fclose(f);
  }
  std::printf("FreeLibrary = %d\n", FreeLibrary(g_proxy));
  std::printf("\n%s: %d failure(s)\n", g_failures ? "FAILED" : "passed", g_failures);
  return g_failures ? 1 : 0;
}
