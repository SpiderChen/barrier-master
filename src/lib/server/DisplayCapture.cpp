// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef _WIN32
#include "server/DisplayCapture.h"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <chrono>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

struct DisplayCapture::Impl {
    std::wstring name;
    int sw = 0, sh = 0, width = 0, height = 0;
    ComPtr<ID3D11Device> gpu;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutputDuplication> duplication;
    ComPtr<ID3D11Texture2D> staging;
    std::vector<unsigned char> image;
    Clock::time_point retry{};
    HDC source = nullptr, dest = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    void* pixels = nullptr;

    ~Impl() {
        if (old) SelectObject(dest,old);
        if (bitmap) DeleteObject(bitmap);
        if (dest) DeleteDC(dest);
        if (source) DeleteDC(source);
    }

    bool openDuplication() {
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) return false;
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(i, adapter.GetAddressOf()))) break;
            for (UINT j = 0;; ++j) {
                ComPtr<IDXGIOutput> output;
                if (FAILED(adapter->EnumOutputs(j, output.GetAddressOf()))) break;
                DXGI_OUTPUT_DESC desc{};
                if (FAILED(output->GetDesc(&desc)) || name != desc.DeviceName || !desc.AttachedToDesktop) continue;
                ComPtr<IDXGIOutput1> output1;
                if (FAILED(output.As(&output1)) || desc.Rotation != DXGI_MODE_ROTATION_IDENTITY) return false;
                if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                    nullptr, 0, D3D11_SDK_VERSION, gpu.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf()))) return false;
                return SUCCEEDED(output1->DuplicateOutput(gpu.Get(), duplication.ReleaseAndGetAddressOf()));
            }
        }
        return false;
    }
    bool copyTexture(IDXGIResource* resource) {
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource->QueryInterface(IID_PPV_ARGS(texture.GetAddressOf())))) return false;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (desc.Width != UINT(sw) || desc.Height != UINT(sh) || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return false;
        if (!staging) {
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = desc.MiscFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(gpu->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return false;
        }
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        image.resize(width*height*4);
        for (int y=0; y<height; ++y) {
            auto* line = static_cast<unsigned char*>(mapped.pData) + size_t(y*int64_t(sh)/height)*mapped.RowPitch;
            auto* out = image.data()+y*width*4;
            if (width==sw) std::memcpy(out,line,width*4);
            else for (int x=0; x<width; ++x) std::memcpy(out+x*4,line+size_t(x*int64_t(sw)/width)*4,4);
        }
        context->Unmap(staging.Get(),0);
        return true;
    }
    // An indirect display driver can decline desktop duplication. Reuse a
    // display-specific DC and avoid CAPTUREBLT, which affects cursor composition.
    unsigned char* readGdi() {
        if (!pixels) {
            if (!source) source = CreateDCW(L"DISPLAY",name.c_str(),nullptr,nullptr);
            if (!source) return nullptr;
            if (!dest) dest = CreateCompatibleDC(source);
            if (!dest) return nullptr;
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = width;
            info.bmiHeader.biHeight = -height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            bitmap = CreateDIBSection(source,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
            if (!bitmap || !pixels) return nullptr;
            old = SelectObject(dest,bitmap);
            SetStretchBltMode(dest,HALFTONE);
            SetBrushOrgEx(dest,0,0,nullptr);
        }
        if (!StretchBlt(dest,0,0,width,height,source,0,0,sw,sh,SRCCOPY)) return nullptr;
        GdiFlush();
        return static_cast<unsigned char*>(pixels);
    }
};
DisplayCapture::DisplayCapture() : impl_(new Impl) {}
DisplayCapture::~DisplayCapture() = default;
unsigned char* DisplayCapture::read(const std::wstring& name,int sw,int sh,int w,int h) {
    if (impl_->name!=name || impl_->sw!=sw || impl_->sh!=sh || impl_->width!=w || impl_->height!=h) {
        impl_.reset(new Impl);
        impl_->name=name; impl_->sw=sw; impl_->sh=sh; impl_->width=w; impl_->height=h;
    }
    auto& c = *impl_;
    if (!c.duplication && Clock::now()>=c.retry) {
        c.retry=Clock::now()+std::chrono::seconds(10);
        c.openDuplication();
    }
    if (c.duplication) {
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        HRESULT hr = c.duplication->AcquireNextFrame(0,&info,resource.GetAddressOf());
        if (hr==DXGI_ERROR_WAIT_TIMEOUT) return c.image.empty() ? nullptr : c.image.data();
        if (SUCCEEDED(hr)) {
            bool valid = (!c.image.empty() && !info.LastPresentTime.QuadPart) || c.copyTexture(resource.Get());
            c.duplication->ReleaseFrame();
            if (valid) return c.image.data();
        }
        c.duplication.Reset(); c.staging.Reset(); c.image.clear();
        c.retry=Clock::now()+std::chrono::seconds(10);
    }
    return c.readGdi();
}
#endif
