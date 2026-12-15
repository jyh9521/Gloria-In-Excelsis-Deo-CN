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
#include <memory>
#include <string>
#include <vector>
#include "gloria_hdtext.h"

// ============================================================================
// Minimal, native 16-bit RGB565 DirectDraw 2 wrapper for Gloria in Excelsis Deo
// - Zero third-party / OpenGL driver dependencies (Delphi 5 FPU-safe!)
// - 4:3 aspect-ratio scaling: Direct3D 11 sharpened upscale, GDI HALFTONE fallback
// - HD text: strings drawn through the text hooks are redrawn at window resolution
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
static POINT   g_cursorGame = { -1000, -1000 };   // last cursor position handed to the game

// Optional gloria_video.ini next to the exe:
//   [Video]
//   Filter=sharp | smooth | pixel | gdi   (default sharp)
//   Sharpness=0..100                       (default 50, sharp filter only)
//   HDText=1 | 0                           (default 1)
enum VideoFilter { kFilterSharp = 0, kFilterSmooth = 1, kFilterPixel = 2, kFilterGdi = 3 };
static int  g_filter    = kFilterSharp;
static int  g_sharpness = 50;
static bool g_hdText    = true;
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
    g_hdText = GetPrivateProfileIntA("Video", "HDText", 1, path) != 0;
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
    g_cursorGame = *pt;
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
// Recorded text (HD text)
// Each string drawn onto a surface DC keeps the pixels under it before and after
// drawing. Blits carry the records along with the pixels. On present the records
// whose pixels are still intact are removed from a copy of the frame (restoring
// the "before" pixels, newest first) and redrawn at window resolution on top of
// the upscaled picture.
// ============================================================================
struct TextItem {
    RECT                  bounds;   // surface coordinates when recorded
    std::vector<uint16_t> before;
    std::vector<uint16_t> after;
    std::wstring          text;
    LOGFONTW              font;
    COLORREF              color;
    COLORREF              bkColor;
    int                   bkMode;
    UINT                  align;
    GloriaTextCmd         cmd;      // cmd.text is not kept (see text)
    uint64_t              key;      // hash of everything except position (see MakeKey)
};

// Menus redraw the same strings every frame; strings that look the same must not force
// the HD layer to be redrawn
static uint64_t MakeKey(const TextItem& it) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    mix(it.text.data(), it.text.size() * sizeof(wchar_t));
    mix(&it.font, sizeof(it.font));
    mix(&it.color, sizeof(it.color));
    mix(&it.bkColor, sizeof(it.bkColor));
    mix(&it.bkMode, sizeof(it.bkMode));
    mix(&it.align, sizeof(it.align));
    mix(&it.cmd.kind, sizeof(it.cmd.kind));
    mix(&it.cmd.flags, sizeof(it.cmd.flags));
    mix(&it.cmd.hasRect, sizeof(it.cmd.hasRect));
    mix(&it.cmd.outline, sizeof(it.cmd.outline));
    int rw = it.cmd.rect.right - it.cmd.rect.left, rh = it.cmd.rect.bottom - it.cmd.rect.top;
    mix(&rw, sizeof(rw));
    mix(&rh, sizeof(rh));
    return h;
}

struct TextRef {
    std::shared_ptr<const TextItem> item;
    int dx;
    int dy;
    bool     keyed = false;   // reached this surface through a colour-keyed blit:
    uint16_t keyLo = 0;       // "after" pixels in [keyLo, keyHi] were not copied
    uint16_t keyHi = 0;
    bool Transparent(uint16_t v) const { return keyed && v >= keyLo && v <= keyHi; }
    RECT Bounds() const { RECT r = item->bounds; OffsetRect(&r, dx, dy); return r; }
    // Same string at the same place (possibly a fresh record of an identical redraw)
    bool Same(const TextRef& o) const {
        if (item == o.item) return dx == o.dx && dy == o.dy;
        const TextItem& a = *item;
        const TextItem& b = *o.item;
        return a.key == b.key && a.text == b.text &&
               a.cmd.x + dx == b.cmd.x + o.dx && a.cmd.y + dy == b.cmd.y + o.dy &&
               a.cmd.rect.left + dx == b.cmd.rect.left + o.dx && a.cmd.rect.top + dy == b.cmd.rect.top + o.dy;
    }
};

static const size_t kMaxTextsPerSurface = 256;

static bool RectInside(const RECT& in, const RECT& out) {
    return in.left >= out.left && in.top >= out.top && in.right <= out.right && in.bottom <= out.bottom;
}

