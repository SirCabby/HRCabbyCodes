// The panel on the screen, through the built DLL: a program that shows frames the
// way the game does - a window of the engine's class whose messages one thread
// reads, and another that clears and presents a flip-model swap chain - loads the
// DLL and reads back what was presented.
//
//   x86_64-w64-mingw32-g++ -std=c++20 -O2 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -static tests/test_present.cpp
//       -ldxguid -luser32 -o tests/build/test_present.exe
//   cp build/steam_api64.dll <dir>/; cp "$GAME_DIR/steam_api64_orig.dll" <dir>/
//   wine tests/build/test_present.exe <dir> <mode> [picture.ppm]
//
// It needs a D3D12 device (a scratch Wine prefix without a display does with
// Mesa's software Vulkan driver, VK_DRIVER_FILES). The engine is not there, so the
// panel (AlwaysShow in the ini) says that it waits for it: enough to see that it
// is drawn, where, and in which colours. The modes:
//
//   adopted  Direct3D 12, the DLL loaded before the swap chain is made: the game's way
//   hdr      the same with 10-bit buffers and the HDR10 colour space: the panel's white
//            must be a comfortable one, not the display's brightest (where the display
//            has no HDR10 the test answers for it)
//   late     the swap chain made before the DLL comes: nothing to adopt, so the class
//            hook goes in after 10 s and the command queue is looked for (Windows' DXGI
//            and DXVK's have one class for both APIs; Wine's own has two: not there)
//   dx11     Direct3D 11
//   off      Disable = overlay: no panel - but the window still ticks the mod
//
// In each, the toggle key must take the panel away and bring it back, a resize
// must go through with the panel up, and the game's thread must get every message.
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
void check(bool ok, const char* what) {
  std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
  std::fflush(stdout);
  if (!ok) ++g_failures;
}

constexpr float kClear[4] = {0.10f, 0.20f, 0.30f, 1.0f};
UINT g_w = 1280, g_h = 720;

// --- the window and its thread -------------------------------------------------------------
HWND g_window = nullptr;
std::atomic<int> g_keys_seen{0}, g_ticks_leaked{0};
UINT g_tick_msg = 0;
LRESULT CALLBACK game_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_KEYDOWN) ++g_keys_seen;
  if (m == g_tick_msg) ++g_ticks_leaked;
  return DefWindowProcW(h, m, w, l);
}
DWORD WINAPI window_thread(LPVOID ready) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = game_proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"UnrealWindow";
  RegisterClassW(&wc);
  g_window = CreateWindowExW(0, L"UnrealWindow", L"test_present", WS_POPUP | WS_VISIBLE, 0, 0, static_cast<int>(g_w),
                             static_cast<int>(g_h), nullptr, nullptr, wc.hInstance, nullptr);
  SetForegroundWindow(g_window);
  SetEvent(static_cast<HANDLE>(ready));
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);  // (the engine reads a frame's messages at its start)
  return 0;
}
void press(int vk) {
  PostMessageW(g_window, WM_KEYDOWN, static_cast<WPARAM>(vk), 1);
  PostMessageW(g_window, WM_KEYUP, static_cast<WPARAM>(vk), static_cast<LPARAM>(0xC0000001u));
}

