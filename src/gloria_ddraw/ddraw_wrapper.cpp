#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <float.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// ============================================================================
// Minimal, native 16-bit RGB565 DirectDraw 2 wrapper for Gloria in Excelsis Deo
// - Zero third-party / OpenGL driver dependencies (Delphi 5 FPU-safe!)
// - 4:3 aspect-ratio scaling: Direct3D 11 sharpened upscale, GDI HALFTONE fallback
// - Resizable window + Maximize + Alt+Enter borderless fullscreen
// - Exports Gloria_MapCursorPos & Gloria_UnmapCursorPos for exact mouse/key mapping
// ============================================================================

static HWND    g_hwnd       = nullptr;
static WNDPROC g_origWndProc = nullptr;
static int     g_gameW      = 640;
static int     g_gameH      = 480;
static bool    g_fullscreen = false;
static RECT    g_savedWinRect = {};
static DWORD   g_savedStyle   = 0;
static DWORD   g_savedExStyle = 0;

// Cached destination rect inside client area (updated on Present/Resize)
static RECT    g_dstRect    = { 0, 0, 640, 480 };

// Optional gloria_video.ini next to the exe:
//   [Video]
//   Filter=sharp | smooth | pixel | gdi   (default sharp)
//   Sharpness=0..100                       (default 50, sharp filter only)
enum VideoFilter { kFilterSharp = 0, kFilterSmooth = 1, kFilterPixel = 2, kFilterGdi = 3 };
static int  g_filter    = kFilterSharp;
static int  g_sharpness = 50;
static bool g_cfgLoaded = false;

static void LoadVideoConfig() {
    if (g_cfgLoaded) return;
    g_cfgLoaded = true;
    char path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (n == 0 || n >= MAX_PATH || !slash) return;
    strcpy_s(slash + 1, MAX_PATH - static_cast<size_t>(slash + 1 - path), "gloria_video.ini");
    char buf[64] = {};
    GetPrivateProfileStringA("Video", "Filter", "sharp", buf, sizeof(buf), path);
    buf[strcspn(buf, " \t;")] = '\0';   // tolerate a trailing comment
    if (_stricmp(buf, "smooth") == 0)     g_filter = kFilterSmooth;
    else if (_stricmp(buf, "pixel") == 0) g_filter = kFilterPixel;
    else if (_stricmp(buf, "gdi") == 0)   g_filter = kFilterGdi;
    g_sharpness = static_cast<int>(GetPrivateProfileIntA("Video", "Sharpness", 50, path));
    if (g_sharpness < 0) g_sharpness = 0;
    if (g_sharpness > 100) g_sharpness = 100;
}

static const UINT_PTR kPresentTimer = 0x47A1;
static bool g_presentPending = false;
static void FlushPendingPresent();

static void ComputeDstRect(HWND hwnd, RECT* outClient, RECT* outDst) {
    RECT cr = { 0, 0, g_gameW, g_gameH };
    if (hwnd) GetClientRect(hwnd, &cr);
    if (outClient) *outClient = cr;
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    if (cw <= 0 || ch <= 0) {
        *outDst = { 0, 0, g_gameW, g_gameH };
        return;
    }
    // Maintain exact game aspect ratio (e.g. 4:3) centered in client area
    double scaleX = static_cast<double>(cw) / g_gameW;
    double scaleY = static_cast<double>(ch) / g_gameH;
    double scale  = (scaleX < scaleY) ? scaleX : scaleY;
    int dw = static_cast<int>(g_gameW * scale + 0.5);
    int dh = static_cast<int>(g_gameH * scale + 0.5);
    int dx = (cw - dw) / 2;
    int dy = (ch - dh) / 2;
    outDst->left   = dx;
    outDst->top    = dy;
    outDst->right  = dx + dw;
    outDst->bottom = dy + dh;
    g_dstRect = *outDst;
}