static bool RectsOverlap(const RECT& a, const RECT& b) {
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

static void CopyRectOut(const uint8_t* bits, int pitch, const RECT& r, uint16_t* dst) {
    int w = r.right - r.left;
    for (int y = r.top; y < r.bottom; ++y, dst += w) {
        memcpy(dst, bits + y * pitch + r.left * 2, static_cast<size_t>(w) * 2);
    }
}

static void CopyRectIn(uint8_t* bits, int pitch, const RECT& r, const uint16_t* src) {
    int w = r.right - r.left;
    for (int y = r.top; y < r.bottom; ++y, src += w) {
        memcpy(bits + y * pitch + r.left * 2, src, static_cast<size_t>(w) * 2);
    }
}

// The engine draws its own pointer sprite at the cursor; that area may differ from a
// recorded string without the string being gone.
static RECT PointerArea() {
    return { g_cursorGame.x - 4, g_cursorGame.y - 4, g_cursorGame.x + 40, g_cursorGame.y + 48 };
}

// Only the string's own pixels (those drawing it changed) are checked: a string is still
// on screen while each of them equals its "after" value, the pointer area excepted.
// Background changes around the glyphs do not matter; fades and overlapping windows
// change the glyphs themselves and drop the record (the low-res text is shown).
static bool TextIntact(const uint8_t* bits, int pitch, const TextRef& t) {
    const TextItem& it = *t.item;
    RECT r = t.Bounds();
    RECT p = PointerArea();
    int w = r.right - r.left;
    const uint16_t* after = it.after.data();
    const uint16_t* before = it.before.data();
    for (int y = r.top; y < r.bottom; ++y, after += w, before += w) {
        const uint16_t* row = reinterpret_cast<const uint16_t*>(bits + y * pitch) + r.left;
        bool rowInPtr = y >= p.top && y < p.bottom;
        for (int x = 0; x < w; ++x) {
            if (after[x] == before[x] || row[x] == after[x] || t.Transparent(after[x])) continue;
            int cx = r.left + x;
            if (rowInPtr && cx >= p.left && cx < p.right) continue;
            return false;
        }
    }
    return true;
}

// Removes the low-res glyphs: puts "before" back on the string's own pixels where the frame
// still shows "after"; glyph pixels under the pointer stay and are marked in occ (dilated by
// one pixel) so the HD string is not drawn over the pointer. Strings that came through a
// colour-keyed blit keep their low-res glyphs ("before" is the source surface, not what is
// behind them here); the HD string is drawn over them.
static void RestoreText(uint8_t* bits, int pitch, const TextRef& t, uint8_t* occ, int ow, int oh) {
    const TextItem& it = *t.item;
    RECT r = t.Bounds();
    int w = r.right - r.left;
    const uint16_t* after = it.after.data();
    const uint16_t* before = it.before.data();
    for (int y = r.top; y < r.bottom; ++y, after += w, before += w) {
        uint16_t* row = reinterpret_cast<uint16_t*>(bits + y * pitch) + r.left;
        for (int x = 0; x < w; ++x) {
            if (after[x] == before[x] || t.Transparent(after[x])) continue;
            if (row[x] == after[x]) {
                if (!t.keyed) row[x] = before[x];
                continue;
            }
            int cx = r.left + x;
            for (int yy = (std::max)(0, y - 1); yy <= (std::min)(oh - 1, y + 1); ++yy) {
                for (int xx = (std::max)(0, cx - 1); xx <= (std::min)(ow - 1, cx + 1); ++xx) occ[yy * ow + xx] = 255;
            }
        }
    }
}

// Area a string covers on the surface (outline included), from the DC's current font and alignment
static bool ComputeTextBounds(HDC hdc, const GloriaTextCmd& cmd, RECT* out) {
    TEXTMETRICW tm = {};
    GetTextMetricsW(hdc, &tm);
    RECT b;
    if (cmd.kind == kGloriaDrawText) {
        RECT r = cmd.rect;
        RECT calc = r;
        DrawTextW(hdc, cmd.text, cmd.len, &calc, (cmd.flags | DT_CALCRECT) & ~(DT_VCENTER | DT_BOTTOM));
        int cw = calc.right - calc.left;
        int ch = calc.bottom - calc.top;
        int left = r.left;
        if (cmd.flags & DT_CENTER)      left = r.left + ((r.right - r.left) - cw) / 2;
        else if (cmd.flags & DT_RIGHT)  left = r.right - cw;
        int top = r.top;
        if (cmd.flags & DT_SINGLELINE) {
            if (cmd.flags & DT_VCENTER)     top = r.top + ((r.bottom - r.top) - ch) / 2;
            else if (cmd.flags & DT_BOTTOM) top = r.bottom - ch;
        }
        b = { left - 2, top - 2, left + cw + 2, top + ch + 2 };
        if ((cmd.flags & DT_NOCLIP) == 0) {
            RECT clip = r;
            InflateRect(&clip, 1, 1);
            IntersectRect(&b, &b, &clip);
        }
    } else {
        SIZE sz = {};
        GetTextExtentPoint32W(hdc, cmd.text, cmd.len, &sz);
        UINT align = GetTextAlign(hdc);
        int left = cmd.x;
        if ((align & TA_CENTER) == TA_CENTER)     left = cmd.x - sz.cx / 2;
        else if ((align & TA_RIGHT) == TA_RIGHT)  left = cmd.x - sz.cx;
        int top = cmd.y;
        if ((align & TA_BASELINE) == TA_BASELINE) top = cmd.y - tm.tmAscent;
        else if ((align & TA_BOTTOM) == TA_BOTTOM) top = cmd.y - sz.cy;
        b = { left - 2, top - 2, left + sz.cx + tm.tmOverhang + 2, top + sz.cy + 2 };
        if (cmd.hasRect && (cmd.flags & ETO_CLIPPED)) IntersectRect(&b, &b, &cmd.rect);
        if (cmd.hasRect && (cmd.flags & ETO_OPAQUE))  UnionRect(&b, &b, &cmd.rect);
    }
    *out = b;
    return b.right > b.left && b.bottom > b.top;
}

// ============================================================================
// HD text layer: recorded strings drawn at window resolution into a premultiplied
// BGRA image. GDI has no alpha, so each change is drawn on black and on white and
// coverage is recovered from the difference (grayscale antialiasing).
// ============================================================================
class HdTextLayer {
public:
    int    w = 0;
    int    h = 0;
    double scale = 0.0;
    std::vector<uint32_t> rgba;     // premultiplied BGRA, w*h
    RECT   content = {};            // union of drawn strings
    RECT   dirty   = {};            // area changed by the last Update

    ~HdTextLayer() { Release(); }

    // Returns true when the image changed (see dirty)
    bool Update(const std::vector<TextRef>& texts, int dw, int dh, double s) {
        bool full = false;
        if (dw != w || dh != h || s != scale) {
            if (!Resize(dw, dh)) return false;
            scale = s;
            ClearFonts();
            m_drawn.clear();
            m_sig.clear();
            full = true;
        }
        std::vector<RECT> drawn;
        drawn.reserve(texts.size());
        RECT c = {};
        for (const TextRef& t : texts) {
            RECT r = ScaledBounds(t);
            drawn.push_back(r);
            UnionRect(&c, &c, &r);
        }
        // Only strings that appeared or disappeared need redrawing
        RECT d = {};
        if (full) {
            d = { 0, 0, w, h };
        } else {
            std::vector<char> matched(m_sig.size(), 0);
            for (size_t i = 0; i < texts.size(); ++i) {
                bool found = false;
                for (size_t j = 0; j < m_sig.size(); ++j) {
                    if (!matched[j] && texts[i].Same(m_sig[j])) { matched[j] = 1; found = true; break; }
                }
                if (!found) UnionRect(&d, &d, &drawn[i]);
            }
            for (size_t j = 0; j < m_sig.size(); ++j) {
                if (!matched[j]) UnionRect(&d, &d, &m_drawn[j]);
            }
        }
        m_sig = texts;
        m_drawn.swap(drawn);
        content = c;
        dirty = d;
        if (IsRectEmpty(&d)) return full;

        FillRect(m_dcB, &d, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        FillRect(m_dcW, &d, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        HDC dcs[2] = { m_dcB, m_dcW };
        for (HDC dc : dcs) {
            int saved = SaveDC(dc);
            IntersectClipRect(dc, d.left, d.top, d.right, d.bottom);
            for (size_t i = 0; i < texts.size(); ++i) {
                if (RectsOverlap(m_drawn[i], d)) DrawItem(dc, texts[i]);
            }
            RestoreDC(dc, saved);
        }
        GdiFlush();
        for (int y = d.top; y < d.bottom; ++y) {
            const uint32_t* pb = m_pxB + y * w;
            const uint32_t* pw = m_pxW + y * w;
            uint32_t* po = rgba.data() + y * w;
            for (int x = d.left; x < d.right; ++x) {
                uint32_t b = pb[x], wv = pw[x];
                int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
                int wr = (wv >> 16) & 0xFF, wg = (wv >> 8) & 0xFF, wb = wv & 0xFF;
                int a = 255 - ((wr - br) + (wg - bg) + (wb - bb)) / 3;
                if (a <= 0) { po[x] = 0; continue; }
                if (a > 255) a = 255;
                br = (std::min)(br, a); bg = (std::min)(bg, a); bb = (std::min)(bb, a);
                po[x] = (static_cast<uint32_t>(a) << 24) | (br << 16) | (bg << 8) | bb;
            }
        }
        return true;
    }

private:
    HDC       m_dcB = nullptr, m_dcW = nullptr;
    HBITMAP   m_bmB = nullptr, m_bmW = nullptr;
    HGDIOBJ   m_oldB = nullptr, m_oldW = nullptr;
    uint32_t* m_pxB = nullptr;
    uint32_t* m_pxW = nullptr;
    std::vector<TextRef> m_sig;
    std::vector<RECT>    m_drawn;
    struct FontEntry { LOGFONTW lf; HFONT font; };
    std::vector<FontEntry> m_fonts;

    int Sc(int v) const { return static_cast<int>(std::lround(v * scale)); }
    int Outline() const { return (std::max)(1, static_cast<int>(std::lround(scale))); }

    RECT ScaledBounds(const TextRef& t) const {
        RECT r = t.Bounds();
        int pad = Outline() + 2 + static_cast<int>(scale + 1.0);
        RECT o = { static_cast<LONG>(std::floor(r.left * scale)) - pad, static_cast<LONG>(std::floor(r.top * scale)) - pad,
                   static_cast<LONG>(std::ceil(r.right * scale)) + pad, static_cast<LONG>(std::ceil(r.bottom * scale)) + pad };
        RECT lim = { 0, 0, w, h };
        IntersectRect(&o, &o, &lim);
        return o;
    }

    HFONT Font(const LOGFONTW& lf) {
        for (const FontEntry& e : m_fonts) {
            if (memcmp(&e.lf, &lf, sizeof(lf)) == 0) return e.font;
        }
        if (m_fonts.size() >= 64) ClearFonts();
        HFONT f = CreateFontIndirectW(&lf);
        if (f) m_fonts.push_back({ lf, f });
        return f;
    }

    void ClearFonts() {
        for (FontEntry& e : m_fonts) DeleteObject(e.font);
        m_fonts.clear();
    }

    void DrawItem(HDC dc, const TextRef& t) {
        const TextItem& it = *t.item;
        LOGFONTW lf = it.font;
        lf.lfHeight  = static_cast<LONG>(std::lround(lf.lfHeight * scale));
        lf.lfWidth   = static_cast<LONG>(std::lround(lf.lfWidth * scale));
        lf.lfQuality = ANTIALIASED_QUALITY;
        HFONT f = Font(lf);
        HGDIOBJ oldFont = f ? SelectObject(dc, f) : nullptr;
        SetTextAlign(dc, it.align & ~TA_UPDATECP);
        const GloriaTextCmd& c = it.cmd;
        RECT rc = { Sc(c.rect.left + t.dx), Sc(c.rect.top + t.dy), Sc(c.rect.right + t.dx), Sc(c.rect.bottom + t.dy) };
        if (c.kind == kGloriaDrawText && (c.flags & DT_WORDBREAK)) rc.right += Sc(1);
        int x = Sc(c.x + t.dx), y = Sc(c.y + t.dy);
        const wchar_t* str = it.text.c_str();
        int len = static_cast<int>(it.text.size());

        auto draw = [&](int ox, int oy, UINT opts) {
            if (c.kind == kGloriaDrawText) {
                RECT r = rc;
                OffsetRect(&r, ox, oy);
                DrawTextW(dc, str, len, &r, c.flags & ~DT_CALCRECT);
            } else {
                ExtTextOutW(dc, x + ox, y + oy, opts, c.hasRect ? &rc : nullptr, str, static_cast<UINT>(len), nullptr);
            }
        };
        if (c.outline) {
            int o = Outline();
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(0, 0, 0));
            for (int oy = -o; oy <= o; ++oy) {
                for (int ox = -o; ox <= o; ++ox) {
                    if ((ox == 0 && oy == 0) || ox * ox + oy * oy > o * o + o) continue;
                    draw(ox, oy, c.flags & ~(ETO_OPAQUE | ETO_PDY));
                }
            }
        }
        SetBkMode(dc, it.bkMode);
        SetBkColor(dc, it.bkColor);
        SetTextColor(dc, it.color);
        draw(0, 0, c.flags & ~ETO_PDY);
        if (oldFont) SelectObject(dc, oldFont);
    }

    bool Resize(int nw, int nh) {
        Release();
        if (nw <= 0 || nh <= 0) return false;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth       = nw;
        bi.bmiHeader.biHeight      = -nh;
        bi.bmiHeader.biPlanes      = 1;
        bi.bmiHeader.biBitCount    = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC screen = ::GetDC(nullptr);
        void* pb = nullptr;
        void* pw = nullptr;
        m_dcB = CreateCompatibleDC(screen);
        m_dcW = CreateCompatibleDC(screen);
        m_bmB = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &pb, nullptr, 0);
        m_bmW = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &pw, nullptr, 0);
        if (screen) ::ReleaseDC(nullptr, screen);
        if (!m_dcB || !m_dcW || !m_bmB || !m_bmW) { Release(); return false; }
        m_oldB = SelectObject(m_dcB, m_bmB);
        m_oldW = SelectObject(m_dcW, m_bmW);
        m_pxB = static_cast<uint32_t*>(pb);
        m_pxW = static_cast<uint32_t*>(pw);
        w = nw;
        h = nh;
        rgba.assign(static_cast<size_t>(nw) * nh, 0);
        content = {};
        return true;
    }

    void Release() {
        if (m_dcB && m_oldB) SelectObject(m_dcB, m_oldB);
        if (m_dcW && m_oldW) SelectObject(m_dcW, m_oldW);
        if (m_bmB) DeleteObject(m_bmB);
        if (m_bmW) DeleteObject(m_bmW);
        if (m_dcB) DeleteDC(m_dcB);
        if (m_dcW) DeleteDC(m_dcW);
        m_dcB = m_dcW = nullptr;
        m_bmB = m_bmW = nullptr;
        m_oldB = m_oldW = nullptr;
        m_pxB = m_pxW = nullptr;
        w = h = 0;
        scale = 0.0;
    }
};

