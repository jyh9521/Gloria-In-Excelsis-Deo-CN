#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "winmm.lib")

// Forward all 17 version.dll exports natively via the PE export table.
#pragma comment(linker, "/export:GetFileVersionInfoA=C:\\Windows\\System32\\version.GetFileVersionInfoA,@1")
#pragma comment(linker, "/export:GetFileVersionInfoByHandle=C:\\Windows\\System32\\version.GetFileVersionInfoByHandle,@2")
#pragma comment(linker, "/export:GetFileVersionInfoExA=C:\\Windows\\System32\\version.GetFileVersionInfoExA,@3")
#pragma comment(linker, "/export:GetFileVersionInfoExW=C:\\Windows\\System32\\version.GetFileVersionInfoExW,@4")
#pragma comment(linker, "/export:GetFileVersionInfoSizeA=C:\\Windows\\System32\\version.GetFileVersionInfoSizeA,@5")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExA=C:\\Windows\\System32\\version.GetFileVersionInfoSizeExA,@6")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExW=C:\\Windows\\System32\\version.GetFileVersionInfoSizeExW,@7")
#pragma comment(linker, "/export:GetFileVersionInfoSizeW=C:\\Windows\\System32\\version.GetFileVersionInfoSizeW,@8")
#pragma comment(linker, "/export:GetFileVersionInfoW=C:\\Windows\\System32\\version.GetFileVersionInfoW,@9")
#pragma comment(linker, "/export:VerFindFileA=C:\\Windows\\System32\\version.VerFindFileA,@10")
#pragma comment(linker, "/export:VerFindFileW=C:\\Windows\\System32\\version.VerFindFileW,@11")
#pragma comment(linker, "/export:VerInstallFileA=C:\\Windows\\System32\\version.VerInstallFileA,@12")
#pragma comment(linker, "/export:VerInstallFileW=C:\\Windows\\System32\\version.VerInstallFileW,@13")
#pragma comment(linker, "/export:VerLanguageNameA=C:\\Windows\\System32\\version.VerLanguageNameA,@14")
#pragma comment(linker, "/export:VerLanguageNameW=C:\\Windows\\System32\\version.VerLanguageNameW,@15")
#pragma comment(linker, "/export:VerQueryValueA=C:\\Windows\\System32\\version.VerQueryValueA,@16")
#pragma comment(linker, "/export:VerQueryValueW=C:\\Windows\\System32\\version.VerQueryValueW,@17")

// ============================================================================
// Globals & Logger (%TEMP%\gloria_hook.log)
// ============================================================================
static FILE* g_log = nullptr;
static wchar_t g_exeDir[MAX_PATH] = {};
static std::unordered_map<std::string, std::wstring> g_uiMap;
static std::unordered_map<std::string, std::wstring> g_uiMapCompact;
static int g_currentBgmTrack = -1;

static void OpenLog() {
    char tmpDir[MAX_PATH] = {};
    DWORD n = GetTempPathA(MAX_PATH, tmpDir);
    if (n == 0 || n >= MAX_PATH - 32) return;
    char logPath[MAX_PATH] = {};
    snprintf(logPath, sizeof(logPath), "%sgloria_hook.log", tmpDir);
    fopen_s(&g_log, logPath, "w");
}

static void LogMsg(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    fprintf(g_log, "\n");
    fflush(g_log);
    va_end(ap);
}

// ============================================================================
// Encoding helpers & UI dictionary (data\ui_zh_cn.tsv: CP949 hex or UTF-8)
// Format: <UTF-8 Korean source>\t<UTF-8 Chinese target>
// On load, Korean source is encoded to CP949 bytes as map key, and Chinese
// target is converted to UTF-16 wstring as map value for O(1) rendering!
// ============================================================================
static std::wstring DecodeToWide(UINT cp, const char* s, int len) {
    if (!s || len <= 0) return {};
    int wlen = MultiByteToWideChar(cp, 0, s, len, nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring buf(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(cp, 0, s, len, &buf[0], wlen);
    return buf;
}

static std::string WideToCodePage(UINT cp, const std::wstring& ws) {
    if (ws.empty()) return {};
    int mlen = WideCharToMultiByte(cp, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (mlen <= 0) return {};
    std::string out(static_cast<size_t>(mlen), '\0');
    WideCharToMultiByte(cp, 0, ws.data(), static_cast<int>(ws.size()), &out[0], mlen, nullptr, nullptr);
    return out;
}

static void LoadUiDictionary() {
    wchar_t path[MAX_PATH] = {};
    swprintf_s(path, L"%s\\data\\ui_zh_cn.tsv", g_exeDir);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) {
        LogMsg("[INFO] No UI dictionary at data\\ui_zh_cn.tsv");
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 16 * 1024 * 1024) { fclose(f); return; }
    std::string data(static_cast<size_t>(sz), '\0');
    fread(&data[0], 1, static_cast<size_t>(sz), f);
    fclose(f);

    // Strip UTF-8 BOM if present
    size_t pos = 0;
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF) {
        pos = 3;
    }

    size_t count = 0;
    while (pos < data.size()) {
        size_t eol = data.find('\n', pos);
        if (eol == std::string::npos) eol = data.size();
        size_t lineEnd = eol;
        if (lineEnd > pos && data[lineEnd - 1] == '\r') --lineEnd;
        std::string line = data.substr(pos, lineEnd - pos);
        pos = (eol < data.size()) ? (eol + 1) : data.size();

        if (line.empty() || line[0] == '#') continue;
        size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        std::string srcUtf8 = line.substr(0, tab);
        std::string dstUtf8 = line.substr(tab + 1);
        if (srcUtf8.empty() || dstUtf8.empty()) continue;

        std::wstring srcW = DecodeToWide(CP_UTF8, srcUtf8.data(), static_cast<int>(srcUtf8.size()));
        std::wstring dstW = DecodeToWide(CP_UTF8, dstUtf8.data(), static_cast<int>(dstUtf8.size()));
        std::string srcCp949 = WideToCodePage(949, srcW);
        if (!srcCp949.empty() && !dstW.empty()) {
            g_uiMap[srcCp949] = dstW;
            std::string compact;
            for (char ch : srcCp949) { if (ch != ' ') compact.push_back(ch); }
            if (compact.size() >= 4 && g_uiMapCompact.find(compact) == g_uiMapCompact.end()) {
                g_uiMapCompact[compact] = dstW;
            }
            ++count;
        }
    }
    LogMsg("[OK] Loaded %zu UI translations from data\\ui_zh_cn.tsv", count);
}

static std::string StripSpaces(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        if (ch != ' ') out.push_back(ch);
    }
    return out;
}

static bool LookupUiExactOrTrim(const std::string& key, std::wstring& out) {
    auto it = g_uiMap.find(key);
    if (it != g_uiMap.end()) { out = it->second; return true; }

    size_t start = 0;
    while (start < key.size() && key[start] == ' ') ++start;
    size_t end = key.size();
    while (end > start && key[end - 1] == ' ') --end;
    if (end == start) return false;

    if (end < key.size()) {
        auto it2 = g_uiMap.find(key.substr(0, end));
        if (it2 != g_uiMap.end()) { out = it2->second; return true; }
    }
    std::string trimmed = key.substr(start, end - start);
    if (start > 0 || end < key.size()) {
        auto it3 = g_uiMap.find(trimmed);
        if (it3 != g_uiMap.end()) {
            out = it3->second;
            return true;
        }
    }
    // Space-stripped compact fallback (catches padded labels like "레    벨", "상  태", "그녀의  기사단")
    std::string compact = StripSpaces(trimmed);
    if (compact.size() >= 4 && compact != trimmed) {
        auto it4 = g_uiMapCompact.find(compact);
        if (it4 != g_uiMapCompact.end()) {
            out = it4->second;
            return true;
        }
    }
    return false;
}

// Both CP949 and GBK are DBCS: a lead byte 0x81..0xFE is followed by a trail byte that may be
// 0x40..0x7E (e.g. '[' 0x5B, ']' 0x5D). Never treat a trail byte as an ASCII delimiter.
static inline size_t DbcsCharLen(const std::string& s, size_t i) {
    return (static_cast<unsigned char>(s[i]) >= 0x81 && i + 1 < s.size()) ? 2 : 1;
}

static size_t DbcsFind(const std::string& s, char ch, size_t from = 0) {
    for (size_t i = from; i < s.size(); i += DbcsCharLen(s, i)) {
        if (s[i] == ch) return i;
    }
    return std::string::npos;
}

// True when `suffix` ends `s` exactly on a DBCS character boundary
static bool DbcsEndsWith(const std::string& s, const char* suffix) {
    size_t sl = strlen(suffix);
    if (s.size() <= sl || s.compare(s.size() - sl, sl, suffix) != 0) return false;
    size_t cut = s.size() - sl;
    size_t i = 0;
    while (i < cut) i += DbcsCharLen(s, i);
    return i == cut;
}

// Korean particles the engine appends to a name before a fixed sentence tail
// (0x0050BD57 picks 을/를, 0x0050BDE4 picks 으로/로 from the last syllable's final consonant)
static const char* const kKrParticles[] = {
    "\xC0\xB8\xB7\xCE", "\xB7\xCE", "\xC0\xBB", "\xB8\xA6",               // 으로 로 을 를
    "\xC0\xCC", "\xB0\xA1", "\xC0\xBA", "\xB4\xC2", "\xC0\xC7",           // 이 가 은 는 의
    "\xBF\xA1", "\xBF\xCD", "\xB0\xFA", "\xB5\xB5",                       // 에 와 과 도
};

static std::wstring TranslateOrDecode(const char* s, int len);