// --- a frame read back -----------------------------------------------------------------------
struct Image {
  UINT w = 0, h = 0;
  std::vector<float> px;  // r, g, b as the buffer has them, 0 to 1
  const float* at(UINT x, UINT y) const { return &px[(static_cast<size_t>(y) * w + x) * 3]; }
};
void unpack(Image& im, const uint8_t* data, size_t pitch, DXGI_FORMAT format) {
  im.px.resize(static_cast<size_t>(im.w) * im.h * 3);
  for (UINT y = 0; y < im.h; ++y)
    for (UINT x = 0; x < im.w; ++x) {
      uint32_t v;
      std::memcpy(&v, data + y * pitch + x * 4u, 4);
      float* o = &im.px[(static_cast<size_t>(y) * im.w + x) * 3];
      if (format == DXGI_FORMAT_R10G10B10A2_UNORM)
        for (int k = 0; k < 3; ++k) o[k] = static_cast<float>((v >> (10 * k)) & 0x3FF) / 1023.0f;
      else
        for (int k = 0; k < 3; ++k) o[k] = static_cast<float>((v >> (8 * k)) & 0xFF) / 255.0f;
    }
}
struct Seen {
  size_t pixels = 0;  // that are not the cleared colour
  UINT x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  float brightest = 0;
};
Seen look(const Image& im) {  // (but for the corner the pointer is in: the panel may draw one there)
  Seen s;
  s.x0 = im.w;
  s.y0 = im.h;
  for (UINT y = 0; y < im.h; ++y)
    for (UINT x = y < 64 ? 64 : 0; x < im.w; ++x) {
      const float* p = im.at(x, y);
      if (std::abs(p[0] - kClear[0]) < 0.01f && std::abs(p[1] - kClear[1]) < 0.01f && std::abs(p[2] - kClear[2]) < 0.01f) continue;
      ++s.pixels;
      s.x0 = std::min(s.x0, x), s.y0 = std::min(s.y0, y), s.x1 = std::max(s.x1, x), s.y1 = std::max(s.y1, y);
      s.brightest = std::max({s.brightest, p[0], p[1], p[2]});
    }
  return s;
}
void save(const Image& im, const char* path) {
  if (FILE* f = std::fopen(path, "wb")) {
    std::fprintf(f, "P6\n%u %u\n255\n", im.w, im.h);
    for (const float c : im.px) std::fputc(static_cast<int>(c * 255.0f + 0.5f), f);
    std::fclose(f);
  }
}

// --- the game's frames ------------------------------------------------------------------------
struct Screen {  // a device and its swap chain
  virtual ~Screen() = default;
  virtual bool make() = 0;
  virtual bool frame(Image* back) = 0;  // cleared, presented - and read back
  virtual bool resize(UINT w, UINT h) = 0;
  DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
};

using CreateFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
IDXGIFactory4* make_factory() {
  const auto create = reinterpret_cast<CreateFactory2Fn>(GetProcAddress(LoadLibraryA("dxgi.dll"), "CreateDXGIFactory2"));
  IDXGIFactory4* f = nullptr;
  return create && SUCCEEDED(create(0, __uuidof(IDXGIFactory4), reinterpret_cast<void**>(&f))) ? f : nullptr;
}

HRESULT STDMETHODCALLTYPE any_color_space(IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE) { return S_OK; }

struct Screen12 final : Screen {
  static constexpr UINT kBuffers = 3;
  bool hdr = false;
  ID3D12Device* dev = nullptr;
  ID3D12CommandQueue* queue = nullptr;
  ID3D12CommandAllocator* alloc = nullptr;
  ID3D12GraphicsCommandList* list = nullptr;
  ID3D12Fence* fence = nullptr;
  ID3D12DescriptorHeap* rtvs = nullptr;
  HANDLE event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  UINT64 value = 0;
  IDXGISwapChain3* sc = nullptr;

