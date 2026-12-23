#include "PopupWindow.h"
#include "Perf.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// Geometry and colours of the ImGui windows these popups replace, so they look
// and sit the same.
constexpr int kBarWidth = 200;
constexpr int kBarHeight = 8;
constexpr int kBarGap = 8;
constexpr int kCornerRadius = 12;
constexpr int kScreenMargin = 20; // kept free beside a popup that is cut to fit

// Straight (not premultiplied) colour, components 0..1.
struct Color { float r, g, b, a; };
constexpr Color kBackground = { 0.02f, 0.02f, 0.05f, 1.0f }; // alpha comes from the content
constexpr Color kBorder = { 0.43f, 0.43f, 0.50f, 0.50f };
constexpr Color kBarTrack = { 0.20f, 0.20f, 0.20f, 0.50f };

// Premultiplied colour: what UpdateLayeredWindow wants, and what "over" is
// simplest in.
struct Premul {
    float r = 0, g = 0, b = 0, a = 0;

    static Premul From(const Color& c, float coverage = 1.0f) {
        const float a = c.a * coverage;
        return { c.r * a, c.g * a, c.b * a, a };
    }
    Premul Under(const Premul& top) const {
        const float k = 1.0f - top.a;
        return { top.r + r * k, top.g + g * k, top.b + b * k, top.a + a * k };
    }
    uint32_t Pack() const {
        auto byte = [](float v) { return (uint32_t)(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        return byte(a) << 24 | byte(r) << 16 | byte(g) << 8 | byte(b);
    }
};

// Big-endian fields of a TrueType/OpenType file.
WORD ReadU16(const BYTE* p) { return (WORD)(p[0] << 8 | p[1]); }
DWORD ReadU32(const BYTE* p) { return (DWORD)p[0] << 24 | (DWORD)p[1] << 16 | (DWORD)p[2] << 8 | p[3]; }

bool ReadAt(HANDLE file, DWORD offset, void* buffer, DWORD size) {
    OVERLAPPED at = {};
    at.Offset = offset;
    DWORD got = 0;
    return ReadFile(file, buffer, size, &got, &at) && got == size;
}

// CreateFont never fails for an unknown family, it quietly picks another one.
bool FamilyExists(HDC dc, const wchar_t* family) {
    LOGFONTW query = {};
    query.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(query.lfFaceName, family);
    bool found = false;
    EnumFontFamiliesExW(dc, &query, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM result) {
        *(bool*)result = true;
        return 0; // one is enough
    }, (LPARAM)&found, 0);
    return found;
}

} // namespace

bool LogFontFromFile(const std::string& path, LOGFONTW& out) {
    if (path.empty()) return false;
    HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    // Only the table directory and the two tables of interest are read; the
    // file itself can be tens of megabytes.
    std::vector<BYTE> name, os2;
    BYTE header[12];
    if (ReadAt(file, 0, header, sizeof(header)) && ReadU32(header) != 0x74746366 /* 'ttcf' */) {
        const int tableCount = (std::min)((int)ReadU16(header + 4), 256);
        std::vector<BYTE> directory((size_t)tableCount * 16);
        if (tableCount > 0 && ReadAt(file, sizeof(header), directory.data(), (DWORD)directory.size())) {
            for (int i = 0; i < tableCount; ++i) {
                const BYTE* entry = &directory[(size_t)i * 16];
                const DWORD tag = ReadU32(entry), offset = ReadU32(entry + 8), size = ReadU32(entry + 12);
                std::vector<BYTE>* table = tag == 0x6E616D65 /* 'name' */ ? &name
                                         : tag == 0x4F532F32 /* 'OS/2' */ ? &os2 : nullptr;
                if (!table || size == 0 || size > (1u << 20)) continue;
                table->resize(size);
                if (!ReadAt(file, offset, table->data(), size)) table->clear();
            }
        }
    }
    CloseHandle(file);
    if (name.size() < 6) return false;

    // Name ID 1 is the family name GDI groups faces under. English is what every
    // Windows language accepts; any other language is only a fallback.
    std::wstring family;
    const size_t recordCount = ReadU16(&name[2]), strings = ReadU16(&name[4]);
    for (size_t i = 0; i < recordCount && 6 + (i + 1) * 12 <= name.size(); ++i) {
        const BYTE* record = &name[6 + i * 12];
        if (ReadU16(record) != 3 /* Windows, UTF-16BE */ || ReadU16(record + 6) != 1) continue;
        const bool english = ReadU16(record + 4) == 0x0409;
        const size_t length = ReadU16(record + 8), start = strings + ReadU16(record + 10);
        if (start + length > name.size() || (!english && !family.empty())) continue;
        family.clear();
        for (size_t k = 0; k + 1 < length; k += 2) family.push_back((wchar_t)ReadU16(&name[start + k]));
        if (english) break;
    }
    if (family.empty() || family.size() >= LF_FACESIZE) return false;

    wcscpy_s(out.lfFaceName, family.c_str());
    out.lfWeight = FW_NORMAL;
    out.lfItalic = FALSE;
    if (os2.size() >= 64) {
        out.lfWeight = std::clamp<LONG>(ReadU16(&os2[4]), 1, 1000);
        out.lfItalic = (ReadU16(&os2[62]) & 1) ? TRUE : FALSE;
    }
    return true;
}

