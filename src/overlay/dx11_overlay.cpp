#include "overlay/dx11_overlay.h"
#include "overlay/ui_kit.h"

#include <dwmapi.h>
#include <dxgi.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "stb_image.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

constexpr DWORD kWdaExcludeFromCapture = 0x00000011;

void enablePerMonitorDpiAwareness() {
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (!user32) return;
    using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
    auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
    if (fn) {
        fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)));
    }
}

UINT queryWindowDpi(HWND hwnd) {
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        auto fnWin = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"));
        if (fnWin && hwnd) {
            UINT d = fnWin(hwnd);
            if (d > 0) return d;
        }
        using GetDpiForSystemFn = UINT(WINAPI*)();
        auto fnSys = reinterpret_cast<GetDpiForSystemFn>(GetProcAddress(user32, "GetDpiForSystem"));
        if (fnSys) {
            UINT d = fnSys();
            if (d > 0) return d;
        }
    }
    return 96;
}

void setWindowExcludeFromCapture(HWND hwnd, bool enabled) {
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (!user32 || !hwnd) return;
    using SetWdaFn = BOOL(WINAPI*)(HWND, DWORD);
    auto fn = reinterpret_cast<SetWdaFn>(GetProcAddress(user32, "SetWindowDisplayAffinity"));
    if (fn) {
        fn(hwnd, enabled ? kWdaExcludeFromCapture : 0x00000000);
    }
}

uint64_t hashBytes(uint64_t h, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (; len >= 8; p += 8, len -= 8) {
        uint64_t v;
        std::memcpy(&v, p, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    for (; len > 0; ++p, --len) h = (h ^ *p) * 0x100000001B3ull;
    return h;
}

uint64_t drawDataHash(const ImDrawData* dd) {
    uint64_t h = 0xCBF29CE484222325ull;
    if (dd->Textures) {
        for (const ImTextureData* tex : *dd->Textures) {
            if (tex->Status != ImTextureStatus_OK) h ^= static_cast<uint64_t>(ImGui::GetFrameCount()) << 1 | 1; // Pending upload
        }
    }
    for (const ImDrawList* dl : dd->CmdLists) {
        h = hashBytes(h, dl->VtxBuffer.Data, static_cast<size_t>(dl->VtxBuffer.size_in_bytes()));
        h = hashBytes(h, dl->IdxBuffer.Data, static_cast<size_t>(dl->IdxBuffer.size_in_bytes()));
        for (const ImDrawCmd& c : dl->CmdBuffer) {
            const ImTextureID tex = c.TexRef._TexData ? c.TexRef._TexData->TexID : c.TexRef._TexID;
            h = hashBytes(h, &c.ClipRect, sizeof(c.ClipRect));
            h = hashBytes(h, &tex, sizeof(tex));
            h = hashBytes(h, &c.ElemCount, sizeof(c.ElemCount));
        }
    }
    return h;
}

} // namespace

DX11Overlay::~DX11Overlay() {
    shutdown();
}

bool DX11Overlay::init(const wchar_t* title) {
    enablePerMonitorDpiAwareness();

    width_ = GetSystemMetrics(SM_CXSCREEN);
    height_ = GetSystemMetrics(SM_CYSCREEN);
    if (width_ <= 0 || height_ <= 0) {
        width_ = 1920;
        height_ = 1080;
    }

    wc_ = {};
    wc_.cbSize = sizeof(WNDCLASSEXW);
    wc_.style = CS_HREDRAW | CS_VREDRAW;
    wc_.lpfnWndProc = DX11Overlay::wndProc;
    wc_.hInstance = GetModuleHandleW(nullptr);
    wc_.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc_.lpszClassName = L"ChessOverlayWindowClass";
    RegisterClassExW(&wc_);

    DWORD exStyle = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    hwnd_ = CreateWindowExW(
        exStyle,
        wc_.lpszClassName,
        title,
        WS_POPUP,
        0, 0, width_, height_,
        nullptr,
        nullptr,
        wc_.hInstance,
        this
    );

    if (!hwnd_) {
        return false;
    }

    dpiScale_ = std::clamp(static_cast<float>(queryWindowDpi(hwnd_)) / 96.0f, 1.0f, 2.25f);

    SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);

    MARGINS margins = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd_, &margins);

    // Exclude our overlay from DXGI/GDI capture by default (Anti-OBS)
    antiObsEnabled_ = true;
    setWindowExcludeFromCapture(hwnd_, true);

    if (!createDeviceD3D()) {
        cleanupDeviceD3D();
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
        return false;
    }

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd_);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigDebugHighlightIdConflicts = false;

    ui::loadTheme(dpiScale_);

    ImGui_ImplWin32_Init(hwnd_);
    ImGui_ImplDX11_Init(device_, context_);

    clickThrough_ = true;
    shouldClose_ = false;
    return true;
}

