#pragma once
// Vendor-neutral hardware-only Media Foundation MFT selection. Platform DLL is
// loaded lazily from System32 after a normal authorized session starts. The
// OpenH264 fallback remains usable if Windows media components are absent.
#include <windows.h>
#include <d3d11.h>
#include <d3d10.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <codecapi.h>
#include <strmif.h>
#include <wrl/client.h>
#include <chrono>
#include <string>
#include <vector>
#include <algorithm>
#include "H264.h"
#include "H264AnnexB.h"
#include "Nv12Conversion.h"
namespace rc::video {
using Microsoft::WRL::ComPtr;
class MfHardwareEncoder {
    HMODULE mf_=nullptr;
    bool com_=false,platform_=false;
    decltype(&::MFStartup) startup_=nullptr;
    decltype(&::MFShutdown) shutdown_=nullptr;
    decltype(&::MFTEnumEx) enum_=nullptr;
    using Enum2=HRESULT(WINAPI*)(GUID,UINT32,const MFT_REGISTER_TYPE_INFO*,const MFT_REGISTER_TYPE_INFO*,IMFAttributes*,IMFActivate***,UINT32*);
    Enum2 enum2_=nullptr;
    decltype(&::MFCreateAttributes) attrs_=nullptr;
    decltype(&::MFCreateMediaType) type_=nullptr;
    decltype(&::MFCreateSample) sample_=nullptr;
    decltype(&::MFCreateMemoryBuffer) mem_=nullptr;
    decltype(&::MFCreateAlignedMemoryBuffer) aligned_=nullptr;
    decltype(&::MFCreateDXGIDeviceManager) managerFn_=nullptr;
    decltype(&::MFCreateDXGISurfaceBuffer) surfaceFn_=nullptr;
    ComPtr<IMFActivate> activate_;
    ComPtr<IMFTransform> transform_;
    ComPtr<IMFMediaEventGenerator> events_;
    ComPtr<ICodecAPI> codec_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IMFDXGIDeviceManager> manager_;
    ComPtr<ID3D11VideoDevice> videoDevice_;
    ComPtr<ID3D11VideoContext> videoContext_;
    ComPtr<ID3D11VideoProcessorEnumerator> processorEnum_;
    ComPtr<ID3D11VideoProcessor> processor_;
    ComPtr<ID3D11Texture2D> bgraTexture_;
    ComPtr<ID3D11VideoProcessorInputView> inputView_;
    MFT_OUTPUT_STREAM_INFO outputInfo_{};
    DWORD inputId_=0,outputId_=0;
    unsigned credits_=0;
    int selectedAdapter_=-1;
    bool gpuInput_=false,first_=true,force_=true;
    int w_=0,h_=0,fps_=0,bitrate_=0;
    int64_t baseMs_=-1,lastSampleTime_=-1;
    std::vector<uint8_t> sequence_,nv12_;
    std::string name_="Media Foundation hardware";
    HRESULT last_=E_FAIL;
    std::string stage_="not initialized";
    template<class F> bool load(F&f,const char*n){f=reinterpret_cast<F>(GetProcAddress(mf_,n));return f!=nullptr;}
    bool ok(HRESULT hr,const char*stage){if(FAILED(hr)){last_=hr;stage_=stage;return false;}return true;}
    bool platform(){
        if(platform_)return true;
        const HRESULT ci=CoInitializeEx(nullptr,COINIT_MULTITHREADED);if(FAILED(ci)){last_=ci;stage_="COM initialization";return false;}com_=true;
        mf_=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!mf_){last_=HRESULT_FROM_WIN32(GetLastError());stage_="Media Foundation not installed";return false;}
        if(!load(startup_,"MFStartup")||!load(shutdown_,"MFShutdown")||!load(enum_,"MFTEnumEx")||!load(attrs_,"MFCreateAttributes")||!load(type_,"MFCreateMediaType")||!load(sample_,"MFCreateSample")||!load(mem_,"MFCreateMemoryBuffer")||!load(aligned_,"MFCreateAlignedMemoryBuffer")){last_=E_NOTIMPL;stage_="MF entry points";return false;}
        load(enum2_,"MFTEnum2");load(managerFn_,"MFCreateDXGIDeviceManager");load(surfaceFn_,"MFCreateDXGISurfaceBuffer");
        if(!ok(startup_(MF_VERSION,MFSTARTUP_FULL),"MFStartup"))return false;platform_=true;return true;
    }
    void releaseTransform(){
        if(transform_){transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH,0);transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING,0);if(manager_)transform_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,0);}
        events_.Reset();codec_.Reset();transform_.Reset();if(activate_)activate_->ShutdownObject();activate_.Reset();
        inputView_.Reset();bgraTexture_.Reset();processor_.Reset();processorEnum_.Reset();videoContext_.Reset();videoDevice_.Reset();manager_.Reset();context_.Reset();device_.Reset();
        credits_=0;gpuInput_=false;sequence_.clear();first_=force_=true;baseMs_=lastSampleTime_=-1;
    }
    void setU32(REFGUID key,ULONG value){if(codec_){VARIANT v{};v.vt=VT_UI4;v.ulVal=value;codec_->SetValue(&key,&v);}}
    void setBool(REFGUID key,bool value){if(codec_){VARIANT v{};v.vt=VT_BOOL;v.boolVal=value?VARIANT_TRUE:VARIANT_FALSE;codec_->SetValue(&key,&v);}}
    static uint64_t pair32(uint32_t a,uint32_t b){return uint64_t(a)<<32|b;}
    bool formats(bool gpu){
        ComPtr<IMFMediaType> out,in;if(!ok(type_(out.GetAddressOf()),"create output type")||!ok(type_(in.GetAddressOf()),"create input type"))return false;
        const auto basic=[&](IMFMediaType*t,REFGUID subtype){return SUCCEEDED(t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video))&&SUCCEEDED(t->SetGUID(MF_MT_SUBTYPE,subtype))&&SUCCEEDED(t->SetUINT64(MF_MT_FRAME_SIZE,pair32(w_,h_)))&&SUCCEEDED(t->SetUINT64(MF_MT_FRAME_RATE,pair32(fps_,1)))&&SUCCEEDED(t->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO,pair32(1,1)))&&SUCCEEDED(t->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));};
        if(!basic(out.Get(),MFVideoFormat_H264)||!basic(in.Get(),MFVideoFormat_NV12))return false;
        if(FAILED(out->SetUINT32(MF_MT_AVG_BITRATE,bitrate_)))return false;
        out->SetUINT32(MF_MT_MPEG2_PROFILE,eAVEncH264VProfile_Main);
        in->SetUINT32(MF_MT_DEFAULT_STRIDE,w_);in->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES,TRUE);in->SetUINT32(MF_MT_SAMPLE_SIZE,w_*h_*3/2);
        in->SetUINT32(MF_MT_YUV_MATRIX,MFVideoTransferMatrix_BT601);in->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,MFNominalRange_16_235);
        if(!ok(transform_->SetOutputType(outputId_,out.Get(),0),"set H264 output")){
            out->SetUINT32(MF_MT_MPEG2_PROFILE,eAVEncH264VProfile_Base);
            if(!ok(transform_->SetOutputType(outputId_,out.Get(),0),"set baseline H264 output"))return false;
        }
        if(!ok(transform_->SetInputType(inputId_,in.Get(),0),gpu?"set GPU NV12 input":"set system NV12 input"))return false;
        if(!ok(transform_->GetOutputStreamInfo(outputId_,&outputInfo_),"query encoder output"))return false;
        return true;
    }
    void headers(){
        ComPtr<IMFMediaType> t;UINT32 n=0;
        if(SUCCEEDED(transform_->GetOutputCurrentType(outputId_,t.GetAddressOf()))&&SUCCEEDED(t->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER,&n))&&n&&n<=65536){
            std::vector<uint8_t> tmp(n);if(SUCCEEDED(t->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,tmp.data(),n,&n))){tmp.resize(n);auto nh=inspectAnnexB(tmp.data(),tmp.size());if(nh.sps&&nh.pps)sequence_=std::move(tmp);}
        }
    }
    bool initGpu(IDXGIAdapter1* adapter){
        if(!adapter||!managerFn_||!surfaceFn_)return false;
        if(!ok(D3D11CreateDevice(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT|D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,device_.GetAddressOf(),nullptr,context_.GetAddressOf()),"create matched GPU device"))return false;
        ComPtr<ID3D10Multithread> mt;if(SUCCEEDED(device_.As(&mt)))mt->SetMultithreadProtected(TRUE);
        UINT token=0;if(!ok(managerFn_(&token,manager_.GetAddressOf()),"create DXGI manager")||!ok(manager_->ResetDevice(device_.Get(),token),"reset DXGI manager")||!ok(transform_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,reinterpret_cast<ULONG_PTR>(manager_.Get())),"attach DXGI manager"))return false;
        // GPU conversion is best effort; CPU NV12 upload can still use the hardware encoder.
        if(FAILED(device_.As(&videoDevice_))||FAILED(context_.As(&videoContext_)))return true;
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC d{};d.InputFrameFormat=D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;d.InputWidth=w_;d.InputHeight=h_;d.OutputWidth=w_;d.OutputHeight=h_;d.InputFrameRate={UINT(fps_),1};d.OutputFrameRate={UINT(fps_),1};d.Usage=D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if(FAILED(videoDevice_->CreateVideoProcessorEnumerator(&d,processorEnum_.GetAddressOf())))return true;
        UINT inSupport=0,outSupport=0;if(FAILED(processorEnum_->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM,&inSupport))||!(inSupport&D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT)||FAILED(processorEnum_->CheckVideoProcessorFormat(DXGI_FORMAT_NV12,&outSupport))||!(outSupport&D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT))return true;
        if(FAILED(videoDevice_->CreateVideoProcessor(processorEnum_.Get(),0,processor_.GetAddressOf())))return true;
        D3D11_TEXTURE2D_DESC tex{};tex.Width=w_;tex.Height=h_;tex.MipLevels=tex.ArraySize=1;tex.Format=DXGI_FORMAT_B8G8R8A8_UNORM;tex.SampleDesc.Count=1;tex.Usage=D3D11_USAGE_DEFAULT;tex.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device_->CreateTexture2D(&tex,nullptr,bgraTexture_.GetAddressOf())))return true;
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC vd{};vd.ViewDimension=D3D11_VPIV_DIMENSION_TEXTURE2D;vd.Texture2D.MipSlice=vd.Texture2D.ArraySlice=0;
        if(FAILED(videoDevice_->CreateVideoProcessorInputView(bgraTexture_.Get(),processorEnum_.Get(),&vd,inputView_.GetAddressOf())))return true;
        RECT r{0,0,w_,h_};videoContext_->VideoProcessorSetStreamFrameFormat(processor_.Get(),0,D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        videoContext_->VideoProcessorSetStreamSourceRect(processor_.Get(),0,TRUE,&r);videoContext_->VideoProcessorSetStreamDestRect(processor_.Get(),0,TRUE,&r);videoContext_->VideoProcessorSetOutputTargetRect(processor_.Get(),TRUE,&r);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE input{};input.RGB_Range=0;input.Nominal_Range=D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE output{};output.YCbCr_Matrix=0;output.Nominal_Range=D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        videoContext_->VideoProcessorSetStreamColorSpace(processor_.Get(),0,&input);videoContext_->VideoProcessorSetOutputColorSpace(processor_.Get(),&output);
        return true;
    }
    bool configure(IMFActivate* a,IDXGIAdapter1* adapter,bool useGpu){
        releaseTransform();activate_=a;
        if(!ok(a->ActivateObject(IID_PPV_ARGS(transform_.ReleaseAndGetAddressOf())),"activate encoder"))return false;
        ComPtr<IMFAttributes> attr;if(!ok(transform_->GetAttributes(attr.GetAddressOf()),"read encoder attributes"))return false;
        UINT32 async=0;if(FAILED(attr->GetUINT32(MF_TRANSFORM_ASYNC,&async))||!async)return false; // only hardware/async transforms
        if(!ok(attr->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK,TRUE),"unlock async encoder")||!ok(transform_.As(&events_),"encoder event queue"))return false;
        attr->SetUINT32(MF_LOW_LATENCY,TRUE);
        DWORD inCount=0,outCount=0;if(!ok(transform_->GetStreamCount(&inCount,&outCount),"stream count")||inCount!=1||outCount!=1)return false;
        inputId_=outputId_=0;const auto sid=transform_->GetStreamIDs(1,&inputId_,1,&outputId_);if(FAILED(sid)&&sid!=E_NOTIMPL)return false;
        transform_->QueryInterface(IID_ICodecAPI,reinterpret_cast<void**>(codec_.ReleaseAndGetAddressOf()));setBool(CODECAPI_AVLowLatencyMode,true);setU32(CODECAPI_AVEncCommonRateControlMode,eAVEncCommonRateControlMode_CBR);setU32(CODECAPI_AVEncCommonMeanBitRate,bitrate_);setU32(CODECAPI_AVEncMPVDefaultBPictureCount,0);setU32(CODECAPI_AVEncMPVGOPSize,fps_*2);
        gpuInput_=useGpu;if(gpuInput_&&!initGpu(adapter))return false;
        if(!formats(gpuInput_))return false;
        setBool(CODECAPI_AVLowLatencyMode,true);setU32(CODECAPI_AVEncCommonMeanBitRate,bitrate_);setU32(CODECAPI_AVEncCommonMaxBitRate,bitrate_+bitrate_/10);setU32(CODECAPI_AVEncMPVDefaultBPictureCount,0);
        if(!ok(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0),"begin encoding")||!ok(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0),"start encoding"))return false;
        headers();return true;
    }
    bool tryCandidates(IMFActivate** list,UINT32 count,IDXGIAdapter1* adapter){
        bool found=false;
        for(UINT32 j=0;j<count&&!found;++j){if(adapter)found=configure(list[j],adapter,true);if(!found)found=configure(list[j],nullptr,false);}
        for(UINT32 j=0;j<count;++j)if(list[j])list[j]->Release();CoTaskMemFree(list);
        if(!found)releaseTransform();return found;
    }
    bool makeSample(const uint8_t* bgra,int stride,int64_t pts,ComPtr<IMFSample>&s){
        if(!ok(sample_(s.ReleaseAndGetAddressOf()),"allocate input sample"))return false;
        ComPtr<IMFMediaBuffer> buffer;const size_t bytes=size_t(w_)*h_*3/2;
        if(gpuInput_){
            ComPtr<ID3D11Texture2D> nv;D3D11_TEXTURE2D_DESC d{};d.Width=w_;d.Height=h_;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_NV12;d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET;
            bool converted=false;
            if(inputView_&&processor_&&SUCCEEDED(device_->CreateTexture2D(&d,nullptr,nv.GetAddressOf()))){
                ComPtr<ID3D11VideoProcessorOutputView> view;D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ov{};ov.ViewDimension=D3D11_VPOV_DIMENSION_TEXTURE2D;ov.Texture2D.MipSlice=0;
                if(SUCCEEDED(videoDevice_->CreateVideoProcessorOutputView(nv.Get(),processorEnum_.Get(),&ov,view.GetAddressOf()))){
                    context_->UpdateSubresource(bgraTexture_.Get(),0,nullptr,bgra,UINT(stride),0);D3D11_VIDEO_PROCESSOR_STREAM stream{};stream.Enable=TRUE;stream.pInputSurface=inputView_.Get();converted=SUCCEEDED(videoContext_->VideoProcessorBlt(processor_.Get(),view.Get(),0,1,&stream));
                }
            }
            if(!converted){ // hardware encoder stays selected even if GPU color conversion is unavailable
                if(inputView_){inputView_.Reset();bgraTexture_.Reset();processor_.Reset();const auto p=name_.find("-GPU-convert");if(p!=std::string::npos)name_.replace(p,12,"-CPU-convert");}
                nv.Reset();d.BindFlags=0;nv12_.resize(bytes);if(!bgraToNv12(bgra,w_,h_,stride,nv12_.data(),nv12_.size()))return false;
                D3D11_SUBRESOURCE_DATA src{};src.pSysMem=nv12_.data();src.SysMemPitch=w_;src.SysMemSlicePitch=static_cast<UINT>(bytes);
                if(!ok(device_->CreateTexture2D(&d,&src,nv.GetAddressOf()),"upload NV12 texture"))return false;
            }
            context_->Flush();
            if(!ok(surfaceFn_(__uuidof(ID3D11Texture2D),nv.Get(),0,FALSE,buffer.GetAddressOf()),"wrap NV12 surface"))return false;
            DWORD capacity=0;if(SUCCEEDED(buffer->GetMaxLength(&capacity))&&capacity>=bytes)buffer->SetCurrentLength(static_cast<DWORD>(bytes));
        }else{
            if(!ok(mem_(static_cast<DWORD>(bytes),buffer.GetAddressOf()),"allocate NV12 input"))return false;
            BYTE* data=nullptr;DWORD capacity=0;if(!ok(buffer->Lock(&data,&capacity,nullptr),"lock NV12 input"))return false;
            const bool converted=bgraToNv12(bgra,w_,h_,stride,data,capacity);buffer->Unlock();if(!converted||FAILED(buffer->SetCurrentLength(static_cast<DWORD>(bytes))))return false;
        }
        if(!ok(s->AddBuffer(buffer.Get()),"add NV12 buffer"))return false;
        if(baseMs_<0)baseMs_=pts;const int64_t time=std::max(lastSampleTime_+1,std::max<int64_t>(0,pts-baseMs_)*10000);lastSampleTime_=time;
        return SUCCEEDED(s->SetSampleTime(time))&&SUCCEEDED(s->SetSampleDuration(10000000/fps_));
    }
    bool readOutput(std::vector<uint8_t>&out){
        ComPtr<IMFSample> supplied;MFT_OUTPUT_DATA_BUFFER data{};data.dwStreamID=outputId_;
        if(!(outputInfo_.dwFlags&(MFT_OUTPUT_STREAM_PROVIDES_SAMPLES|MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))){
            const DWORD size=std::max<DWORD>(outputInfo_.cbSize,std::min<size_t>(maxAccessUnitBytes,size_t(w_)*h_*2));if(!size||size>maxAccessUnitBytes)return false;
            ComPtr<IMFMediaBuffer>b;if(FAILED(sample_(supplied.GetAddressOf()))||FAILED(aligned_(size,outputInfo_.cbAlignment,b.GetAddressOf()))||FAILED(supplied->AddBuffer(b.Get())))return false;data.pSample=supplied.Get();
        }
        DWORD status=0;const HRESULT hr=transform_->ProcessOutput(0,1,&data,&status);if(data.pEvents)data.pEvents->Release();
        ComPtr<IMFSample> returned;if(data.pSample==supplied.Get())returned=supplied;else if(data.pSample)returned.Attach(data.pSample);
        if(hr==MF_E_TRANSFORM_STREAM_CHANGE){
            for(DWORD i=0;i<32;++i){ComPtr<IMFMediaType> type;if(FAILED(transform_->GetOutputAvailableType(outputId_,i,type.GetAddressOf())))break;GUID subtype{};UINT64 dims=0;if(SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE,&subtype))&&subtype==MFVideoFormat_H264&&SUCCEEDED(type->GetUINT64(MF_MT_FRAME_SIZE,&dims))&&dims==pair32(w_,h_)&&SUCCEEDED(transform_->SetOutputType(outputId_,type.Get(),0))){headers();return SUCCEEDED(transform_->GetOutputStreamInfo(outputId_,&outputInfo_));}}
            return ok(hr,"unsupported encoder stream change");
        }
        if(hr==MF_E_TRANSFORM_NEED_MORE_INPUT)return true;if(!ok(hr,"read encoder output")||!returned)return false;
        ComPtr<IMFMediaBuffer>b;if(!ok(returned->ConvertToContiguousBuffer(b.GetAddressOf()),"contiguous H264 output"))return false;
        BYTE* p=nullptr;DWORD length=0;if(!ok(b->Lock(&p,nullptr,&length),"lock H264 output"))return false;
        std::vector<uint8_t> bytes;const bool normalized=normalizeH264(p,length,bytes);b->Unlock();if(!normalized)return false;
        const auto nal=inspectAnnexB(bytes.data(),bytes.size());if(!nal.picture){if(nal.sps&&nal.pps)sequence_=std::move(bytes);return true;}
        if(nal.idr)headers();if(!withParameterSets(bytes,sequence_,first_)){last_=E_FAIL;stage_="missing initial IDR/parameter sets";return false;}
        first_=false;out=std::move(bytes);return true;
    }
    bool nextEvent(MediaEventType&type){ComPtr<IMFMediaEvent> ev;HRESULT hr=events_->GetEvent(MF_EVENT_FLAG_NO_WAIT,ev.GetAddressOf());if(hr==MF_E_NO_EVENTS_AVAILABLE){type=MEUnknown;return true;}
        if(!ok(hr,"hardware event")||!ev)return false;HRESULT eventStatus=S_OK;if(FAILED(ev->GetStatus(&eventStatus))||FAILED(eventStatus))return ok(eventStatus==S_OK?E_FAIL:eventStatus,"hardware event rejected");return ok(ev->GetType(&type),"hardware event type");}