// Sentences the exe builds at run time: fixed head + name(s) + particle + fixed tail.
// Each piece is in the dictionary on its own, but the joined line never is, and the
// token fallback used to print the untranslated parts as GBK mojibake.
struct ComposeRule {
    const char* head;        // CP949
    const char* tail;        // CP949
    bool list;               // middle is "A, B, C"
    int particles;           // how many of kKrParticles may end the middle (0 = none)
    const wchar_t* pre;
    const wchar_t* post;
};
static const ComposeRule kComposeRules[] = {
    // 0x004844FB: "오늘은 " + 재료 목록 + (으)로 + " 만든 요리예요!" (Remian's cooking)
    { "\xBF\xC0\xB4\xC3\xC0\xBA ", " \xB8\xB8\xB5\xE7 \xBF\xE4\xB8\xAE\xBF\xB9\xBF\xE4!", true, 2, L"今天是用", L"做的料理！" },
    { "\xBF\xC0\xB4\xC3\xC0\xBA ", " \xB8\xB8\xB5\xE7 \xBF\xE4\xB8\xAE\xBF\xB9\xBF\xE4.", true, 2, L"今天是用", L"做的料理。" },
    // 0x004ED156: "무기를 " + 무기 + (으)로 + " 바꿨습니다."
    { "\xB9\xAB\xB1\xE2\xB8\xA6 ", " \xB9\xD9\xB2\xE5\xBD\xC0\xB4\xCF\xB4\xD9.", false, 2, L"武器换成了", L"" },
    // 0x0047A9BE / 0x0047C7A9: 품목 + 을/를 + " 구입하겠습니까?" / " 파시겠습니까?"
    { "", " \xB1\xB8\xC0\xD4\xC7\xCF\xB0\xDA\xBD\xC0\xB4\xCF\xB1\xEE?", false, 4, L"要购买", L"吗？" },
    { "", " \xC6\xC4\xBD\xC3\xB0\xDA\xBD\xC0\xB4\xCF\xB1\xEE?", false, 4, L"要出售", L"吗？" },
    // 0x004EC527: 아이템 + 을/를 + " 사용하였습니다."
    { "", " \xBB\xE7\xBF\xEB\xC7\xCF\xBF\xB4\xBD\xC0\xB4\xCF\xB4\xD9.", false, 4, L"使用了", L"" },
    // 0x00502232: 금액 + "GP를 얻었습니다"
    { "", "GP\xB8\xA6 \xBE\xF2\xBE\xFA\xBD\xC0\xB4\xCF\xB4\xD9", false, 0, L"获得了", L"GP" },
};

static bool TranslateComposite(const std::string& key, std::wstring& out) {
    for (const auto& r : kComposeRules) {
        size_t hl = strlen(r.head);
        size_t tl = strlen(r.tail);
        if (key.size() <= hl + tl) continue;
        if (key.compare(0, hl, r.head) != 0) continue;
        if (!DbcsEndsWith(key, r.tail)) continue;
        std::string mid = key.substr(hl, key.size() - hl - tl);
        for (int k = 0; k < r.particles; ++k) {
            if (DbcsEndsWith(mid, kKrParticles[k])) {
                mid.resize(mid.size() - strlen(kKrParticles[k]));
                break;
            }
        }
        while (!mid.empty() && mid.back() == ' ') mid.pop_back();
        if (mid.empty()) continue;

        std::wstring midW;
        if (r.list) {
            size_t pos = 0;
            while (pos <= mid.size()) {
                size_t comma = DbcsFind(mid, ',', pos);
                if (comma == std::string::npos) comma = mid.size();
                size_t a = pos;
                while (a < comma && mid[a] == ' ') ++a;
                if (comma > a) {
                    if (!midW.empty()) midW += L"、";
                    midW += TranslateOrDecode(mid.data() + a, static_cast<int>(comma - a));
                }
                pos = comma + 1;
            }
        } else {
            midW = TranslateOrDecode(mid.data(), static_cast<int>(mid.size()));
        }
        out = std::wstring(r.pre) + midW + r.post;
        return true;
    }
    return false;
}

// Unknown "<name><particle>" token: translate the name and drop the particle
static bool LookupWithoutParticle(const std::string& tok, std::wstring& out) {
    for (const char* p : kKrParticles) {
        if (DbcsEndsWith(tok, p) && LookupUiExactOrTrim(tok.substr(0, tok.size() - strlen(p)), out)) {
            return true;
        }
    }
    return false;
}

static std::wstring TranslateOrDecode(const char* s, int len) {
    if (!s || len <= 0) return {};
    if (!g_uiMap.empty()) {
        std::string key(s, static_cast<size_t>(len));
        std::wstring hit;
        if (LookupUiExactOrTrim(key, hit)) return hit;
        if (TranslateComposite(key, hit)) return hit;

        // Numbered list prefix: "1. ..." .. "9. ..." (Save/Load slots!)
        if (key.size() >= 4 && key[0] >= '0' && key[0] <= '9' && key[1] == '.' && key[2] == ' ') {
            std::wstring pfx = DecodeToWide(936, key.data(), 3);
            std::wstring rest = TranslateOrDecode(key.data() + 3, static_cast<int>(key.size() - 3));
            return pfx + rest;
        }

        // Bracketed prefix: "[카미암 공주] 레미앙" (Status screen!)
        if (key.size() >= 4 && key[0] == '[') {
            size_t rb = DbcsFind(key, ']', 1);
            if (rb != std::string::npos && rb > 1) {
                std::wstring inside = TranslateOrDecode(key.data() + 1, static_cast<int>(rb - 1));
                std::wstring after;
                if (rb + 1 < key.size()) {
                    size_t nextPos = rb + 1;
                    while (nextPos < key.size() && key[nextPos] == ' ') ++nextPos;
                    std::wstring sp(nextPos - (rb + 1), L' ');
                    after = sp + TranslateOrDecode(key.data() + nextPos, static_cast<int>(key.size() - nextPos));
                }
                return L"[" + inside + L"]" + after;
            }
        }

        // Colon key-value: "이름 : 진주목걸이", "성취도 : 4%", "화면모드 : 사용안함", "HP :100/100"
        size_t colon = key.find(':');
        if (colon != std::string::npos && colon > 0 && colon + 1 < key.size()) {
            std::string left = key.substr(0, colon);
            std::string right = key.substr(colon + 1);
            std::wstring wLeft;
            bool leftMatched = LookupUiExactOrTrim(key.substr(0, colon + 1), wLeft);
            if (!leftMatched) {
                leftMatched = LookupUiExactOrTrim(left, wLeft);
                if (leftMatched) wLeft += L" :";
            }
            if (leftMatched) {
                size_t rStart = 0;
                while (rStart < right.size() && right[rStart] == ' ') ++rStart;
                std::wstring rSp(rStart, L' ');
                std::wstring wRight = (rStart < right.size())
                    ? TranslateOrDecode(right.data() + rStart, static_cast<int>(right.size() - rStart))
                    : L"";
                return wLeft + rSp + wRight;
            }
        }

        // Dash suffix: "HP :100/100 - 전투 불가 -"
        size_t dash = key.find(" - ");
        if (dash != std::string::npos && dash + 3 < key.size()) {
            std::string tail = key.substr(dash + 1);
            std::wstring wTail;
            if (LookupUiExactOrTrim(tail, wTail)) {
                return DecodeToWide(936, key.data(), static_cast<int>(dash + 1)) + wTail;
            }
        }

        // Equipment inventory suffix: "<name>의 소지물품" / "<name> 소지물품" (CP949)
        static const char kOfItems[] = "\xC0\xC7 \xBC\xD2\xC1\xF6\xB9\xB0\xC7\xB0"; // "의 소지물품" (11 bytes)
        static const char kSpItems[] = " \xBC\xD2\xC1\xF6\xB9\xB0\xC7\xB0";         // " 소지물품" (9 bytes)
        if (key.size() > 11 && memcmp(key.data() + key.size() - 11, kOfItems, 11) == 0) {
            std::wstring owner = TranslateOrDecode(key.data(), static_cast<int>(key.size() - 11));
            return owner + L"的持有物品";
        }
        if (key.size() > 9 && memcmp(key.data() + key.size() - 9, kSpItems, 9) == 0) {
            std::wstring owner = TranslateOrDecode(key.data(), static_cast<int>(key.size() - 9));
            return owner + L" 持有物品";
        }

        // Save/Load slot and tabular multi-space lines: e.g. "멜로암              2026/12/ 3  7:36"
        size_t dblSp = key.find("  ");
        if (dblSp != std::string::npos && dblSp > 0) {
            size_t afterSp = dblSp;
            while (afterSp < key.size() && key[afterSp] == ' ') ++afterSp;
            std::wstring leftW = TranslateOrDecode(key.data(), static_cast<int>(dblSp));
            std::wstring spW(afterSp - dblSp, L' ');
            std::wstring rightW = (afterSp < key.size())
                ? TranslateOrDecode(key.data() + afterSp, static_cast<int>(key.size() - afterSp))
                : L"";
            return leftW + spW + rightW;
        }

        // General safety-net: if string contains raw CP949 Hangul (0xB0..0xC8) and wasn't matched as a whole,
        // split on ASCII punctuation/parens/digits first (e.g. "(이동거리 3)") and try whole-phrase lookup
        // before per-token lookup (e.g. "접근하면 공격", "공격을 방어", "쥬농 아스페디온").
        bool hasHangul = false;
        for (size_t i = 0; i + 1 < key.size(); ++i) {
            unsigned char b1 = static_cast<unsigned char>(key[i]);
            unsigned char b2 = static_cast<unsigned char>(key[i + 1]);
            if (b1 >= 0xB0 && b1 <= 0xC8 && b2 >= 0xA1 && b2 <= 0xFE) {
                hasHangul = true;
                break;
            }
        }
        if (hasHangul) {
            auto isHardDelim = [](unsigned char c) -> bool {
                if (c >= '0' && c <= '9') return true;
                switch (c) {
                case '(': case ')': case '[': case ']': case ':':
                case ',': case '.': case '/': case '-': case '!':
                case '?': case '+': case '%': case '\t': case '\r': case '\n':
                    return true;
                default:
                    return false;
                }
            };
            std::wstring out;
            size_t pos = 0;
            while (pos < key.size()) {
                unsigned char ch = static_cast<unsigned char>(key[pos]);
                if (isHardDelim(ch) || ch == ' ') {
                    out.push_back(static_cast<wchar_t>(ch));
                    ++pos;
                    continue;
                }
                size_t end = pos;
                while (end < key.size()) {
                    size_t cl = DbcsCharLen(key, end);
                    if (cl == 1 && isHardDelim(static_cast<unsigned char>(key[end]))) break;
                    end += cl;
                }
                size_t trimmedEnd = end;
                while (trimmedEnd > pos && key[trimmedEnd - 1] == ' ') {
                    --trimmedEnd;
                }
                std::string phrase = key.substr(pos, trimmedEnd - pos);
                std::wstring phraseW;
                if (LookupUiExactOrTrim(phrase, phraseW)) {
                    out += phraseW;
                } else {
                    size_t tpos = 0;
                    while (tpos < phrase.size()) {
                        if (phrase[tpos] == ' ') {
                            out.push_back(L' ');
                            ++tpos;
                        } else {
                            size_t nextSp = phrase.find(' ', tpos);
                            if (nextSp == std::string::npos) nextSp = phrase.size();
                            std::string tok = phrase.substr(tpos, nextSp - tpos);
                            std::wstring tokW;
                            if (LookupUiExactOrTrim(tok, tokW) || LookupWithoutParticle(tok, tokW)) {
                                out += tokW;
                            } else {
                                out += DecodeToWide(936, tok.data(), static_cast<int>(tok.size()));
                            }
                            tpos = nextSp;
                        }
                    }
                }
                for (size_t k = trimmedEnd; k < end; ++k) {
                    out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(key[k])));
                }
                pos = end;
            }
            return out;
        }
    }
    return DecodeToWide(936, s, len);
}