static void ToggleBorderlessFullscreen(HWND hwnd) {
    if (!hwnd) return;
    if (!g_fullscreen) {
        g_savedStyle   = static_cast<DWORD>(GetWindowLongA(hwnd, GWL_STYLE));
        g_savedExStyle = static_cast<DWORD>(GetWindowLongA(hwnd, GWL_EXSTYLE));
        GetWindowRect(hwnd, &g_savedWinRect);
        HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoA(hMon, &mi);
        SetWindowLongA(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hwnd, HWND_TOP,
            mi.rcMonitor.left, mi.rcMonitor.top,
            mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g_fullscreen = true;
    } else {
        SetWindowLongA(hwnd, GWL_STYLE, g_savedStyle);
        SetWindowLongA(hwnd, GWL_EXSTYLE, g_savedExStyle);
        SetWindowPos(hwnd, HWND_NOTOPMOST,
            g_savedWinRect.left, g_savedWinRect.top,
            g_savedWinRect.right - g_savedWinRect.left,
            g_savedWinRect.bottom - g_savedWinRect.top,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g_fullscreen = false;
    }
    RECT dst;
    ComputeDstRect(hwnd, nullptr, &dst);
}

// Exported for version.dll's GetCursorPos hook
// The engine scrolls the map only when the cursor sits on the outermost game pixel row/column
// (x <= 0, x >= 639, y <= 0, y >= 479; 0x004AC23D). In a window, or maximized above the taskbar,
// the cursor usually leaves the client area before that row is sampled, so a cursor just outside
// the picture (title bar, frame, taskbar, a monitor below) is clamped onto the nearest edge.
// Further away it reports the last in-game position, so the map does not scroll on its own.
static const int kEdgeBand = 64;   // client pixels around the picture that still count as its edge

extern "C" __declspec(dllexport) BOOL WINAPI Gloria_MapCursorPos(LPPOINT pt) {
    static POINT s_last = { 320, 240 };
    if (!pt || !g_hwnd) return FALSE;
    // While the game is in the background report the last in-game position
    if (GetForegroundWindow() != g_hwnd) { *pt = s_last; return TRUE; }
    POINT cp = *pt;
    ScreenToClient(g_hwnd, &cp);
    RECT dst = g_dstRect;
    int dw = dst.right - dst.left;
    int dh = dst.bottom - dst.top;
    if (dw <= 0 || dh <= 0) return FALSE;
    RECT cr;
    GetClientRect(g_hwnd, &cr);
    bool inClient = PtInRect(&cr, cp) != FALSE;
    if (!inClient) {
        RECT band = { cr.left - kEdgeBand, cr.top - kEdgeBand, cr.right + kEdgeBand, cr.bottom + kEdgeBand };
        if (!PtInRect(&band, cp)) { *pt = s_last; return TRUE; }
    }
    int gx = ((cp.x - dst.left) * g_gameW) / dw;
    int gy = ((cp.y - dst.top)  * g_gameH) / dh;
    if (cp.x < dst.left) gx = 0;
    if (cp.y < dst.top)  gy = 0;
    if (gx >= g_gameW) gx = g_gameW - 1;
    if (gy >= g_gameH) gy = g_gameH - 1;
    pt->x = gx;
    pt->y = gy;
    if (inClient) s_last = *pt;
    return TRUE;
}

// Exported for version.dll's SetCursorPos hook (fixes arrow-key movement dragging cursor to top-left)
extern "C" __declspec(dllexport) BOOL WINAPI Gloria_UnmapCursorPos(int* px, int* py) {
    if (!px || !py || !g_hwnd) return FALSE;
    // Never hijack the user's cursor if the game window is not in the foreground
    if (GetForegroundWindow() != g_hwnd) return FALSE;
    RECT dst = g_dstRect;
    int dw = dst.right - dst.left;
    int dh = dst.bottom - dst.top;
    if (dw <= 0 || dh <= 0) return FALSE;
    int gx = *px;
    int gy = *py;
    if (gx < 0) gx = 0;
    if (gx >= g_gameW) gx = g_gameW - 1;
    if (gy < 0) gy = 0;
    if (gy >= g_gameH) gy = g_gameH - 1;
    POINT cp;
    cp.x = dst.left + (gx * dw + g_gameW / 2) / g_gameW;
    cp.y = dst.top  + (gy * dh + g_gameH / 2) / g_gameH;
    ClientToScreen(g_hwnd, &cp);
    *px = cp.x;
    *py = cp.y;
    return TRUE;
}

static LRESULT CALLBACK SubclassWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SYSKEYDOWN && wParam == VK_RETURN && (lParam & (1 << 29))) {
        ToggleBorderlessFullscreen(hwnd);
        return 0;
    }
    if (msg == 0x02E0 /* WM_DPICHANGED */ && !g_fullscreen && lParam) {
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    if (msg == WM_TIMER && wParam == kPresentTimer) {
        KillTimer(hwnd, kPresentTimer);
        FlushPendingPresent();
        return 0;
    }
    if (msg == WM_SIZE) {
        RECT dst;
        ComputeDstRect(hwnd, nullptr, &dst);
        InvalidateRect(hwnd, nullptr, TRUE);
        g_presentPending = true;
        SetTimer(hwnd, kPresentTimer, 1, nullptr);
    }
    if (msg == WM_ERASEBKGND) {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        RECT cr;
        GetClientRect(hwnd, &cr);
        FillRect(hdc, &cr, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
    }
    // Map mouse messages into game coordinates (in case game uses WM_LBUTTONDOWN / WM_MOUSEMOVE)
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_LBUTTONDBLCLK) {
        int mx = static_cast<short>(LOWORD(lParam));
        int my = static_cast<short>(HIWORD(lParam));
        RECT dst = g_dstRect;
        int dw = dst.right - dst.left;
        int dh = dst.bottom - dst.top;
        if (dw > 0 && dh > 0) {
            int gx = ((mx - dst.left) * g_gameW) / dw;
            int gy = ((my - dst.top)  * g_gameH) / dh;
            if (gx < 0) gx = 0;
            if (gx >= g_gameW) gx = g_gameW - 1;
            if (gy < 0) gy = 0;
            if (gy >= g_gameH) gy = g_gameH - 1;
            lParam = MAKELPARAM(gx, gy);
        }
    }
    return CallWindowProcA(g_origWndProc, hwnd, msg, wParam, lParam);
}

static void SetupWindow(HWND hwnd, int w, int h) {
    if (!hwnd) return;
    g_hwnd  = hwnd;
    g_gameW = (w > 0) ? w : 640;
    g_gameH = (h > 0) ? h : 480;

    if (!g_origWndProc) {
        g_origWndProc = reinterpret_cast<WNDPROC>(
            SetWindowLongA(hwnd, GWL_WNDPROC, reinterpret_cast<LONG>(SubclassWndProc)));
    }

    // Make window a clean resizable 4:3 window with maximize button
    DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    SetWindowLongA(hwnd, GWL_STYLE, style);
    // Keep only ONE taskbar / Alt+Tab window by hiding Delphi's hidden TApplication owner
    HWND owner = GetWindow(hwnd, GW_OWNER);
    if (owner) {
        ShowWindow(owner, SW_HIDE);
        LONG ownerEx = GetWindowLongA(owner, GWL_EXSTYLE);
        SetWindowLongA(owner, GWL_EXSTYLE, (ownerEx & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW);
    }
    SetWindowLongA(hwnd, GWL_EXSTYLE, WS_EX_APPWINDOW);

    // 1.5x the game size at 100% scaling, grown with the monitor's DPI and kept inside its work area
    HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoA(hMon, &mi);
    HDC sdc = ::GetDC(nullptr);
    int dpi = sdc ? GetDeviceCaps(sdc, LOGPIXELSX) : 96;
    if (sdc) ::ReleaseDC(nullptr, sdc);
    int initW = MulDiv(g_gameW * 3 / 2, dpi, 96);
    int initH = MulDiv(g_gameH * 3 / 2, dpi, 96);
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;
    RECT frame = { 0, 0, 0, 0 };
    AdjustWindowRectEx(&frame, style, FALSE, WS_EX_APPWINDOW);
    int maxW = workW - (frame.right - frame.left);
    int maxH = workH - (frame.bottom - frame.top);
    if (maxW > 0 && maxH > 0 && (initW > maxW || initH > maxH)) {
        double f = (std::min)(static_cast<double>(maxW) / initW, static_cast<double>(maxH) / initH);
        initW = static_cast<int>(initW * f);
        initH = static_cast<int>(initH * f);
    }
    RECT wr = { 0, 0, initW, initH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_APPWINDOW);
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;
    int posX = mi.rcWork.left + (workW - winW) / 2;
    int posY = mi.rcWork.top + (workH - winH) / 2;
    if (posX < mi.rcWork.left) posX = mi.rcWork.left;
    if (posY < mi.rcWork.top) posY = mi.rcWork.top;

    SetWindowPos(hwnd, HWND_NOTOPMOST, posX, posY, winW, winH, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    // Call DefWindowProcW directly so ANSI Delphi windows still display crisp Unicode Chinese title on any OS locale
    DefWindowProcW(hwnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"她的骑士团：荣耀归于至高之神"));
    RECT dst;
    ComputeDstRect(hwnd, nullptr, &dst);
}

// ============================================================================
// RGB565 PixelFormat helper
// ============================================================================
static void FillRGB565PixelFormat(DDPIXELFORMAT* pf) {
    if (!pf) return;
    memset(pf, 0, sizeof(*pf));
    pf->dwSize        = sizeof(*pf);
    pf->dwFlags       = DDPF_RGB;
    pf->dwRGBBitCount = 16;
    pf->dwRBitMask    = 0xF800;
    pf->dwGBitMask    = 0x07E0;
    pf->dwBBitMask    = 0x001F;
}

// ============================================================================
// Direct3D 11 presenter: uploads the 640x480 frame and scales it in a pixel
// shader (sharpened Catmull-Rom / bilinear / sharp-pixel). Loaded dynamically;
// any failure falls back to GDI.
// ============================================================================
static const char kShaderSrc[] = R"(
Texture2D    src : register(t0);
SamplerState lin : register(s0);
SamplerState pnt : register(s1);
cbuffer Params : register(b0) {
    float4 srcSize;   // w, h, 1/w, 1/h
    float4 dstInfo;   // dst x, dst y, scale x, scale y
    float4 opts;      // sharpness, mode (0 sharp, 1 smooth, 2 pixel)
};
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.uv  = t;
    o.pos = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float3 CatmullRom(float2 uv) {
    float2 sp = uv * srcSize.xy;
    float2 t1 = floor(sp - 0.5) + 0.5;
    float2 f  = sp - t1;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 t0  = (t1 - 1) * srcSize.zw;
    float2 t3  = (t1 + 2) * srcSize.zw;
    float2 t12 = (t1 + w2 / w12) * srcSize.zw;
    float3 r = 0;
    r += src.SampleLevel(lin, float2(t0.x,  t0.y),  0).rgb * w0.x  * w0.y;
    r += src.SampleLevel(lin, float2(t12.x, t0.y),  0).rgb * w12.x * w0.y;
    r += src.SampleLevel(lin, float2(t3.x,  t0.y),  0).rgb * w3.x  * w0.y;
    r += src.SampleLevel(lin, float2(t0.x,  t12.y), 0).rgb * w0.x  * w12.y;
    r += src.SampleLevel(lin, float2(t12.x, t12.y), 0).rgb * w12.x * w12.y;
    r += src.SampleLevel(lin, float2(t3.x,  t12.y), 0).rgb * w3.x  * w12.y;
    r += src.SampleLevel(lin, float2(t0.x,  t3.y),  0).rgb * w0.x  * w3.y;
    r += src.SampleLevel(lin, float2(t12.x, t3.y),  0).rgb * w12.x * w3.y;
    r += src.SampleLevel(lin, float2(t3.x,  t3.y),  0).rgb * w3.x  * w3.y;
    return r;
}
float4 PSMain(VSOut i) : SV_Target {
    float3 c;
    if (opts.y > 1.5) {
        float2 tex = i.uv * srcSize.xy - 0.5;
        float2 fl  = floor(tex);
        float2 f   = saturate((tex - fl - 0.5) * dstInfo.zw + 0.5);
        c = src.SampleLevel(lin, (fl + f + 0.5) * srcSize.zw, 0).rgb;
    } else if (opts.y > 0.5) {
        c = src.SampleLevel(lin, i.uv, 0).rgb;
    } else {
        float2 sp = i.uv * srcSize.xy;
        float2 tl = (floor(sp - 0.5) + 0.5) * srcSize.zw;
        float3 a = src.SampleLevel(pnt, tl, 0).rgb;
        float3 b = src.SampleLevel(pnt, tl + float2(srcSize.z, 0), 0).rgb;
        float3 d = src.SampleLevel(pnt, tl + float2(0, srcSize.w), 0).rgb;
        float3 e = src.SampleLevel(pnt, tl + srcSize.zw, 0).rgb;
        float3 mn = min(min(a, b), min(d, e));
        float3 mx = max(max(a, b), max(d, e));
        float3 cr = clamp(CatmullRom(i.uv), mn, mx);
        float3 bl = src.SampleLevel(lin, i.uv, 0).rgb;
        c = clamp(cr + opts.x * (cr - bl), mn, mx);
    }
    return float4(c, 1);
}
)";

template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// Keep the Delphi FPU control word intact around Direct3D calls
struct FpuGuard {
    unsigned int cw;
    FpuGuard() : cw(_control87(0, 0)) {}
    ~FpuGuard() { _control87(cw, _MCW_EM | _MCW_RC | _MCW_PC | _MCW_IC); }
};

static uint32_t* Rgb565Lut() {
    static std::vector<uint32_t> lut;
    if (lut.empty()) {
        lut.resize(65536);
        for (uint32_t v = 0; v < 65536; ++v) {
            uint32_t r = (v >> 11) & 0x1F, g = (v >> 5) & 0x3F, b = v & 0x1F;
            r = (r << 3) | (r >> 2);
            g = (g << 2) | (g >> 4);
            b = (b << 3) | (b >> 2);
            lut[v] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    return lut.data();
}

class GpuPresenter {
public:
    bool ok     = false;
    bool failed = false;

    bool Init(HWND hwnd) {
        FpuGuard fpu;
        if (failed) return false;
        failed = true;   // until proven otherwise
        HMODULE hD3d = LoadLibraryA("d3d11.dll");
        HMODULE hCmp = LoadLibraryA("d3dcompiler_47.dll");
        if (!hD3d || !hCmp) return false;
        auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(
            GetProcAddress(hD3d, "D3D11CreateDeviceAndSwapChain"));
        auto compile = reinterpret_cast<pD3DCompile>(GetProcAddress(hCmp, "D3DCompile"));
        if (!create || !compile) return false;

        RECT cr;
        GetClientRect(hwnd, &cr);
        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferDesc.Width  = static_cast<UINT>((std::max)(1L, cr.right));
        sd.BufferDesc.Height = static_cast<UINT>((std::max)(1L, cr.bottom));
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count  = 1;
        sd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow      = hwnd;
        sd.Windowed          = TRUE;
        const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
        D3D_FEATURE_LEVEL got;
        sd.BufferCount = 2;
        sd.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 3, D3D11_SDK_VERSION,
                            &sd, &m_sc, &m_dev, &got, &m_ctx);
        if (FAILED(hr)) {
            sd.BufferCount = 1;
            sd.SwapEffect  = DXGI_SWAP_EFFECT_DISCARD;
            hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 3, D3D11_SDK_VERSION,
                        &sd, &m_sc, &m_dev, &got, &m_ctx);
        }
        if (FAILED(hr)) { Release(); return false; }
        m_bbW = static_cast<int>(sd.BufferDesc.Width);
        m_bbH = static_cast<int>(sd.BufferDesc.Height);

        // Alt+Enter is handled by the window procedure (borderless fullscreen), not DXGI
        IDXGIFactory* factory = nullptr;
        if (SUCCEEDED(m_sc->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory)))) {
            factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
            factory->Release();
        }

        ID3DBlob* vsb = nullptr;
        ID3DBlob* psb = nullptr;
        ID3DBlob* err = nullptr;
        bool good =
            SUCCEEDED(compile(kShaderSrc, sizeof(kShaderSrc) - 1, "gloria", nullptr, nullptr, "VSMain", "vs_4_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &err)) &&
            SUCCEEDED(compile(kShaderSrc, sizeof(kShaderSrc) - 1, "gloria", nullptr, nullptr, "PSMain", "ps_4_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err)) &&
            SUCCEEDED(m_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &m_vs)) &&
            SUCCEEDED(m_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &m_ps));
        SafeRelease(vsb);
        SafeRelease(psb);
        SafeRelease(err);
        if (!good) { Release(); return false; }

        D3D11_SAMPLER_DESC smp = {};
        smp.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        smp.MaxLOD   = D3D11_FLOAT32_MAX;
        if (FAILED(m_dev->CreateSamplerState(&smp, &m_linear))) { Release(); return false; }
        smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        if (FAILED(m_dev->CreateSamplerState(&smp, &m_point))) { Release(); return false; }

        D3D11_BUFFER_DESC cb = {};
        cb.ByteWidth = sizeof(float) * 12;
        cb.Usage     = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(m_dev->CreateBuffer(&cb, nullptr, &m_cb))) { Release(); return false; }
        if (!CreateTarget()) { Release(); return false; }
        failed = false;
        ok = true;
        return true;
    }

    bool Present(const uint8_t* bits, int pitch, int w, int h, const RECT& dst, int cw, int ch) {
        FpuGuard fpu;
        if (!ok) return false;
        if (cw != m_bbW || ch != m_bbH) {
            // ResizeBuffers fails while the context still holds the back buffer: unbind it first.
            // Without this every resize dropped the device, and after three resizes (maximize,
            // Alt+Enter, dragging the border) the game was stuck on the GDI fallback.
            m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
            m_ctx->Flush();
            SafeRelease(m_rtv);
            if (FAILED(m_sc->ResizeBuffers(0, static_cast<UINT>(cw), static_cast<UINT>(ch), DXGI_FORMAT_UNKNOWN, 0)) ||
                !CreateTarget()) {
                return Fail();
            }
            m_bbW = cw;
            m_bbH = ch;
        }
        if (!EnsureTexture(m_src, m_srcSrv, m_srcW, m_srcH, w, h)) return Fail();
        const uint32_t* lut = Rgb565Lut();
        m_conv.resize(static_cast<size_t>(w) * h);
        for (int y = 0; y < h; ++y) {
            const uint16_t* s = reinterpret_cast<const uint16_t*>(bits + y * pitch);
            uint32_t* d = m_conv.data() + y * w;
            for (int x = 0; x < w; ++x) d[x] = lut[s[x]];
        }
        m_ctx->UpdateSubresource(m_src, 0, nullptr, m_conv.data(), static_cast<UINT>(w * 4), 0);

        int dw = dst.right - dst.left;
        int dh = dst.bottom - dst.top;
        float params[12] = {
            static_cast<float>(w), static_cast<float>(h), 1.0f / w, 1.0f / h,
            static_cast<float>(dst.left), static_cast<float>(dst.top),
            static_cast<float>(dw) / w, static_cast<float>(dh) / h,
            g_sharpness / 100.0f, static_cast<float>(g_filter == kFilterSmooth ? 1 : (g_filter == kFilterPixel ? 2 : 0)),
            0.0f, 0.0f,
        };
        m_ctx->UpdateSubresource(m_cb, 0, nullptr, params, 0, 0);

        const float black[4] = { 0, 0, 0, 1 };
        m_ctx->OMSetRenderTargets(1, &m_rtv, nullptr);
        m_ctx->ClearRenderTargetView(m_rtv, black);
        D3D11_VIEWPORT vp = { static_cast<float>(dst.left), static_cast<float>(dst.top),
                              static_cast<float>(dw), static_cast<float>(dh), 0.0f, 1.0f };
        m_ctx->RSSetViewports(1, &vp);
        m_ctx->IASetInputLayout(nullptr);
        m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_ctx->VSSetShader(m_vs, nullptr, 0);
        m_ctx->PSSetShader(m_ps, nullptr, 0);
        m_ctx->PSSetShaderResources(0, 1, &m_srcSrv);
        ID3D11SamplerState* smps[2] = { m_linear, m_point };
        m_ctx->PSSetSamplers(0, 2, smps);
        m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
        m_ctx->Draw(3, 0);
        HRESULT hr = m_sc->Present(0, 0);
        if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) return Fail();
        m_failures = 0;   // only consecutive failures give up on the GPU path
        return true;
    }

