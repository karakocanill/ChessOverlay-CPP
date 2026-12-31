#include "capture/screen_capture.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

struct ScreenCapture::DxgiImpl {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIOutputDuplication* duplication = nullptr;
    ID3D11Texture2D* staging = nullptr;
};

struct ScreenCapture::GdiImpl {
    HDC memDC = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ oldObj = nullptr;
    void* bits = nullptr;
    int w = 0;
    int h = 0;
};

ScreenCapture::~ScreenCapture() {
    shutdown();
}

bool ScreenCapture::init() {
    shutdown();
    width_ = GetSystemMetrics(SM_CXSCREEN);
    height_ = GetSystemMetrics(SM_CYSCREEN);

    if (initDxgi()) {
        usingDxgi_ = true;
        return true;
    }

    // Fallback to GDI BitBlt (always available on desktop)
    usingDxgi_ = false;
    return width_ > 0 && height_ > 0;
}

void ScreenCapture::shutdown() {
    releaseDxgi();
    releaseGdi();
    usingDxgi_ = false;
    dxgiTimeoutStreak_ = 0;
}

std::string ScreenCapture::backendName() const {
    if (preferGdiNoLayered_.load()) {
        return "Pencere okuma";
    }
    return usingDxgi_ ? "DXGI Desktop Duplication" : "GDI BitBlt";
}

void ScreenCapture::releaseDxgi() {
    if (!dxgi_) return;
    if (dxgi_->staging) dxgi_->staging->Release();
    if (dxgi_->duplication) dxgi_->duplication->Release();
    if (dxgi_->context) dxgi_->context->Release();
    if (dxgi_->device) dxgi_->device->Release();
    delete dxgi_;
    dxgi_ = nullptr;
}

bool ScreenCapture::initDxgi() {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) {
        return false;
    }

    IDXGIAdapter1* chosenAdapter = nullptr;
    IDXGIOutput* chosenOutput = nullptr;
    DXGI_OUTPUT_DESC chosenDesc{};

    for (UINT ai = 0; ; ++ai) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        for (UINT oi = 0; ; ++oi) {
            IDXGIOutput* output = nullptr;
            if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop) {
                bool isPrimary = (desc.DesktopCoordinates.left == 0 && desc.DesktopCoordinates.top == 0);
                if (!chosenOutput || isPrimary) {
                    if (chosenOutput) chosenOutput->Release();
                    if (chosenAdapter) chosenAdapter->Release();
                    chosenOutput = output;
                    chosenAdapter = adapter;
                    chosenAdapter->AddRef();
                    chosenDesc = desc;
                    if (isPrimary) break;
                } else {
                    output->Release();
                }
            } else {
                output->Release();
            }
        }
        adapter->Release();
        if (chosenOutput && chosenDesc.DesktopCoordinates.left == 0 && chosenDesc.DesktopCoordinates.top == 0) {
            break;
        }
    }

    factory->Release();

    if (!chosenAdapter || !chosenOutput) {
        if (chosenOutput) chosenOutput->Release();
        if (chosenAdapter) chosenAdapter->Release();
        return false;
    }

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL featureLevel{};
    HRESULT hr = D3D11CreateDevice(
        chosenAdapter,
        D3D_DRIVER_TYPE_UNKNOWN,
        nullptr,
        0,
        nullptr,
        0,
        D3D11_SDK_VERSION,
        &device,
        &featureLevel,
        &context
    );
    chosenAdapter->Release();

    if (FAILED(hr) || !device || !context) {
        chosenOutput->Release();
        if (context) context->Release();
        if (device) device->Release();
        return false;
    }

    IDXGIOutput1* output1 = nullptr;
    hr = chosenOutput->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&output1));
    chosenOutput->Release();
    if (FAILED(hr) || !output1) {
        context->Release();
        device->Release();
        return false;
    }

    IDXGIOutputDuplication* duplication = nullptr;
    hr = output1->DuplicateOutput(device, &duplication);
    output1->Release();
    if (FAILED(hr) || !duplication) {
        context->Release();
        device->Release();
        return false;
    }

    int w = chosenDesc.DesktopCoordinates.right - chosenDesc.DesktopCoordinates.left;
    int h = chosenDesc.DesktopCoordinates.bottom - chosenDesc.DesktopCoordinates.top;
    if (w <= 0 || h <= 0) {
        duplication->Release();
        context->Release();
        device->Release();
        return false;
    }

    D3D11_TEXTURE2D_DESC texDesc{};
    texDesc.Width = static_cast<UINT>(w);
    texDesc.Height = static_cast<UINT>(h);
    texDesc.MipLevels = 1;
    texDesc.ArraySize = 1;
    texDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    texDesc.SampleDesc.Count = 1;
    texDesc.Usage = D3D11_USAGE_STAGING;
    texDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    ID3D11Texture2D* staging = nullptr;
    hr = device->CreateTexture2D(&texDesc, nullptr, &staging);
    if (FAILED(hr) || !staging) {
        duplication->Release();
        context->Release();
        device->Release();
        return false;
    }

    dxgi_ = new DxgiImpl();
    dxgi_->device = device;
    dxgi_->context = context;
    dxgi_->duplication = duplication;
    dxgi_->staging = staging;
    width_ = w;
    height_ = h;
    return true;
}

