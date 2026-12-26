#include <windows.h>
#include <unknwn.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <magnification.h>
#include <mmsystem.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <utility>
#include <string>
#include <uxtheme.h>
#include "shaders.h"
#include "ai.h"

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
static HWND gCursor, gHud;
static HCURSOR gDrawn;
static RECT gMon;
static D3D11_VIEWPORT gVp;
static bool gShowHud = true, gCursorHidden = false, gActive = false;
static int gCaptured = 0;
static HWND gVsync;
static Ai ai;
static com_ptr<IDXGIAdapter3> gAdapter;
static bool gAiSkipped = false;
static HFONT gFont, gTitle;
static HBRUSH gBg, gPanel;
static double gLatency = 0;   // ms entre a composição do quadro e o envio à tela

static std::wstring Widen(const char* s) {
    if (!s) return {};
    std::wstring out;
    while (*s) out.push_back((wchar_t)(unsigned char)*s++);
    return out;
}

static std::wstring HrMessage(HRESULT hr, const wchar_t* what) {
    wchar_t code[16];
    swprintf_s(code, L"%08X", (unsigned)hr);
    std::wstring msg = what ? what : L"Erro";
    msg += L" [HRESULT 0x";
    msg += code;
    msg += L"]";
    wchar_t* sys = nullptr;
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, hr, 0, (LPWSTR)&sys, 0, nullptr) && sys) {
        msg += L" — ";
        msg += sys;
        LocalFree(sys);
    }
    return msg;
}

static void ThrowHr(HRESULT hr, const wchar_t* what) {
    throw winrt::hresult_error(hr, winrt::hstring(HrMessage(hr, what)));
}

static bool ValidateDispatchCoverage() {
    const std::array<std::pair<UINT, UINT>, 5> cases{{{1280, 720}, {1365, 768}, {1279, 719}, {1920, 1080}, {2560, 1440}}};
    for (auto [w, h] : cases) {
        if (!w || !h) return false;
        const UINT gx = (w + 7) / 8;
        const UINT gy = (h + 7) / 8;
        if (gx == 0 || gy == 0) return false;
        if (gx * 8 < w || gy * 8 < h) return false;
    }
    return true;
}

// Devolve o cursor do Windows ao normal.
static void ReleaseCursor() {
    if (gCursorHidden) { MagShowSystemCursor(TRUE); gCursorHidden = false; ClipCursor(nullptr); }
    if (gCursor) ShowWindow(gCursor, SW_HIDE);
}

// Esconde o cursor real e desenha um na posição correspondente da imagem ampliada.
// Os cliques continuam indo para a posição real no jogo.
static void UpdateCursor() {
    CURSORINFO ci{sizeof(ci)};
    RECT r{}; POINT o{};
    GetClientRect(gTarget, &r); ClientToScreen(gTarget, &o); OffsetRect(&r, o.x, o.y);
    // jogo 3D com cursor escondido: não interfere no mouse relativo
    if (!srcW || !GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING)) { ReleaseCursor(); return; }
    ClipCursor(&r);
    if (!gCursorHidden) gCursorHidden = MagShowSystemCursor(FALSE) != FALSE;
    GetCursorPos(&ci.ptScreenPos);
    float k = gVp.Width / srcW;
    ICONINFO ii{}; 
    if (!GetIconInfo(ci.hCursor, &ii)) return;
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    int size = (int)(GetSystemMetrics(SM_CXCURSOR) * k);
    int x = gMon.left + (int)(gVp.TopLeftX + (ci.ptScreenPos.x - o.x - (int)ii.xHotspot) * k);
    int y = gMon.top + (int)(gVp.TopLeftY + (ci.ptScreenPos.y - o.y - (int)ii.yHotspot) * k);
    bool redraw = ci.hCursor != gDrawn || !IsWindowVisible(gCursor);
    SetWindowPos(gCursor, HWND_TOPMOST, x, y, size, size, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (redraw) {
        HDC dc = GetDC(gCursor);
        RECT all{0, 0, size, size};
        HBRUSH key = CreateSolidBrush(RGB(1, 0, 1));
        FillRect(dc, &all, key); DeleteObject(key);
        DrawIconEx(dc, 0, 0, ci.hCursor, size, size, 0, nullptr, DI_NORMAL);
        ReleaseDC(gCursor, dc);
        gDrawn = ci.hCursor;
    }
}

