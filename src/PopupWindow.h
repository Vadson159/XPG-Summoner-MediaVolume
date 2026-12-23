#pragma once
#include <windows.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

// The timed popups (volume OSD, mute OSD, "Now Playing", quick-action notice).
//
// Each is a small layered window of its own, sized to its content, whose pixels
// are composed on the CPU and handed to DWM with UpdateLayeredWindow. They used
// to be ImGui windows inside the fullscreen D3D11 overlay, which meant that two
// lines of text and a bar cost a D3D device (~40 ms to create, ~50 MB of
// process memory, ~40 MB of GPU memory, a dozen driver threads) and a
// full-screen copy per frame. The settings menu is now the only thing that
// still needs any of that (see OverlayWindow).
//
// Nothing in here knows about ImGui, D3D or g_Config: UIManager::BuildPopup
// says what a popup contains, OverlayWindow::UpdatePopups shows it. Everything
// runs on the render thread, which owns the windows and pumps their messages.

struct PopupLine {
    std::wstring text;
    COLORREF color = RGB(255, 255, 255);
    bool large = false; // sizeLarge instead of sizeNormal
    int gapAbove = 0;

    bool operator==(const PopupLine&) const = default;
};

struct PopupContent {
    enum class Anchor { BottomRight, TopCenter };

    std::vector<PopupLine> lines;
    float bar = -1.0f; // 0..1 draws a progress bar under the text, negative = none
    std::array<float, 4> barColor{};

    Anchor anchor = Anchor::BottomRight;
    int offsetX = 0, offsetY = 0; // from the anchored edges of the primary monitor
    int padX = 15, padY = 12;
    float backgroundAlpha = 0.85f;

    std::string fontPath; // .ttf/.otf file (ANSI path); empty or unusable = Segoe UI
    int sizeNormal = 20, sizeLarge = 26; // line heights in pixels, as in ImGui

    bool operator==(const PopupContent&) const = default;
};

// Fills in the family, weight and slant that make GDI pick exactly the face in
// this file. The names in the registry's font list (which is what the config
// stores) are not good enough: for about one in seven of them CreateFont falls
// back to Arial without a word ("Montserrat Regular", "SF Pro Display Bold").
bool LogFontFromFile(const std::string& path, LOGFONTW& out);

// Draws popups into a premultiplied BGRA bitmap. One is shared by all of them.
class PopupCanvas {
public:
    PopupCanvas() = default;
    ~PopupCanvas() { Release(); }
    PopupCanvas(const PopupCanvas&) = delete;
    PopupCanvas& operator=(const PopupCanvas&) = delete;

    // Text that would make the popup wider than maxWidth ends in an ellipsis.
    bool Draw(const PopupContent& content, int maxWidth);
    void Release(); // hands back the bitmap and fonts; the next Draw makes new ones

    HDC Dc() const { return m_dc; }
    SIZE Size() const { return m_size; }
    uint32_t Pixel(int x, int y) const { return m_pixels[(size_t)y * m_bitmapW + x]; }

private:
    bool EnsureFonts(const PopupContent& content);
    bool EnsureBitmap(int width, int height);
    void ReleaseFonts();

    HDC m_dc = nullptr;
    HGDIOBJ m_stockBitmap = nullptr, m_stockFont = nullptr; // what m_dc came with
    HBITMAP m_bitmap = nullptr;
    uint32_t* m_pixels = nullptr;
    int m_bitmapW = 0, m_bitmapH = 0; // only ever grows; m_size is the part in use
    SIZE m_size = {};

    HFONT m_fontNormal = nullptr, m_fontLarge = nullptr;
    std::string m_fontPath; // what the two fonts above were made from
    int m_sizeNormal = 0, m_sizeLarge = 0;
};

class PopupWindow {
public:
    // Draws only when the content differs from what is already up, so callers
    // can pass the current state as often as they like. false = nothing could
    // be shown; the next call tries again.
    bool Show(PopupCanvas& canvas, const PopupContent& content);
    void Hide();
    // The next Show redraws and repositions even if the content is the same
    // (the primary monitor moved or changed size).
    void Invalidate() { m_upToDate = false; }
    void Destroy();

    bool IsVisible() const { return m_visible; }

private:
    HWND m_hwnd = nullptr;
    bool m_visible = false;
    bool m_upToDate = false; // m_content is what the window shows
    PopupContent m_content;
};