  void idle() {
    queue->Signal(fence, ++value);
    fence->SetEventOnCompletion(value, event);
    WaitForSingleObject(event, 5000);
  }
  bool make() override {
    const auto create = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(LoadLibraryA("d3d12.dll"), "D3D12CreateDevice"));
    if (!create || FAILED(create(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev)))) return false;
    D3D12_COMMAND_QUEUE_DESC qd{};
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 1;
    if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) ||
        FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&alloc))) ||
        FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&list))) ||
        FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence))) ||
        FAILED(dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtvs))))
      return false;
    list->Close();
    if (hdr) format = DXGI_FORMAT_R10G10B10A2_UNORM;
    IDXGIFactory4* f = make_factory();
    if (!f) return false;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = g_w;
    sd.Height = g_h;
    sd.Format = format;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = kBuffers;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1* sc1 = nullptr;
    const HRESULT hr = f->CreateSwapChainForHwnd(queue, g_window, &sd, nullptr, nullptr, &sc1);
    f->Release();
    if (FAILED(hr) || !sc1) return false;
    const bool ok = SUCCEEDED(sc1->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&sc)));
    sc1->Release();
    if (ok && hdr) {
      HRESULT cs = sc->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
      std::printf("  SetColorSpace1(HDR10) = 0x%08lX\n", static_cast<unsigned long>(cs));
      if (FAILED(cs)) {
        // A display without HDR10: the class's own function is stood in for, as
        // found through a swap chain that is not the game's.
        IDXGIFactory4* f2 = make_factory();
        IDXGISwapChain1* other = nullptr;
        HWND own = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
        if (f2 && SUCCEEDED(f2->CreateSwapChainForHwnd(queue, own, &sd, nullptr, nullptr, &other)) && other) {
          void** slot = *reinterpret_cast<void***>(other) + 38;
          DWORD was = 0;
          VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &was);
          *slot = reinterpret_cast<void*>(&any_color_space);
          VirtualProtect(slot, sizeof(*slot), was, &was);
          other->Release();
        }
        if (f2) f2->Release();
        cs = sc->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
        std::printf("  ...stood in for: 0x%08lX\n", static_cast<unsigned long>(cs));
      }
    }
    return ok;
  }
  void turn(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Transition.pResource = r;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    list->ResourceBarrier(1, &b);
  }
  void run() {
    list->Close();
    ID3D12CommandList* l[] = {list};
    queue->ExecuteCommandLists(1, l);
    idle();
  }
  void begin() {
    alloc->Reset();
    list->Reset(alloc, nullptr);
  }
  bool frame(Image* back) override {
    ID3D12Resource* buf = nullptr;
    if (FAILED(sc->GetBuffer(sc->GetCurrentBackBufferIndex(), __uuidof(ID3D12Resource), reinterpret_cast<void**>(&buf)))) return false;
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs->GetCPUDescriptorHandleForHeapStart();
    dev->CreateRenderTargetView(buf, nullptr, rtv);
    begin();
    turn(buf, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list->ClearRenderTargetView(rtv, kClear, 0, nullptr);
    turn(buf, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    run();
    const bool ok = sc->Present(0, 0) == S_OK;
    if (back && ok) read(buf, *back);  // (its contents stay until it is drawn to again, whatever the swap effect says)
    buf->Release();
    return ok;
  }
  void read(ID3D12Resource* buf, Image& im) {
    const D3D12_RESOURCE_DESC d = buf->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 size = 0;
    dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &size);
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size;
    rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* out = nullptr;
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                            __uuidof(ID3D12Resource), reinterpret_cast<void**>(&out))))
      return;
    begin();
    turn(buf, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = out;
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = fp;
    from.pResource = buf;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    turn(buf, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    run();
    void* p = nullptr;
    im.w = static_cast<UINT>(d.Width);
    im.h = d.Height;
    if (SUCCEEDED(out->Map(0, nullptr, &p)) && p) {
      unpack(im, static_cast<const uint8_t*>(p), fp.Footprint.RowPitch, format);
      out->Unmap(0, nullptr);
    }
    out->Release();
  }
  bool resize(UINT w, UINT h) override {
    idle();
    return SUCCEEDED(sc->ResizeBuffers(kBuffers, w, h, format, 0));
  }
};

