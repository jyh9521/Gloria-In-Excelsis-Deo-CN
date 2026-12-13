#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <algorithm>
#include <cstdint>
#include <cstring>

// ============================================================================
// Minimal, native 16-bit RGB565 DirectDraw 2 wrapper for Gloria in Excelsis Deo
// - Zero third-party / OpenGL driver dependencies (Delphi 5 FPU-safe!)
// - 100% DPI-aware, true 4:3 aspect-ratio smooth HALFTONE HD scaling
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
// (x <= 0, x >= 639, y <= 0, y >= 479; 0x004BB049). In a window, or maximized above the taskbar,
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
    if (msg == WM_SIZE) {
        RECT dst;
        ComputeDstRect(hwnd, nullptr, &dst);
        InvalidateRect(hwnd, nullptr, TRUE);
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

    // Make window a clean resizable 4:3 window (default 960x720) with maximize button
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

    int initW = (g_gameW == 640) ? 960 : 1024;
    int initH = (g_gameW == 640) ? 720 : 768;
    RECT wr = { 0, 0, initW, initH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_APPWINDOW);
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;
    int scrW = GetSystemMetrics(SM_CXSCREEN);
    int scrH = GetSystemMetrics(SM_CYSCREEN);
    int posX = (scrW - winW) / 2;
    int posY = (scrH - winH) / 2;
    if (posX < 0) posX = 0;
    if (posY < 0) posY = 0;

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
    FakeSurface(int w, int h, bool isPrimary)
        : m_w(w), m_h(h), m_isPrimary(isPrimary) {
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
        if (m_backBuffer) { m_backBuffer->Release(); m_backBuffer = nullptr; }
        if (m_hdc && m_oldBmp) SelectObject(m_hdc, m_oldBmp);
        if (m_hbmp) DeleteObject(m_hbmp);
        if (m_hdc) DeleteDC(m_hdc);
    }

    void AttachBackBuffer(FakeSurface* bb) { m_backBuffer = bb; }

    void PresentToWindow() {
        if (!g_hwnd || !m_hdc || !m_bits) return;
        // Keep the Windows message queue marked responsive during tight Blt/Flip battle/deployment loops
        static DWORD s_lastPump = 0;
        DWORD now = GetTickCount();
        if (now - s_lastPump >= 15) {
            MSG msg;
            PeekMessageA(&msg, nullptr, 0, 0, PM_NOREMOVE);
            s_lastPump = now;
        }
        RECT cr, dst;
        ComputeDstRect(g_hwnd, &cr, &dst);
        int cw = cr.right - cr.left;
        int ch = cr.bottom - cr.top;
        int dw = dst.right - dst.left;
        int dh = dst.bottom - dst.top;
        if (cw <= 0 || ch <= 0 || dw <= 0 || dh <= 0) return;

        // Smooth GDI HALFTONE HD scaling (100% Delphi 5 FPU-safe, zero OpenGL driver conflicts)
        HDC wdc = ::GetDC(g_hwnd);
        if (!wdc) return;
        SetStretchBltMode(wdc, HALFTONE);
        SetBrushOrgEx(wdc, 0, 0, nullptr);
        StretchBlt(wdc, dst.left, dst.top, dw, dh, m_hdc, 0, 0, m_w, m_h, SRCCOPY);
        ::ReleaseDC(g_hwnd, wdc);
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
    }
    return TRUE;
}
