/* SPDX-License-Identifier: GPL-3.0-only
 * Arcade Launcher's look: see arcade_look.h */
#include "arcade_look.h"
#include "neoui.h"
#include "imgui_internal.h"   /* ShadeVertsLinearColorGradientKeepAlpha */

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <strings.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <wincodec.h>
#include <shobjidl.h>
#include <urlmon.h>
#endif

namespace arcade {

static ImFont *g_regular = nullptr, *g_semibold = nullptr;

static bool there(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }

void load_fonts()
{
    ImGuiIO &io = ImGui::GetIO();
    std::string dir = "C:/Windows/Fonts";
    if (const char *w = getenv("WINDIR")) dir = std::string(w) + "/Fonts";
    const std::string reg = dir + "/segoeui.ttf", semi = dir + "/seguisb.ttf", bold = dir + "/segoeuib.ttf";
    if (there(reg)) g_regular = io.Fonts->AddFontFromFileTTF(reg.c_str(), 18.0f);
    if (there(semi)) g_semibold = io.Fonts->AddFontFromFileTTF(semi.c_str(), 18.0f);
    else if (there(bold)) g_semibold = io.Fonts->AddFontFromFileTTF(bold.c_str(), 18.0f);
    if (!g_regular) g_regular = neoui::font();
    if (!g_semibold) g_semibold = g_regular;
}
ImFont *regular() { return g_regular ? g_regular : neoui::font(); }
ImFont *semibold() { return g_semibold ? g_semibold : regular(); }

float scale(ImVec2 window, int text_size)
{
    static const float more[] = { 1.0f, 1.12f, 1.28f };   /* (a step bigger than at first: the user asked) */
    float s = std::min(window.x / 1180.0f, window.y / 700.0f);
    return std::clamp(s, 0.8f, 3.0f) * more[std::clamp(text_size, 0, 2)];
}

float text_w(ImFont *f, float size, const std::string &t)
{
    return f->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str(), t.c_str() + t.size()).x;
}
float text_h(ImFont *f, float size) { return f->CalcTextSizeA(size, FLT_MAX, 0.0f, "Ag").y; }

std::string fit_end(ImFont *f, float size, const std::string &t, float max_w)
{
    if (max_w <= 0) return "";
    if (text_w(f, size, t) <= max_w) return t;
    std::string s = t;
    while (!s.empty()) {
        s.pop_back();
        while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();   /* whole UTF-8 characters */
        if (text_w(f, size, s + "...") <= max_w) return s + "...";
    }
    return "";
}
std::string fit_start(ImFont *f, float size, const std::string &t, float max_w)
{
    if (max_w <= 0) return "";
    if (text_w(f, size, t) <= max_w) return t;
    size_t i = 0;
    while (i < t.size()) {
        i++;
        while (i < t.size() && ((unsigned char)t[i] & 0xC0) == 0x80) i++;
        std::string s = "..." + t.substr(i);
        if (text_w(f, size, s) <= max_w) return s;
    }
    return "";
}

void text(ImDrawList *dl, ImFont *f, float size, float x, float y, ImU32 col, const std::string &t)
{
    dl->AddText(f, size, ImVec2(std::floor(x), std::floor(y)), col, t.c_str(), t.c_str() + t.size());
}