namespace {

bool matches(const FrameBGRA& f, const CaptureRegion& r) {
    return !f.empty() && f.originX == r.x && f.originY == r.y && f.width == r.w && f.height == r.h;
}

void prepare(FrameBGRA& f, const CaptureRegion& r) {
    f.width = r.w;
    f.height = r.h;
    f.originX = r.x;
    f.originY = r.y;
    f.data.resize(static_cast<size_t>(r.w) * r.h * 4);
}

CaptureRegion clipped(CaptureRegion r, int w, int h) {
    if (r.w <= 0 || r.h <= 0) return {0, 0, w, h};
    const int x1 = std::min(w, r.x + r.w), y1 = std::min(h, r.y + r.h);
    r.x = std::max(0, r.x);
    r.y = std::max(0, r.y);
    r.w = x1 - r.x;
    r.h = y1 - r.y;
    return (r.w > 0 && r.h > 0) ? r : CaptureRegion{0, 0, w, h};
}

} // namespace

bool ScreenCapture::capture(FrameBGRA& outFrame, CaptureRegion region) {
    if (preferGdiNoLayered_.load()) {
        // Without a region the board is still being looked for, so there are no arrows on screen to avoid
        if (region.w > 0 && captureWindow(outFrame, clipped(region, width_, height_))) return true;
        if (region.w > 0 && blackReads_ > 0 && blackReads_ < 15) return false; // Passing black picture: wait for the next one
    } else if (usingDxgi_ && captureDxgi(outFrame, region)) {
        return true;
    }
    return captureGdi(outFrame, region);
}

bool ScreenCapture::captureDxgi(FrameBGRA& outFrame, const CaptureRegion& region) {
    if (!dxgi_ || !dxgi_->duplication) return false;

    const CaptureRegion r = clipped(region, width_, height_);
    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    IDXGIResource* resource = nullptr;
    HRESULT hr = dxgi_->duplication->AcquireNextFrame(16, &frameInfo, &resource);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        ++dxgiTimeoutStreak_;
        // Periodically refresh via GDI on consecutive timeouts so Windows 11 MPO /
        // hardware-composited browser surfaces never go stale.
        if (matches(outFrame, r) && (dxgiTimeoutStreak_ % 5) != 0) return true;
        return captureGdi(outFrame, region);
    }

    dxgiTimeoutStreak_ = 0;

    if (hr == DXGI_ERROR_ACCESS_LOST || FAILED(hr)) {
        if (resource) resource->Release();
        releaseDxgi();
        if (initDxgi()) {
            return captureGdi(outFrame, region);
        }
        usingDxgi_ = false;
        return false;
    }

    ID3D11Texture2D* gpuTex = nullptr;
    hr = resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&gpuTex));
    resource->Release();
    if (FAILED(hr) || !gpuTex) {
        dxgi_->duplication->ReleaseFrame();
        return false;
    }

    dxgi_->context->CopyResource(dxgi_->staging, gpuTex);
    gpuTex->Release();
    dxgi_->duplication->ReleaseFrame();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = dxgi_->context->Map(dxgi_->staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
        return false;
    }

    prepare(outFrame, r);
    const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
    const size_t rowBytes = static_cast<size_t>(r.w) * 4;
    for (int y = 0; y < r.h; ++y) {
        std::memcpy(outFrame.data.data() + y * rowBytes,
                    src + static_cast<size_t>(r.y + y) * mapped.RowPitch + static_cast<size_t>(r.x) * 4, rowBytes);
    }

    dxgi_->context->Unmap(dxgi_->staging, 0);
    return true;
}

