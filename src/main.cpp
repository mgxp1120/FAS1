#include <windows.h>
#include <unknwn.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <algorithm>
#include <cwchar>
#include <string>
#include "shaders.h"

using winrt::com_ptr;
namespace cap = winrt::Windows::Graphics::Capture;
namespace dx = winrt::Windows::Graphics::DirectX;

static HWND gMain, gList, gMode, gSharp, gOverlay, gTarget;
static bool gRunning = false;
static com_ptr<ID3D11Device> dev;
static com_ptr<ID3D11DeviceContext> ctx;
static com_ptr<IDXGISwapChain1> swap;
static com_ptr<ID3D11RenderTargetView> rtv;
static com_ptr<ID3D11VertexShader> vs;
static com_ptr<ID3D11PixelShader> ps;
static com_ptr<ID3D11SamplerState> smp;
static com_ptr<ID3D11Buffer> cb;
static com_ptr<ID3D11Texture2D> src;
static com_ptr<ID3D11ShaderResourceView> srv;
static dx::Direct3D11::IDirect3DDevice rtDev{nullptr};
static cap::GraphicsCaptureItem item{nullptr};
static cap::Direct3D11CaptureFramePool pool{nullptr};
static cap::GraphicsCaptureSession session{nullptr};
static winrt::Windows::Graphics::SizeInt32 poolSize{};
static UINT outW, outH, srcW, srcH;

static com_ptr<ID3DBlob> Compile(const char* entry, const char* target) {
    com_ptr<ID3DBlob> code, err;
    HRESULT hr = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, entry,
        target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), err.put());
    if (FAILED(hr) && err) OutputDebugStringA((char*)err->GetBufferPointer());
    winrt::check_hresult(hr);
    return code;
}

static void Stop() {
    gRunning = false;
    if (session) session.Close();
    if (pool) pool.Close();
    session = nullptr; pool = nullptr; item = nullptr; rtDev = nullptr;
    if (ctx) ctx->ClearState();
    srv = nullptr; src = nullptr; rtv = nullptr; swap = nullptr;
    cb = nullptr; smp = nullptr; ps = nullptr; vs = nullptr; ctx = nullptr; dev = nullptr;
    srcW = srcH = 0;
    if (gOverlay) DestroyWindow(gOverlay);
    gOverlay = nullptr;
    SetWindowTextW(gMain, L"FAS1");
}

static void Start() {
    Stop();
    int i = (int)SendMessageW(gList, LB_GETCURSEL, 0, 0);
    if (i < 0) return;
    gTarget = (HWND)SendMessageW(gList, LB_GETITEMDATA, i, 0);
    if (!IsWindow(gTarget)) return;
    if (IsIconic(gTarget)) ShowWindow(gTarget, SW_RESTORE);

    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(gTarget, MONITOR_DEFAULTTONEAREST), &mi);
    outW = mi.rcMonitor.right - mi.rcMonitor.left;
    outH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    gOverlay = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"FAS1Overlay", L"", WS_POPUP, mi.rcMonitor.left, mi.rcMonitor.top, outW, outH,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    winrt::check_bool(gOverlay != nullptr);
    SetLayeredWindowAttributes(gOverlay, 0, 255, LWA_ALPHA);

    winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        dev.put(), nullptr, ctx.put()));
    auto dxgiDev = dev.as<IDXGIDevice>();
    com_ptr<IDXGIAdapter> ad; winrt::check_hresult(dxgiDev->GetAdapter(ad.put()));
    com_ptr<IDXGIFactory2> fac;
    winrt::check_hresult(ad->GetParent(__uuidof(IDXGIFactory2), fac.put_void()));
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = outW; sd.Height = outH; sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    winrt::check_hresult(fac->CreateSwapChainForHwnd(dev.get(), gOverlay, &sd, nullptr, nullptr, swap.put()));
    com_ptr<ID3D11Texture2D> back;
    winrt::check_hresult(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), back.put_void()));
    winrt::check_hresult(dev->CreateRenderTargetView(back.get(), nullptr, rtv.put()));

    auto v = Compile("VS", "vs_5_0"), p = Compile("PS", "ps_5_0");
    winrt::check_hresult(dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, vs.put()));
    winrt::check_hresult(dev->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, ps.put()));
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    winrt::check_hresult(dev->CreateSamplerState(&s, smp.put()));
    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    winrt::check_hresult(dev->CreateBuffer(&bd, nullptr, cb.put()));

    com_ptr<IInspectable> insp;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgiDev.get(), insp.put()));
    rtDev = insp.as<dx::Direct3D11::IDirect3DDevice>();
    auto interop = winrt::get_activation_factory<cap::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    winrt::check_hresult(interop->CreateForWindow(gTarget,
        winrt::guid_of<cap::IGraphicsCaptureItem>(), winrt::put_abi(item)));
    poolSize = item.Size();
    pool = cap::Direct3D11CaptureFramePool::CreateFreeThreaded(
        rtDev, dx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, poolSize);
    session = pool.CreateCaptureSession(item);
    session.StartCapture();
    ShowWindow(gOverlay, SW_SHOWNOACTIVATE);
    SetForegroundWindow(gTarget);
    gRunning = true;
}