std::string nice(const std::string &label)
{
    bool has_lower = false, has_upper = false;
    for (unsigned char c : label) { has_lower |= islower(c) != 0; has_upper |= isupper(c) != 0; }
    if (has_lower || !has_upper) return label;
    if (label.find('/') != std::string::npos || label.find('\\') != std::string::npos || label.find('_') != std::string::npos)
        return label;
    if (label.find(' ') == std::string::npos && label.find('-') != std::string::npos) return label;   /* a code */
    static const std::map<std::string, std::string> names = {
        { "CPS", "CPS" }, { "CD", "CD" }, { "MVS", "MVS" }, { "AES", "AES" }, { "USA", "USA" }, { "VRR", "VRR" },
        { "CRT", "CRT" }, { "UDP", "UDP" }, { "LAN", "LAN" }, { "ID", "ID" }, { "PC", "PC" }, { "ROM", "ROM" },
        { "ROMS", "ROMs" }, { "BIOS", "BIOS" }, { "DIP", "DIP" }, { "DIPS", "DIPs" }, { "HZ", "Hz" }, { "FPS", "FPS" },
        { "OK", "OK" }, { "NEO", "Neo" }, { "GEO", "Geo" }, { "CAPCOM", "Capcom" }, { "JAPAN", "Japan" },
        { "EUROPE", "Europe" }, { "UPNP", "UPnP" }, { "WINDOWS", "Windows" }, { "ESC", "Esc" }, { "ENTER", "Enter" },
        { "TAB", "Tab" }, { "LB", "LB" }, { "RB", "RB" }, { "LT", "LT" }, { "RT", "RT" }, { "SEL", "Select" },
        { "I", "I" }, { "II", "II" }, { "III", "III" }, { "P1", "P1" }, { "P2", "P2" }, { "X", "X" }, { "Y", "Y" },
        { "A", "A" }, { "B", "B" }, { "F1", "F1" }, { "F2", "F2" }, { "VSYNC", "vsync" },
    };
    std::string out;
    bool sentence = true;
    size_t i = 0;
    while (i < label.size()) {
        unsigned char c = (unsigned char)label[i];
        if (!isalnum(c)) {
            out += (char)c;
            if (c == '.' || c == ':' || c == '?' || c == '!') sentence = true;
            i++;
            continue;
        }
        size_t j = i;
        while (j < label.size() && isalnum((unsigned char)label[j])) j++;
        std::string word = label.substr(i, j - i);
        auto it = names.find(word);
        bool single_letter_key = word.size() == 1 && j < label.size() && label[j] == ':';   /* "A:OK" */
        if (it != names.end() && (word.size() > 1 || single_letter_key || word == "I")) out += it->second;
        else {
            for (auto &ch : word) ch = (char)tolower((unsigned char)ch);
            if (sentence) word[0] = (char)toupper((unsigned char)word[0]);
            out += word;
        }
        sentence = false;
        i = j;
    }
    return out;
}

bool over(ImVec2 a, ImVec2 b)
{
    ImVec2 m = ImGui::GetIO().MousePos;
    return m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y;
}
bool clicked(ImVec2 a, ImVec2 b) { return ImGui::GetIO().MouseClicked[0] && over(a, b); }

ImU32 BG, BG_TOP, BAR, SURFACE, SURFACE_HI, TEXT, SECOND, THIRD, LINE, CONTROL, CONTROL_HOVER, CONTROL_ACTIVE,
      ACCENT, ACCENT_HOVER, ON_ACCENT, ACCENT_SOFT, HOT1, HOT2, DANGER, SUCCESS, WARN, ROW_LINE, FIELD, DISABLED;
static bool g_light = false;
bool light_theme() { return g_light; }
void set_theme(bool light)
{
    g_light = light;
    HOT1 = IM_COL32(255, 107, 94, 255);
    ON_ACCENT = IM_COL32(40, 14, 10, 255);
    if (!light) {
        BG = IM_COL32(10, 9, 21, 255); BG_TOP = IM_COL32(26, 20, 58, 255); BAR = IM_COL32(15, 13, 34, 255);
        SURFACE = IM_COL32(27, 24, 56, 255); SURFACE_HI = IM_COL32(38, 34, 78, 255);
        TEXT = IM_COL32(244, 242, 255, 255); SECOND = IM_COL32(178, 173, 214, 255); THIRD = IM_COL32(122, 117, 164, 255);
        LINE = IM_COL32(52, 47, 100, 255); CONTROL = IM_COL32(36, 32, 76, 255); CONTROL_HOVER = IM_COL32(48, 43, 98, 255);
        CONTROL_ACTIVE = IM_COL32(60, 54, 120, 255); ACCENT = IM_COL32(92, 225, 230, 255); ACCENT_HOVER = IM_COL32(150, 240, 243, 255);
        ACCENT_SOFT = IM_COL32(92, 225, 230, 46); HOT2 = IM_COL32(255, 183, 77, 255);
        DANGER = IM_COL32(255, 107, 122, 255); SUCCESS = IM_COL32(110, 231, 160, 255); WARN = IM_COL32(255, 200, 87, 255);
        ROW_LINE = IM_COL32(40, 36, 82, 255); FIELD = IM_COL32(20, 18, 44, 255); DISABLED = DISABLED;
    } else {
        BG = IM_COL32(243, 241, 250, 255); BG_TOP = IM_COL32(226, 221, 248, 255); BAR = IM_COL32(255, 255, 255, 255);
        SURFACE = IM_COL32(255, 255, 255, 255); SURFACE_HI = IM_COL32(244, 241, 255, 255);
        TEXT = IM_COL32(28, 24, 58, 255); SECOND = IM_COL32(86, 80, 126, 255); THIRD = IM_COL32(130, 124, 166, 255);
        LINE = IM_COL32(216, 211, 236, 255); CONTROL = IM_COL32(236, 233, 248, 255); CONTROL_HOVER = IM_COL32(226, 222, 244, 255);
        CONTROL_ACTIVE = IM_COL32(210, 205, 236, 255); ACCENT = IM_COL32(12, 134, 156, 255); ACCENT_HOVER = IM_COL32(8, 104, 124, 255);
        ACCENT_SOFT = IM_COL32(12, 134, 156, 34); HOT2 = IM_COL32(255, 170, 60, 255);
        DANGER = IM_COL32(204, 44, 66, 255); SUCCESS = IM_COL32(20, 146, 88, 255); WARN = IM_COL32(184, 112, 0, 255);
        ROW_LINE = IM_COL32(224, 220, 240, 255); FIELD = IM_COL32(236, 233, 248, 255); DISABLED = IM_COL32(236, 234, 244, 255);
    }
}
static const bool g_theme_ready = (set_theme(false), true);