// ---------------------------------------------------------------------------
// PopupCanvas

void PopupCanvas::ReleaseFonts() {
    if (m_dc && m_stockFont) SelectObject(m_dc, m_stockFont);
    if (m_fontNormal) DeleteObject(m_fontNormal);
    if (m_fontLarge) DeleteObject(m_fontLarge);
    m_fontNormal = m_fontLarge = nullptr;
}

void PopupCanvas::Release() {
    ReleaseFonts();
    if (m_dc && m_stockBitmap) SelectObject(m_dc, m_stockBitmap);
    if (m_bitmap) DeleteObject(m_bitmap);
    if (m_dc) DeleteDC(m_dc);
    m_dc = nullptr;
    m_stockBitmap = m_stockFont = nullptr;
    m_bitmap = nullptr;
    m_pixels = nullptr;
    m_bitmapW = m_bitmapH = 0;
    m_size = {};
}

bool PopupCanvas::EnsureFonts(const PopupContent& content) {
    // The sizes come straight from config.json, which can be edited by hand.
    const int sizeNormal = std::clamp(content.sizeNormal, 6, 200);
    const int sizeLarge = std::clamp(content.sizeLarge, 6, 200);
    if (m_fontNormal && m_fontLarge && m_fontPath == content.fontPath &&
        m_sizeNormal == sizeNormal && m_sizeLarge == sizeLarge) return true;

    ReleaseFonts();
    LOGFONTW lf = {};
    if (!LogFontFromFile(content.fontPath, lf) || !FamilyExists(m_dc, lf.lfFaceName)) {
        lf = {};
        wcscpy_s(lf.lfFaceName, L"Segoe UI");
        lf.lfWeight = FW_NORMAL;
    }
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_PRECIS;
    // Greyscale, not ClearType: the text goes onto a translucent background, so
    // there is no single coverage value per pixel for ClearType to express.
    lf.lfQuality = ANTIALIASED_QUALITY;
    // Positive = height of the whole line, which is how ImGui sizes fonts too.
    lf.lfHeight = sizeNormal;
    m_fontNormal = CreateFontIndirectW(&lf);
    lf.lfHeight = sizeLarge;
    m_fontLarge = CreateFontIndirectW(&lf);
    if (!m_fontNormal || !m_fontLarge) {
        ReleaseFonts();
        return false;
    }
    m_fontPath = content.fontPath;
    m_sizeNormal = sizeNormal;
    m_sizeLarge = sizeLarge;
    return true;
}

bool PopupCanvas::EnsureBitmap(int width, int height) {
    if (m_bitmap && width <= m_bitmapW && height <= m_bitmapH) return true;
    width = (std::max)(width, m_bitmapW);
    height = (std::max)(height, m_bitmapH);

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(m_dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap) return false;

    HGDIOBJ previous = SelectObject(m_dc, bitmap);
    if (m_bitmap) DeleteObject(m_bitmap);
    else m_stockBitmap = previous;
    m_bitmap = bitmap;
    m_pixels = (uint32_t*)pixels;
    m_bitmapW = width;
    m_bitmapH = height;
    return true;
}