void DX11Overlay::shutdown() {
    if (ImGui::GetCurrentContext()) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    cleanupDeviceD3D();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (wc_.lpszClassName) {
        UnregisterClassW(wc_.lpszClassName, wc_.hInstance);
        wc_.lpszClassName = nullptr;
    }
}

bool DX11Overlay::createDeviceD3D() {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = static_cast<UINT>(width_);
    sd.BufferDesc.Height = static_cast<UINT>(height_);
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd_;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createFlags = 0;
    D3D_FEATURE_LEVEL featureLevel{};
    const D3D_FEATURE_LEVEL featureLevels[2] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_0
    };

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        createFlags,
        featureLevels,
        2,
        D3D11_SDK_VERSION,
        &sd,
        &swapChain_,
        &device_,
        &featureLevel,
        &context_
    );

    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            createFlags,
            featureLevels,
            2,
            D3D11_SDK_VERSION,
            &sd,
            &swapChain_,
            &device_,
            &featureLevel,
            &context_
        );
    }

    if (FAILED(hr)) {
        return false;
    }

    createRenderTarget();
    return rtv_ != nullptr;
}

void* DX11Overlay::createSrvFromRgba(const unsigned char* rgba, int w, int h) {
    if (!device_ || !rgba || w <= 0 || h <= 0) return nullptr;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sub{};
    sub.pSysMem = rgba;
    sub.SysMemPitch = static_cast<UINT>(w * 4);

    ID3D11Texture2D* tex = nullptr;
    HRESULT hr = device_->CreateTexture2D(&desc, &sub, &tex);
    if (FAILED(hr) || !tex) {
        if (tex) tex->Release();
        return nullptr;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    ID3D11ShaderResourceView* srv = nullptr;
    hr = device_->CreateShaderResourceView(tex, &srvDesc, &srv);
    tex->Release();
    return (SUCCEEDED(hr) && srv) ? srv : nullptr;
}

void DX11Overlay::releasePieceTextures() {
    for (void*& ptr : pieceTextures_) {
        if (ptr) {
            static_cast<ID3D11ShaderResourceView*>(ptr)->Release();
            ptr = nullptr;
        }
    }
}

void DX11Overlay::clearPlayerAvatar() {
    if (playerAvatarTex_) {
        static_cast<ID3D11ShaderResourceView*>(playerAvatarTex_)->Release();
        playerAvatarTex_ = nullptr;
    }
}

bool DX11Overlay::setPlayerAvatarFromMemory(const uint8_t* bytes, size_t len) {
    clearPlayerAvatar();
    if (!device_ || !bytes || len == 0) return false;

    int w = 0, h = 0, ch = 0;
    unsigned char* rgba = stbi_load_from_memory(bytes, static_cast<int>(len), &w, &h, &ch, 4);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        return false;
    }
    playerAvatarTex_ = createSrvFromRgba(rgba, w, h);
    stbi_image_free(rgba);
    return playerAvatarTex_ != nullptr;
}