void grad_rect(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 c0, ImU32 c1, float rounding, ImDrawFlags corners, bool down)
{
    const int v0 = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, c0, rounding, corners);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, a, down ? ImVec2(a.x, b.y) : ImVec2(b.x, a.y), c0, c1);
}
void glow(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 col, float rounding, float spread)
{
    const int alpha = (int)((col >> IM_COL32_A_SHIFT) & 0xFF);
    for (int i = 4; i >= 1; i--) {
        float d = spread * i / 4;
        ImU32 c = (col & ~IM_COL32_A_MASK) | ((ImU32)(alpha / (i * 2 + 1)) << IM_COL32_A_SHIFT);
        dl->AddRectFilled(ImVec2(a.x - d, a.y - d), ImVec2(b.x + d, b.y + d), c, rounding + d);
    }
}

bool button(ImDrawList *dl, ImVec2 a, ImVec2 b, const std::string &label, ButtonKind kind, float s, bool enabled)
{
    bool hot = enabled && over(a, b);
    float h = b.y - a.y, size = (h >= 44 * s ? 16.0f : 14.0f) * s, r = std::min(h / 2, 14 * s);
    ImU32 fg = TEXT;
    if (!enabled) {
        if (kind != GHOST) { dl->AddRectFilled(a, b, DISABLED, r); dl->AddRect(a, b, LINE, r, 0, 1.0f); }
        fg = THIRD;
    } else if (kind == PRIMARY) {      /* coral to amber, with a light under it */
        glow(dl, ImVec2(a.x + 6 * s, a.y + 6 * s), ImVec2(b.x - 6 * s, b.y + 2 * s), IM_COL32(255, 120, 90, hot ? 110 : 70), r, 10 * s);
        grad_rect(dl, a, b, hot ? IM_COL32(255, 128, 112, 255) : HOT1, hot ? IM_COL32(255, 200, 110, 255) : HOT2, r);
        fg = ON_ACCENT;
    } else if (kind == SECONDARY) {
        grad_rect(dl, a, b, hot ? CONTROL_ACTIVE : CONTROL_HOVER, hot ? CONTROL_HOVER : CONTROL, r, 0, true);
        dl->AddRect(a, b, hot ? ACCENT : LINE, r, 0, 1.2f * s);
    } else {
        if (hot) dl->AddRectFilled(a, b, CONTROL, r);
        fg = hot ? TEXT : SECOND;
    }
    ImFont *f = semibold();
    std::string t = fit_end(f, size, label, b.x - a.x - 16 * s);
    text(dl, f, size, a.x + (b.x - a.x - text_w(f, size, t)) / 2, a.y + (h - text_h(f, size)) / 2, fg, t);
    return hot && ImGui::GetIO().MouseClicked[0];
}