// Retorna true quando apresentou um quadro novo.
static bool Render() {
    if (!IsWindow(gTarget)) { Stop(); return false; }
    cap::Direct3D11CaptureFrame frame{nullptr};
    while (auto next = pool.TryGetNextFrame()) frame = next;   // só o mais recente: menos latência
    if (!frame) return false;
    auto size = frame.ContentSize();
    if (size.Width != poolSize.Width || size.Height != poolSize.Height) {
        poolSize = size; frame = nullptr;
        pool.Recreate(rtDev, dx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, poolSize);
        return false;
    }
    auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
    com_ptr<ID3D11Texture2D> t;
    winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), t.put_void()));
    D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);

    // recorta barra de título e bordas
    RECT fr{}, cr{}; POINT o{};
    DwmGetWindowAttribute(gTarget, DWMWA_EXTENDED_FRAME_BOUNDS, &fr, sizeof(fr));
    GetClientRect(gTarget, &cr); ClientToScreen(gTarget, &o);
    UINT x = (UINT)std::max<LONG>(0, o.x - fr.left), y = (UINT)std::max<LONG>(0, o.y - fr.top);
    if (x >= d.Width || y >= d.Height) return false;
    UINT w = std::min<UINT>(cr.right, d.Width - x), h = std::min<UINT>(cr.bottom, d.Height - y);
    if (!w || !h) return false;
    if (w != srcW || h != srcH) {
        srv = nullptr; src = nullptr; srcW = w; srcH = h;
        D3D11_TEXTURE2D_DESC nd = d;
        nd.Width = w; nd.Height = h; nd.MipLevels = nd.ArraySize = 1;
        nd.Usage = D3D11_USAGE_DEFAULT; nd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        nd.CPUAccessFlags = nd.MiscFlags = 0;
        winrt::check_hresult(dev->CreateTexture2D(&nd, nullptr, src.put()));
        winrt::check_hresult(dev->CreateShaderResourceView(src.get(), nullptr, srv.put()));
    }
    D3D11_BOX box{x, y, 0, x + w, y + h, 1};
    ctx->CopySubresourceRegion(src.get(), 0, 0, 0, 0, t.get(), 0, &box);

    bool quality = SendMessageW(gMode, CB_GETCURSEL, 0, 0) == 0;
    int level = (int)SendMessageW(gSharp, CB_GETCURSEL, 0, 0);
    float data[4] = {(float)w, (float)h, level * 0.4f, quality ? 1.f : 0.f};
    ctx->UpdateSubresource(cb.get(), 0, nullptr, data, 0, 0);

    float black[4] = {0, 0, 0, 1};
    auto target = rtv.get();
    ctx->OMSetRenderTargets(1, &target, nullptr);
    ctx->ClearRenderTargetView(target, black);
    float k = std::min((float)outW / w, (float)outH / h);      // mantém proporção
    D3D11_VIEWPORT vp{(outW - w * k) / 2, (outH - h * k) / 2, w * k, h * k, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.get(), nullptr, 0);
    ctx->PSSetShader(ps.get(), nullptr, 0);
    auto view = srv.get(); auto sam = smp.get(); auto buf = cb.get();
    ctx->PSSetShaderResources(0, 1, &view);
    ctx->PSSetSamplers(0, 1, &sam);
    ctx->PSSetConstantBuffers(0, 1, &buf);
    ctx->Draw(3, 0);
    winrt::check_hresult(swap->Present(1, 0));
    return true;
}

