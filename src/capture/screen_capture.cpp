#include "capture/screen_capture.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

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
    lastFrame_ = FrameBGRA{};
    usingDxgi_ = false;
    dxgiTimeoutStreak_ = 0;
}

std::string ScreenCapture::backendName() const {
    if (preferGdiNoLayered_.load()) {
        return "GDI (Anti-OBS Kapali Modu)";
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

bool ScreenCapture::capture(FrameBGRA& outFrame) {
    if (preferGdiNoLayered_.load()) {
        return captureGdi(outFrame);
    }
    if (usingDxgi_) {
        if (captureDxgi(outFrame)) {
            return true;
        }
        if (captureGdi(outFrame)) {
            return true;
        }
        return false;
    }
    return captureGdi(outFrame);
}

bool ScreenCapture::captureDxgi(FrameBGRA& outFrame) {
    if (!dxgi_ || !dxgi_->duplication) return false;

    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    IDXGIResource* resource = nullptr;
    HRESULT hr = dxgi_->duplication->AcquireNextFrame(16, &frameInfo, &resource);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        ++dxgiTimeoutStreak_;
        // Periodically refresh via GDI on consecutive timeouts so Windows 11 MPO /
        // hardware-composited browser surfaces never go stale.
        if (lastFrame_.empty() || (dxgiTimeoutStreak_ % 5) == 0) {
            if (captureGdi(outFrame)) {
                lastFrame_ = outFrame;
                return true;
            }
        }
        if (!lastFrame_.empty()) {
            outFrame = lastFrame_;
            return true;
        }
        return false;
    }

    dxgiTimeoutStreak_ = 0;

    if (hr == DXGI_ERROR_ACCESS_LOST || FAILED(hr)) {
        if (resource) resource->Release();
        releaseDxgi();
        if (initDxgi()) {
            return captureGdi(outFrame);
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

    outFrame.width = width_;
    outFrame.height = height_;
    outFrame.data.resize(static_cast<size_t>(width_) * height_ * 4);

    const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
    uint8_t* dst = outFrame.data.data();
    const size_t rowBytes = static_cast<size_t>(width_) * 4;
    for (int y = 0; y < height_; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * rowBytes, src + static_cast<size_t>(y) * mapped.RowPitch, rowBytes);
    }

    dxgi_->context->Unmap(dxgi_->staging, 0);
    lastFrame_ = outFrame;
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

bool ScreenCapture::captureGdi(FrameBGRA& outFrame) {
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return false;
    width_ = w;
    height_ = h;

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

    HDC screenDC = GetDC(nullptr);
    if (!screenDC) return false;

    // Omit CAPTUREBLT so WS_EX_LAYERED overlay arrows are never captured by vision
    BOOL ok = BitBlt(gdi_->memDC, 0, 0, w, h, screenDC, 0, 0, SRCCOPY);
    ReleaseDC(nullptr, screenDC);

    if (ok) {
        outFrame.width = w;
        outFrame.height = h;
        outFrame.data.resize(static_cast<size_t>(w) * h * 4);
        std::memcpy(outFrame.data.data(), gdi_->bits, outFrame.data.size());
    }
    return ok == TRUE;
}