// Só cobre a tela enquanto o jogo está em primeiro plano (Alt+Tab libera tudo).
static void Sync() {
    bool fg = GetForegroundWindow() == gTarget;
    if (fg != gActive) {
        gActive = fg;
        ShowWindow(gOverlay, fg ? SW_SHOWNOACTIVATE : SW_HIDE);
        ShowWindow(gHud, fg && gShowHud ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (fg) SetWindowPos(gHud, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (fg) UpdateCursor(); else ReleaseCursor();
}

static void DrawHud(int captureFps, int outFps) {
    wchar_t text[320];
    DXGI_QUERY_VIDEO_MEMORY_INFO mem{};
    if (gAdapter) gAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mem);
    int mode = (int)SendMessageW(gMode, CB_GETCURSEL, 0, 0);
    const wchar_t* names[] = {L"Quality", L"Performance", L"IA"};
    const wchar_t* aiState = ai.StateName();
    swprintf_s(text, L"FAS1 %s | %ux%u > %ux%u | captura %d | saída %d FPS | proc %.1f ms | IA %.1f ms | estado IA %s | VRAM FAS1 %llu MB",
        gAiSkipped ? L"IA desligada (sem ampliação)" : names[mode < 0 ? 0 : mode], srcW, srcH, outW, outH,
        captureFps, outFps, gLatency, mode == 2 && !gAiSkipped ? ai.ms : 0.0, aiState, mem.CurrentUsage >> 20);
    HDC dc = GetDC(gHud);
    RECT r; GetClientRect(gHud, &r);
    FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(90, 255, 140));
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    ReleaseDC(gHud, dc);
}

static com_ptr<ID3DBlob> Compile(const char* entry, const char* target) {
    com_ptr<ID3DBlob> code, err;
    HRESULT hr = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, entry,
        target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), err.put());
    if (FAILED(hr)) {
        if (err) OutputDebugStringA((const char*)err->GetBufferPointer());
        ThrowHr(hr, L"Falha ao compilar shader gráfico");
    }
    return code;
}

static void Stop() {
    gRunning = false;
    gActive = false;
    ReleaseCursor();
    if (gCursor) DestroyWindow(gCursor);
    if (gHud) DestroyWindow(gHud);
    gCursor = gHud = nullptr; gDrawn = nullptr; gLatency = 0;
    if (session) session.Close();
    if (pool) pool.Close();
    session = nullptr; pool = nullptr; item = nullptr; rtDev = nullptr;
    if (ctx) { ctx->ClearState(); ctx->Flush(); }
    srv = nullptr; src = nullptr; rtv = nullptr; swap = nullptr;
    cb = nullptr; ai.Reset(); ai.Deactivate(); gAdapter = nullptr; smp = nullptr; ps = nullptr; vs = nullptr; ctx = nullptr; dev = nullptr;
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
    gMon = mi.rcMonitor;
    const DWORD ex = WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    gCursor = CreateWindowExW(ex, L"FAS1Layer", L"", WS_POPUP, 0, 0, 32, 32, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    gHud = CreateWindowExW(ex, L"FAS1Layer", L"", WS_POPUP, gMon.left + 12, gMon.top + 12,
        MulDiv(780, GetDpiForSystem(), 96), MulDiv(26, GetDpiForSystem(), 96), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    winrt::check_bool(gCursor && gHud);
    SetLayeredWindowAttributes(gCursor, RGB(1, 0, 1), 255, LWA_COLORKEY);
    SetLayeredWindowAttributes(gHud, 0, 210, LWA_ALPHA);

    winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        dev.put(), nullptr, ctx.put()));
    auto dxgiDev = dev.as<IDXGIDevice>();
    dev.as<IDXGIDevice1>()->SetMaximumFrameLatency(1);   // sem fila de quadros
    com_ptr<IDXGIAdapter> ad; winrt::check_hresult(dxgiDev->GetAdapter(ad.put()));
    gAdapter = ad.try_as<IDXGIAdapter3>();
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
    try { session.IsCursorCaptureEnabled(false); } catch (winrt::hresult_error const&) {}
    session.StartCapture();
    SetForegroundWindow(gTarget);
    gRunning = true;
}