static BOOL CALLBACK AddWindow(HWND h, LPARAM) {
    wchar_t title[256];
    BOOL cloaked = FALSE;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (h == gMain || !IsWindowVisible(h) || cloaked || !GetWindowTextW(h, title, 256) ||
        (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
    auto i = SendMessageW(gList, LB_ADDSTRING, 0, (LPARAM)title);
    SendMessageW(gList, LB_SETITEMDATA, i, (LPARAM)h);
    return TRUE;
}
static void Refresh() { SendMessageW(gList, LB_RESETCONTENT, 0, 0); EnumWindows(AddWindow, 0); }

static std::wstring Ini() {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p; return s.substr(0, s.find_last_of(L'\\') + 1) + L"fas1.ini";
}

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (h != gMain) return DefWindowProcW(h, m, w, l);
    if (m == WM_COMMAND) {
        if (LOWORD(w) == 1) {
            try { Start(); }
            catch (winrt::hresult_error const& e) { Stop(); MessageBoxW(h, e.message().c_str(), L"FAS1", MB_ICONERROR); }
        }
        if (LOWORD(w) == 2) Stop();
        if (LOWORD(w) == 3) Refresh();
        return 0;
    }
    if (m == WM_HOTKEY) { Stop(); return 0; }
    if (m == WM_DESTROY) {
        WritePrivateProfileStringW(L"fas1", L"mode", std::to_wstring(SendMessageW(gMode, CB_GETCURSEL, 0, 0)).c_str(), Ini().c_str());
        WritePrivateProfileStringW(L"fas1", L"sharp", std::to_wstring(SendMessageW(gSharp, CB_GETCURSEL, 0, 0)).c_str(), Ini().c_str());
        Stop(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static HWND Ctl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id = 0) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
        gMain, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return c;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    if (wcsstr(cmd, L"--selftest")) {   // usado pelo GitHub Actions
        try { Compile("VS", "vs_5_0"); Compile("PS", "ps_5_0"); return 0; }
        catch (...) { return 1; }
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc; wc.hInstance = inst; wc.lpszClassName = L"FAS1";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);
    wc.lpszClassName = L"FAS1Overlay";
    RegisterClassW(&wc);
    UINT dpi = GetDpiForSystem();
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    gMain = CreateWindowExW(0, L"FAS1", L"FAS1", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, S(440), S(380), nullptr, nullptr, inst, nullptr);
    Ctl(L"STATIC", L"Escolha o jogo ou janela (Ctrl+Alt+S para parar)", 0, S(12), S(10), S(400), S(20));
    gList = Ctl(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY, S(12), S(34), S(400), S(190));
    gMode = Ctl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, S(12), S(234), S(195), S(120));
    gSharp = Ctl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, S(217), S(234), S(195), S(120));
    for (auto s : {L"Quality", L"Performance"}) SendMessageW(gMode, CB_ADDSTRING, 0, (LPARAM)s);
    for (auto s : {L"Sem nitidez", L"Nitidez suave", L"Nitidez média", L"Nitidez forte"})
        SendMessageW(gSharp, CB_ADDSTRING, 0, (LPARAM)s);
    SendMessageW(gMode, CB_SETCURSEL, GetPrivateProfileIntW(L"fas1", L"mode", 0, Ini().c_str()), 0);
    SendMessageW(gSharp, CB_SETCURSEL, GetPrivateProfileIntW(L"fas1", L"sharp", 2, Ini().c_str()), 0);
    Ctl(L"BUTTON", L"Iniciar", 0, S(12), S(280), S(128), S(36), 1);
    Ctl(L"BUTTON", L"Parar", 0, S(148), S(280), S(128), S(36), 2);
    Ctl(L"BUTTON", L"Atualizar lista", 0, S(284), S(280), S(128), S(36), 3);
    Refresh();
    RegisterHotKey(gMain, 1, MOD_CONTROL | MOD_ALT, 'S');
    ShowWindow(gMain, SW_SHOW);

    MSG msg{};
    int frames = 0; ULONGLONG last = GetTickCount64();
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg); continue;
        }
        if (!gRunning) { WaitMessage(); continue; }
        try {
            if (Render()) ++frames;
            else MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
        } catch (winrt::hresult_error const& e) {
            Stop(); MessageBoxW(gMain, e.message().c_str(), L"FAS1", MB_ICONERROR);
        }
        ULONGLONG now = GetTickCount64();
        if (gRunning && now - last >= 1000) {
            SetWindowTextW(gMain, (L"FAS1 - " + std::to_wstring(frames * 1000 / (now - last)) + L" FPS").c_str());
            frames = 0; last = now;
        }
    }
    return 0;
}
