#pragma once

#include <windows.h>
#include <d3d11.h>

#include <array>
#include <cstdint>
#include <string>

struct ImFont;

struct InteractiveRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool active = false;
};

class DX11Overlay {
public:
    DX11Overlay() = default;
    ~DX11Overlay();

    DX11Overlay(const DX11Overlay&) = delete;
    DX11Overlay& operator=(const DX11Overlay&) = delete;

    bool init(const wchar_t* title = L"ChessOverlay");
    void shutdown();

    // Runs a single message pump + frame render. Returns false when window should close.
    bool beginFrame();
    void endFrame(bool captureClicksEverywhere, const InteractiveRect& panelRect);

    HWND hwnd() const { return hwnd_; }
    int width() const { return width_; }
    int height() const { return height_; }
    float dpiScale() const { return dpiScale_; }
    ImFont* boldFont() const { return boldFont_; }
    void setAntiObs(bool enabled);
    bool isAntiObsEnabled() const { return antiObsEnabled_; }
    bool loadPieceTextures(const std::string& piecesDir);
    const std::array<void*, 12>& pieceTextures() const { return pieceTextures_; }
    bool setPlayerAvatarFromMemory(const uint8_t* bytes, size_t len);
    void clearPlayerAvatar();
    void* playerAvatarTexture() const { return playerAvatarTex_; }
    void requestClose() { shouldClose_ = true; }

private:
    bool createDeviceD3D();
    void cleanupDeviceD3D();
    void* createSrvFromRgba(const unsigned char* rgba, int w, int h);
    void releasePieceTextures();
    void createRenderTarget();
    void cleanupRenderTarget();
    void updateClickThrough(bool clickThrough);

    static LRESULT CALLBACK wndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND hwnd_ = nullptr;
    WNDCLASSEXW wc_{};
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    IDXGISwapChain* swapChain_ = nullptr;
    ID3D11RenderTargetView* rtv_ = nullptr;

    int width_ = 1920;
    int height_ = 1080;
    float dpiScale_ = 1.0f;
    ImFont* regularFont_ = nullptr;
    ImFont* boldFont_ = nullptr;
    bool clickThrough_ = true;
    bool antiObsEnabled_ = true;
    bool shouldClose_ = false;
    std::array<void*, 12> pieceTextures_{};
    void* playerAvatarTex_ = nullptr;
};