// ============================================================================
// Local CD3 BGM Player (replaces MCI CD-Audio at PlayBGM 0x00513214)
// ============================================================================
static int g_requestedBgmTrack = 0;   // last track the engine asked for (kept while BGM option is off)

// Option/config record. [0x00541BEC] is an initialized DATA cell holding its address
// (0x0055B064 in 4.0.3), so read through it instead of hard-coding the BSS address.
static volatile BYTE* GameConfig() {
    return *reinterpret_cast<volatile BYTE* const*>(0x00541BEC);
}

static bool IsBgmOptionEnabled() {
    // cfg+0x0F = Option "배경음악" (1 = on). Original PlayBGM returns early when 0.
    return GameConfig()[0x0F] != 0;
}

static void StopLocalBgm() {
    if (g_currentBgmTrack > 0) {
        mciSendStringW(L"stop gloria_bgm", nullptr, 0, nullptr);
        mciSendStringW(L"close gloria_bgm", nullptr, 0, nullptr);
    }
    g_currentBgmTrack = 0;
}

static void StartLocalBgm(int track) {
    if (track == g_currentBgmTrack) return;

    int cdTrack = track + 1; // Original engine maps play CD(N) -> Track N+1
    wchar_t filePath[MAX_PATH] = {};
    swprintf_s(filePath, L"%s\\music\\track%02d.mp3", g_exeDir, cdTrack);
    if (GetFileAttributesW(filePath) == INVALID_FILE_ATTRIBUTES) {
        swprintf_s(filePath, L"%s\\music\\track%02d.wav", g_exeDir, cdTrack);
        if (GetFileAttributesW(filePath) == INVALID_FILE_ATTRIBUTES) {
            StopLocalBgm();
            return;
        }
    }

    StopLocalBgm();
    wchar_t cmd[MAX_PATH + 96] = {};
    swprintf_s(cmd, L"open \"%s\" type mpegvideo alias gloria_bgm", filePath);
    if (mciSendStringW(cmd, nullptr, 0, nullptr) == 0) {
        mciSendStringW(L"play gloria_bgm repeat", nullptr, 0, nullptr);
        g_currentBgmTrack = track;
    }
}

static void __stdcall HandlePlayBGM(int track) {
    // Original: track outside 1..27 only stops the current CD track (PlayBGM(0) = stop).
    if (track <= 0 || track > 27) {
        g_requestedBgmTrack = 0;
        StopLocalBgm();
        return;
    }
    g_requestedBgmTrack = track;
    if (!IsBgmOptionEnabled()) {
        StopLocalBgm();
        return;
    }
    StartLocalBgm(track);
}

static __declspec(naked) void Trampoline_PlayBGM() {
    __asm {
        pushad
        push eax
        call HandlePlayBGM
        popad
        ret
    }
}

// TMediaPlayer.Pause / Resume are only used by the BGM option toggles (option menu,
// in-game system menu, save-game load). Without a CD the player is never opened, so the
// original Pause raises EMCIDeviceError("not open") and aborts the caller (e.g. loading
// a save made with BGM off). Redirect both to the local BGM player.
static void __stdcall HandleBgmPause() {
    StopLocalBgm();
}

static void __stdcall HandleBgmResume() {
    if (g_requestedBgmTrack > 0 && IsBgmOptionEnabled()) {
        StartLocalBgm(g_requestedBgmTrack);
    }
}

static __declspec(naked) void Trampoline_MediaPause() {
    __asm {
        pushad
        call HandleBgmPause
        popad
        ret
    }
}

static __declspec(naked) void Trampoline_MediaResume() {
    __asm {
        pushad
        call HandleBgmResume
        popad
        ret
    }
}

// ============================================================================
// Option menu loop hook: stay in Option menu after changing a setting
// instead of bouncing back to the Main Menu (exit only on ESC / cancel = 0)
// ============================================================================
static int   g_lastOptionChoice = 0;
static DWORD g_optRetAddr       = 0;
static DWORD g_fnShowMenu       = 0x0050464C;

static __declspec(naked) void Trampoline_OptionMenuChoice() {
    // Replaces `call 0x0050464C` at 0x0050578E (1 stack arg already pushed by caller!)
    // MUST preserve ALL callee-saved registers (EBX, ESI, EDI, EBP) because 0x00505780 has no prologue!
    __asm {
        pop g_optRetAddr
        call dword ptr [g_fnShowMenu]
        mov g_lastOptionChoice, eax
        jmp g_optRetAddr
    }
}

static void __stdcall LoopShowOptionMenu() {
    auto fnShowOpt = reinterpret_cast<void(__cdecl*)()>(0x00505780);
    auto fnSaveOpt = reinterpret_cast<void(__cdecl*)()>(0x005043E8);
    do {
        g_lastOptionChoice = 0;
        fnShowOpt();
        if (g_lastOptionChoice >= 1 && g_lastOptionChoice <= 10) {
            fnSaveOpt();
        }
    } while (g_lastOptionChoice >= 1 && g_lastOptionChoice <= 10);
}

static __declspec(naked) void Trampoline_LoopOptionMenu() {
    __asm {
        pushad
        call LoopShowOptionMenu
        popad
        ret
    }
}

// ============================================================================
// Fix original engine bug: saving while in-game dumps live runtime game-mode
// game mode (cfg+0x11) = 2 into savedata\Option.set. On next launch, LoadOption() at
// 0x00505FA8 loads mode 2 right after the two intro logos, jumping
// straight into the uninitialized in-game loop (0x0047F8A3 / 0x0047D164 crash)
// instead of showing the Main Menu!
// ============================================================================
static void __stdcall SafeLoadOption() {
    auto fnLoadOpt = reinterpret_cast<void(__cdecl*)()>(0x005044DC);
    fnLoadOpt();
    volatile BYTE* cfg = GameConfig();
    cfg[0x11] = 0; // Restore Title / Main Menu mode
    cfg[0x03] = 0; // Keep GDI Chinese font enabled
    cfg[0x06] = 1; // Keep No-CD flag enabled
}

static __declspec(naked) void Trampoline_SafeLoadOption() {
    __asm {
        pushad
        call SafeLoadOption
        popad
        ret
    }
}

// ============================================================================
// Center-align all TMenu items (Pause, System, Option, Submenu, Camp menus)
// Hooks `call 0x00502B78` inside TMenu item renderer 0x00503090 (at 0x005030F7)
// ============================================================================
static int   g_menuCenterX = 0;
static bool  g_inMenuDraw  = false;
static DWORD g_menuDrawRet = 0;
static DWORD g_fnDrawLarge = 0x00502B78;

static void __stdcall SetupMenuCenterFromEbp(DWORD callerEbp) {
    const BYTE* menu = *reinterpret_cast<const BYTE* const*>(callerEbp - 0x0C);
    if (menu) {
        int leftCol  = menu[0];
        int rightCol = menu[2];
        if (rightCol > leftCol) {
            int* pOrigX  = *reinterpret_cast<int**>(0x00541C50);
            int origX    = pOrigX ? *pOrigX : 0;
            int barLeft  = leftCol * 8 + 1 + origX;
            int barWidth = (rightCol - leftCol) * 8 + 6;
            g_menuCenterX = barLeft + barWidth / 2;
            g_inMenuDraw  = true;
        }
    }
}

static __declspec(naked) void Trampoline_MenuDrawCentered() {
    __asm {
        pop g_menuDrawRet
        pushad
        push ebp
        call SetupMenuCenterFromEbp
        popad
        call dword ptr [g_fnDrawLarge]
        mov g_inMenuDraw, 0
        jmp g_menuDrawRet
    }
}

// ============================================================================
// Custom SIL OFL 1.1 Open-Source Font + 8-Way 1px Black Outlined Text Hooks
// ============================================================================
static bool    g_hasCustomFont = false;
static wchar_t g_fontPath[MAX_PATH] = {};

static void LoadCustomFont() {
    if (g_exeDir[0] == L'\0') return;
    swprintf_s(g_fontPath, L"%s\\data\\gloria_font.ttf", g_exeDir);
    if (GetFileAttributesW(g_fontPath) != INVALID_FILE_ATTRIBUTES) {
        int added = AddFontResourceExW(g_fontPath, FR_PRIVATE, nullptr);
        if (added > 0) {
            g_hasCustomFont = true;
            LogMsg("[OK] Loaded private SIL OFL font data\\gloria_font.ttf (%d faces)", added);
        }
    }
}

