#include "PopupWindow.h"
#include <cstdio>
#include <cstdlib>
#include <string>

// Checks the popup renderer without needing the app, a player or a GPU.
//   PopupWindowTests                 run the checks
//   PopupWindowTests --fonts         also check every installed font by file size
//   PopupWindowTests --bmp <prefix>  write each sample popup over a mid-grey
//                                    backdrop, to look at

static void Require(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}

static int Alpha(uint32_t p) { return p >> 24; }
static int Red(uint32_t p) { return (p >> 16) & 0xFF; }
static int Green(uint32_t p) { return (p >> 8) & 0xFF; }
static int Blue(uint32_t p) { return p & 0xFF; }

static const char kSegoe[] = "C:\\Windows\\Fonts\\segoeui.ttf";

static PopupContent Volume(float level, const wchar_t* text = L"spotify: 42%") {
    PopupContent c;
    c.lines = { { text, RGB(255, 255, 255), true } };
    c.bar = level;
    c.barColor = { 0.4f, 0.6f, 1.0f, 1.0f };
    c.fontPath = kSegoe;
    return c;
}

static PopupContent Track(const wchar_t* title) {
    PopupContent c;
    c.lines = { { L"Now Playing:", RGB(102, 255, 102) }, { title, RGB(255, 255, 255), true, 8 } };
    c.fontPath = kSegoe;
    return c;
}

static PopupContent Notice() {
    PopupContent c;
    c.anchor = PopupContent::Anchor::TopCenter;
    c.offsetY = 40;
    c.padX = 18;
    c.padY = 14;
    c.backgroundAlpha = 0.88f;
    c.lines = { { L"Audio at 192 kHz", RGB(115, 217, 255) }, { L"Back in 6 h 0 min", RGB(115, 217, 255) } };
    c.fontPath = kSegoe;
    return c;
}

// UpdateLayeredWindow wants premultiplied pixels: no channel above its alpha.
static void RequirePremultiplied(const PopupCanvas& canvas, const char* what) {
    for (int y = 0; y < canvas.Size().cy; ++y) {
        for (int x = 0; x < canvas.Size().cx; ++x) {
            const uint32_t p = canvas.Pixel(x, y);
            Require(Red(p) <= Alpha(p) && Green(p) <= Alpha(p) && Blue(p) <= Alpha(p), what);
        }
    }
}

static bool HasText(const PopupCanvas& canvas, int top, int bottom) {
    for (int y = top; y < bottom; ++y)
        for (int x = 12; x < canvas.Size().cx - 12; ++x)
            if (Green(canvas.Pixel(x, y)) > 150) return true;
    return false;
}

static bool SamePixels(const PopupCanvas& a, const PopupCanvas& b) {
    if (a.Size().cx != b.Size().cx || a.Size().cy != b.Size().cy) return false;
    for (int y = 0; y < a.Size().cy; ++y)
        for (int x = 0; x < a.Size().cx; ++x)
            if (a.Pixel(x, y) != b.Pixel(x, y)) return false;
    return true;
}

static void TestLayout() {
    PopupCanvas canvas;
    Require(canvas.Draw(Volume(0.42f), 2000), "volume popup draws");
    // 12 padding + 26 text + 8 gap + 8 bar + 12 padding; as wide as the bar.
    Require(canvas.Size().cy == 66, "volume popup height");
    Require(canvas.Size().cx == 230, "volume popup width");
    RequirePremultiplied(canvas, "volume popup is premultiplied");
    Require(HasText(canvas, 12, 38), "volume popup has text");

    Require(Alpha(canvas.Pixel(0, 0)) == 0 && Alpha(canvas.Pixel(229, 65)) == 0, "corners are transparent");
    Require(Alpha(canvas.Pixel(5, 30)) == 217, "background is 85% opaque");

    Require(canvas.Draw(Track(L"Artist - Title"), 2000), "track popup draws");
    Require(canvas.Size().cy == 12 + 20 + 8 + 26 + 12, "track popup height");
    RequirePremultiplied(canvas, "track popup is premultiplied");

    Require(canvas.Draw(Notice(), 2000), "notice draws");
    Require(canvas.Size().cy == 14 + 20 + 20 + 14, "notice height");
    Require(HasText(canvas, 14, 34) && HasText(canvas, 34, 54), "notice has both lines");
}

static void TestBar() {
    PopupCanvas canvas;
    auto filledWidth = [&](float level) {
        Require(canvas.Draw(Volume(level), 2000), "bar popup draws");
        int n = 0;
        for (int x = 15; x < 215; ++x) n += Blue(canvas.Pixel(x, 50)) == 255;
        return n;
    };
    Require(filledWidth(0.0f) == 0, "empty bar");
    Require(filledWidth(0.5f) == 100, "half bar");
    Require(filledWidth(1.0f) == 200, "full bar");
    Require(filledWidth(7.0f) == 200, "bar is clamped");
}