struct Screen11 final : Screen {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  IDXGISwapChain1* sc = nullptr;
  bool make() override {
    const auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(LoadLibraryA("d3d11.dll"), "D3D11CreateDevice"));
    const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (!create || FAILED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return false;
    IDXGIFactory4* f = make_factory();
    if (!f) return false;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = g_w;
    sd.Height = g_h;
    sd.Format = format;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;  // (one buffer that keeps what was shown, so that it can be read back)
    const HRESULT hr = f->CreateSwapChainForHwnd(dev, g_window, &sd, nullptr, nullptr, &sc);
    f->Release();
    return SUCCEEDED(hr) && sc;
  }
  bool frame(Image* back) override {
    ID3D11Texture2D* buf = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buf)))) return false;
    if (FAILED(dev->CreateRenderTargetView(buf, nullptr, &rtv))) return false;
    ctx->ClearRenderTargetView(rtv, kClear);
    rtv->Release();
    const bool ok = sc->Present(0, 0) == S_OK;
    if (back && ok) {
      D3D11_TEXTURE2D_DESC d{};
      buf->GetDesc(&d);
      d.Usage = D3D11_USAGE_STAGING;
      d.BindFlags = 0;
      d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      d.MiscFlags = 0;
      ID3D11Texture2D* copy = nullptr;
      D3D11_MAPPED_SUBRESOURCE m{};
      if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &copy))) {
        ctx->CopyResource(copy, buf);
        if (SUCCEEDED(ctx->Map(copy, 0, D3D11_MAP_READ, 0, &m))) {
          back->w = d.Width;
          back->h = d.Height;
          unpack(*back, static_cast<const uint8_t*>(m.pData), m.RowPitch, format);
          ctx->Unmap(copy, 0);
        }
        copy->Release();
      }
    }
    buf->Release();
    return ok;
  }
  bool resize(UINT w, UINT h) override {
    ctx->ClearState();
    ctx->Flush();
    return SUCCEEDED(sc->ResizeBuffers(1, w, h, format, 0));
  }
};

// Frames for so many milliseconds; false when one was not presented.
bool play(Screen& s, DWORD ms, int* n = nullptr) {
  const DWORD start = GetTickCount();
  bool ok = true;
  do {
    ok &= s.frame(nullptr);
    if (n) ++*n;
    Sleep(8);
  } while (GetTickCount() - start < ms);
  return ok;
}

