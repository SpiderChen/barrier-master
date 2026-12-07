// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "server/DisplayVideoEncoder.h"
#include "barrier/DisplayWire.h"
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
HRESULT setCodec(ICodecAPI* codec, const GUID& setting, ULONG v, bool boolean = false) {
    if (!codec) return E_NOINTERFACE;
    VARIANT value{};
    value.vt = boolean ? VT_BOOL : VT_UI4;
    if (boolean) value.boolVal = v ? VARIANT_TRUE : VARIANT_FALSE;
    else value.ulVal = v;
    return codec->SetValue(&setting,&value);
}
bool videoType(IMFMediaType* type,const GUID& format,unsigned w,unsigned h) {
    return SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)) &&
           SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE,format)) &&
           SUCCEEDED(MFSetAttributeSize(type,MF_MT_FRAME_SIZE,w,h)) &&
           SUCCEEDED(MFSetAttributeRatio(type,MF_MT_FRAME_RATE,60,1)) &&
           SUCCEEDED(MFSetAttributeRatio(type,MF_MT_PIXEL_ASPECT_RATIO,1,1)) &&
           SUCCEEDED(type->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
}
// NV12 stores one chroma sample for each 2x2 block of desktop pixels.
void toNV12(const BYTE* src, BYTE* out, int w, int h) {
    BYTE* uv = out + w*h;
    for (int y = 0; y < h; y += 2) {
        for (int x = 0; x < w; x += 2) {
            int red = 0, green = 0, blue = 0;
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    const int i = (y+dy)*w + x+dx;
                    const BYTE* p = src + 4*i;
                    out[i] = static_cast<BYTE>(16 + ((66*p[2]+129*p[1]+25*p[0]+128)>>8));
                    blue += p[0]; green += p[1]; red += p[2];
                }
            }
            uv[(y/2)*w+x] = static_cast<BYTE>(128 + ((-38*red-74*green+112*blue+512)>>10));
            uv[(y/2)*w+x+1] = static_cast<BYTE>(128 + ((112*red-94*green-18*blue+512)>>10));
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
        // Let a scene cut spend more bytes. The transport paces completed
        // pictures against the link budget, including large intra frames.
        const ULONG quality = bitrate <= 8000000 ? 70 : 85;
        if (FAILED(setCodec(codec.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality)) ||
            FAILED(setCodec(codec.Get(), CODECAPI_AVEncCommonQuality, quality))) return false;
        ComPtr<IMFMediaType> in,out;
        if (FAILED(MFCreateMediaType(&out)) || !videoType(out.Get(),MFVideoFormat_H264,w,h) ||
            FAILED(out->SetUINT32(MF_MT_AVG_BITRATE,bitrate)) ||
            FAILED(out->SetUINT32(MF_MT_MPEG2_PROFILE,66)) ||
            FAILED(candidate->SetOutputType(0,out.Get(),0)) ||
            FAILED(MFCreateMediaType(&in)) || !videoType(in.Get(),MFVideoFormat_NV12,w,h) ||
            FAILED(candidate->SetInputType(0,in.Get(),0)) ||
            FAILED(candidate->GetOutputStreamInfo(0,&output))) return false;
        candidate->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0);
        candidate->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0);
        encoder=std::move(candidate);
        return true;
    }
};
DisplayVideoEncoder::DisplayVideoEncoder() = default;
DisplayVideoEncoder::~DisplayVideoEncoder() = default;
bool DisplayVideoEncoder::encode(const unsigned char* src,int w,int h,unsigned bitrate,std::string& bytes) {
    bytes.clear();
    if (w < 2 || h < 2 || w%2 || h%2) return false;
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
    toNV12(src,p,w,h);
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
    if (length && length<=display_wire::maxVideoAccessUnit) bytes.assign(reinterpret_cast<const char*>(p),length);
    data->Unlock();
    return bytes.size()==length;
}
#endif
