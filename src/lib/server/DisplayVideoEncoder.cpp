// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "server/DisplayVideoEncoder.h"
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <codecapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>

using Microsoft::WRL::ComPtr;
namespace {
void setCodec(ICodecAPI* codec, const GUID& setting, ULONG v, bool boolean = false) {
    if (!codec) return;
    VARIANT value{};
    value.vt = boolean ? VT_BOOL : VT_UI4;
    if (boolean) value.boolVal = v ? VARIANT_TRUE : VARIANT_FALSE;
    else value.ulVal = v;
    codec->SetValue(&setting,&value);
}
bool videoType(IMFMediaType* type,const GUID& format,unsigned w,unsigned h) {
    return SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)) &&
           SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE,format)) &&
           SUCCEEDED(MFSetAttributeSize(type,MF_MT_FRAME_SIZE,w,h)) &&
           SUCCEEDED(MFSetAttributeRatio(type,MF_MT_FRAME_RATE,60,1)) &&
           SUCCEEDED(MFSetAttributeRatio(type,MF_MT_PIXEL_ASPECT_RATIO,1,1)) &&
           SUCCEEDED(type->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
}
void toNV12(const BYTE* src,int sw,int sh,BYTE* out,int w,int h) {
    BYTE* uv=out+w*h;
    for (int y=0;y<h;y++) {
        const BYTE* line=src+(y*sh/h)*sw*4;
        for (int x=0;x<w;x++) {
            const BYTE* p=line+4*(x*sw/w);
            int b=p[0],g=p[1],r=p[2];
            out[y*w+x]=static_cast<BYTE>(16+((66*r+129*g+25*b+128)>>8));
            if (!(y%2) && !(x%2)) {
                uv[(y/2)*w+x]=static_cast<BYTE>(128+((-38*r-74*g+112*b+128)>>8));
                uv[(y/2)*w+x+1]=static_cast<BYTE>(128+((112*r-94*g-18*b+128)>>8));
            }
        }
    }
}
}
struct DisplayVideoEncoder::Impl {
    bool com=false,mf=false;
    ComPtr<IMFTransform> encoder;
    int width=0,height=0;
    unsigned rate=0;
    LONGLONG frame=0;
    MFT_OUTPUT_STREAM_INFO output{};
    Impl() {
        const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        com=SUCCEEDED(hr);
        if (com || hr==RPC_E_CHANGED_MODE) mf=SUCCEEDED(MFStartup(MF_VERSION,MFSTARTUP_LITE));
    }
    ~Impl() {
        encoder.Reset();
        if (mf) MFShutdown();
        if (com) CoUninitialize();
    }
    bool configure(int w,int h,unsigned bitrate) {
        encoder.Reset();
        width=w; height=h; rate=bitrate; frame=0;
        if (!mf) return false;
        ComPtr<IMFTransform> candidate;
        if (FAILED(CoCreateInstance(CLSID_CMSH264EncoderMFT,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(candidate.GetAddressOf())))) return false;
        ComPtr<ICodecAPI> codec;
        candidate->QueryInterface(IID_ICodecAPI,reinterpret_cast<void**>(codec.GetAddressOf()));
        setCodec(codec.Get(), CODECAPI_AVLowLatencyMode,1,true);
        setCodec(codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount,0);
        setCodec(codec.Get(), CODECAPI_AVEncCommonRateControlMode,eAVEncCommonRateControlMode_CBR);
        setCodec(codec.Get(), CODECAPI_AVEncCommonQualityVsSpeed,5);
        setCodec(codec.Get(), CODECAPI_AVEncCommonMeanBitRate,bitrate);
        setCodec(codec.Get(), CODECAPI_AVEncCommonMaxBitRate,bitrate);
        setCodec(codec.Get(), CODECAPI_AVEncCommonBufferSize,bitrate/8/4);
        ComPtr<IMFMediaType> in,out;
        if (FAILED(MFCreateMediaType(&out)) || !videoType(out.Get(),MFVideoFormat_H264,w,h) ||
            FAILED(out->SetUINT32(MF_MT_AVG_BITRATE,bitrate)) ||
            FAILED(out->SetUINT32(MF_MT_MPEG2_PROFILE,66)) ||
            FAILED(candidate->SetOutputType(0,out.Get(),0)) ||
            FAILED(MFCreateMediaType(&in)) || !videoType(in.Get(),MFVideoFormat_NV12,w,h) ||
            FAILED(candidate->SetInputType(0,in.Get(),0)) ||
            FAILED(candidate->GetOutputStreamInfo(0,&output))) return false;
        // Set the QP floor after type negotiation. On busy desktops the first
        // intra frame can otherwise consume hundreds of milliseconds of link time.
        setCodec(codec.Get(), CODECAPI_AVEncVideoMinQP,bitrate<=1500000 ? 40 : bitrate<=8000000 ? 33 : 27);
        candidate->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0);
        candidate->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0);
        encoder=std::move(candidate);
        return true;
    }
};
DisplayVideoEncoder::DisplayVideoEncoder() = default;
DisplayVideoEncoder::~DisplayVideoEncoder() = default;
void DisplayVideoEncoder::restart() { if (impl_) impl_->width=0; }
bool DisplayVideoEncoder::encode(const unsigned char* src,int sw,int sh,int w,int h,unsigned bitrate,std::string& bytes) {
    bytes.clear();
    if (!impl_) impl_.reset(new Impl);
    auto& e=*impl_;
    if (e.width!=w || e.height!=h || e.rate!=bitrate) e.configure(w,h,bitrate);
    if (!e.encoder) return false;
    const DWORD n=w*h*3/2;
    ComPtr<IMFMediaBuffer> input;
    ComPtr<IMFSample> sample;
    BYTE* p=nullptr;
    if (FAILED(MFCreateMemoryBuffer(n,&input)) || FAILED(MFCreateSample(&sample)) ||
        FAILED(input->Lock(&p,nullptr,nullptr))) return false;
    toNV12(src,sw,sh,p,w,h);
    input->Unlock();
    input->SetCurrentLength(n); sample->AddBuffer(input.Get());
    sample->SetSampleTime(e.frame*10000000/60);
    sample->SetSampleDuration((e.frame+1)*10000000/60-e.frame*10000000/60);
    ++e.frame;
    if (FAILED(e.encoder->ProcessInput(0,sample.Get(),0))) return false;
    MFT_OUTPUT_DATA_BUFFER output{};
    ComPtr<IMFSample> result;
    if (!(e.output.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {
        ComPtr<IMFMediaBuffer> buf;
        if (FAILED(MFCreateSample(&result)) || FAILED(MFCreateMemoryBuffer(std::max<DWORD>(e.output.cbSize,w*h),&buf)) ||
            FAILED(result->AddBuffer(buf.Get()))) return false;
        output.pSample=result.Get();
    }
    DWORD flags=0;
    const HRESULT hr=e.encoder->ProcessOutput(0,1,&output,&flags);
    if (output.pEvents) output.pEvents->Release();
    if (!result && output.pSample) result.Attach(output.pSample);
    if (hr==MF_E_TRANSFORM_NEED_MORE_INPUT) return true;
    if (FAILED(hr) || !result) return false;
    ComPtr<IMFMediaBuffer> data;
    DWORD length=0;
    if (FAILED(result->ConvertToContiguousBuffer(&data)) || FAILED(data->Lock(&p,nullptr,&length))) return false;
    if (length && length<=2*1024*1024) bytes.assign(reinterpret_cast<const char*>(p),length);
    data->Unlock();
    return bytes.size()==length;
}
#endif