private:
    IDXGISwapChain*           m_sc = nullptr;
    ID3D11Device*             m_dev = nullptr;
    ID3D11DeviceContext*      m_ctx = nullptr;
    ID3D11RenderTargetView*   m_rtv = nullptr;
    ID3D11VertexShader*       m_vs = nullptr;
    ID3D11PixelShader*        m_ps = nullptr;
    ID3D11SamplerState*       m_linear = nullptr;
    ID3D11SamplerState*       m_point = nullptr;
    ID3D11Buffer*             m_cb = nullptr;
    ID3D11Texture2D*          m_src = nullptr;
    ID3D11ShaderResourceView* m_srcSrv = nullptr;
    int m_bbW = 0, m_bbH = 0, m_srcW = 0, m_srcH = 0;
    int m_failures = 0;
    std::vector<uint32_t> m_conv;

    bool CreateTarget() {
        ID3D11Texture2D* bb = nullptr;
        if (FAILED(m_sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb)))) return false;
        HRESULT hr = m_dev->CreateRenderTargetView(bb, nullptr, &m_rtv);
        bb->Release();
        return SUCCEEDED(hr);
    }

    bool EnsureTexture(ID3D11Texture2D*& tex, ID3D11ShaderResourceView*& srv, int& curW, int& curH, int w, int h) {
        if (tex && curW == w && curH == h) return true;
        SafeRelease(srv);
        SafeRelease(tex);
        curW = curH = 0;
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(m_dev->CreateTexture2D(&td, nullptr, &tex))) return false;
        if (FAILED(m_dev->CreateShaderResourceView(tex, nullptr, &srv))) { SafeRelease(tex); return false; }
        curW = w;
        curH = h;
        return true;
    }

    // Drop the device; the next present re-creates it. After repeated failures stay on GDI.
    bool Fail() {
        Release();
        if (++m_failures >= 3) failed = true;
        return false;
    }

    void Release() {
        if (m_ctx) m_ctx->ClearState();
        SafeRelease(m_srcSrv); SafeRelease(m_src);
        SafeRelease(m_cb); SafeRelease(m_point); SafeRelease(m_linear);
        SafeRelease(m_ps); SafeRelease(m_vs); SafeRelease(m_rtv);
        SafeRelease(m_sc); SafeRelease(m_ctx); SafeRelease(m_dev);
        m_bbW = m_bbH = m_srcW = m_srcH = 0;
        ok = false;
    }
};