static HFONT WINAPI Hook_CreateFontIndirectA(const LOGFONTA* lplf) {
    if (!lplf) return CreateFontIndirectA(lplf);
    LOGFONTW lfw = {};
    int h = lplf->lfHeight;
    HDC screenDc = GetDC(nullptr);
    int dpiY = screenDc ? GetDeviceCaps(screenDc, LOGPIXELSY) : 96;
    if (screenDc) ReleaseDC(nullptr, screenDc);
    if (dpiY > 96 && h != 0) {
        h = MulDiv(h, 96, dpiY);
    }
    // Keep large font at -14px so rose-border narration boxes, bottom dialogue boxes,
    // and save/load slots never touch or overflow the bottom frame; keep small hover font at -14px for clarity!
    if (h <= -15) h = -14;
    else if (h < 0) h = -14;
    else if (h >= 15) h = 14;
    else if (h > 0) h = 14;

    lfw.lfHeight         = h;
    lfw.lfWidth          = 0;
    lfw.lfEscapement     = lplf->lfEscapement;
    lfw.lfOrientation    = lplf->lfOrientation;
    lfw.lfWeight         = lplf->lfWeight;
    lfw.lfItalic         = lplf->lfItalic;
    lfw.lfUnderline      = lplf->lfUnderline;
    lfw.lfStrikeOut      = lplf->lfStrikeOut;
    lfw.lfCharSet        = GB2312_CHARSET;
    lfw.lfOutPrecision   = lplf->lfOutPrecision;
    lfw.lfClipPrecision  = lplf->lfClipPrecision;
    lfw.lfQuality        = ANTIALIASED_QUALITY;
    lfw.lfPitchAndFamily = lplf->lfPitchAndFamily;
    wcsncpy_s(lfw.lfFaceName, LF_FACESIZE,
        g_hasCustomFont ? L"LXGW WenKai Mono GB Screen" : L"Microsoft YaHei", _TRUNCATE);
    return CreateFontIndirectW(&lfw);
}

static std::wstring NormalizeMenuLabel(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && s[a] == L' ') ++a;
    while (b > a && s[b - 1] == L' ') --b;
    std::wstring out;
    out.reserve(b - a);
    for (size_t i = a; i < b; ++i) {
        if (s[i] == L' ' && !out.empty() && out.back() >= 0x4E00 && i + 1 < b && s[i + 1] >= 0x4E00) {
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

static BOOL WINAPI Hook_ExtTextOutA(
    HDC hdc, int x, int y, UINT options, const RECT* lprect,
    LPCSTR lpString, UINT c, const INT* lpDx) {
    if (!lpString || c == 0) {
        return ExtTextOutW(hdc, x, y, options, lprect, L"", 0, lpDx);
    }
    std::wstring w = TranslateOrDecode(lpString, static_cast<int>(c));
    if (w.empty()) {
        return ExtTextOutA(hdc, x, y, options, lprect, lpString, c, lpDx);
    }

    COLORREF origCol = GetTextColor(hdc);
    int lum = static_cast<int>(GetRValue(origCol)) + static_cast<int>(GetGValue(origCol)) + static_cast<int>(GetBValue(origCol));

    if (g_inMenuDraw) {
        w = NormalizeMenuLabel(w);
        SIZE sz = {};
        if (GetTextExtentPoint32W(hdc, w.data(), static_cast<int>(w.size()), &sz)) {
            int cx = g_menuCenterX - sz.cx / 2;
            x = (lum <= 48) ? (cx + 1) : cx;
        }
        // Skip original 1-sided black shadow in menus since we draw a crisp 8-way black stroke below
        if (lum <= 48) return TRUE;
    }

    // 8-way 1px black outline for all non-dark text (readable even on pure white backgrounds!)
    if (lum > 48) {
        int oldBk = SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        UINT outlineOpts = options & ~ETO_OPAQUE;
        for (int oy = -1; oy <= 1; ++oy) {
            for (int ox = -1; ox <= 1; ++ox) {
                if (ox != 0 || oy != 0) {
                    ExtTextOutW(hdc, x + ox, y + oy, outlineOpts, lprect, w.data(), static_cast<UINT>(w.size()), nullptr);
                }
            }
        }
        SetTextColor(hdc, origCol);
        SetBkMode(hdc, oldBk);
    }
    // lpDx holds one advance per ANSI *byte*; it does not match the UTF-16 (possibly translated) text.
    (void)lpDx;
    return ExtTextOutW(hdc, x, y, options & ~ETO_PDY, lprect, w.data(), static_cast<UINT>(w.size()), nullptr);
}

static BOOL WINAPI Hook_GetTextExtentPoint32A(HDC hdc, LPCSTR lpString, int c, LPSIZE psizl) {
    if (!lpString || c <= 0) {
        return GetTextExtentPoint32W(hdc, L"", 0, psizl);
    }
    std::wstring w = TranslateOrDecode(lpString, c);
    if (w.empty()) {
        return GetTextExtentPoint32A(hdc, lpString, c, psizl);
    }
    return GetTextExtentPoint32W(hdc, w.data(), static_cast<int>(w.size()), psizl);
}

static BOOL WINAPI Hook_GetTextExtentPointA(HDC hdc, LPCSTR lpString, int c, LPSIZE psizl) {
    return Hook_GetTextExtentPoint32A(hdc, lpString, c, psizl);
}

static int WINAPI Hook_DrawTextA(HDC hdc, LPCSTR lpchText, int cchText, LPRECT lprc, UINT format) {
    if (!lpchText || cchText == 0) {
        return DrawTextW(hdc, L"", 0, lprc, format);
    }
    int len = (cchText < 0) ? static_cast<int>(strlen(lpchText)) : cchText;
    std::wstring w = TranslateOrDecode(lpchText, len);
    if (w.empty()) {
        return DrawTextA(hdc, lpchText, cchText, lprc, format);
    }
    if (lprc && (format & DT_CALCRECT) == 0) {
        COLORREF origCol = GetTextColor(hdc);
        int lum = static_cast<int>(GetRValue(origCol)) + static_cast<int>(GetGValue(origCol)) + static_cast<int>(GetBValue(origCol));
        if (lum > 48) {
            int oldBk = SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(0, 0, 0));
            for (int oy = -1; oy <= 1; ++oy) {
                for (int ox = -1; ox <= 1; ++ox) {
                    if (ox != 0 || oy != 0) {
                        RECT rc = *lprc;
                        OffsetRect(&rc, ox, oy);
                        DrawTextW(hdc, w.data(), static_cast<int>(w.size()), &rc, format);
                    }
                }
            }
            SetTextColor(hdc, origCol);
            SetBkMode(hdc, oldBk);
        }
    }
    return DrawTextW(hdc, w.data(), static_cast<int>(w.size()), lprc, format);
}

static int WINAPI Hook_MessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType) {
    if (lpText) {
        LogMsg("[MessageBoxA] caption='%s' text='%s'", lpCaption ? lpCaption : "", lpText);
    }
    std::wstring wText = lpText ? TranslateOrDecode(lpText, static_cast<int>(strlen(lpText))) : L"";
    std::wstring wCap  = lpCaption ? TranslateOrDecode(lpCaption, static_cast<int>(strlen(lpCaption))) : L"";
    return MessageBoxW(hWnd, wText.c_str(), wCap.c_str(), uType);
}

static MCIERROR WINAPI Hook_mciSendCommandA(MCIDEVICEID IDDevice, UINT uMsg, DWORD_PTR fdwCommand, DWORD_PTR dwParam) {
    (void)IDDevice;
    (void)fdwCommand;
    if (uMsg == MCI_OPEN && dwParam) {
        auto* p = reinterpret_cast<LPMCI_OPEN_PARMSA>(dwParam);
        p->wDeviceID = 1;
    } else if (uMsg == MCI_STATUS && dwParam) {
        auto* p = reinterpret_cast<LPMCI_STATUS_PARMS>(dwParam);
        p->dwReturn = MCI_MODE_STOP;
    }
    return 0;
}

typedef BOOL (WINAPI *PFN_GloriaMapCursorPos)(LPPOINT);
typedef BOOL (WINAPI *PFN_GloriaUnmapCursorPos)(int*, int*);
static PFN_GloriaMapCursorPos   g_mapCursorPos   = nullptr;
static PFN_GloriaUnmapCursorPos g_unmapCursorPos = nullptr;

// ----------------------------------------------------------------------------
// Keyboard mode: the engine draws its own pointer sprite at the cursor position
// (system cursor is hidden by ShowCursor(FALSE) at 0x00514BAF). While the player
// uses the keyboard that sprite is skipped; any real mouse movement or click
// brings it back.
// ----------------------------------------------------------------------------
static volatile bool g_kbMode = false;
static POINT g_kbAnchor   = {};                  // real screen position when keyboard mode began
static POINT g_lastGamePt = { -10000, -10000 };  // last cursor position handed to the game

static void EnterKeyboardMode() {
    POINT pt;
    if (GetCursorPos(&pt)) {
        g_kbAnchor = pt;
        g_kbMode = true;
    }
}

// Called with the sprite position the engine passes to its blitters (map coordinates)
static BOOL __stdcall ShouldHideCursorSprite(int x, int y) {
    if (!g_kbMode) return FALSE;
    // Camera X/Y; 0x00541C50 / 0x00541BC8 are DATA cells pointing at them
    int sx = x - **reinterpret_cast<volatile int* const*>(0x00541C50);
    int sy = y - **reinterpret_cast<volatile int* const*>(0x00541BC8);
    return (sx == g_lastGamePt.x && sy == g_lastGamePt.y) ? TRUE : FALSE;
}

// 0x0050B7A4 DrawSprite(x=eax, y=edx, sprite=ecx): register args, plain ret
static __declspec(naked) void Trampoline_DrawSprite() {
    __asm {
        pushad
        push edx
        push eax
        call ShouldHideCursorSprite
        test eax, eax
        popad
        jnz skip_sprite
        push ebp
        mov ebp, esp
        add esp, -0x18
        push 0x0050B7AA
        ret
    skip_sprite:
        ret
    }
}

// 0x0050B358 DrawSpriteEx(x=eax, y=edx, ecx, 2 stack args): ret 8
static __declspec(naked) void Trampoline_DrawSpriteEx() {
    __asm {
        pushad
        push edx
        push eax
        call ShouldHideCursorSprite
        test eax, eax
        popad
        jnz skip_sprite_ex
        push ebp
        mov ebp, esp
        add esp, -0x1C
        push 0x0050B35E
        ret
    skip_sprite_ex:
        ret 8
    }
}