void ScreenCapture::releaseGdi() {
    if (!gdi_) return;
    if (gdi_->memDC && gdi_->oldObj) {
        SelectObject(gdi_->memDC, gdi_->oldObj);
    }
    if (gdi_->dib) DeleteObject(gdi_->dib);
    if (gdi_->memDC) DeleteDC(gdi_->memDC);
    delete gdi_;
    gdi_ = nullptr;
}

bool ScreenCapture::ensureDib(int w, int h) {
    if (!gdi_ || gdi_->w != w || gdi_->h != h) {
        releaseGdi();
        HDC screenDC = GetDC(nullptr);
        if (!screenDC) return false;

        HDC memDC = CreateCompatibleDC(screenDC);
        if (!memDC) {
            ReleaseDC(nullptr, screenDC);
            return false;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, screenDC);

        if (!dib || !bits) {
            if (dib) DeleteObject(dib);
            DeleteDC(memDC);
            return false;
        }

        HGDIOBJ oldObj = SelectObject(memDC, dib);
        gdi_ = new GdiImpl();
        gdi_->memDC = memDC;
        gdi_->dib = dib;
        gdi_->oldObj = oldObj;
        gdi_->bits = bits;
        gdi_->w = w;
        gdi_->h = h;
    }
    return true;
}

// Reads the window below the overlay directly. Its pixels line up exactly with the screen.
bool ScreenCapture::captureWindow(FrameBGRA& outFrame, const CaptureRegion& r) {
    HWND target = nullptr;
    RECT wr{};
    for (HWND h = GetTopWindow(nullptr); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (!IsWindowVisible(h) || IsIconic(h) || !GetWindowRect(h, &wr)) continue;
        constexpr int kSlack = 24; // Matches boardRegion's margin so a board touching the window edge still fits
        if (wr.left > r.x + kSlack || wr.top > r.y + kSlack ||
            wr.right < r.x + r.w - kSlack || wr.bottom < r.y + r.h - kSlack) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId() || (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TRANSPARENT)) continue;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) continue;
        target = h;
        break;
    }
    if (!target || target == unreadableWindow_ || IsHungAppWindow(target)) return false;

    const int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (!ensureDib(w, h)) return false;
    constexpr UINT kRenderFullContent = 2; // PW_RENDERFULLCONTENT: includes what the browser draws on the GPU
    if (!PrintWindow(target, gdi_->memDC, kRenderFullContent)) return false;
    GdiFlush();

    prepare(outFrame, r);
    const uint8_t* src = static_cast<const uint8_t*>(gdi_->bits);
    std::fill(outFrame.data.begin(), outFrame.data.end(), uint8_t{0});
    const int x0 = std::max<int>(r.x, wr.left), x1 = std::min<int>(r.x + r.w, wr.right);
    const int y0 = std::max<int>(r.y, wr.top), y1 = std::min<int>(r.y + r.h, wr.bottom);
    bool black = true;
    for (int y = y0; y < y1; ++y) {
        const uint8_t* row = src + (static_cast<size_t>(y - wr.top) * w + (x0 - wr.left)) * 4;
        std::memcpy(outFrame.data.data() + (static_cast<size_t>(y - r.y) * r.w + (x0 - r.x)) * 4, row, static_cast<size_t>(x1 - x0) * 4);
        for (int x = 0; black && x < x1 - x0; x += 16) black = (row[x * 4] | row[x * 4 + 1] | row[x * 4 + 2]) < 8;
    }
    if (target != readWindow_) {
        readWindow_ = target;
        blackReads_ = 0;
    }
    blackReads_ = black ? blackReads_ + 1 : 0;
    // One black picture can happen while the browser redraws. Only a window that never shows anything is given up,
    // because the screen copy used instead contains the overlay's own arrows.
    if (blackReads_ >= 15) unreadableWindow_ = target;
    return !black;
}