bool DX11Overlay::loadPieceTextures(const std::string& piecesDir) {
    releasePieceTextures();
    if (!device_ || piecesDir.empty()) return false;

    static constexpr const char* kNames[12] = {
        "wp", "wn", "wb", "wr", "wq", "wk",
        "bp", "bn", "bb", "br", "bq", "bk"
    };

    namespace fs = std::filesystem;
    int loaded = 0;
    for (int i = 0; i < 12; ++i) {
        fs::path p1 = fs::path(piecesDir) / "neo" / (std::string(kNames[i]) + ".png");
        fs::path p2 = fs::path(piecesDir) / "wikipedia" / (std::string(kNames[i]) + ".png");
        fs::path chosen = fs::exists(p1) ? p1 : p2;
        if (!fs::exists(chosen)) continue;

        int w = 0, h = 0, ch = 0;
        unsigned char* rgba = stbi_load(chosen.string().c_str(), &w, &h, &ch, 4);
        if (!rgba || w <= 0 || h <= 0) {
            if (rgba) stbi_image_free(rgba);
            continue;
        }

        void* srv = createSrvFromRgba(rgba, w, h);
        stbi_image_free(rgba);
        if (srv) {
            pieceTextures_[i] = srv;
            ++loaded;
        }
    }
    return loaded == 12;
}

void DX11Overlay::cleanupDeviceD3D() {
    clearPlayerAvatar();
    releasePieceTextures();
    cleanupRenderTarget();
    if (swapChain_) { swapChain_->Release(); swapChain_ = nullptr; }
    if (context_) { context_->Release(); context_ = nullptr; }
    if (device_) { device_->Release(); device_ = nullptr; }
}

void DX11Overlay::createRenderTarget() {
    ID3D11Texture2D* backBuffer = nullptr;
    if (swapChain_ && SUCCEEDED(swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))) && backBuffer) {
        device_->CreateRenderTargetView(backBuffer, nullptr, &rtv_);
        backBuffer->Release();
    }
}

void DX11Overlay::cleanupRenderTarget() {
    if (rtv_) {
        rtv_->Release();
        rtv_ = nullptr;
    }
}

void DX11Overlay::setAntiObs(bool enabled) {
    antiObsEnabled_ = enabled;
    setWindowExcludeFromCapture(hwnd_, enabled);
}

void DX11Overlay::updateClickThrough(bool clickThrough) {
    if (!hwnd_ || clickThrough_ == clickThrough) return;
    clickThrough_ = clickThrough;
    LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (clickThrough) {
        exStyle |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    } else {
        exStyle &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    }
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle);
}

bool DX11Overlay::beginFrame() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (msg.message == WM_QUIT) {
            shouldClose_ = true;
        }
    }

    if (shouldClose_) return false;

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    return true;
}

void DX11Overlay::endFrame(bool captureClicksEverywhere, const InteractiveRect& panelRect) {
    bool wantClickThrough = true;
    if (captureClicksEverywhere || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) || ImGui::GetIO().WantCaptureMouse) {
        wantClickThrough = false;
    } else if (panelRect.active) {
        POINT pt{};
        if (GetCursorPos(&pt)) {
            bool inside = (pt.x >= panelRect.x && pt.x <= panelRect.x + panelRect.w &&
                           pt.y >= panelRect.y && pt.y <= panelRect.y + panelRect.h);
            if (inside) {
                wantClickThrough = false;
            }
        }
    }
    updateClickThrough(wantClickThrough);

    ImGui::Render();

    // The window covers the whole screen, so every Present makes Windows recompose everything below it.
    // Skip that while the picture stays the same (refreshed once a second just in case).
    const uint64_t hash = drawDataHash(ImGui::GetDrawData());
    const ULONGLONG now = GetTickCount64();
    if (hash == lastFrameHash_ && now - lastPresentMs_ < 1000) {
        Sleep(12);
        return;
    }
    lastFrameHash_ = hash;
    lastPresentMs_ = now;

    const float clearColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    context_->OMSetRenderTargets(1, &rtv_, nullptr);
    context_->ClearRenderTargetView(rtv_, clearColor);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    swapChain_->Present(1, 0);
}

LRESULT CALLBACK DX11Overlay::wndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) {
        return 1;
    }

    DX11Overlay* self = reinterpret_cast<DX11Overlay*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_CLOSE:
        case WM_DESTROY:
            if (self) self->shouldClose_ = true;
            PostQuitMessage(0);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        default:
            break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