static void TestLimitsAndReuse() {
    PopupCanvas canvas;
    const std::wstring longTitle(600, L'W');
    Require(canvas.Draw(Track(longTitle.c_str()), 800), "long title draws");
    Require(canvas.Size().cx == 800, "long title is cut to the limit");
    for (int y = 40; y < 66; ++y)
        Require(Green(canvas.Pixel(799 - 7, y)) < 60, "long title stays out of the padding");

    // A smaller popup drawn after a bigger one must not show leftovers of it.
    Require(canvas.Draw(Volume(0.42f), 2000), "reuse draws");
    PopupCanvas fresh;
    Require(fresh.Draw(Volume(0.42f), 2000), "fresh draws");
    Require(SamePixels(canvas, fresh), "reuse leaves nothing behind");

    PopupContent odd = Volume(0.5f, L"");
    odd.sizeNormal = -5;
    odd.sizeLarge = 100000;
    odd.fontPath = "C:\\no\\such\\font.ttf";
    Require(canvas.Draw(odd, 2000), "hand-edited sizes, a missing font and empty text still draw");
    Require(canvas.Draw(Volume(0.5f), -50), "a nonsensical width limit still draws");

    canvas.Release();
    Require(canvas.Draw(Volume(0.42f), 2000), "draws again after Release");
}

// GDI answers an unknown family with Arial; the popups must use Segoe UI, like
// the settings menu does.
static void TestFontFallback() {
    PopupCanvas expected, actual;
    Require(expected.Draw(Volume(0.42f), 2000), "Segoe UI draws");
    for (const char* path : { "", "C:\\no\\such\\font.ttf", "C:\\Windows\\Fonts\\SegUIVar.ttf" }) {
        PopupContent c = Volume(0.42f);
        c.fontPath = path;
        Require(actual.Draw(c, 2000) && SamePixels(actual, expected), "unusable font falls back to Segoe UI");
    }
    PopupContent arial = Volume(0.42f);
    arial.fontPath = "C:\\Windows\\Fonts\\arial.ttf";
    Require(actual.Draw(arial, 2000) && !SamePixels(actual, expected), "a usable font is used");
}

static void TestFontFile() {
    LOGFONTW lf = {};
    Require(LogFontFromFile(kSegoe, lf), "Segoe UI is read");
    Require(!wcscmp(lf.lfFaceName, L"Segoe UI") && lf.lfWeight == 400 && !lf.lfItalic, "Segoe UI face");
    Require(LogFontFromFile("C:\\Windows\\Fonts\\segoeuiz.ttf", lf), "Segoe UI Bold Italic is read");
    Require(!wcscmp(lf.lfFaceName, L"Segoe UI") && lf.lfWeight == 700 && lf.lfItalic, "Segoe UI Bold Italic face");
    Require(!LogFontFromFile("", lf) && !LogFontFromFile("C:\\Windows\\win.ini", lf), "non-fonts are refused");
}

static void TestWindow() {
    PopupCanvas canvas;
    PopupWindow window;
    PopupContent c = Volume(0.42f);
    c.offsetX = 5;
    c.offsetY = 55;
    Require(window.Show(canvas, c) && window.IsVisible(), "window shows");
    HWND hwnd = FindWindowW(L"SmartMixerPopup", nullptr);
    DWORD pid = 0;
    // The installed app may have popups of its own; find ours.
    while (hwnd && (GetWindowThreadProcessId(hwnd, &pid), pid != GetCurrentProcessId()))
        hwnd = FindWindowExW(nullptr, hwnd, L"SmartMixerPopup", nullptr);
    Require(hwnd != nullptr, "window exists");
    RECT rc = {};
    GetWindowRect(hwnd, &rc);
    Require(rc.right == GetSystemMetrics(SM_CXSCREEN) - 5 && rc.bottom == GetSystemMetrics(SM_CYSCREEN) - 55 &&
            rc.right - rc.left == 230 && rc.bottom - rc.top == 66, "window sits at the bottom right");
    Require(GetForegroundWindow() != hwnd, "window does not take the focus");

    c.offsetX = 100;
    Require(window.Show(canvas, c), "window moves");
    GetWindowRect(hwnd, &rc);
    Require(rc.right == GetSystemMetrics(SM_CXSCREEN) - 100, "window follows its offset");
    window.Hide();
    Require(!window.IsVisible() && !IsWindowVisible(hwnd), "window hides");
    Require(window.Show(canvas, c) && IsWindowVisible(hwnd), "window comes back");
    window.Destroy();
    Require(!IsWindow(hwnd), "window is destroyed");
}

