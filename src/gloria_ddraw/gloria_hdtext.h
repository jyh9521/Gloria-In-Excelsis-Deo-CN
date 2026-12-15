#pragma once
#include <windows.h>

// Shared between version.dll (text hooks) and ddraw.dll (HD text layer).
// version.dll calls Gloria_TextBegin before drawing a string onto a DC and
// Gloria_TextEnd right after; ddraw.dll records the string when the DC belongs
// to one of its surfaces and redraws it at window resolution on present.
enum GloriaTextKind {
    kGloriaExtTextOut = 0,   // x, y, flags = ETO_* options, rect when hasRect
    kGloriaDrawText   = 1,   // rect, flags = DT_* format
};

struct GloriaTextCmd {
    int            kind;
    int            x;
    int            y;
    UINT           flags;
    RECT           rect;
    BOOL           hasRect;
    const wchar_t* text;
    int            len;
    BOOL           outline;  // 8-way 1px black outline drawn under the text
};

typedef void* (WINAPI* PFN_GloriaTextBegin)(HDC hdc, const GloriaTextCmd* cmd);
typedef void  (WINAPI* PFN_GloriaTextEnd)(void* token);
