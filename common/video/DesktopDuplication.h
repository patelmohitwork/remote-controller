#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <vector>
#include "ScaleBgra.h"

namespace rc::video {
// D3D objects are created/used/released on the capture thread. Only the
// explicitly selected HMONITOR and matching bounds are eligible.
class DesktopDuplication {
    using ComDevice=Microsoft::WRL::ComPtr<ID3D11Device>;
    ComDevice device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    ScaleBgra scaler_;
    std::vector<uint8_t> pixels_;
    int width_=0,height_=0;
    HRESULT last_=S_OK;
public:
    enum class Result { updated, idle, failed };
    DesktopDuplication()=default;
    DesktopDuplication(const DesktopDuplication&)=delete;
    DesktopDuplication& operator=(const DesktopDuplication&)=delete;
    void reset(){staging_.Reset();duplication_.Reset();context_.Reset();device_.Reset();std::vector<uint8_t>().swap(pixels_);width_=height_=0;}
    HRESULT lastError()const{return last_;}
    const std::vector<uint8_t>& pixels()const{return pixels_;}
    bool start(HMONITOR monitor,const RECT& bounds,int dw,int dh){
        reset();last_=E_FAIL;
        int sw=bounds.right-bounds.left,sh=bounds.bottom-bounds.top;
        if(!monitor||!scaler_.configure(sw,sh,dw,dh))return false;
        using Microsoft::WRL::ComPtr;
        ComPtr<IDXGIFactory1> factory;
        last_=CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));if(FAILED(last_))return false;
        for(UINT a=0;;++a){
            ComPtr<IDXGIAdapter1> adapter;
            HRESULT hr=factory->EnumAdapters1(a,adapter.GetAddressOf());
            if(hr==DXGI_ERROR_NOT_FOUND)break;if(FAILED(hr)){last_=hr;return false;}
            for(UINT o=0;;++o){
                ComPtr<IDXGIOutput> output;hr=adapter->EnumOutputs(o,output.GetAddressOf());
                if(hr==DXGI_ERROR_NOT_FOUND)break;if(FAILED(hr)){last_=hr;return false;}
                DXGI_OUTPUT_DESC desc{};if(FAILED(output->GetDesc(&desc)))continue;
                if(desc.Monitor!=monitor)continue;
                // Rotated/stereo/unsupported outputs fall back, never silently
                // choose another monitor or reinterpret rotated coordinates.
                if(!desc.AttachedToDesktop||desc.Rotation!=DXGI_MODE_ROTATION_IDENTITY||!EqualRect(&desc.DesktopCoordinates,&bounds)){last_=DXGI_ERROR_UNSUPPORTED;return false;}
                ComPtr<IDXGIOutput1> output1;last_=output.As(&output1);if(FAILED(last_))return false;
                constexpr D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0,D3D_FEATURE_LEVEL_10_1,D3D_FEATURE_LEVEL_10_0};
                last_=D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_SINGLETHREADED,levels,3,D3D11_SDK_VERSION,device_.GetAddressOf(),nullptr,context_.GetAddressOf());
                if(FAILED(last_))return false;
                last_=output1->DuplicateOutput(device_.Get(),duplication_.GetAddressOf());if(FAILED(last_))return false;
                DXGI_OUTDUPL_DESC d{};duplication_->GetDesc(&d);
                if(d.Rotation!=DXGI_MODE_ROTATION_IDENTITY||d.ModeDesc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM||d.ModeDesc.Width!=UINT(sw)||d.ModeDesc.Height!=UINT(sh)){last_=DXGI_ERROR_UNSUPPORTED;return false;}
                D3D11_TEXTURE2D_DESC tex{};tex.Width=UINT(sw);tex.Height=UINT(sh);tex.MipLevels=tex.ArraySize=1;tex.Format=DXGI_FORMAT_B8G8R8A8_UNORM;tex.SampleDesc.Count=1;tex.Usage=D3D11_USAGE_STAGING;tex.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                last_=device_->CreateTexture2D(&tex,nullptr,staging_.GetAddressOf());if(FAILED(last_))return false;
                width_=sw;height_=sh;return true;
            }
        }
        last_=DXGI_ERROR_NOT_FOUND;return false;
    }
    Result capture(){
        if(!duplication_||!staging_)return Result::failed;
        Microsoft::WRL::ComPtr<IDXGIResource> resource;DXGI_OUTDUPL_FRAME_INFO info{};
        last_=duplication_->AcquireNextFrame(0,&info,resource.GetAddressOf());
        if(last_==DXGI_ERROR_WAIT_TIMEOUT)return Result::idle;
        if(FAILED(last_))return Result::failed;
        struct FrameRelease{IDXGIOutputDuplication* dup;~FrameRelease(){dup->ReleaseFrame();}} release{duplication_.Get()};
        // Ignore hardware-pointer-only updates after the first surface.
        // Match the prior GDI path, which also omitted separate cursor composition.
        if(!pixels_.empty()&&info.LastPresentTime.QuadPart==0)return Result::idle;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> image;last_=resource.As(&image);if(FAILED(last_))return Result::failed;
        D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);
        if(d.Width!=UINT(width_)||d.Height!=UINT(height_)||d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM){last_=DXGI_ERROR_ACCESS_LOST;return Result::failed;}
        context_->CopyResource(staging_.Get(),image.Get());
        D3D11_MAPPED_SUBRESOURCE map{};last_=context_->Map(staging_.Get(),0,D3D11_MAP_READ,0,&map);
        if(FAILED(last_))return Result::failed;
        struct Unmap{ID3D11DeviceContext* ctx;ID3D11Texture2D* texture;~Unmap(){ctx->Unmap(texture,0);}} unmap{context_.Get(),staging_.Get()};
        if(!scaler_.copy(map.pData,map.RowPitch,pixels_)){last_=E_FAIL;return Result::failed;}
        return Result::updated;
    }
};
}