// ----------------------------------------------------------------------------
// ESC closes the status / inventory screens. Those screens run a modal loop
// (0x00470708, state byte [obj+0xCD8], obj = [0x005443A4]) whose only way out is
// clicking the EXIT button. ESC is turned into one synthetic click on that button:
// the next cursor read returns the button centre and the next LBUTTON poll
// (0x0047CECC -> GetAsyncKeyState) reports a fresh press.
// ----------------------------------------------------------------------------
static volatile DWORD g_menuLoopTick = 0;   // last time the modal loop read the cursor
static volatile int   g_escPhase     = 0;   // 0 idle, 1 armed, 2 cursor delivered
static DWORD g_escTick    = 0;
static POINT g_escClickPt = {};

static void __stdcall MarkMenuLoop() { g_menuLoopTick = GetTickCount(); }

// 0x0047075D: call 0x0050937C (read cursor) inside the modal loop
static __declspec(naked) void Trampoline_MenuLoopCursor() {
    __asm {
        pushad
        call MarkMenuLoop
        popad
        push 0x0050937C
        ret
    }
}

static bool ArmEscExitClick() {
    if (GetTickCount() - g_menuLoopTick > 250) return false;
    const BYTE* obj = *reinterpret_cast<const BYTE* const*>(0x005443A4);
    if (!obj) return false;
    BYTE st = obj[0xCD8];
    int cx, cy;
    if (st == 6) {
        // Status screen: button 2 (EXIT), Bounds(x, y, w, h) at 0x0054ABE4
        const int* b = reinterpret_cast<const int*>(0x0054ABE4);
        if (b[2] <= 0 || b[3] <= 0) return false;
        cx = b[0] + b[2] / 2;
        cy = b[1] + b[3] / 2;
    } else if (st == 4 || st == 12) {
        // Character screens: id -1 (EXIT), Rect(l, t, r, b) at 0x0054AA3C
        const int* r = reinterpret_cast<const int*>(0x0054AA3C);
        if (r[2] <= r[0] || r[3] <= r[1]) return false;
        cx = (r[0] + r[2]) / 2;
        cy = (r[1] + r[3]) / 2;
    } else {
        return false;
    }
    if (cx < 0 || cx >= 640 || cy < 0 || cy >= 480) return false;
    g_escClickPt.x = cx;
    g_escClickPt.y = cy;
    g_escTick  = GetTickCount();
    g_escPhase = 1;
    LogMsg("ESC -> exit click (state %u) at %d,%d", st, cx, cy);
    return true;
}

static SHORT WINAPI Hook_GetAsyncKeyState(int vKey) {
    if (g_escPhase != 0 && GetTickCount() - g_escTick > 500) g_escPhase = 0;
    if (vKey == VK_LBUTTON && g_escPhase == 2) {
        g_escPhase = 0;
        return static_cast<SHORT>(0x8001);
    }
    return GetAsyncKeyState(vKey);
}

// ----------------------------------------------------------------------------
// Field clicks: the engine maps the cursor to the floor tile under it
// (0x0047EDC4 PixelToTile at 0x004AC47E) and only reacts to characters standing
// on that tile (plus a few tiles below it). Clicks are resolved against the
// character sprites drawn in the last frame instead: a click on any opaque pixel
// of a character selects that character's tile; a click that misses every
// character never starts a conversation, even on the floor at its feet.
// ----------------------------------------------------------------------------
struct CharDraw {
    const BYTE* chr;
    const WORD* data;     // sprite {w, h, pixels}
    int x0, y0;           // map coordinates of the sprite's top-left pixel
    DWORD tick, seq;
};
static const int kMaxCharDraws = 96;
static CharDraw g_charDraws[kMaxCharDraws];
static int   g_charDrawCount = 0;
static DWORD g_charDrawSeq   = 0;
static DWORD g_charDrawTick  = 0;
static volatile bool g_clickNoChar = false;   // last field click missed every character

static int CharFrameIndex(const BYTE* chr) {
    int r;
    __asm {
        mov eax, chr
        mov ecx, 0x00480340
        call ecx
        mov r, eax
    }
    return r & 0xFFFF;
}

// Mirrors the body sprite placement of 0x004804C0 (eax = character, edx = &point)
static void __stdcall RecordCharDraw(const BYTE* chr, const int* pt) {
    if (!chr || !pt) return;
    const BYTE* g = *reinterpret_cast<const BYTE* const*>(0x00551610);
    if (!g) return;
    int idx = CharFrameIndex(chr);
    const BYTE* spr = *reinterpret_cast<const BYTE* const*>(g + 0x9F4 + idx * 4);
    if (!spr) return;
    const WORD* data = *reinterpret_cast<const WORD* const*>(spr + 0xC);
    if (!data || data[0] == 0 || data[1] == 0) return;
    int w = *reinterpret_cast<const WORD*>(spr + 4);
    int h = *reinterpret_cast<const WORD*>(spr + 6);
    DWORD now = GetTickCount();
    CharDraw* d = nullptr;
    for (int i = 0; i < g_charDrawCount; ++i) {
        if (g_charDraws[i].chr == chr) { d = &g_charDraws[i]; break; }
    }
    if (!d) {
        if (g_charDrawCount < kMaxCharDraws) {
            d = &g_charDraws[g_charDrawCount++];
        } else {
            d = &g_charDraws[0];
            for (int i = 1; i < kMaxCharDraws; ++i) {
                if (g_charDraws[i].tick < d->tick) d = &g_charDraws[i];
            }
        }
    }
    d->chr  = chr;
    d->data = data;
    d->x0   = pt[0] + *reinterpret_cast<const int*>(chr + 0x1C) - w / 2;
    d->y0   = pt[1] + *reinterpret_cast<const int*>(chr + 0x20) - h -
              *reinterpret_cast<const int*>(chr + 0x24);
    d->tick = now;
    d->seq  = ++g_charDrawSeq;
    g_charDrawTick = now;
}

// Field render loop: call 0x004804C0 (draw character)
static __declspec(naked) void Trampoline_DrawCharacter() {
    __asm {
        pushad
        push edx
        push eax
        call RecordCharDraw
        popad
        push 0x004804C0
        ret
    }
}

static bool SpriteOpaqueNear(const CharDraw& d, int wx, int wy, WORD key) {
    int w = d.data[0], h = d.data[1];
    const WORD* pix = d.data + 2;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            int lx = wx + dx - d.x0, ly = wy + dy - d.y0;
            if (lx < 0 || ly < 0 || lx >= w || ly >= h) continue;
            WORD p = pix[ly * w + lx];
            if (p != key && p != 0) return true;
        }
    }
    return false;
}

static int MapCharLayer(const BYTE* map, int tx, int ty) {
    int w = *reinterpret_cast<const int*>(map + 0x174);
    int h = *reinterpret_cast<const int*>(map + 0x178);
    if (tx < 0 || ty < 0 || tx >= w || ty >= h) return 0;
    const BYTE* cells = *reinterpret_cast<const BYTE* const*>(map + 4);
    if (!cells) return 0;
    return cells[(ty * w + tx) * 10 + 9];
}

static void PixelToTile(const BYTE* map, const int* pt, int* out) {
    __asm {
        mov eax, map
        mov edx, pt
        mov ecx, out
        mov esi, 0x0047EDC4
        call esi
    }
}

static void __stdcall FieldPickTile(BYTE* const* pObj, const BYTE* map, const int* worldPt, int* outTile) {
    PixelToTile(map, worldPt, outTile);
    g_clickNoChar = false;
    if (!map || !pObj || !*pObj) return;
    DWORD now = GetTickCount();
    if (g_charDrawCount == 0 || now - g_charDrawTick > 300) return;   // no field frame: engine default

    const BYTE* obj = *pObj;
    int idx = *reinterpret_cast<const int*>(obj + 0x1F8);
    const BYTE* player = (idx >= 0 && idx < 16)
        ? *reinterpret_cast<const BYTE* const*>(obj + 0x242C + idx * 4) : nullptr;
    const BYTE* form = **reinterpret_cast<const BYTE* const* const*>(0x00541ADC);
    WORD key = form ? *reinterpret_cast<const WORD*>(form + 0x2E6) : 0;

    // Topmost character (latest draw of the last frame) with an opaque pixel under the cursor
    const CharDraw* best = nullptr;
    for (int i = 0; i < g_charDrawCount; ++i) {
        const CharDraw& d = g_charDraws[i];
        if (g_charDrawTick - d.tick > 150 || d.chr == player) continue;
        if (best && d.seq < best->seq) continue;
        if (SpriteOpaqueNear(d, worldPt[0], worldPt[1], key)) best = &d;
    }
    if (best) {
        int tx = *reinterpret_cast<const int*>(best->chr + 0x14);
        int ty = *reinterpret_cast<const int*>(best->chr + 0x18);
        if (MapCharLayer(map, tx, ty) != 0) {
            outTile[0] = tx;
            outTile[1] = ty;
        }
        // A walking character can be between tiles (layer 2 not yet on its tile):
        // still a hit, so the engine's own snap handles it instead of a floor click.
        return;
    }

    // Missed every character: plain floor click
    g_clickNoChar = true;
    int c = MapCharLayer(map, outTile[0], outTile[1]);
    bool own = player && outTile[0] == *reinterpret_cast<const int*>(player + 0x14) &&
                         outTile[1] == *reinterpret_cast<const int*>(player + 0x18);
    if (c == 0 || own) return;
    // The floor under the cursor belongs to a character's tile: use the nearest free tile
    static const int off[][2] = { {0,12},{-16,0},{16,0},{0,-12},{-16,12},{16,12},{-16,-12},{16,-12},
                                  {0,24},{-32,0},{32,0},{0,-24} };
    for (const auto& o : off) {
        int p[2] = { worldPt[0] + o[0], worldPt[1] + o[1] };
        int t[2];
        PixelToTile(map, p, t);
        if (MapCharLayer(map, t[0], t[1]) == 0) {
            outTile[0] = t[0];
            outTile[1] = t[1];
            return;
        }
    }
}

// 0x004AC47E: call 0x0047EDC4 (eax = map, edx = &worldPt, ecx = &outTile), ebx -> field object
static __declspec(naked) void Trampoline_FieldPickTile() {
    __asm {
        pushad
        push ecx
        push edx
        push eax
        push ebx
        call FieldPickTile
        popad
        ret
    }
}