public:
    MfHardwareEncoder()=default;MfHardwareEncoder(const MfHardwareEncoder&)=delete;MfHardwareEncoder&operator=(const MfHardwareEncoder&)=delete;
    ~MfHardwareEncoder(){reset();}
    void reset(){releaseTransform();if(platform_&&shutdown_)shutdown_();platform_=false;if(mf_)FreeLibrary(mf_);mf_=nullptr;if(com_)CoUninitialize();com_=false;nv12_.clear();}
    std::string failure()const{return stage_+" HRESULT="+std::to_string(static_cast<uint32_t>(last_));}
    const std::string& engine()const{return name_;}
    int selectedAdapter()const{return selectedAdapter_;}
    bool start(int w,int h,int fps,int bitrate,UINT vendor=0,int startIndex=0,bool preferGpu=true){
        if(!validSize(w,h)||fps<1||fps>60)return false;
        if(!platform())return false;w_=w;h_=h;fps_=fps;bitrate_=bitrate;selectedAdapter_=-1;
        MFT_REGISTER_TYPE_INFO out{MFMediaType_Video,MFVideoFormat_H264};constexpr UINT32 flags=MFT_ENUM_FLAG_HARDWARE|MFT_ENUM_FLAG_SORTANDFILTER;
        // SDK attribute {1D39518C-E220-4DA8-A07F-BA172552D6B1}; define locally for older SDK headers.
        constexpr GUID adapterLuid{0x1d39518c,0xe220,0x4da8,{0xa0,0x7f,0xba,0x17,0x25,0x52,0xd6,0xb1}};
        ComPtr<IDXGIFactory1> factory;
        if(enum2_&&SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))){
            for(UINT i=static_cast<UINT>(std::max(0,startIndex));i<16;++i){ComPtr<IDXGIAdapter1> adapter;HRESULT hr=factory->EnumAdapters1(i,adapter.GetAddressOf());if(FAILED(hr))break;DXGI_ADAPTER_DESC1 d{};if(FAILED(adapter->GetDesc1(&d))||(d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)||(vendor&&d.VendorId!=vendor))continue;
                ComPtr<IMFAttributes> attr;if(FAILED(attrs_(attr.GetAddressOf(),1))||FAILED(attr->SetBlob(adapterLuid,reinterpret_cast<const UINT8*>(&d.AdapterLuid),sizeof(d.AdapterLuid))))continue;
                IMFActivate** list=nullptr;UINT32 count=0;if(SUCCEEDED(enum2_(MFT_CATEGORY_VIDEO_ENCODER,flags,nullptr,&out,attr.Get(),&list,&count))&&tryCandidates(list,count,preferGpu?adapter.Get():nullptr)){
                    selectedAdapter_=static_cast<int>(i);
                    name_=d.VendorId==0x1002?"MF-AMD":d.VendorId==0x10de?"MF-NVIDIA":d.VendorId==0x8086?"MF-Intel":"MF-hardware";
                    name_+=gpuInput_?(inputView_?"-DXGI-input-GPU-convert":"-DXGI-input-CPU-convert"):"-system-input";return true;}
            }
        }
        if(vendor||startIndex>0){last_=E_NOTIMPL;stage_="no compatible hardware encoder on selected adapter(s)";return false;}
        IMFActivate** list=nullptr;UINT32 count=0;if(ok(enum_(MFT_CATEGORY_VIDEO_ENCODER,flags,nullptr,&out,&list,&count),"enumerate hardware H264 encoders")&&count&&tryCandidates(list,count,nullptr)){name_="MF-hardware-system-input";return true;}if(list&&count==0)CoTaskMemFree(list);
        if(!count){last_=E_NOTIMPL;stage_="no compatible hardware H264 MFT";}return false;
    }
    bool encode(const uint8_t*bgra,int stride,int64_t pts,std::vector<uint8_t>&out){
        out.clear();if(!transform_||!events_||!bgra||stride<w_*4)return false;
        using Clock=std::chrono::steady_clock;auto deadline=Clock::now()+std::chrono::milliseconds(first_?700:200);
        while(!credits_&&Clock::now()<deadline){MediaEventType t;if(!nextEvent(t))return false;if(t==METransformNeedInput)++credits_;else if(t==METransformHaveOutput){std::vector<uint8_t> discarded;if(!readOutput(discarded)||!discarded.empty())return false;}else if(t==MEUnknown)Sleep(1);}
        if(!credits_){last_=HRESULT_FROM_WIN32(ERROR_TIMEOUT);stage_="hardware encoder input timeout";return false;}
        ComPtr<IMFSample>s;if(!makeSample(bgra,stride,pts,s))return false;
        if(force_){setU32(CODECAPI_AVEncVideoForceKeyFrame,1);force_=false;}
        if(!ok(transform_->ProcessInput(inputId_,s.Get(),0),"submit hardware input"))return false;--credits_;
        deadline=Clock::now()+std::chrono::milliseconds(first_?700:200);
        while(Clock::now()<deadline){MediaEventType t;if(!nextEvent(t))return false;if(t==METransformNeedInput)credits_=std::min(credits_+1,16u);else if(t==METransformHaveOutput){if(!readOutput(out))return false;if(!out.empty())return true;}else if(t==MEUnknown)Sleep(1);}
        last_=HRESULT_FROM_WIN32(ERROR_TIMEOUT);stage_="hardware encoder output timeout";return false;
    }
    bool changeBitrate(int bitrate){
        if(!codec_||bitrate<=0)return false;VARIANT value{};value.vt=VT_UI4;value.ulVal=bitrate;
        if(FAILED(codec_->SetValue(&CODECAPI_AVEncCommonMeanBitRate,&value)))return false;
        value.ulVal=bitrate+bitrate/10;codec_->SetValue(&CODECAPI_AVEncCommonMaxBitRate,&value);bitrate_=bitrate;return true;
    }
    void forceKeyframe(){force_=true;}
};
}