bool pill(ImDrawList *dl, ImVec2 a, float h, const std::string &label, bool active, float s, float *w)
{
    ImFont *f = active ? semibold() : regular();
    float size = 13.5f * s, tw = text_w(f, size, label), pw = tw + 28 * s;
    ImVec2 b(a.x + pw, a.y + h);
    bool hot = over(a, b);
    if (active) grad_rect(dl, a, b, HOT1, HOT2, h / 2);
    else {
        if (hot) dl->AddRectFilled(a, b, CONTROL, h / 2);
        dl->AddRect(a, b, hot ? ACCENT : LINE, h / 2, 0, 1.2f * s);
    }
    text(dl, f, size, a.x + 14 * s, a.y + (h - text_h(f, size)) / 2, active ? ON_ACCENT : hot ? TEXT : SECOND, label);
    if (w) *w = pw;
    return hot && ImGui::GetIO().MouseClicked[0];
}

void star(ImDrawList *dl, ImVec2 c, float r, ImU32 col)
{
    ImVec2 p[10];
    for (int i = 0; i < 10; i++) {
        float ang = -1.5707963f + i * 0.6283185f, rr = i % 2 ? r * 0.42f : r;
        p[i] = ImVec2(c.x + std::cos(ang) * rr, c.y + std::sin(ang) * rr);
    }
    dl->AddConcavePolyFilled(p, 10, col);
}

#ifdef _WIN32
static std::wstring wide(const char *utf8)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    std::wstring w((size_t)std::max(n, 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &w[0], n);
    return w;
}

SDL_Surface *picture_load(const char *path)
{
    size_t n = strlen(path);
    if (n > 4 && !strcasecmp(path + n - 4, ".bmp")) return SDL_LoadBMP(path);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   /* again on the same thread is fine */
    IWICImagingFactory *factory = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICFormatConverter *conv = nullptr;
    SDL_Surface *out = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void **)&factory)) &&
        SUCCEEDED(factory->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0;
        conv->GetSize(&w, &h);
        if (w && h && w <= 8192 && h <= 8192 &&
            (out = SDL_CreateRGBSurfaceWithFormat(0, (int)w, (int)h, 32, SDL_PIXELFORMAT_ARGB8888)) &&
            FAILED(conv->CopyPixels(nullptr, (UINT)out->pitch, (UINT)out->pitch * h, (BYTE *)out->pixels))) {
            SDL_FreeSurface(out);
            out = nullptr;
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    return out;
}

bool pick_folder_native(void *owner, std::string &folder)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileOpenDialog *d = nullptr;
    bool ok = false;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void **)&d))) return false;
    DWORD opt = 0;
    d->GetOptions(&opt);
    d->SetOptions(opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"Choose the folder your games are in");
    if (SUCCEEDED(d->Show((HWND)owner))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(d->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                int n = WideCharToMultiByte(CP_UTF8, 0, p, -1, nullptr, 0, nullptr, nullptr);
                std::string s((size_t)std::max(n, 1), '\0');
                WideCharToMultiByte(CP_UTF8, 0, p, -1, &s[0], n, nullptr, nullptr);
                s.resize(strlen(s.c_str()));
                for (auto &c : s) if (c == '\\') c = '/';
                while (s.size() > 3 && s.back() == '/') s.pop_back();
                folder = s;
                ok = !s.empty();
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    d->Release();
    return ok;
}
#else
SDL_Surface *picture_load(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".bmp") ? SDL_LoadBMP(path) : nullptr;
}
bool pick_folder_native(void *, std::string &) { return false; }
#endif

int fetch_png(const char *url, const char *file)
{
#ifdef _WIN32
    const std::string part = std::string(file) + ".part";
    HRESULT hr = URLDownloadToFileA(nullptr, url, part.c_str(), 0, nullptr);
    if (FAILED(hr)) { remove(part.c_str()); return hr == (HRESULT)0x800C0006L ? 0 : -1; }
    unsigned char m[8] = {};
    if (FILE *f = fopen(part.c_str(), "rb")) { if (fread(m, 1, 8, f) != 8) m[0] = 0; fclose(f); }
    if (memcmp(m, "\x89PNG\r\n\x1a\n", 8)) { remove(part.c_str()); return 0; }
    remove(file);
    return rename(part.c_str(), file) == 0 ? 1 : -1;
#else
    (void)url; (void)file;
    return -1;
#endif
}

} // namespace arcade