// Map cell value of a layer (0x0047D144: eax = map, dl = layer, ecx = x, [esp] = y)
static int MapLayer(const BYTE* map, int layer, int tx, int ty) {
    int r;
    __asm {
        push ty
        mov eax, map
        mov edx, layer
        mov ecx, tx
        mov esi, 0x0047D144
        call esi
        movsx eax, ax
        mov r, eax
    }
    return r;
}

// 0x0047D978: layer-0 value is a building/object tile with a hover description
static bool IsObjectTile(int v) {
    bool r;
    __asm {
        mov edx, v
        mov esi, 0x0047D978
        call esi
        mov r, al
    }
    return r;
}

// The engine's per-frame snap (0x004AC625..0x004AC889) moves the cursor tile onto a
// character or a building tile just below it, which is what makes hovering the upper
// part of a building show its description. After a character miss only the
// building part is kept, so hovering a building still works and the floor next to
// a character still never selects it.
static void __stdcall SnapToObjectTile(int* tile) {
    const BYTE* g = *reinterpret_cast<const BYTE* const*>(0x00551610);
    const BYTE* st = *reinterpret_cast<const BYTE* const*>(0x005419EC);
    if (!g || !tile || (st && (st[2] & 4))) return;
    const BYTE* map = *reinterpret_cast<const BYTE* const*>(g + 0x9D8);
    if (!map) return;
    int x = tile[0], y = tile[1];
    if (MapLayer(map, 2, x, y) != 0 || IsObjectTile(MapLayer(map, 0, x, y))) return;
    static const int off[][2] = { {-1,0}, {0,1}, {-1,2}, {-2,1}, {-1,1}, {-2,2} };
    for (const auto& o : off) {
        if (IsObjectTile(MapLayer(map, 0, x + o[0], y + o[1]))) {
            tile[0] = x + o[0];
            tile[1] = y + o[1];
            return;
        }
    }
}

// 0x004AC618: call 0x0047CEF8 (nonzero skips the snap). After a character miss the
// original snap is skipped and only the building part of it runs.
static __declspec(naked) void Trampoline_ClickSnapGate() {
    __asm {
        cmp byte ptr g_clickNoChar, 0
        je orig_gate
        mov eax, 0x0047CEF8
        call eax
        test al, al
        jnz gate_done
        pushad
        lea eax, [ebp - 0x20]
        push eax
        call SnapToObjectTile
        popad
        mov al, 1
    gate_done:
        ret
    orig_gate:
        push 0x0047CEF8
        ret
    }
}

// 0x004ADA05: call 0x0047D144 (layer 2 at the player's next step). A single click
// that missed every character does not walk into (and talk to) an adjacent character.
static __declspec(naked) void Trampoline_StepBumpGate() {
    __asm {
        push dword ptr [esp + 4]
        call step_orig
        test ax, ax
        jz step_done
        cmp byte ptr g_clickNoChar, 0
        je step_done
        add esp, 8
        push 0x004ADBE3
        ret
    step_done:
        ret 4
    step_orig:
        push 0x0047D144
        ret
    }
}

static BOOL WINAPI Hook_GetCursorPos(LPPOINT lpPoint) {
    BOOL ok = GetCursorPos(lpPoint);
    if (!ok || !lpPoint) return ok;
    if (g_kbMode && (abs(lpPoint->x - g_kbAnchor.x) > 2 || abs(lpPoint->y - g_kbAnchor.y) > 2)) {
        g_kbMode = false;
    }
    if (!g_mapCursorPos) {
        HMODULE hDd = GetModuleHandleA("ddraw.dll");
        if (hDd) {
            g_mapCursorPos = reinterpret_cast<PFN_GloriaMapCursorPos>(
                GetProcAddress(hDd, "Gloria_MapCursorPos"));
        }
    }
    if (g_mapCursorPos) {
        g_mapCursorPos(lpPoint);
    }
    if (g_escPhase != 0) {
        if (GetTickCount() - g_escTick > 500) {
            g_escPhase = 0;
        } else {
            *lpPoint = g_escClickPt;
            g_escPhase = 2;
            return TRUE;
        }
    }
    g_lastGamePt = *lpPoint;
    return TRUE;
}

static BOOL WINAPI Hook_SetCursorPos(int X, int Y) {
    if (!g_unmapCursorPos) {
        HMODULE hDd = GetModuleHandleA("ddraw.dll");
        if (hDd) {
            g_unmapCursorPos = reinterpret_cast<PFN_GloriaUnmapCursorPos>(
                GetProcAddress(hDd, "Gloria_UnmapCursorPos"));
        }
    }
    if (g_unmapCursorPos) {
        if (!g_unmapCursorPos(&X, &Y)) {
            return TRUE; // Window not focused or not ready: safe no-op
        }
    }
    BOOL ok = SetCursorPos(X, Y);
    // The engine moves the cursor itself for keyboard menu navigation: not a mouse move
    if (ok && g_kbMode) {
        g_kbAnchor.x = X;
        g_kbAnchor.y = Y;
    }
    return ok;
}

// Resolve CP949 audio path across ALL Windows locales (ko-KR / zh-CN / ja-JP / en-US):
// Tries true Korean Unicode (CP949) first, then current OS CP_ACP, then CP936/CP932/CP1252
// so WAV voices & SFX work even if the game was installed on one locale and copied to another!
static std::wstring ResolveAudioPathW(const char* rawPath) {
    if (!rawPath || rawPath[0] == '\0') return {};
    int len = static_cast<int>(strlen(rawPath));
    static const UINT kCodePages[] = { 949, CP_ACP, 936, 932, 1252 };
    std::wstring firstCandidate;
    for (UINT cp : kCodePages) {
        std::wstring cand = DecodeToWide(cp, rawPath, len);
        if (cand.empty()) continue;
        if (firstCandidate.empty()) firstCandidate = cand;
        if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return cand;
        }
        // If relative path, also test against g_exeDir
        if (cand.size() >= 2 && cand[1] != L':' && cand[0] != L'\\' && g_exeDir[0] != L'\0') {
            std::wstring full = std::wstring(g_exeDir) + L"\\" + cand;
            if (GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES) {
                return full;
            }
        }
    }
    return firstCandidate;
}

static DWORD g_mainThreadId      = 0;
static DWORD g_lastPumpTick      = 0;
static bool  g_lastSndWasVoice   = false;
static DWORD g_lastVoiceStartTick = 0;

static void PumpQueueIfDue() {
    if (GetCurrentThreadId() != g_mainThreadId) return;
    DWORD now = GetTickCount();
    if (now - g_lastPumpTick >= 15) {
        MSG msg;
        PeekMessageA(&msg, nullptr, 0, 0, PM_NOREMOVE);
        g_lastPumpTick = now;
    }
}

static VOID WINAPI Hook_Sleep(DWORD dwMilliseconds) {
    PumpQueueIfDue();
    Sleep(dwMilliseconds);
}

static BOOL WINAPI Hook_PeekMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg) {
    g_lastPumpTick = GetTickCount();
    BOOL ok = PeekMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
    if (ok && lpMsg && (wRemoveMsg & PM_REMOVE) != 0) {
        switch (lpMsg->message) {
        case WM_KEYDOWN:
            EnterKeyboardMode();
            if (lpMsg->wParam == VK_ESCAPE && ArmEscExitClick()) {
                lpMsg->message = WM_NULL;   // keep the engine from seeing the ESC itself
            }
            break;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_MOUSEWHEEL:
            g_kbMode = false;
            break;
        default:
            break;
        }
    }
    if (ok && lpMsg && (wRemoveMsg & PM_REMOVE) != 0 && g_lastSndWasVoice) {
        bool isSkipInput = (lpMsg->message == WM_LBUTTONDOWN) ||
                           (lpMsg->message == WM_KEYDOWN && (lpMsg->wParam == VK_SPACE || lpMsg->wParam == VK_RETURN));
        if (isSkipInput && (GetTickCount() - g_lastVoiceStartTick > 80)) {
            sndPlaySoundW(nullptr, 0);
            g_lastSndWasVoice = false;
        }
    }
    return ok;
}

static BOOL WINAPI Hook_sndPlaySoundA(LPCSTR lpszSound, UINT fuSound) {
    if (!lpszSound) {
        g_lastSndWasVoice = false;
        return sndPlaySoundW(nullptr, fuSound);
    }
    if ((fuSound & SND_MEMORY) != 0) {
        return sndPlaySoundA(lpszSound, fuSound);
    }
    bool hasHangul = false;
    bool hasDigit  = false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(lpszSound); *p; ++p) {
        if (*p >= 0xB0 && *p <= 0xC8) hasHangul = true;
        if (*p >= '0' && *p <= '9') hasDigit = true;
    }
    g_lastSndWasVoice = (hasHangul && hasDigit);
    if (g_lastSndWasVoice) {
        g_lastVoiceStartTick = GetTickCount();
    }
    std::wstring wpath = ResolveAudioPathW(lpszSound);
    if (!wpath.empty()) {
        return sndPlaySoundW(wpath.c_str(), fuSound | SND_NODEFAULT);
    }
    return sndPlaySoundA(lpszSound, fuSound | SND_NODEFAULT);
}

static HMMIO WINAPI Hook_mmioOpenA(LPSTR pszFileName, LPMMIOINFO pmmioinfo, DWORD fdwOpen) {
    if (pszFileName && pszFileName[0] != '\0') {
        bool hasNonAscii = false;
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(pszFileName); *p; ++p) {
            if (*p >= 0x80) { hasNonAscii = true; break; }
        }
        if (hasNonAscii) {
            std::wstring wpath = ResolveAudioPathW(pszFileName);
            if (!wpath.empty()) {
                HMMIO h = mmioOpenW(&wpath[0], pmmioinfo, fdwOpen);
                if (h) return h;
            }
        }
    }
    return mmioOpenA(pszFileName, pmmioinfo, fdwOpen);
}

// ============================================================================
// Verified in-memory patching & IAT hooking for hergloria.exe
// ============================================================================
struct BytePatch {
    const char* name;
    DWORD va;
    size_t len;
    const BYTE* expected;
    const BYTE* replacement;
};