bool PopupCanvas::Draw(const PopupContent& content, int maxWidth) {
    m_size = {};
    if (!m_dc) {
        m_dc = CreateCompatibleDC(nullptr);
        if (!m_dc) return false;
        m_stockFont = GetCurrentObject(m_dc, OBJ_FONT);
        SetBkMode(m_dc, TRANSPARENT);
        SetTextColor(m_dc, RGB(255, 255, 255));
    }
    if (!EnsureFonts(content)) return false;

    const bool hasBar = content.bar >= 0.0f;
    const int padX = content.padX, padY = content.padY;

    // Layout: the lines on top of each other, then the bar.
    int textWidth = 0, height = padY;
    std::vector<int> widths, tops;
    widths.reserve(content.lines.size());
    tops.reserve(content.lines.size());
    for (const PopupLine& line : content.lines) {
        SIZE extent = {};
        SelectObject(m_dc, line.large ? m_fontLarge : m_fontNormal);
        GetTextExtentPoint32W(m_dc, line.text.c_str(), (int)line.text.size(), &extent);
        widths.push_back(extent.cx);
        textWidth = (std::max)(textWidth, (int)extent.cx);
        height += line.gapAbove;
        tops.push_back(height);
        height += line.large ? m_sizeLarge : m_sizeNormal;
    }
    if (hasBar) {
        textWidth = (std::max)(textWidth, kBarWidth);
        height += kBarGap + kBarHeight;
    }
    height += padY;
    const int width = (std::min)(textWidth + 2 * padX, (std::max)(maxWidth, 2 * padX + 1));
    if (!EnsureBitmap(width, height)) return false;

    // GDI writes no alpha, so the text is drawn white on black first and that is
    // read back as coverage while the real colours are composed over it.
    for (int y = 0; y < height; ++y) memset(m_pixels + (size_t)y * m_bitmapW, 0, (size_t)width * 4);
    for (size_t i = 0; i < content.lines.size(); ++i) {
        const PopupLine& line = content.lines[i];
        if (line.text.empty()) continue;
        SelectObject(m_dc, line.large ? m_fontLarge : m_fontNormal);
        RECT rc = { padX, tops[i], width - padX, tops[i] + (line.large ? m_sizeLarge : m_sizeNormal) };
        const UINT fit = widths[i] > rc.right - rc.left ? DT_END_ELLIPSIS : DT_NOCLIP;
        DrawTextW(m_dc, line.text.c_str(), (int)line.text.size(), &rc, DT_SINGLELINE | DT_NOPREFIX | fit);
    }
    GdiFlush();

    Color backgroundColor = kBackground;
    backgroundColor.a = std::clamp(content.backgroundAlpha, 0.0f, 1.0f);
    const Premul background = Premul::From(backgroundColor);
    uint32_t shade[256]; // text coverage -> finished pixel, for the current line
    std::fill(std::begin(shade), std::end(shade), background.Pack());

    // A row belongs to the last line that starts at or above it, so a glyph that
    // hangs out of its own line still gets a colour.
    size_t next = 0;
    for (int y = 0; y < height; ++y) {
        if (next < tops.size() && (next == 0 || y >= tops[next])) {
            const COLORREF c = content.lines[next].color;
            const Color text = { GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f };
            for (int i = 0; i < 256; ++i) shade[i] = background.Under(Premul::From(text, i / 255.0f)).Pack();
            ++next;
        }
        uint32_t* row = m_pixels + (size_t)y * m_bitmapW;
        for (int x = 0; x < width; ++x) row[x] = shade[(row[x] >> 8) & 0xFF];
    }

    if (hasBar) {
        const Premul track = background.Under(Premul::From(kBarTrack));
        const Color fill = { content.barColor[0], content.barColor[1], content.barColor[2], content.barColor[3] };
        const float filled = kBarWidth * std::clamp(content.bar, 0.0f, 1.0f);
        const int top = height - padY - kBarHeight;
        const int right = (std::min)(kBarWidth, width - 2 * padX);
        for (int x = 0; x < right; ++x) {
            const float coverage = std::clamp(filled - (float)x, 0.0f, 1.0f);
            const uint32_t pixel = track.Under(Premul::From(fill, coverage)).Pack();
            for (int y = top; y < top + kBarHeight; ++y) m_pixels[(size_t)y * m_bitmapW + padX + x] = pixel;
        }
    }

    // The one-pixel border, and the anti-aliased corners. Both lie inside the
    // padding, so they never touch text or the bar.
    const uint32_t edge = background.Under(Premul::From(kBorder)).Pack();
    for (int x = 0; x < width; ++x) {
        m_pixels[x] = edge;
        m_pixels[(size_t)(height - 1) * m_bitmapW + x] = edge;
    }
    for (int y = 0; y < height; ++y) {
        m_pixels[(size_t)y * m_bitmapW] = edge;
        m_pixels[(size_t)y * m_bitmapW + width - 1] = edge;
    }
    const int radius = (std::min)({ kCornerRadius, width / 2, height / 2 });
    for (int y = 0; y < radius; ++y) {
        for (int x = 0; x < radius; ++x) {
            const float dx = (float)radius - (x + 0.5f), dy = (float)radius - (y + 0.5f);
            const float inside = (float)radius - std::sqrt(dx * dx + dy * dy); // distance to the outline
            const float outer = std::clamp(inside + 0.5f, 0.0f, 1.0f);
            const float inner = std::clamp(inside - 0.5f, 0.0f, 1.0f);
            const uint32_t pixel = Premul::From(backgroundColor, outer)
                                       .Under(Premul::From(kBorder, outer - inner)).Pack();
            uint32_t* upper = m_pixels + (size_t)y * m_bitmapW;
            uint32_t* lower = m_pixels + (size_t)(height - 1 - y) * m_bitmapW;
            upper[x] = upper[width - 1 - x] = lower[x] = lower[width - 1 - x] = pixel;
        }
    }

    m_size = { width, height };
    return true;
}

