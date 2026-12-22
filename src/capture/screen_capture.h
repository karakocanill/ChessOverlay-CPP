#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct FrameBGRA {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> data; // 4 bytes per pixel: B, G, R, A

    bool empty() const { return width <= 0 || height <= 0 || data.empty(); }
};

class ScreenCapture {
public:
    ScreenCapture() = default;
    ~ScreenCapture();

    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    bool init();
    void shutdown();

    // When Anti-OBS is OFF (overlay visible to OBS/screenshots), use GDI BitBlt without
    // CAPTUREBLT so WS_EX_LAYERED overlay arrows are never captured by vision.
    void setPreferGdiNoLayered(bool enable) { preferGdiNoLayered_.store(enable); }

    bool capture(FrameBGRA& outFrame);

    std::string backendName() const;
    int screenWidth() const { return width_; }
    int screenHeight() const { return height_; }

private:
    bool initDxgi();
    void releaseDxgi();
    void releaseGdi();
    bool captureDxgi(FrameBGRA& outFrame);
    bool captureGdi(FrameBGRA& outFrame);

    struct DxgiImpl;
    struct GdiImpl;
    DxgiImpl* dxgi_ = nullptr;
    GdiImpl* gdi_ = nullptr;

    int width_ = 0;
    int height_ = 0;
    bool usingDxgi_ = false;
    std::atomic<bool> preferGdiNoLayered_{false};
    int dxgiTimeoutStreak_ = 0;
    FrameBGRA lastFrame_;
};