static bool ApplyVerifiedPatches() {
    static const BYTE exp_mciopen[] = { 0x75, 0x17 };             // 0x00452107: TMediaPlayer.CheckIfOpen
    static const BYTE rep_mciopen[] = { 0xEB, 0x17 };

    static const BYTE exp_findcd[]  = { 0x55, 0x8B, 0xEC };       // 0x00513124: FindCDDrive
    static const BYTE rep_findcd[]  = { 0x33, 0xC0, 0xC3 };

    static const BYTE exp_playbgm[] = { 0x55, 0x8B, 0xEC, 0x83, 0xC4 }; // 0x00513214: PlayBGM
    BYTE rep_playbgm[5] = { 0xE9, 0, 0, 0, 0 };
    DWORD relBgm = reinterpret_cast<DWORD>(&Trampoline_PlayBGM) - (0x00513214 + 5);
    memcpy(rep_playbgm + 1, &relBgm, 4);

    static const BYTE exp_mpause[]  = { 0x53, 0x8B, 0xD8, 0x80, 0xBB }; // 0x004527B0: TMediaPlayer.Pause
    BYTE rep_mpause[5] = { 0xE9, 0, 0, 0, 0 };
    DWORD relPause = reinterpret_cast<DWORD>(&Trampoline_MediaPause) - (0x004527B0 + 5);
    memcpy(rep_mpause + 1, &relPause, 4);

    static const BYTE exp_mresume[] = { 0x53, 0x56, 0x51, 0x8B, 0xD8 }; // 0x00452890: TMediaPlayer.Resume
    BYTE rep_mresume[5] = { 0xE9, 0, 0, 0, 0 };
    DWORD relResume = reinterpret_cast<DWORD>(&Trampoline_MediaResume) - (0x00452890 + 5);
    memcpy(rep_mresume + 1, &relResume, 4);

    static const BYTE exp_avi[]     = { 0x55, 0x8B, 0xEC };       // 0x00513528: PlayOpeningAVI
    static const BYTE rep_avi[]     = { 0xC3, 0x90, 0x90 };

    static const BYTE exp_notify[]  = { 0x53, 0x56, 0x8B };       // 0x0051368C: MediaPlayerNotify
    static const BYTE rep_notify[]  = { 0xC3, 0x90, 0x90 };

    static const BYTE exp_deact[]   = { 0x75, 0x08 };             // 0x00516A52: FormDeactivate
    static const BYTE rep_deact[]   = { 0xEB, 0x08 };

    static const BYTE exp_altkey[]  = { 0x75, 0x10 };             // 0x00516A6D: FormKeyDown VK_MENU
    static const BYTE rep_altkey[]  = { 0xEB, 0x10 };

    static const BYTE exp_nocd[]    = { 0x72, 0x4B };             // 0x00518AE3: Bypass CD-2 check
    static const BYTE rep_nocd[]    = { 0xEB, 0x4B };

    static const BYTE exp_cfgfont[] = { 0xC6, 0x43, 0x03, 0x01 }; // 0x00518B3E: Disable bitmap font
    static const BYTE rep_cfgfont[] = { 0xC6, 0x43, 0x03, 0x00 };

    static const BYTE exp_gdi_lg[]  = { 0x74, 0x37 };             // 0x00502BA4: Force GDI large
    static const BYTE rep_gdi_lg[]  = { 0xEB, 0x37 };

    static const BYTE exp_gdi_sm[]  = { 0x74, 0x37 };             // 0x00502D0C: Force GDI small
    static const BYTE rep_gdi_sm[]  = { 0xEB, 0x37 };

    static const BYTE exp_optch[]   = { 0xE8, 0xB9, 0xEE, 0xFF, 0xFF }; // 0x0050578E: call 0x0050464C
    BYTE rep_optch[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relOptCh = reinterpret_cast<DWORD>(&Trampoline_OptionMenuChoice) - (0x0050578E + 5);
    memcpy(rep_optch + 1, &relOptCh, 4);

    static const BYTE exp_optloop[] = { 0xE8, 0x42, 0xF0, 0xFF, 0xFF }; // 0x00506739: call 0x00505780
    BYTE rep_optloop[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relOptLoop = reinterpret_cast<DWORD>(&Trampoline_LoopOptionMenu) - (0x00506739 + 5);
    memcpy(rep_optloop + 1, &relOptLoop, 4);

    static const BYTE exp_loadopt[] = { 0xE8, 0x2F, 0xE5, 0xFF, 0xFF }; // 0x00505FA8: call 0x005044DC (LoadOption)
    BYTE rep_loadopt[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relLoadOpt = reinterpret_cast<DWORD>(&Trampoline_SafeLoadOption) - (0x00505FA8 + 5);
    memcpy(rep_loadopt + 1, &relLoadOpt, 4);

    // Hide the engine's pointer sprite in keyboard mode (sprite blitters' prologues)
    static const BYTE exp_sprite[]   = { 0x55, 0x8B, 0xEC, 0x83, 0xC4, 0xE8 }; // 0x0050B7A4
    BYTE rep_sprite[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
    DWORD relSprite = reinterpret_cast<DWORD>(&Trampoline_DrawSprite) - (0x0050B7A4 + 5);
    memcpy(rep_sprite + 1, &relSprite, 4);

    static const BYTE exp_spriteex[] = { 0x55, 0x8B, 0xEC, 0x83, 0xC4, 0xE4 }; // 0x0050B358
    BYTE rep_spriteex[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
    DWORD relSpriteEx = reinterpret_cast<DWORD>(&Trampoline_DrawSpriteEx) - (0x0050B358 + 5);
    memcpy(rep_spriteex + 1, &relSpriteEx, 4);

    // Mark the status/inventory modal loop so ESC can close it
    static const BYTE exp_menuloop[] = { 0xE8, 0x1A, 0x8C, 0x09, 0x00 }; // 0x0047075D: call 0x0050937C
    BYTE rep_menuloop[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relMenuLoop = reinterpret_cast<DWORD>(&Trampoline_MenuLoopCursor) - (0x0047075D + 5);
    memcpy(rep_menuloop + 1, &relMenuLoop, 4);

    // Click anywhere on a character's sprite, not only the tile under its feet
    static const BYTE exp_pick[] = { 0xE8, 0x41, 0x29, 0xFD, 0xFF }; // 0x004AC47E: call 0x0047EDC4
    BYTE rep_pick[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relPick = reinterpret_cast<DWORD>(&Trampoline_FieldPickTile) - (0x004AC47E + 5);
    memcpy(rep_pick + 1, &relPick, 4);

    // Record character sprites drawn by the field render loop (0x004804C0 call sites)
    static const DWORD drawCharSites[] = { 0x0048D8E2, 0x0048DA34, 0x0048E233, 0x0048E385, 0x0048E46F };
    BYTE exp_drawch[5][5], rep_drawch[5][5];
    for (int i = 0; i < 5; ++i) {
        DWORD a = drawCharSites[i];
        DWORD relOrig = 0x004804C0 - (a + 5);
        DWORD relNew  = reinterpret_cast<DWORD>(&Trampoline_DrawCharacter) - (a + 5);
        exp_drawch[i][0] = rep_drawch[i][0] = 0xE8;
        memcpy(exp_drawch[i] + 1, &relOrig, 4);
        memcpy(rep_drawch[i] + 1, &relNew, 4);
    }

    static const BYTE exp_snap[] = { 0xE8, 0xDB, 0x08, 0xFD, 0xFF }; // 0x004AC618: call 0x0047CEF8
    BYTE rep_snap[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relSnap = reinterpret_cast<DWORD>(&Trampoline_ClickSnapGate) - (0x004AC618 + 5);
    memcpy(rep_snap + 1, &relSnap, 4);

    static const BYTE exp_bump[] = { 0xE8, 0x3A, 0xF7, 0xFC, 0xFF }; // 0x004ADA05: call 0x0047D144
    BYTE rep_bump[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relBump = reinterpret_cast<DWORD>(&Trampoline_StepBumpGate) - (0x004ADA05 + 5);
    memcpy(rep_bump + 1, &relBump, 4);

    // Center-align all TMenu items (0x005030F7: call 0x00502B78)
    static const BYTE exp_menuc[] = { 0xE8, 0x7C, 0xFA, 0xFF, 0xFF };
    BYTE rep_menuc[5] = { 0xE8, 0, 0, 0, 0 };
    DWORD relMenuC = reinterpret_cast<DWORD>(&Trampoline_MenuDrawCentered) - (0x005030F7 + 5);
    memcpy(rep_menuc + 1, &relMenuC, 4);

    const BytePatch patches[] = {
        { "Compat_SkipMciCheckOpen", 0x00452107, sizeof(exp_mciopen), exp_mciopen, rep_mciopen },
        { "NoCD_BgmOptionPause",     0x004527B0, sizeof(exp_mpause),  exp_mpause,  rep_mpause  },
        { "NoCD_BgmOptionResume",    0x00452890, sizeof(exp_mresume), exp_mresume, rep_mresume },
        { "NoCD_DisableDriveScan",   0x00513124, sizeof(exp_findcd),  exp_findcd,  rep_findcd  },
        { "NoCD_HookLocalPlayBGM",   0x00513214, sizeof(exp_playbgm), exp_playbgm, rep_playbgm },
        { "Compat_SkipIndeoAVI",     0x00513528, sizeof(exp_avi),     exp_avi,     rep_avi     },
        { "NoCD_SkipMciNotify",      0x0051368C, sizeof(exp_notify),  exp_notify,  rep_notify  },
        { "Compat_NoDeactTerminate", 0x00516A52, sizeof(exp_deact),   exp_deact,   rep_deact   },
        { "Compat_NoAltKeyAbort",    0x00516A6D, sizeof(exp_altkey),  exp_altkey,  rep_altkey  },
        { "NoCD_BypassCD2Check",     0x00518AE3, sizeof(exp_nocd),    exp_nocd,    rep_nocd    },
        { "Font_DisableBitmapCfg",   0x00518B3E, sizeof(exp_cfgfont), exp_cfgfont, rep_cfgfont },
        { "Font_ForceGDI_Large",     0x00502BA4, sizeof(exp_gdi_lg),  exp_gdi_lg,  rep_gdi_lg  },
        { "Font_ForceGDI_Small",     0x00502D0C, sizeof(exp_gdi_sm),  exp_gdi_sm,  rep_gdi_sm  },
        { "UX_MenuCenterItems",      0x005030F7, sizeof(exp_menuc),   exp_menuc,   rep_menuc   },
        { "UX_OptionMenuCapture",    0x0050578E, sizeof(exp_optch),   exp_optch,   rep_optch   },
        { "Compat_SafeLoadOption",   0x00505FA8, sizeof(exp_loadopt), exp_loadopt, rep_loadopt },
        { "UX_OptionMenuStayLoop",   0x00506739, sizeof(exp_optloop), exp_optloop, rep_optloop },
        { "UX_HidePointerSprite",    0x0050B7A4, sizeof(exp_sprite),   exp_sprite,   rep_sprite   },
        { "UX_HidePointerSpriteEx",  0x0050B358, sizeof(exp_spriteex), exp_spriteex, rep_spriteex },
        { "UX_EscClosesStatus",      0x0047075D, sizeof(exp_menuloop), exp_menuloop, rep_menuloop },
        { "UX_ClickCharacterBody",   0x004AC47E, sizeof(exp_pick),     exp_pick,     rep_pick     },
        { "UX_ClickNoSnapOnMiss",    0x004AC618, sizeof(exp_snap),     exp_snap,     rep_snap     },
        { "UX_ClickNoBumpOnMiss",    0x004ADA05, sizeof(exp_bump),     exp_bump,     rep_bump     },
        { "UX_TrackCharSprite1",     0x0048D8E2, 5, exp_drawch[0], rep_drawch[0] },
        { "UX_TrackCharSprite2",     0x0048DA34, 5, exp_drawch[1], rep_drawch[1] },
        { "UX_TrackCharSprite3",     0x0048E233, 5, exp_drawch[2], rep_drawch[2] },
        { "UX_TrackCharSprite4",     0x0048E385, 5, exp_drawch[3], rep_drawch[3] },
        { "UX_TrackCharSprite5",     0x0048E46F, 5, exp_drawch[4], rep_drawch[4] },
    };

    for (const auto& p : patches) {
        const BYTE* addr = reinterpret_cast<const BYTE*>(p.va);
        if (memcmp(addr, p.expected, p.len) != 0) {
            LogMsg("[SKIP] Byte mismatch at 0x%08lX (%s)", p.va, p.name);
            return false;
        }
    }

    for (const auto& p : patches) {
        BYTE* addr = reinterpret_cast<BYTE*>(p.va);
        DWORD oldProt = 0;
        if (VirtualProtect(addr, p.len, PAGE_EXECUTE_READWRITE, &oldProt)) {
            memcpy(addr, p.replacement, p.len);
            VirtualProtect(addr, p.len, oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), addr, p.len);
            LogMsg("[OK] Applied patch %s at 0x%08lX", p.name, p.va);
        } else {
            LogMsg("[ERR] VirtualProtect failed at 0x%08lX (%s)", p.va, p.name);
            return false;
        }
    }
    return true;
}

static bool PatchIATSlot(DWORD iatVa, void* hookFunc) {
    DWORD* slot = reinterpret_cast<DWORD*>(iatVa);
    DWORD oldProt = 0;
    if (!VirtualProtect(slot, sizeof(DWORD), PAGE_READWRITE, &oldProt)) return false;
    *slot = reinterpret_cast<DWORD>(hookFunc);
    VirtualProtect(slot, sizeof(DWORD), oldProt, &oldProt);
    return true;
}

static void InitGloriaHook() {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    const wchar_t* slash = wcsrchr(exePath, L'\\');
    const wchar_t* baseName = slash ? (slash + 1) : exePath;
    if (_wcsicmp(baseName, L"hergloria.exe") != 0) return;

    if (slash) {
        size_t dirLen = static_cast<size_t>(slash - exePath);
        if (dirLen < MAX_PATH) {
            wcsncpy_s(g_exeDir, exePath, dirLen);
            g_exeDir[dirLen] = L'\0';
        }
    }

    g_mainThreadId = GetCurrentThreadId();
    OpenLog();
    // The engine opens data\*, savedata/* and *.sm with relative paths and never creates
    // savedata\ itself: launching from a shortcut with another "Start in" folder, or with
    // savedata\ missing, breaks loading/saving. Pin the working directory to the exe folder.
    if (g_exeDir[0]) {
        SetCurrentDirectoryW(g_exeDir);
        wchar_t saveDir[MAX_PATH] = {};
        swprintf_s(saveDir, L"%s\\savedata", g_exeDir);
        CreateDirectoryW(saveDir, nullptr);
    }
    LogMsg("gloria_hook loaded into hergloria.exe");
    LoadCustomFont();
    LoadUiDictionary();

    if (!ApplyVerifiedPatches()) {
        LogMsg("Aborting IAT hooks because executable verification failed.");
        return;
    }

    struct IatSlot { const char* name; DWORD va; void* hook; };
    const IatSlot hooks[] = {
        { "gdi32!CreateFontIndirectA",   0x00644498, reinterpret_cast<void*>(&Hook_CreateFontIndirectA)   },
        { "gdi32!ExtTextOutA",           0x00644470, reinterpret_cast<void*>(&Hook_ExtTextOutA)           },
        { "gdi32!GetTextExtentPoint32A", 0x00644428, reinterpret_cast<void*>(&Hook_GetTextExtentPoint32A) },
        { "gdi32!GetTextExtentPointA",   0x00644424, reinterpret_cast<void*>(&Hook_GetTextExtentPointA)   },
        { "user32!DrawTextA",            0x006446F8, reinterpret_cast<void*>(&Hook_DrawTextA)             },
        { "user32!MessageBoxA#1",        0x00644224, reinterpret_cast<void*>(&Hook_MessageBoxA)           },
        { "user32!MessageBoxA#2",        0x006445A0, reinterpret_cast<void*>(&Hook_MessageBoxA)           },
        { "user32!GetCursorPos",         0x006446A4, reinterpret_cast<void*>(&Hook_GetCursorPos)          },
        { "user32!SetCursorPos",         0x00644540, reinterpret_cast<void*>(&Hook_SetCursorPos)          },
        { "user32!PeekMessageA",         0x00644590, reinterpret_cast<void*>(&Hook_PeekMessageA)          },
        { "user32!GetAsyncKeyState",     0x006446C0, reinterpret_cast<void*>(&Hook_GetAsyncKeyState)      },
        { "kernel32!Sleep",              0x006442A4, reinterpret_cast<void*>(&Hook_Sleep)                 },
        { "winmm!sndPlaySoundA",         0x006447EC, reinterpret_cast<void*>(&Hook_sndPlaySoundA)         },
        { "winmm!mciSendCommandA",       0x006447F0, reinterpret_cast<void*>(&Hook_mciSendCommandA)       },
    };
    for (const auto& h : hooks) {
        bool ok = PatchIATSlot(h.va, h.hook);
        LogMsg("[%s] IAT slot 0x%08lX (%s)", ok ? "OK" : "ERR", h.va, h.name);
    }

    // Hook SMSound.dll!mmioOpenA (IAT RVA 0x0004365C) so Korean CP949 WAV filenames work on any OS locale
    HMODULE hSm = GetModuleHandleA("SMSound.dll");
    if (hSm) {
        // Only patch when the slot really holds winmm!mmioOpenA (guards against other SMSound.dll builds)
        DWORD smIatVa = reinterpret_cast<DWORD>(hSm) + 0x0004365C;
        HMODULE hWinmm = GetModuleHandleA("winmm.dll");
        FARPROC realMmio = hWinmm ? GetProcAddress(hWinmm, "mmioOpenA") : nullptr;
        MEMORY_BASIC_INFORMATION mbi = {};
        bool readable = VirtualQuery(reinterpret_cast<LPCVOID>(smIatVa), &mbi, sizeof(mbi)) == sizeof(mbi) &&
                        mbi.State == MEM_COMMIT && mbi.AllocationBase == hSm;
        // Known build: SMSound.dll is 304,640 bytes (manifest/inputs.json). Compatibility shims may
        // redirect the slot, so accept either the exact winmm pointer or the verified file size.
        bool knownBuild = false;
        wchar_t smPath[MAX_PATH] = {};
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (GetModuleFileNameW(hSm, smPath, MAX_PATH) &&
            GetFileAttributesExW(smPath, GetFileExInfoStandard, &fad)) {
            knownBuild = (fad.nFileSizeHigh == 0 && fad.nFileSizeLow == 304640);
        }
        if (readable && ((realMmio && *reinterpret_cast<FARPROC*>(smIatVa) == realMmio) || knownBuild)) {
            bool okSm = PatchIATSlot(smIatVa, reinterpret_cast<void*>(&Hook_mmioOpenA));
            LogMsg("[%s] SMSound.dll!mmioOpenA IAT slot 0x%08lX", okSm ? "OK" : "ERR", smIatVa);
        } else {
            LogMsg("[SKIP] SMSound.dll IAT slot 0x%08lX does not hold mmioOpenA (unsupported SMSound.dll?)", smIatVa);
        }
    } else {
        LogMsg("[SKIP] SMSound.dll not loaded at init; Korean voice filenames rely on fix_wav_filenames.ps1");
    }
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
        InitGloriaHook();
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        if (lpReserved != nullptr) {
            // Process is terminating: other threads are gone and the OS reclaims MCI/font resources.
            // Calling into MCI here (under the loader lock) can deadlock and leave a zombie process.
            if (g_log) { fclose(g_log); g_log = nullptr; }
            return TRUE;
        }
        if (g_currentBgmTrack > 0) {
            mciSendStringW(L"close gloria_bgm", nullptr, 0, nullptr);
        }
        if (g_hasCustomFont && g_fontPath[0] != L'\0') {
            RemoveFontResourceExW(g_fontPath, FR_PRIVATE, nullptr);
            g_hasCustomFont = false;
        }
        if (g_log) {
            fclose(g_log);
            g_log = nullptr;
        }
    }
    return TRUE;
}