// ============================================================================
// Direct3D 11 presenter: uploads the 640x480 frame and scales it in a pixel
// shader (sharpened Catmull-Rom / bilinear / sharp-pixel), then blends the HD
// text layer. Loaded dynamically; any failure falls back to GDI.
// ============================================================================
static const char kShaderSrc[] = R"(
Texture2D    src : register(t0);
Texture2D    txt : register(t1);
Texture2D    occ : register(t2);
SamplerState lin : register(s0);
SamplerState pnt : register(s1);
cbuffer Params : register(b0) {
    float4 srcSize;   // w, h, 1/w, 1/h
    float4 dstInfo;   // dst x, dst y, scale x, scale y
    float4 opts;      // sharpness, mode (0 sharp, 1 smooth, 2 pixel), text layer on, occlusion mask on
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
    if (opts.z > 0.5) {
        float4 t = txt.Load(int3(int2(i.pos.xy - dstInfo.xy), 0));
        if (opts.w > 0.5) t *= 1.0 - occ.SampleLevel(pnt, i.uv, 0).r;
        c = t.rgb + (1.0 - t.a) * c;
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

    bool Present(const uint8_t* bits, int pitch, int w, int h, const RECT& dst, int cw, int ch,
                 const HdTextLayer* layer, bool layerChanged, const uint8_t* occMask) {
        FpuGuard fpu;
        if (!ok) return false;
        if (cw != m_bbW || ch != m_bbH) {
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

        bool useText = layer && layer->w > 0 && !IsRectEmpty(&layer->content);
        if (layer && layer->w > 0) {
            bool fresh = (m_txtW != layer->w || m_txtH != layer->h);
            if (!EnsureTexture(m_txt, m_txtSrv, m_txtW, m_txtH, layer->w, layer->h)) return Fail();
            RECT up = fresh ? RECT{ 0, 0, layer->w, layer->h } : (layerChanged ? layer->dirty : RECT{});
            if (!IsRectEmpty(&up)) {
                D3D11_BOX box = { static_cast<UINT>(up.left), static_cast<UINT>(up.top), 0,
                                  static_cast<UINT>(up.right), static_cast<UINT>(up.bottom), 1 };
                m_ctx->UpdateSubresource(m_txt, 0, &box, layer->rgba.data() + up.top * layer->w + up.left,
                                         static_cast<UINT>(layer->w * 4), 0);
            }
        }

        bool useOcc = useText && occMask;
        if (useOcc) {
            if (!m_occ || m_occW != w || m_occH != h) {
                SafeRelease(m_occSrv);
                SafeRelease(m_occ);
                m_occW = m_occH = 0;
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = static_cast<UINT>(w);
                td.Height = static_cast<UINT>(h);
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(m_dev->CreateTexture2D(&td, nullptr, &m_occ)) ||
                    FAILED(m_dev->CreateShaderResourceView(m_occ, nullptr, &m_occSrv))) {
                    return Fail();
                }
                m_occW = w;
                m_occH = h;
            }
            m_ctx->UpdateSubresource(m_occ, 0, nullptr, occMask, static_cast<UINT>(w), 0);
        }

        int dw = dst.right - dst.left;
        int dh = dst.bottom - dst.top;
        float params[12] = {
            static_cast<float>(w), static_cast<float>(h), 1.0f / w, 1.0f / h,
            static_cast<float>(dst.left), static_cast<float>(dst.top),
            static_cast<float>(dw) / w, static_cast<float>(dh) / h,
            g_sharpness / 100.0f, static_cast<float>(g_filter == kFilterSmooth ? 1 : (g_filter == kFilterPixel ? 2 : 0)),
            useText ? 1.0f : 0.0f, useOcc ? 1.0f : 0.0f,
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
        ID3D11ShaderResourceView* srvs[3] = { m_srcSrv, useText ? m_txtSrv : nullptr, useOcc ? m_occSrv : nullptr };
        m_ctx->PSSetShaderResources(0, 3, srvs);
        ID3D11SamplerState* smps[2] = { m_linear, m_point };
        m_ctx->PSSetSamplers(0, 2, smps);
        m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
        m_ctx->Draw(3, 0);
        HRESULT hr = m_sc->Present(0, 0);
        if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) return Fail();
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
    ID3D11Texture2D*          m_txt = nullptr;
    ID3D11ShaderResourceView* m_txtSrv = nullptr;
    ID3D11Texture2D*          m_occ = nullptr;
    ID3D11ShaderResourceView* m_occSrv = nullptr;
    int m_occW = 0, m_occH = 0;
    int m_bbW = 0, m_bbH = 0, m_srcW = 0, m_srcH = 0, m_txtW = 0, m_txtH = 0;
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
        SafeRelease(m_occSrv); SafeRelease(m_occ);
        SafeRelease(m_txtSrv); SafeRelease(m_txt);
        SafeRelease(m_srcSrv); SafeRelease(m_src);
        SafeRelease(m_cb); SafeRelease(m_point); SafeRelease(m_linear);
        SafeRelease(m_ps); SafeRelease(m_vs); SafeRelease(m_rtv);
        SafeRelease(m_sc); SafeRelease(m_ctx); SafeRelease(m_dev);
        m_bbW = m_bbH = m_srcW = m_srcH = m_txtW = m_txtH = m_occW = m_occH = 0;
        ok = false;
    }
};

static GpuPresenter g_gpu;
static HdTextLayer  g_textLayer;

// GDI path: HALFTONE stretch, HD text blended on the CPU
static void PresentGdi(const uint8_t* bits, int pitch, int w, int h, const RECT& dst, const HdTextLayer* layer,
                       const uint8_t* occMask) {
    int dw = dst.right - dst.left;
    int dh = dst.bottom - dst.top;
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
    const BITMAPINFO* pbi = reinterpret_cast<const BITMAPINFO*>(&bi);

    HDC wdc = ::GetDC(g_hwnd);
    if (!wdc) return;
    bool text = layer && layer->w == dw && layer->h == dh && !IsRectEmpty(&layer->content);
    if (!text) {
        SetStretchBltMode(wdc, HALFTONE);
        SetBrushOrgEx(wdc, 0, 0, nullptr);
        StretchDIBits(wdc, dst.left, dst.top, dw, dh, 0, 0, w, h, bits, pbi, DIB_RGB_COLORS, SRCCOPY);
        ::ReleaseDC(g_hwnd, wdc);
        return;
    }
    static HDC s_dc = nullptr;
    static HBITMAP s_bmp = nullptr;
    static uint32_t* s_px = nullptr;
    static int s_w = 0, s_h = 0;
    if (!s_dc || s_w != dw || s_h != dh) {
        if (s_dc) { DeleteDC(s_dc); s_dc = nullptr; }
        if (s_bmp) { DeleteObject(s_bmp); s_bmp = nullptr; }
        BITMAPINFO ob = {};
        ob.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        ob.bmiHeader.biWidth       = dw;
        ob.bmiHeader.biHeight      = -dh;
        ob.bmiHeader.biPlanes      = 1;
        ob.bmiHeader.biBitCount    = 32;
        ob.bmiHeader.biCompression = BI_RGB;
        void* pv = nullptr;
        s_dc  = CreateCompatibleDC(wdc);
        s_bmp = CreateDIBSection(wdc, &ob, DIB_RGB_COLORS, &pv, nullptr, 0);
        if (!s_dc || !s_bmp) {
            if (s_dc) { DeleteDC(s_dc); s_dc = nullptr; }
            if (s_bmp) { DeleteObject(s_bmp); s_bmp = nullptr; }
            s_w = s_h = 0;
            ::ReleaseDC(g_hwnd, wdc);
            return;
        }
        SelectObject(s_dc, s_bmp);
        s_px = static_cast<uint32_t*>(pv);
        s_w = dw;
        s_h = dh;
    }
    SetStretchBltMode(s_dc, HALFTONE);
    SetBrushOrgEx(s_dc, 0, 0, nullptr);
    StretchDIBits(s_dc, 0, 0, dw, dh, 0, 0, w, h, bits, pbi, DIB_RGB_COLORS, SRCCOPY);
    GdiFlush();
    const RECT& c = layer->content;
    for (int y = c.top; y < c.bottom; ++y) {
        const uint32_t* t = layer->rgba.data() + y * dw;
        uint32_t* o = s_px + y * dw;
        const uint8_t* occRow = occMask ? occMask + (y * h / dh) * w : nullptr;
        for (int x = c.left; x < c.right; ++x) {
            uint32_t tv = t[x];
            uint32_t a = tv >> 24;
            if (a == 0 || (occRow && occRow[x * w / dw])) continue;
            uint32_t ov = o[x], ia = 255 - a;
            uint32_t r = ((tv >> 16) & 0xFF) + (((ov >> 16) & 0xFF) * ia + 127) / 255;
            uint32_t g = ((tv >> 8) & 0xFF) + (((ov >> 8) & 0xFF) * ia + 127) / 255;
            uint32_t b = (tv & 0xFF) + ((ov & 0xFF) * ia + 127) / 255;
            o[x] = (r << 16) | (g << 8) | b;
        }
    }
    BitBlt(wdc, dst.left, dst.top, dw, dh, s_dc, 0, 0, SRCCOPY);
    ::ReleaseDC(g_hwnd, wdc);
}

static std::vector<uint16_t> g_workFrame;   // frame copy with recorded low-res text removed
static std::vector<uint8_t>  g_occMask;     // frame pixels where something covers a recorded string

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
    std::vector<TextRef> m_texts;   // recorded strings on this surface, oldest first

    struct BITMAPINFO_565 {
        BITMAPINFOHEADER bmiHeader;
        DWORD            bmiMasks[3];
    };

public:
    static std::vector<FakeSurface*>& All() { static std::vector<FakeSurface*> v; return v; }
    static FakeSurface* s_primary;

    static FakeSurface* FromDC(HDC hdc) {
        for (FakeSurface* s : All()) {
            if (s->m_hdc == hdc) return s;
        }
        return nullptr;
    }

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

    // ---- HD text records ------------------------------------------------
    struct PendingText {
        FakeSurface* surf;
        std::shared_ptr<TextItem> item;
    };
    static PendingText s_pending;

    void* BeginText(HDC hdc, const GloriaTextCmd& cmd) {
        if (!m_bits) return nullptr;
        RECT b;
        if (!ComputeTextBounds(hdc, cmd, &b)) return nullptr;
        RECT lim = { 0, 0, m_w, m_h };
        if (!IntersectRect(&b, &b, &lim)) return nullptr;
        GdiFlush();
        // Records under the new string whose pixels already changed are gone for good
        for (size_t i = m_texts.size(); i-- > 0;) {
            RECT rb = m_texts[i].Bounds();
            if (RectsOverlap(rb, b) && !TextIntact(m_bits, m_pitch, m_texts[i])) {
                m_texts.erase(m_texts.begin() + static_cast<ptrdiff_t>(i));
            }
        }
        auto it = std::make_shared<TextItem>();
        it->bounds = b;
        it->before.resize(static_cast<size_t>(b.right - b.left) * (b.bottom - b.top));
        CopyRectOut(m_bits, m_pitch, b, it->before.data());
        it->text.assign(cmd.text, static_cast<size_t>(cmd.len));
        memset(&it->font, 0, sizeof(it->font));
        GetObjectW(GetCurrentObject(hdc, OBJ_FONT), sizeof(LOGFONTW), &it->font);
        it->color   = GetTextColor(hdc);
        it->bkColor = GetBkColor(hdc);
        it->bkMode  = GetBkMode(hdc);
        it->align   = GetTextAlign(hdc);
        it->cmd     = cmd;
        it->cmd.text = nullptr;
        it->key = MakeKey(*it);
        s_pending = { this, it };
        return &s_pending;
    }

    void EndText(const std::shared_ptr<TextItem>& it) {
        GdiFlush();
        it->after.resize(it->before.size());
        CopyRectOut(m_bits, m_pitch, it->bounds, it->after.data());
        // A redraw of identical text changes nothing: keep the earlier record only
        if (it->after == it->before) return;
        TextRef nr = { it, 0, 0 };
        m_texts.erase(std::remove_if(m_texts.begin(), m_texts.end(),
                          [&](const TextRef& t) { return t.Same(nr); }),
                      m_texts.end());
        m_texts.push_back(nr);
        CapTexts();
    }

    void CapTexts() {
        if (m_texts.size() > kMaxTextsPerSurface) {
            m_texts.erase(m_texts.begin(), m_texts.begin() + static_cast<ptrdiff_t>(m_texts.size() - kMaxTextsPerSurface));
        }
    }

    void RemoveTextsIn(const RECT& r) {
        m_texts.erase(std::remove_if(m_texts.begin(), m_texts.end(),
                          [&](const TextRef& t) { RECT b = t.Bounds(); return RectsOverlap(b, r); }),
                      m_texts.end());
    }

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

        const uint8_t* bits = m_bits;
        int pitch = m_pitch;
        HdTextLayer* layer = nullptr;
        bool layerChanged = false;
        const uint8_t* occ = nullptr;
        if (g_hdText) {
            GdiFlush();
            g_workFrame.resize(static_cast<size_t>(m_w) * m_h);
            uint8_t* work = reinterpret_cast<uint8_t*>(g_workFrame.data());
            int wp = m_w * 2;
            for (int y = 0; y < m_h; ++y) memcpy(work + y * wp, m_bits + y * m_pitch, static_cast<size_t>(wp));
            g_occMask.assign(static_cast<size_t>(m_w) * m_h, 0);
            // Newest first: a record is valid while its "after" pixels are still on screen
            std::vector<TextRef> valid;
            RECT lim = { 0, 0, m_w, m_h };
            for (size_t i = m_texts.size(); i-- > 0;) {
                const TextRef& tr = m_texts[i];
                RECT rb = tr.Bounds();
                if (RectInside(rb, lim) && TextIntact(work, wp, tr)) {
                    RestoreText(work, wp, tr, g_occMask.data(), m_w, m_h);
                    valid.push_back(tr);
                } else {
                    m_texts.erase(m_texts.begin() + static_cast<ptrdiff_t>(i));
                }
            }
            std::reverse(valid.begin(), valid.end());
            layerChanged = g_textLayer.Update(valid, dw, dh, static_cast<double>(dw) / m_w);
            if (g_textLayer.w == dw && g_textLayer.h == dh) layer = &g_textLayer;
            if (layer && !IsRectEmpty(&layer->content)) {
                bits = work;
                pitch = wp;
                occ = g_occMask.data();
            }
        }

        if (g_filter != kFilterGdi && !g_gpu.failed) {
            if (!g_gpu.ok) g_gpu.Init(g_hwnd);
            if (g_gpu.ok && g_gpu.Present(bits, pitch, m_w, m_h, dst, cw, ch, layer, layerChanged, occ)) return;
            if (!g_gpu.failed) return;   // device lost: retry on the next frame
        }
        PresentGdi(bits, pitch, m_w, m_h, dst, layer, occ);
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
            RemoveTextsIn(dr);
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
        {
            // Records travel with 1:1 copies. An opaque blit also replaces the records under it;
            // a keyed blit leaves them (validation drops the ones whose glyphs it covered).
            std::vector<TextRef> carried;
            if (sw == dw && sh == dh) {
                for (const TextRef& t : src->m_texts) {
                    RECT b = t.Bounds();
                    if (!RectInside(b, sr)) continue;
                    TextRef c = t;
                    c.dx += dr.left - sr.left;
                    c.dy += dr.top - sr.top;
                    if (useKey && !c.keyed) {
                        c.keyed = true;
                        c.keyLo = src->m_srcKeyLow;
                        c.keyHi = src->m_srcKeyHigh;
                    }
                    carried.push_back(c);
                }
            }
            if (!useKey) RemoveTextsIn(dr);
            for (const TextRef& c : carried) {
                // the same string blitted to the same place again replaces the older copy
                m_texts.erase(std::remove_if(m_texts.begin(), m_texts.end(),
                                  [&](const TextRef& t) { return t.Same(c); }),
                              m_texts.end());
                m_texts.push_back(c);
            }
            CapTexts();
        }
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
            m_texts = m_backBuffer->m_texts;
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
FakeSurface::PendingText FakeSurface::s_pending;

static void FlushPendingPresent() {
    if (g_presentPending && FakeSurface::s_primary) FakeSurface::s_primary->PresentToWindow(true);
}

// Exported for version.dll's text hooks (see gloria_hdtext.h)
extern "C" __declspec(dllexport) void* WINAPI Gloria_TextBegin(HDC hdc, const GloriaTextCmd* cmd) {
    LoadVideoConfig();
    if (!g_hdText || !hdc || !cmd || !cmd->text || cmd->len <= 0) return nullptr;
    FakeSurface* s = FakeSurface::FromDC(hdc);
    return s ? s->BeginText(hdc, *cmd) : nullptr;
}

extern "C" __declspec(dllexport) void WINAPI Gloria_TextEnd(void* token) {
    if (!token) return;
    auto* p = static_cast<FakeSurface::PendingText*>(token);
    if (p->surf && p->item) p->surf->EndText(p->item);
    p->surf = nullptr;
    p->item.reset();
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