// Every .ttf/.otf the settings menu offers must end up as that very face.
static void ReportFonts() {
    HDC dc = CreateCompatibleDC(nullptr);
    int total = 0, unread = 0, wrong = 0;
    for (HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) {
        HKEY key;
        if (RegOpenKeyExA(root, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0, KEY_READ, &key)) continue;
        for (DWORD i = 0;; ++i) {
            char name[512], data[1024];
            DWORD nameSize = sizeof(name), dataSize = sizeof(data);
            if (RegEnumValueA(key, i, name, &nameSize, nullptr, nullptr, (BYTE*)data, &dataSize)) break;
            std::string path = data;
            for (char& c : path) c = (char)tolower((unsigned char)c);
            if (path.find(".ttf") == std::string::npos && path.find(".otf") == std::string::npos) continue;
            if (path.find('\\') == std::string::npos) path = "C:\\Windows\\Fonts\\" + path;
            ++total;
            LOGFONTW lf = {};
            if (!LogFontFromFile(path, lf)) {
                ++unread;
                std::printf("unread: %s (%s)\n", name, path.c_str());
                continue;
            }
            lf.lfHeight = 26;
            lf.lfCharSet = DEFAULT_CHARSET;
            HFONT font = CreateFontIndirectW(&lf);
            HGDIOBJ old = SelectObject(dc, font);
            WIN32_FILE_ATTRIBUTE_DATA file = {};
            GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &file);
            const DWORD got = GetFontData(dc, 0, 0, nullptr, 0);
            if (got != file.nFileSizeLow) {
                wchar_t face[LF_FACESIZE] = L"";
                GetTextFaceW(dc, LF_FACESIZE, face);
                ++wrong;
                std::printf("other file: %s wants '%ls' %ld%s, got '%ls'\n", name, lf.lfFaceName, lf.lfWeight,
                            lf.lfItalic ? " italic" : "", face);
            }
            SelectObject(dc, old);
            DeleteObject(font);
        }
        RegCloseKey(key);
    }
    DeleteDC(dc);
    std::printf("fonts: %d, unread %d, other file %d\n", total, unread, wrong);
}

static void WriteBmp(const std::string& path, const PopupContent& content) {
    PopupCanvas canvas;
    Require(canvas.Draw(content, 1000), "sample draws");
    const int margin = 20, w = canvas.Size().cx + 2 * margin, h = canvas.Size().cy + 2 * margin;
    std::vector<uint32_t> out((size_t)w * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int back = 70 + 90 * x / w; // a gradient, so translucency is visible
            const int px = x - margin, py = y - margin;
            const bool in = px >= 0 && py >= 0 && px < canvas.Size().cx && py < canvas.Size().cy;
            const uint32_t p = in ? canvas.Pixel(px, py) : 0;
            auto mix = [&](int c) { return (uint32_t)(c + back * (255 - Alpha(p)) / 255); };
            out[(size_t)y * w + x] = mix(Red(p)) << 16 | mix(Green(p)) << 8 | mix(Blue(p));
        }
    }
    BITMAPFILEHEADER fh = { 0x4D42, 0, 0, 0, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) };
    BITMAPINFOHEADER ih = { sizeof(ih), w, -h, 1, 32, BI_RGB };
    fh.bfSize = fh.bfOffBits + (DWORD)(out.size() * 4);
    FILE* f = nullptr;
    Require(fopen_s(&f, path.c_str(), "wb") == 0 && f, "sample file opens");
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(out.data(), 4, out.size(), f);
    fclose(f);
}

int main(int argc, char** argv) {
    TestFontFile();
    TestFontFallback();
    TestLayout();
    TestBar();
    TestLimitsAndReuse();
    TestWindow();
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--fonts") {
            ReportFonts();
        } else if (arg == "--bmp" && i + 1 < argc) {
            const std::string prefix = argv[++i];
            PopupContent muted = Volume(-1.0f, L"spotify: MUTED");
            muted.lines[0].color = RGB(255, 77, 77);
            WriteBmp(prefix + "volume.bmp", Volume(0.42f));
            WriteBmp(prefix + "track.bmp", Track(L"\x041A\x0438\x043D\x043E - \x0413\x0440\x0443\x043F\x043F\x0430 \x043A\x0440\x043E\x0432\x0438 / \x5B87\x591A\x7530\x30D2\x30AB\x30EB"));
            WriteBmp(prefix + "muted.bmp", muted);
            WriteBmp(prefix + "notice.bmp", Notice());
        }
    }
    std::puts("PopupWindow tests passed");
    return 0;
}
