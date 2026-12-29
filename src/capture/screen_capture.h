#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct FrameBGRA {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> data; // 4 bytes per pixel: B, G, R, A
    int originX = 0; // Screen position of the top-left pixel
    int originY = 0;

    bool empty() const { return width <= 0 || height <= 0 || data.empty(); }
};

struct CaptureRegion {
    int x = 0, y = 0, w = 0, h = 0; // w == 0: whole screen
};

struct ScreenRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool active = false;
};

// Converts an overlay client-space rectangle into virtual-screen coordinates.
ScreenRect overlayClientRectToScreen(float x, float y, float w, float h, bool active,
                                     int overlayOriginX, int overlayOriginY);

// Blacks out the region of `frame` covered by `rect` (in virtual-screen coordinates),
// converting with frame.originX/originY and clamping to frame bounds.
void blackoutScreenRect(FrameBGRA& frame, const ScreenRect& rect);

class ScreenCapture {
public:
    ScreenCapture() = default;
    ~ScreenCapture();

    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    bool init();
    void shutdown();

    // When Anti-OBS is OFF the overlay is part of every screen copy, even without CAPTUREBLT, and its own
    // arrows would be read as pieces and moves. The window that shows the board is read instead.
    void setPreferGdiNoLayered(bool enable) { preferGdiNoLayered_.store(enable); }

    // Reading only the board instead of the whole screen is several times cheaper.
    // Pass the same frame again each time: it is left as it is when nothing on screen changed.
    bool capture(FrameBGRA& outFrame, CaptureRegion region = {});

    std::string backendName() const;
    int screenWidth() const { return width_; }
    int screenHeight() const { return height_; }

private:
    bool initDxgi();
    void releaseDxgi();
    void releaseGdi();
    bool captureDxgi(FrameBGRA& outFrame, const CaptureRegion& r);
    bool captureGdi(FrameBGRA& outFrame, const CaptureRegion& r);

    bool captureWindow(FrameBGRA& outFrame, const CaptureRegion& r);
    bool ensureDib(int w, int h);

    struct DxgiImpl;
    struct GdiImpl;
    DxgiImpl* dxgi_ = nullptr;
    GdiImpl* gdi_ = nullptr;
    void* unreadableWindow_ = nullptr; // Window that only returns black
    void* readWindow_ = nullptr;       // Window the board is read from
    int blackReads_ = 0;               // Black pictures in a row from readWindow_

    int width_ = 0;
    int height_ = 0;
    bool usingDxgi_ = false;
    std::atomic<bool> preferGdiNoLayered_{false};
    int dxgiTimeoutStreak_ = 0;
};
