#pragma once
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <string>
#include "PopupWindow.h"

// Two things live here: the fullscreen D3D11/ImGui overlay, which since the
// popups moved to windows of their own (PopupWindow.h) only ever shows the
// settings menu, and the render loop that drives both.
class OverlayWindow {
public:
    static OverlayWindow& Get();

    bool Create();
    void Destroy();
    void RunLoop();

    void UpdateClickability(bool clickable);

    // Re-fits the overlay to the primary monitor after a resolution change or a
    // primary-display swap (the console-swap hotkey triggers exactly that).
    void OnDisplayChanged();

    // Says "what is on screen has changed" and wakes the render loop. The loop
    // sleeps indefinitely while nothing is on screen and only draws when told
    // (see RunLoop), so any thread that changes what is shown - the MTA worker
    // via the UIManager Show*/Toggle setters, the tray menu, the key-capture
    // callback - has to call this. Safe to call before the window exists: the
    // request is counted, and the loop's first pass picks it up.
    void RequestRedraw();

private:
    OverlayWindow();
    ~OverlayWindow() = default;

    bool AddTrayIcon();
    void UpdateTrayTip();
    // Picks the tray timer's period for the current state (see kTrayFastMs /
    // kTraySlowMs) and refreshes the tooltip when that state flipped.
    void SyncTrayTimer();

    // Takes the menu's window in and out of DWM's composition path. A visible
    // fullscreen layered TOPMOST window is composited over the whole desktop
    // every frame whether or not it has anything in it, and can keep fullscreen
    // apps off the independent-flip path — so it stays hidden while the menu is closed.
    void SetOverlayVisible(bool visible);

    // Brings the popup windows in line with these VisibleMask() bits: shows and
    // redraws the ones that are up, hides the rest. Needs no device.
    void UpdatePopups(unsigned visible);

    // Draws and presents one frame of the settings menu. false = no usable
    // device right now; the caller retries later.
    bool RenderFrame(bool hasContent);

    // Runs a while after the menu or the last popup went away (see RunLoop):
    // releases the D3D device with everything on it (if the menu was open) and
    // the popups' bitmap and fonts, compacts the heap and trims the working
    // set, so the hours this app spends idle cost as little memory as possible.
    // Whatever is shown next brings back only what it needs.
    void IdleCleanup();

    // Rebuilds the font atlas from the font files (plus the settings menu's
    // preview face when previewName is non-empty), uploads it, and then drops
    // every CPU-side copy of it. Requires an initialised DX11 backend.
    bool RebuildFonts(const std::string& previewName);

    // The font file behind g_Config.fontFamily, "" if there is no usable one.
    // Looked up again only when the family changes.
    const std::string& ResolvedFontPath();

    // Tears down the D3D device and ImGui's DX11 backend (if there still is
    // one) and brings both back up on a fresh device: after IdleCleanup
    // released it, or after Present reported it lost.
    bool RecreateDevice();

    // The swapchain only exists while there is something on screen: the first
    // frame that needs one creates it at the window's size (or re-fits the one
    // there is), IdleCleanup releases it. Resizing and releasing both unbind
    // and drop every view of the back buffer first, which DXGI requires.
    bool EnsureSwapChain();
    bool CreateSwapChain(UINT width, UINT height);
    bool ResizeSwapChain(UINT width, UINT height);
    void ReleaseSwapChain();

    HWND m_hwnd = nullptr;
    WNDCLASSEXW m_wc = {};
    bool m_isClickable = false;
    bool m_isVisible = false;
    bool m_dx11BackendReady = false;   // ImGui_ImplDX11_Init holds a live device
    bool m_deviceObjectsReady = false; // ...and its shaders/font texture exist
    UINT m_bufferW = 0, m_bufferH = 0; // current back-buffer size, 0 = no swapchain
    std::string m_previewFontName;     // preview face currently in the atlas
    std::string m_resolvedFontFamily;  // g_Config.fontFamily that m_resolvedFontPath answers
    std::string m_resolvedFontPath;

    // The popups, in no particular order. They share one canvas because they
    // are drawn one at a time and keep no reference to it.
    struct Popup { unsigned kind; PopupWindow window; };
    Popup m_popups[4];
    PopupCanvas m_popupCanvas;
    bool m_popupsStale = false;        // draw them again on the next pass regardless

    // Render-loop state (RunLoop). Only the render thread touches these;
    // m_redrawRequests is the one field other threads write.
    std::atomic<unsigned> m_redrawRequests{0};
    int m_framesOwed = 0;              // menu frames still to draw before going quiet
    int m_unpacedFrames = 0;           // next N frames follow without kFrameIntervalMs
    ULONGLONG m_nextFrameAt = 0;       // GetTickCount64 pacing for those frames
    ULONGLONG m_lastFrameAt = 0;
    ULONGLONG m_idleCleanupAt = 0;     // GetTickCount64 deadline, 0 = none pending
    std::wstring m_trayTip;
    HICON m_trayIcon = nullptr;
    UINT m_msgTaskbarCreated = 0;      // RegisterWindowMessageW(L"TaskbarCreated")
    bool m_trayIconAdded = false;
    UINT m_trayTimerMs = 0;            // current IDT_TRAY_REFRESH period, 0 = not set

    // D3D11
    Microsoft::WRL::ComPtr<ID3D11Device> m_pd3dDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_pd3dDeviceContext;
    Microsoft::WRL::ComPtr<IDXGISwapChain> m_pSwapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_mainRenderTargetView;

    bool CreateDeviceD3D();
    void CleanupDeviceD3D();
    void CreateRenderTarget();
    void CleanupRenderTarget();

    static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
};