bool in_log(const std::string& path, const char* what) {
  bool hit = false;
  if (FILE* f = std::fopen(path.c_str(), "r")) {
    char line[2048];
    while (!hit && std::fgets(line, sizeof(line), f)) hit = std::strstr(line, what) != nullptr;
    std::fclose(f);
  }
  return hit;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::printf("usage: test_present.exe <dir with steam_api64.dll and steam_api64_orig.dll> adopted|hdr|late|dx11|off [picture.ppm]\n");
    return 2;
  }
  const std::string dir = argv[1], mode = argv[2], log = dir + "\\HRCabbyCodes.log";
  const bool off = mode == "off", late = mode == "late";
  DeleteFileA(log.c_str());
  DeleteFileA((dir + "\\HRCabbyCodes.imgui.ini").c_str());
  if (FILE* f = std::fopen((dir + "\\HRCabbyCodes.ini").c_str(), "w")) {
    std::fprintf(f, "ToggleKey = 0x76\nAlwaysShow = 1\nDisable = %s\n", off ? "overlay" : "");
    std::fclose(f);
  }
  g_tick_msg = RegisterWindowMessageA("HRCabbyCodes.Tick");
  if (mode == "adopted") g_w = 1920, g_h = 1080;

  std::printf("%s\n", mode.c_str());
  HANDLE ready = CreateEventA(nullptr, TRUE, FALSE, nullptr);
  CloseHandle(CreateThread(nullptr, 0, window_thread, ready, 0, nullptr));
  WaitForSingleObject(ready, 10000);
  check(g_window != nullptr, "a window of the engine's class");

  Screen* s;
  if (mode == "dx11") s = new Screen11;
  else {
    auto* s12 = new Screen12;
    s12->hdr = mode == "hdr";
    s = s12;
  }
  const auto load = [&] {
    const HMODULE mod = LoadLibraryA((dir + "\\steam_api64.dll").c_str());
    check(mod != nullptr, "the DLL loads");
    return mod != nullptr;
  };
  if (!late && !load()) return 1;
  if (!s->make()) {
    std::printf("  (no device or no swap chain here - not tested)\n");
    return 3;
  }
  check(play(*s, 300), "frames are presented");
  if (late) {
    if (!load()) return 1;
    check(play(*s, 12500), "frames are presented for as long as the mod waits for a swap chain of the game's");
    check(in_log(log, "swap chain class hooked"), "the log: the swap chain class is hooked instead");
    check(in_log(log, "a swap chain keeps its command queue at"), "the log: the command queue was found");
  } else {
    check(play(*s, 700), "and with the DLL in");
  }

  Image im;
  check(s->frame(&im) && im.w == g_w && im.h == g_h, "a presented frame is read back");
  if (im.px.empty()) return 1;
  Seen seen = look(im);
  std::printf("  not the game's own colour: %zu pixels, (%u,%u)-(%u,%u), brightest %.3f\n", seen.pixels, seen.x0, seen.y0,
              seen.x1, seen.y1, static_cast<double>(seen.brightest));
  if (argc > 3) save(im, argv[3]);

  if (off) {
    check(seen.pixels == 0, "nothing is drawn");
    Sleep(1500);
    check(in_log(log, "the game's window ticks the mod"), "the window ticks the mod all the same");
    press(VK_F7);
    play(*s, 200);
    check(g_keys_seen == 1, "the toggle key is the game's, there being no panel");
  } else {
    // As first shown: 930 x 960, 30 from the right and 60 from the top - as far as the window has room.
    const UINT ph = std::min(960u, g_h), px = g_w - 960, py = std::min(60u, g_h - ph);
    check(seen.pixels > 100000 && seen.x0 >= px && seen.x0 <= px + 2 && seen.y0 >= py && seen.y0 <= py + 2 &&
              seen.x1 + 1 <= px + 930 && seen.x1 + 3 >= px + 930 && seen.y1 + 1 <= py + ph && seen.y1 + 3 >= py + ph,
          "the panel is there, in its place");
    check(seen.brightest > 0.45f, "with light text on it");
    if (mode == "hdr") check(seen.brightest < 0.62f, "its white at about 200 nits (PQ 0.58), not the display's brightest");
    press(VK_F7);
    play(*s, 250);
    s->frame(&im);
    check(look(im).pixels == 0, "the toggle key takes it away");
    check(g_keys_seen == 0, "...and does not reach the game");
    press(VK_F7);
    play(*s, 250);
    s->frame(&im);
    check(look(im).pixels > 100000, "...and brings it back");
    press('A');
    play(*s, 100);
    check(g_keys_seen == 1, "another key is the game's");
    check(s->resize(1024, 640), "the swap chain is resized with the panel up: nothing of the mod's holds its buffers");
    check(play(*s, 200), "and presents on");
    s->frame(&im);
    seen = look(im);
    // (the window stays as it was: the smaller buffer is stretched over it, and the panel with it)
    const UINT rx = px * 1024 / g_w, ry = py * 640 / g_h;
    check(im.w == 1024 && seen.pixels > 100000 && seen.x0 + 2 >= rx && seen.x0 <= rx + 2 && seen.y0 + 2 >= ry && seen.y0 <= ry + 2,
          "with the panel on it, in the same place of the window");
  }
  check(g_ticks_leaked == 0, "the tick's messages stop at the mod");
  int n = 0;
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&a);
  for (; n < 60; ++n) s->frame(nullptr);
  QueryPerformanceCounter(&b);
  std::printf("  a frame, all told: %.2f ms\n", 1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart) / n);
  check(!in_log(log, "ERROR") && !in_log(log, "CRASH"), "no error in the log");
  if (FILE* fl = std::fopen(log.c_str(), "r")) {
    char line[2048];
    while (std::fgets(line, sizeof(line), fl)) std::printf("    %s", line);
    std::fclose(fl);
  }
  std::printf("\n%s %s: %d failure(s)\n", mode.c_str(), g_failures ? "FAILED" : "passed", g_failures);
  std::fflush(stdout);
  TerminateProcess(GetCurrentProcess(), g_failures ? 1u : 0u);  // (the DLL stays to the end: its thread runs on)
}