bool ScreenCapture::captureGdi(FrameBGRA& outFrame, const CaptureRegion& region) {
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return false;
    width_ = w;
    height_ = h;

    if (!ensureDib(w, h)) return false;

    HDC screenDC = GetDC(nullptr);
    if (!screenDC) return false;

    const CaptureRegion r = clipped(region, w, h);
    BOOL ok = BitBlt(gdi_->memDC, 0, 0, r.w, r.h, screenDC, r.x, r.y, SRCCOPY);
    ReleaseDC(nullptr, screenDC);
    GdiFlush();

    if (ok) {
        prepare(outFrame, r);
        const uint8_t* src = static_cast<const uint8_t*>(gdi_->bits);
        const size_t rowBytes = static_cast<size_t>(r.w) * 4;
        for (int y = 0; y < r.h; ++y) {
            std::memcpy(outFrame.data.data() + y * rowBytes, src + static_cast<size_t>(y) * w * 4, rowBytes);
        }
    }
    return ok == TRUE;
}

ScreenRect overlayClientRectToScreen(float x, float y, float w, float h, bool active,
                                     int overlayOriginX, int overlayOriginY) {
    ScreenRect out{};
    if (!active || w <= 0.0f || h <= 0.0f) return out;
    const int x0 = overlayOriginX + static_cast<int>(std::floor(x));
    const int y0 = overlayOriginY + static_cast<int>(std::floor(y));
    const int x1 = overlayOriginX + static_cast<int>(std::ceil(x + w));
    const int y1 = overlayOriginY + static_cast<int>(std::ceil(y + h));
    if (x1 <= x0 || y1 <= y0) return out;
    out.x = x0;
    out.y = y0;
    out.w = x1 - x0;
    out.h = y1 - y0;
    out.active = true;
    return out;
}

void blackoutScreenRect(FrameBGRA& frame, const ScreenRect& rect) {
    if (!rect.active || rect.w <= 0 || rect.h <= 0 || frame.empty()) return;
    if (frame.data.size() < static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height) * 4) return;

    const int64_t fx0 = static_cast<int64_t>(rect.x) - static_cast<int64_t>(frame.originX);
    const int64_t fy0 = static_cast<int64_t>(rect.y) - static_cast<int64_t>(frame.originY);
    const int64_t fx1 = fx0 + static_cast<int64_t>(rect.w);
    const int64_t fy1 = fy0 + static_cast<int64_t>(rect.h);

    const int x0 = static_cast<int>(std::clamp<int64_t>(fx0, 0, frame.width));
    const int y0 = static_cast<int>(std::clamp<int64_t>(fy0, 0, frame.height));
    const int x1 = static_cast<int>(std::clamp<int64_t>(fx1, 0, frame.width));
    const int y1 = static_cast<int>(std::clamp<int64_t>(fy1, 0, frame.height));
    if (x1 <= x0 || y1 <= y0) return;

    for (int y = y0; y < y1; ++y) {
        uint8_t* row = frame.data.data() + (static_cast<size_t>(y) * frame.width + x0) * 4;
        for (int x = x0; x < x1; ++x) {
            row[0] = 0;
            row[1] = 0;
            row[2] = 0;
            row[3] = 255;
            row += 4;
        }
    }
}