// ---------------------------------------------------------------------------
// PopupWindow

static HWND CreatePopupHwnd() {
    static const wchar_t kClassName[] = L"SmartMixerPopup";
    static const ATOM atom = [] {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClassName;
        return RegisterClassExW(&wc);
    }();
    if (!atom) return nullptr;
    // Click-through, never activated, not in the taskbar or Alt+Tab.
    return CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                           kClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
}

bool PopupWindow::Show(PopupCanvas& canvas, const PopupContent& content) {
    if (m_visible && m_upToDate && content == m_content) return true;
    PERF_ONLY(const LONGLONG perfT0 = Perf::Now();)

    if (!m_hwnd) m_hwnd = CreatePopupHwnd();
    if (!m_hwnd) return false;

    const int screenW = GetSystemMetrics(SM_CXSCREEN), screenH = GetSystemMetrics(SM_CYSCREEN);
    const bool centred = content.anchor == PopupContent::Anchor::TopCenter;
    const int maxWidth = screenW - kScreenMargin - (centred ? kScreenMargin : content.offsetX);
    if (!canvas.Draw(content, maxWidth)) return false;
    PERF_ONLY(const LONGLONG perfT1 = Perf::Now();)

    SIZE size = canvas.Size();
    POINT position = centred ? POINT{ (screenW - size.cx) / 2, content.offsetY }
                             : POINT{ screenW - content.offsetX - size.cx, screenH - content.offsetY - size.cy };
    POINT source = {};
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    // Moves, resizes and repaints in one step, so no intermediate state shows.
    m_upToDate = UpdateLayeredWindow(m_hwnd, nullptr, &position, &size, canvas.Dc(), &source, 0,
                                     &blend, ULW_ALPHA) != FALSE;
    if (!m_upToDate) return false;
    m_content = content;

    if (!m_visible) {
        // Back to the front of the topmost windows, without taking the focus.
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        m_visible = true;
    }
#ifdef SVM_PERF
    const LONGLONG perfT2 = Perf::Now();
    Perf::frames.fetch_add(1);
    Perf::Write("F popup=1 draw=%.3f present=%.3f total=%.3f", Perf::ToMs(perfT1 - perfT0),
                Perf::ToMs(perfT2 - perfT1), Perf::ToMs(perfT2 - perfT0));
#endif
    return true;
}

void PopupWindow::Hide() {
    if (!m_visible) return;
    ShowWindow(m_hwnd, SW_HIDE);
    m_visible = false;
}

void PopupWindow::Destroy() {
    if (m_hwnd) DestroyWindow(m_hwnd);
    m_hwnd = nullptr;
    m_visible = m_upToDate = false;
}