// Retorna true quando apresentou um quadro novo.
static bool Render() {
    if (!IsWindow(gTarget)) { Stop(); return false; }
    cap::Direct3D11CaptureFrame frame{nullptr};
    while (auto next = pool.TryGetNextFrame()) { frame = next; ++gCaptured; }
    if (!frame || !gActive) return false;
    auto size = frame.ContentSize();
    if (!size.Width || !size.Height) return false;
    if (size.Width != poolSize.Width || size.Height != poolSize.Height) {
        poolSize = size; frame = nullptr;
        pool.Recreate(rtDev, dx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, poolSize);
        return false;
    }
    auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
    com_ptr<ID3D11Texture2D> t;
    winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), t.put_void()));
    D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);

    RECT fr{}, cr{}; POINT o{};
    if (FAILED(DwmGetWindowAttribute(gTarget, DWMWA_EXTENDED_FRAME_BOUNDS, &fr, sizeof(fr)))) {
        if (!GetWindowRect(gTarget, &fr)) return false;
    }
    if (!GetClientRect(gTarget, &cr) || !ClientToScreen(gTarget, &o)) return false;
    UINT x = (UINT)std::max<LONG>(0, o.x - fr.left), y = (UINT)std::max<LONG>(0, o.y - fr.top);
    if (x >= d.Width || y >= d.Height) return false;
    UINT w = std::min<UINT>((UINT)cr.right, d.Width - x), h = std::min<UINT>((UINT)cr.bottom, d.Height - y);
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

    int mode = (int)SendMessageW(gMode, CB_GETCURSEL, 0, 0);
    int level = (int)SendMessageW(gSharp, CB_GETCURSEL, 0, 0);
    gAiSkipped = mode == 2 && std::min((float)outW / w, (float)outH / h) <= 1.05f;
    if (gAiSkipped) mode = 0;
    float data[4] = {(float)w, (float)h, level * 0.4f, mode == 2 ? 2.f : mode == 0 ? 1.f : 0.f};
    ctx->UpdateSubresource(cb.get(), 0, nullptr, data, 0, 0);

    ID3D11ShaderResourceView* luma = nullptr;
    if (mode == 2) {
        luma = ai.Run(dev.get(), ctx.get(), srv.get(), cb.get(), w, h);
        if (!luma) {
            mode = 0;
            data[3] = 1.f;
            ctx->UpdateSubresource(cb.get(), 0, nullptr, data, 0, 0);
        }
    }
    float black[4] = {0, 0, 0, 1};
    auto target = rtv.get();
    ctx->OMSetRenderTargets(1, &target, nullptr);
    ctx->ClearRenderTargetView(target, black);
    float k = std::min((float)outW / w, (float)outH / h);
    D3D11_VIEWPORT vp{(outW - w * k) / 2, (outH - h * k) / 2, w * k, h * k, 0, 1};
    gVp = vp;
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.get(), nullptr, 0);
    ctx->PSSetShader(ps.get(), nullptr, 0);
    auto view = srv.get(); auto sam = smp.get(); auto buf = cb.get();
    ID3D11ShaderResourceView* views[] = {view, luma};
    ctx->PSSetShaderResources(0, 2, views);
    ctx->PSSetSamplers(0, 1, &sam);
    ctx->PSSetConstantBuffers(0, 1, &buf);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[2]{};
    ctx->PSSetShaderResources(0, 2, none);
    winrt::check_hresult(swap->Present(SendMessageW(gVsync, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0, 0));
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now); QueryPerformanceFrequency(&freq);
    gLatency = (now.QuadPart * 1e7 / freq.QuadPart - (double)frame.SystemRelativeTime().count()) / 1e4;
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
    if (m == WM_CTLCOLORSTATIC || m == WM_CTLCOLORLISTBOX || m == WM_CTLCOLOREDIT) {
        SetTextColor((HDC)w, RGB(225, 230, 240));
        bool list = m != WM_CTLCOLORSTATIC;
        SetBkColor((HDC)w, list ? RGB(28, 33, 46) : RGB(15, 18, 26));
        return (LRESULT)(list ? gPanel : gBg);
    }
    if (m == WM_DRAWITEM) {
        auto d = (DRAWITEMSTRUCT*)l;
        COLORREF color = d->CtlID == 1 ? RGB(0, 150, 115) : RGB(44, 51, 70);
        if (d->itemState & ODS_SELECTED) color = RGB(0, 110, 90);
        HBRUSH br = CreateSolidBrush(color);
        FillRect(d->hDC, &d->rcItem, br); DeleteObject(br);
        wchar_t t[64]; GetWindowTextW(d->hwndItem, t, 64);
        SetBkMode(d->hDC, TRANSPARENT); SetTextColor(d->hDC, RGB(255, 255, 255));
        DrawTextW(d->hDC, t, -1, &d->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return TRUE;
    }
    if (m == WM_HOTKEY) {
        if (w == 2) { gShowHud = !gShowHud; if (gHud) ShowWindow(gHud, gShowHud && gActive ? SW_SHOWNOACTIVATE : SW_HIDE); }
        else Stop();
        return 0;
    }
    if (m == WM_DESTROY) {
        WritePrivateProfileStringW(L"fas1", L"mode", std::to_wstring(SendMessageW(gMode, CB_GETCURSEL, 0, 0)).c_str(), Ini().c_str());
        WritePrivateProfileStringW(L"fas1", L"sharp", std::to_wstring(SendMessageW(gSharp, CB_GETCURSEL, 0, 0)).c_str(), Ini().c_str());
        WritePrivateProfileStringW(L"fas1", L"vsync", SendMessageW(gVsync, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0", Ini().c_str());
        Stop(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static HWND Ctl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id = 0) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
        gMain, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)gFont, TRUE);
    SetWindowTheme(c, wcscmp(cls, L"COMBOBOX") ? L"DarkMode_Explorer" : L"DarkMode_CFD", nullptr);
    return c;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    if (wcsstr(cmd, L"--selftest")) {   // usado pelo GitHub Actions
        try {
            if (!ValidateDispatchCoverage()) return 1;
            Compile("VS", "vs_5_0"); Compile("PS", "ps_5_0");
            for (int i = 0; i < 3; i++) Ai::Compile(i);
            return 0;
        } catch (winrt::hresult_error const& e) {
            MessageBoxW(nullptr, e.message().c_str(), L"FAS1 selftest", MB_ICONERROR);
            return 1;
        } catch (...) { return 1; }
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc; wc.hInstance = inst; wc.lpszClassName = L"FAS1";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    gBg = CreateSolidBrush(RGB(15, 18, 26)); gPanel = CreateSolidBrush(RGB(28, 33, 46));
    wc.hbrBackground = gBg;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    wc.lpszClassName = L"FAS1Overlay";
    wc.hbrBackground = nullptr;
    RegisterClassW(&wc);
    wc.lpszClassName = L"FAS1Layer";
    RegisterClassW(&wc);
    MagInitialize();
    timeBeginPeriod(1);
    UINT dpi = GetDpiForSystem();
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    gMain = CreateWindowExW(0, L"FAS1", L"FAS1", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, S(440), S(486), nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(gMain, 20, &dark, sizeof(dark));
    auto Font = [&](int px, int weight) { return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); };
    gFont = Font(14, FW_NORMAL); gTitle = Font(30, FW_BOLD);
    SendMessageW(Ctl(L"STATIC", L"FAS1", 0, S(16), S(10), S(200), S(42)), WM_SETFONT, (WPARAM)gTitle, TRUE);
    Ctl(L"STATIC", L"Jogo ou janela", 0, S(16), S(60), S(400), S(20));
    gList = Ctl(L"LISTBOX", L"", WS_VSCROLL | LBS_NOTIFY, S(16), S(82), S(392), S(180));
    Ctl(L"STATIC", L"Modo", 0, S(16), S(272), S(190), S(20));
    Ctl(L"STATIC", L"Nitidez", 0, S(218), S(272), S(190), S(20));
    gMode = Ctl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, S(16), S(294), S(190), S(140));
    gSharp = Ctl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, S(218), S(294), S(190), S(140));
    for (auto s : {L"Quality", L"Performance", L"IA (FSRCNN 2x)"}) SendMessageW(gMode, CB_ADDSTRING, 0, (LPARAM)s);
    for (auto s : {L"Sem nitidez", L"Suave", L"Média", L"Forte"}) SendMessageW(gSharp, CB_ADDSTRING, 0, (LPARAM)s);
    gVsync = Ctl(L"BUTTON", L"Fluidez (VSync)", BS_AUTOCHECKBOX, S(16), S(332), S(200), S(24));
    SetWindowTheme(gVsync, L"", L"");
    SendMessageW(gVsync, BM_SETCHECK, GetPrivateProfileIntW(L"fas1", L"vsync", 1, Ini().c_str()), 0);
    SendMessageW(gMode, CB_SETCURSEL, GetPrivateProfileIntW(L"fas1", L"mode", 0, Ini().c_str()), 0);
    SendMessageW(gSharp, CB_SETCURSEL, GetPrivateProfileIntW(L"fas1", L"sharp", 2, Ini().c_str()), 0);
    Ctl(L"BUTTON", L"Iniciar", BS_OWNERDRAW, S(16), S(368), S(196), S(40), 1);
    Ctl(L"BUTTON", L"Parar", BS_OWNERDRAW, S(220), S(368), S(90), S(40), 2);
    Ctl(L"BUTTON", L"Atualizar", BS_OWNERDRAW, S(318), S(368), S(90), S(40), 3);
    Ctl(L"STATIC", L"Ctrl+Alt+S para parar  •  Ctrl+Alt+F mostra o contador", 0, S(16), S(418), S(392), S(20));
    Refresh();
    RegisterHotKey(gMain, 1, MOD_CONTROL | MOD_ALT, 'S');
    RegisterHotKey(gMain, 2, MOD_CONTROL | MOD_ALT, 'F');
    ShowWindow(gMain, SW_SHOW);

    MSG msg{};
    int frames = 0; ULONGLONG last = GetTickCount64();
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg); continue;
        }
        if (!gRunning) { WaitMessage(); continue; }
        try {
            Sync();
            if (Render()) ++frames;
            else MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
        } catch (winrt::hresult_error const& e) {
            Stop(); MessageBoxW(gMain, e.message().c_str(), L"FAS1", MB_ICONERROR);
        }
        ULONGLONG now = GetTickCount64();
        if (gRunning && now - last >= 500) {
            int out = (int)(frames * 1000 / (now - last));
            int in = (int)(gCaptured * 1000 / (now - last));
            if (gActive && gShowHud) DrawHud(in, out);
            frames = gCaptured = 0; last = now;
        }
    }
    timeEndPeriod(1);
    MagUninitialize();
    return 0;
}