static GpuPresenter g_gpu;

// GDI fallback: HALFTONE stretch
static void PresentGdi(const uint8_t* bits, int pitch, int w, int h, const RECT& dst) {
    struct { BITMAPINFOHEADER hdr; DWORD masks[3]; } bi = {};
    bi.hdr.biSize        = sizeof(BITMAPINFOHEADER);
    bi.hdr.biWidth       = pitch / 2;
    bi.hdr.biHeight      = -h;
    bi.hdr.biPlanes      = 1;
    bi.hdr.biBitCount    = 16;
    bi.hdr.biCompression = BI_BITFIELDS;
    bi.masks[0] = 0xF800;
    bi.masks[1] = 0x07E0;
    bi.masks[2] = 0x001F;
    HDC wdc = ::GetDC(g_hwnd);
    if (!wdc) return;
    SetStretchBltMode(wdc, HALFTONE);
    SetBrushOrgEx(wdc, 0, 0, nullptr);
    StretchDIBits(wdc, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top, 0, 0, w, h, bits,
                  reinterpret_cast<const BITMAPINFO*>(&bi), DIB_RGB_COLORS, SRCCOPY);
    ::ReleaseDC(g_hwnd, wdc);
}

// ============================================================================
// IDirectDrawClipper stub
// ============================================================================
class FakeClipper : public IDirectDrawClipper {
    LONG m_ref = 1;
    HWND m_hwnd = nullptr;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* ppv) override { *ppv = this; AddRef(); return S_OK; }
    ULONG   STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG   STDMETHODCALLTYPE Release() override { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE GetClipList(LPRECT, LPRGNDATA, LPDWORD) override { return DDERR_NOCLIPLIST; }
    HRESULT STDMETHODCALLTYPE GetHWnd(HWND* ph) override { if (ph) *ph = m_hwnd; return DD_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE IsClipListChanged(BOOL* pb) override { if (pb) *pb = FALSE; return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetClipList(LPRGNDATA, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetHWnd(DWORD, HWND h) override { m_hwnd = h; return DD_OK; }
};

// ============================================================================
// IDirectDrawSurface backed by a real 16-bit RGB565 DIBSection
// ============================================================================
class FakeSurface : public IDirectDrawSurface {
    LONG          m_ref = 1;
    int           m_w = 0;
    int           m_h = 0;
    int           m_pitch = 0;
    bool          m_isPrimary = false;
    bool          m_hasSrcKey = false;
    uint16_t      m_srcKeyLow = 0;
    uint16_t      m_srcKeyHigh = 0;
    HDC           m_hdc = nullptr;
    HBITMAP       m_hbmp = nullptr;
    HGDIOBJ       m_oldBmp = nullptr;
    uint8_t*      m_bits = nullptr;
    FakeSurface*  m_backBuffer = nullptr;

    struct BITMAPINFO_565 {
        BITMAPINFOHEADER bmiHeader;
        DWORD            bmiMasks[3];
    };

public:
    static std::vector<FakeSurface*>& All() { static std::vector<FakeSurface*> v; return v; }
    static FakeSurface* s_primary;

    FakeSurface(int w, int h, bool isPrimary)
        : m_w(w), m_h(h), m_isPrimary(isPrimary) {
        All().push_back(this);
        if (isPrimary) s_primary = this;
        m_pitch = ((w * 2) + 3) & ~3; // 4-byte aligned DIB stride
        BITMAPINFO_565 bi = {};
        bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth       = w;
        bi.bmiHeader.biHeight      = -h; // top-down DIB
        bi.bmiHeader.biPlanes      = 1;
        bi.bmiHeader.biBitCount    = 16;
        bi.bmiHeader.biCompression = BI_BITFIELDS;
        bi.bmiMasks[0] = 0xF800;
        bi.bmiMasks[1] = 0x07E0;
        bi.bmiMasks[2] = 0x001F;

        HDC screenDc = ::GetDC(nullptr);
        m_hdc = CreateCompatibleDC(screenDc);
        void* pvBits = nullptr;
        m_hbmp = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &pvBits, nullptr, 0);
        if (screenDc) ::ReleaseDC(nullptr, screenDc);
        if (m_hdc && m_hbmp) {
            m_oldBmp = SelectObject(m_hdc, m_hbmp);
            m_bits = static_cast<uint8_t*>(pvBits);
            memset(m_bits, 0, static_cast<size_t>(m_pitch) * m_h);
        }
    }

    ~FakeSurface() {
        auto& all = All();
        all.erase(std::remove(all.begin(), all.end(), this), all.end());
        if (s_primary == this) s_primary = nullptr;
        if (m_backBuffer) { m_backBuffer->Release(); m_backBuffer = nullptr; }
        if (m_hdc && m_oldBmp) SelectObject(m_hdc, m_oldBmp);
        if (m_hbmp) DeleteObject(m_hbmp);
        if (m_hdc) DeleteDC(m_hdc);
    }

    void AttachBackBuffer(FakeSurface* bb) { m_backBuffer = bb; }

    void PresentToWindow(bool force = false) {
        if (!g_hwnd || !m_hdc || !m_bits) return;
        // Keep the Windows message queue marked responsive during tight Blt/Flip battle/deployment loops
        static DWORD s_lastPump = 0;
        DWORD now = GetTickCount();
        if (now - s_lastPump >= 15) {
            MSG msg;
            PeekMessageA(&msg, nullptr, 0, 0, PM_NOREMOVE);
            s_lastPump = now;
        }
        LoadVideoConfig();
        // Several primary-surface writes can land in one frame: present at most every 6 ms and
        // let a timer pick up the last one
        static LARGE_INTEGER s_freq = {}, s_last = {};
        if (!s_freq.QuadPart) QueryPerformanceFrequency(&s_freq);
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        if (!force && s_last.QuadPart && (t.QuadPart - s_last.QuadPart) * 1000 < s_freq.QuadPart * 6) {
            if (!g_presentPending) {
                g_presentPending = true;
                SetTimer(g_hwnd, kPresentTimer, 8, nullptr);
            }
            return;
        }
        g_presentPending = false;
        s_last = t;

        RECT cr, dst;
        ComputeDstRect(g_hwnd, &cr, &dst);
        int cw = cr.right - cr.left;
        int ch = cr.bottom - cr.top;
        int dw = dst.right - dst.left;
        int dh = dst.bottom - dst.top;
        if (cw <= 0 || ch <= 0 || dw <= 0 || dh <= 0) return;

        if (g_filter != kFilterGdi && !g_gpu.failed) {
            if (!g_gpu.ok) g_gpu.Init(g_hwnd);
            if (g_gpu.ok && g_gpu.Present(m_bits, m_pitch, m_w, m_h, dst, cw, ch)) return;
            if (!g_gpu.failed) return;   // device lost: retry on the next frame
        }
        PresentGdi(m_bits, m_pitch, m_w, m_h, dst);
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* ppv) override { *ppv = this; AddRef(); return S_OK; }
    ULONG   STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG   STDMETHODCALLTYPE Release() override { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }

    // IDirectDrawSurface
    HRESULT STDMETHODCALLTYPE AddAttachedSurface(LPDIRECTDRAWSURFACE) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE AddOverlayDirtyRect(LPRECT) override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE Blt(LPRECT lpDestRect, LPDIRECTDRAWSURFACE lpDDSrc, LPRECT lpSrcRect, DWORD dwFlags, LPDDBLTFX lpDDBltFx) override {
        if (!m_bits) return DD_OK;
        RECT dr = lpDestRect ? *lpDestRect : RECT{ 0, 0, m_w, m_h };

        if (dwFlags & DDBLT_COLORFILL) {
            if (!lpDDBltFx) return DDERR_INVALIDPARAMS;
            if (dr.left < 0) dr.left = 0;
            if (dr.top  < 0) dr.top  = 0;
            if (dr.right  > m_w) dr.right  = m_w;
            if (dr.bottom > m_h) dr.bottom = m_h;
            int fw = dr.right - dr.left;
            if (fw <= 0 || dr.bottom <= dr.top) return DD_OK;
            uint16_t color = static_cast<uint16_t>(lpDDBltFx->dwFillColor & 0xFFFF);
            for (int y = dr.top; y < dr.bottom; ++y) {
                uint16_t* row = reinterpret_cast<uint16_t*>(m_bits + y * m_pitch) + dr.left;
                for (int x = 0; x < fw; ++x) row[x] = color;
            }
            if (m_isPrimary) PresentToWindow();
            return DD_OK;
        }

        auto* src = static_cast<FakeSurface*>(lpDDSrc);
        if (!src || !src->m_bits) return DD_OK;
        RECT sr = lpSrcRect ? *lpSrcRect : RECT{ 0, 0, src->m_w, src->m_h };
        int sw = sr.right - sr.left;
        int sh = sr.bottom - sr.top;
        int dw = dr.right - dr.left;
        int dh = dr.bottom - dr.top;
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return DD_OK;

        // Clip the destination to this surface and the source to its surface, moving the other
        // rectangle by the same (scaled) amount. Clamping only one side used to squash sprites
        // that were partly outside the screen (map edges, scrolling).
        auto clipAxis = [](LONG& d0, LONG& d1, LONG& s0, LONG& s1, int dLimit, int sLimit) {
            const double scale = static_cast<double>(s1 - s0) / static_cast<double>(d1 - d0);
            if (d0 < 0)      { s0 += static_cast<LONG>(-d0 * scale + 0.5); d0 = 0; }
            if (d1 > dLimit) { s1 -= static_cast<LONG>((d1 - dLimit) * scale + 0.5); d1 = dLimit; }
            if (s0 < 0)      { d0 += static_cast<LONG>(-s0 / scale + 0.5); s0 = 0; }
            if (s1 > sLimit) { d1 -= static_cast<LONG>((s1 - sLimit) / scale + 0.5); s1 = sLimit; }
        };
        clipAxis(dr.left, dr.right, sr.left, sr.right, m_w, src->m_w);
        clipAxis(dr.top, dr.bottom, sr.top, sr.bottom, m_h, src->m_h);
        sw = sr.right - sr.left;  sh = sr.bottom - sr.top;
        dw = dr.right - dr.left;  dh = dr.bottom - dr.top;
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return DD_OK;

        bool useKey = ((dwFlags & DDBLT_KEYSRC) != 0) && src->m_hasSrcKey;
        if (!useKey && sw == dw && sh == dh) {
            // memmove + row order handle overlapping self-blits (e.g. scrolling within one surface)
            bool bottomUp = (src == this) && (dr.top > sr.top);
            for (int i = 0; i < dh; ++i) {
                int y = bottomUp ? (dh - 1 - i) : i;
                memmove(m_bits + (dr.top + y) * m_pitch + dr.left * 2,
                        src->m_bits + (sr.top + y) * src->m_pitch + sr.left * 2,
                        static_cast<size_t>(dw) * 2);
            }
        } else {
            for (int y = 0; y < dh; ++y) {
                int sy = sr.top + (y * sh) / dh;
                uint16_t* drow = reinterpret_cast<uint16_t*>(m_bits + (dr.top + y) * m_pitch) + dr.left;
                const uint16_t* srow = reinterpret_cast<const uint16_t*>(src->m_bits + sy * src->m_pitch);
                for (int x = 0; x < dw; ++x) {
                    uint16_t px = srow[sr.left + (x * sw) / dw];
                    if (useKey && px >= src->m_srcKeyLow && px <= src->m_srcKeyHigh) continue;
                    drow[x] = px;
                }
            }
        }
        if (m_isPrimary) PresentToWindow();
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE BltBatch(LPDDBLTBATCH, DWORD, DWORD) override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE BltFast(DWORD dwX, DWORD dwY, LPDIRECTDRAWSURFACE lpDDSrc, LPRECT lpSrcRect, DWORD dwTrans) override {
        auto* src = static_cast<FakeSurface*>(lpDDSrc);
        if (!src) return DD_OK;
        RECT sr = lpSrcRect ? *lpSrcRect : RECT{ 0, 0, src->m_w, src->m_h };
        RECT dr = { static_cast<LONG>(dwX), static_cast<LONG>(dwY),
                    static_cast<LONG>(dwX) + (sr.right - sr.left),
                    static_cast<LONG>(dwY) + (sr.bottom - sr.top) };
        DWORD flags = (dwTrans & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0;
        return Blt(&dr, lpDDSrc, &sr, flags, nullptr);
    }

    HRESULT STDMETHODCALLTYPE DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EnumAttachedSurfaces(LPVOID, LPDDENUMSURFACESCALLBACK) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE Flip(LPDIRECTDRAWSURFACE, DWORD) override {
        if (m_backBuffer && m_backBuffer->m_bits && m_bits) {
            memcpy(m_bits, m_backBuffer->m_bits, static_cast<size_t>(m_pitch) * m_h);
        }
        if (m_isPrimary) PresentToWindow();
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE GetAttachedSurface(LPDDSCAPS, LPDIRECTDRAWSURFACE* ppSurf) override {
        if (!ppSurf || !m_backBuffer) return DDERR_NOTFOUND;
        m_backBuffer->AddRef();
        *ppSurf = m_backBuffer;
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE GetBltStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDSCAPS lpCaps) override {
        if (lpCaps) lpCaps->dwCaps = m_isPrimary ? (DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX) : DDSCAPS_OFFSCREENPLAIN;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetClipper(LPDIRECTDRAWCLIPPER*) override { return DDERR_NOCLIPPERATTACHED; }
    HRESULT STDMETHODCALLTYPE GetColorKey(DWORD, LPDDCOLORKEY lpCK) override {
        if (lpCK) { lpCK->dwColorSpaceLowValue = m_srcKeyLow; lpCK->dwColorSpaceHighValue = m_srcKeyHigh; }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDC(HDC* lphDC) override {
        if (!lphDC) return DDERR_INVALIDPARAMS;
        GdiFlush();
        *lphDC = m_hdc;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFlipStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetOverlayPosition(LPLONG, LPLONG) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetPalette(LPDIRECTDRAWPALETTE*) override { return DDERR_NOPALETTEATTACHED; }
    HRESULT STDMETHODCALLTYPE GetPixelFormat(LPDDPIXELFORMAT lpPF) override {
        FillRGB565PixelFormat(lpPF);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSurfaceDesc(LPDDSURFACEDESC lpDesc) override {
        if (!lpDesc) return DDERR_INVALIDPARAMS;
        memset(lpDesc, 0, sizeof(*lpDesc));
        lpDesc->dwSize   = sizeof(*lpDesc);
        lpDesc->dwFlags  = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_LPSURFACE;
        lpDesc->dwWidth  = m_w;
        lpDesc->dwHeight = m_h;
        lpDesc->lPitch   = m_pitch;
        lpDesc->lpSurface = m_bits;
        FillRGB565PixelFormat(&lpDesc->ddpfPixelFormat);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, LPDDSURFACEDESC) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE IsLost() override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE Lock(LPRECT lpDestRect, LPDDSURFACEDESC lpDesc, DWORD, HANDLE) override {
        if (!lpDesc) return DDERR_INVALIDPARAMS;
        GdiFlush();
        lpDesc->dwFlags  = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_LPSURFACE;
        lpDesc->dwWidth  = m_w;
        lpDesc->dwHeight = m_h;
        lpDesc->lPitch   = m_pitch;
        FillRGB565PixelFormat(&lpDesc->ddpfPixelFormat);
        if (lpDestRect) {
            lpDesc->lpSurface = m_bits + lpDestRect->top * m_pitch + lpDestRect->left * 2;
        } else {
            lpDesc->lpSurface = m_bits;
        }
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC) override {
        GdiFlush();
        if (m_isPrimary) PresentToWindow();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Restore() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetClipper(LPDIRECTDRAWCLIPPER) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetColorKey(DWORD dwFlags, LPDDCOLORKEY lpCK) override {
        if ((dwFlags & DDCKEY_SRCBLT) && lpCK) {
            m_hasSrcKey  = true;
            m_srcKeyLow  = static_cast<uint16_t>(lpCK->dwColorSpaceLowValue & 0xFFFF);
            m_srcKeyHigh = static_cast<uint16_t>(lpCK->dwColorSpaceHighValue & 0xFFFF);
        }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOverlayPosition(LONG, LONG) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetPalette(LPDIRECTDRAWPALETTE) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE Unlock(LPVOID) override {
        if (m_isPrimary) PresentToWindow();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDOVERLAYFX) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE UpdateOverlayDisplay(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE) override { return DD_OK; }
};

FakeSurface* FakeSurface::s_primary = nullptr;

static void FlushPendingPresent() {
    if (g_presentPending && FakeSurface::s_primary) FakeSurface::s_primary->PresentToWindow(true);
}

// ============================================================================
// IDirectDraw2 (also satisfies IDirectDraw via QueryInterface)
// ============================================================================
class FakeDDraw2 : public IDirectDraw2 {
    LONG m_ref = 1;
    HWND m_hwnd = nullptr;
    int  m_modeW = 640;
    int  m_modeH = 480;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* ppv) override { *ppv = this; AddRef(); return S_OK; }
    ULONG   STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG   STDMETHODCALLTYPE Release() override { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }

    HRESULT STDMETHODCALLTYPE Compact() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE CreateClipper(DWORD, LPDIRECTDRAWCLIPPER* ppClip, IUnknown*) override {
        if (!ppClip) return DDERR_INVALIDPARAMS;
        *ppClip = new FakeClipper();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE CreatePalette(DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE*, IUnknown*) override { return DDERR_UNSUPPORTED; }

    HRESULT STDMETHODCALLTYPE CreateSurface(LPDDSURFACEDESC lpDesc, LPDIRECTDRAWSURFACE* ppSurf, IUnknown*) override {
        if (!lpDesc || !ppSurf) return DDERR_INVALIDPARAMS;
        bool isPrimary = (lpDesc->ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE) != 0;
        int w = (lpDesc->dwFlags & DDSD_WIDTH)  ? static_cast<int>(lpDesc->dwWidth)  : m_modeW;
        int h = (lpDesc->dwFlags & DDSD_HEIGHT) ? static_cast<int>(lpDesc->dwHeight) : m_modeH;
        auto* s = new FakeSurface(w, h, isPrimary);
        if (isPrimary && ((lpDesc->ddsCaps.dwCaps & DDSCAPS_COMPLEX) || (lpDesc->dwFlags & DDSD_BACKBUFFERCOUNT))) {
            s->AttachBackBuffer(new FakeSurface(w, h, false));
        }
        *ppSurf = s;
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override { return DDERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDisplayModes(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE FlipToGDISurface() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDCAPS pHal, LPDDCAPS pHel) override {
        if (pHal) { pHal->dwCaps = DDCAPS_BLT | DDCAPS_COLORKEY; pHal->dwVidMemTotal = 64 * 1024 * 1024; pHal->dwVidMemFree = 64 * 1024 * 1024; }
        if (pHel) { pHel->dwCaps = DDCAPS_BLT | DDCAPS_COLORKEY; }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDisplayMode(LPDDSURFACEDESC lpDesc) override {
        if (!lpDesc) return DDERR_INVALIDPARAMS;
        memset(lpDesc, 0, sizeof(*lpDesc));
        lpDesc->dwSize = sizeof(*lpDesc);
        lpDesc->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        lpDesc->dwWidth = m_modeW;
        lpDesc->dwHeight = m_modeH;
        FillRGB565PixelFormat(&lpDesc->ddpfPixelFormat);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFourCCCodes(LPDWORD, LPDWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetGDISurface(LPDIRECTDRAWSURFACE*) override { return DDERR_NOTFOUND; }
    HRESULT STDMETHODCALLTYPE GetMonitorFrequency(LPDWORD pFreq) override { if (pFreq) *pFreq = 60; return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetScanLine(LPDWORD pLine) override { if (pLine) *pLine = 0; return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetVerticalBlankStatus(LPBOOL pInVB) override { if (pInVB) *pInVB = TRUE; return DD_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(GUID*) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE RestoreDisplayMode() override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND hWnd, DWORD) override {
        m_hwnd = hWnd;
        if (hWnd) SetupWindow(hWnd, m_modeW, m_modeH);
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE SetDisplayMode(DWORD dwWidth, DWORD dwHeight, DWORD, DWORD, DWORD) override {
        m_modeW = static_cast<int>(dwWidth);
        m_modeH = static_cast<int>(dwHeight);
        if (m_hwnd) SetupWindow(m_hwnd, m_modeW, m_modeH);
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE WaitForVerticalBlank(DWORD, HANDLE) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetAvailableVidMem(LPDDSCAPS, LPDWORD pTotal, LPDWORD pFree) override {
        if (pTotal) *pTotal = 64 * 1024 * 1024;
        if (pFree)  *pFree  = 64 * 1024 * 1024;
        return DD_OK;
    }
};

extern "C" HRESULT WINAPI DirectDrawCreate(GUID*, LPDIRECTDRAW* lplpDD, IUnknown*) {
    if (!lplpDD) return DDERR_INVALIDPARAMS;
    *lplpDD = reinterpret_cast<LPDIRECTDRAW>(new FakeDDraw2());
    return DD_OK;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
        // Render at the monitor's real resolution instead of letting Windows stretch a 96-DPI window.
        // Must happen before the game creates its form; ddraw.dll is a static import, so it does.
        typedef BOOL (WINAPI* PFN_SetCtx)(HANDLE);
        HMODULE hUser = GetModuleHandleA("user32.dll");
        auto setCtx = hUser ? reinterpret_cast<PFN_SetCtx>(GetProcAddress(hUser, "SetProcessDpiAwarenessContext")) : nullptr;
        if (!setCtx || !setCtx(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) {   // PER_MONITOR_AWARE_V2
            SetProcessDPIAware();
        }
    }
    return TRUE;
}
