// SPDX-License-Identifier: GPL-2.0-or-later
#include "MacDisplayVideo.h"
#include <VideoToolbox/VideoToolbox.h>
#include <QtEndian>
#include "barrier/DisplayWire.h"

namespace {
int startCode(const QByteArray& bytes,int begin,int& length) {
    for (int i=begin;i+2<bytes.size();++i) {
        if (bytes[i] || bytes[i+1]) continue;
        if (bytes[i+2]==1) { length=3; return i; }
        if (i+3<bytes.size() && !bytes[i+2] && bytes[i+3]==1) { length=4; return i; }
    }
    return -1;
}
void received(void*,void* ref,OSStatus status,VTDecodeInfoFlags,CVImageBufferRef frame,CMTime,CMTime) {
    if (status || !frame || CVPixelBufferGetPixelFormatType(frame)!=kCVPixelFormatType_32BGRA ||
        CVPixelBufferLockBaseAddress(frame,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess) return;
    const auto* data=static_cast<const uchar*>(CVPixelBufferGetBaseAddress(frame));
    auto* image=static_cast<QImage*>(ref);
    *image=QImage(data,int(CVPixelBufferGetWidth(frame)),int(CVPixelBufferGetHeight(frame)),
                  int(CVPixelBufferGetBytesPerRow(frame)),QImage::Format_RGB32).copy();
    CVPixelBufferUnlockBaseAddress(frame,kCVPixelBufferLock_ReadOnly);
}
}
struct MacDisplayVideo::Impl {
    QByteArray sps,pps;
    CMVideoFormatDescriptionRef format=nullptr;
    VTDecompressionSessionRef decoder=nullptr;
    void reset() {
        if (decoder) { VTDecompressionSessionInvalidate(decoder); CFRelease(decoder); decoder=nullptr; }
        if (format) { CFRelease(format); format=nullptr; }
    }
    ~Impl() { reset(); }
    bool open() {
        if (sps.isEmpty() || pps.isEmpty()) return false;
        const uint8_t* params[]={reinterpret_cast<const uint8_t*>(sps.constData()),reinterpret_cast<const uint8_t*>(pps.constData())};
        size_t sizes[]={size_t(sps.size()),size_t(pps.size())};
        if (CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr,2,params,sizes,4,&format)) return false;
        auto dims=CMVideoFormatDescriptionGetDimensions(format);
        if (!display_wire::validSize(dims.width,dims.height)) return false;
        int pixelFormat=kCVPixelFormatType_32BGRA;
        auto number=CFNumberCreate(nullptr,kCFNumberIntType,&pixelFormat);
        const void* key=kCVPixelBufferPixelFormatTypeKey;
        const void* value=number;
        auto attrs=CFDictionaryCreate(nullptr,&key,&value,1,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
        VTDecompressionOutputCallbackRecord cb={received,nullptr};
        OSStatus status=VTDecompressionSessionCreate(nullptr,format,nullptr,attrs,&cb,&decoder);
        CFRelease(attrs); CFRelease(number);
        if (!status) VTSessionSetProperty(decoder,kVTDecompressionPropertyKey_RealTime,kCFBooleanTrue);
        return !status;
    }
};
MacDisplayVideo::MacDisplayVideo() : impl_(new Impl) {}
MacDisplayVideo::~MacDisplayVideo()=default;
bool MacDisplayVideo::decode(const QByteArray& annexB,QImage& image) {
    auto& s=*impl_;
    int prefix=0,pos=startCode(annexB,0,prefix);
    QByteArray avcc;
    while (pos>=0) {
        int begin=pos+prefix;
        pos=startCode(annexB,begin,prefix);
        int length=(pos<0?annexB.size():pos)-begin;
        if (length<=0) continue;
        int type=annexB[begin]&31;
        if (type==7 || type==8) {
            auto& stored=type==7?s.sps:s.pps;
            auto param=annexB.mid(begin,length);
            if (stored!=param) { s.reset(); stored=param; }
        } else if (type==1 || type==5) {
            quint32 size=qToBigEndian(quint32(length));
            avcc.append(reinterpret_cast<const char*>(&size),4);
            avcc.append(annexB.constData()+begin,length);
        }
    }
    if (avcc.isEmpty() || (!s.decoder && !s.open())) return false;
    CMBlockBufferRef block=nullptr;
    if (CMBlockBufferCreateWithMemoryBlock(nullptr,avcc.data(),avcc.size(),kCFAllocatorNull,nullptr,0,avcc.size(),0,&block)) return false;
    size_t size=avcc.size();
    CMSampleBufferRef sample=nullptr;
    OSStatus status=CMSampleBufferCreateReady(nullptr,block,s.format,1,0,nullptr,1,&size,&sample);
    if (!status) {
        // No asynchronous or temporal flags. The callback finishes before the
        // sample bytes and the output image leave the calling thread.
        status=VTDecompressionSessionDecodeFrame(s.decoder,sample,0,&image,nullptr);
        CFRelease(sample);
    }
    CFRelease(block);
    return !status && !image.isNull();
}
