// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <string>
#include <cstdint>

namespace display_wire {
// Each message begins with an operation byte. O=open, C=close, P=poll,
// S=preferred pixel width,height, R=release held inputs, M=pointer (normalized x,y,button mask), W=wheel
// (signed x,y), K=virtual key (code,pressed), T=UTF-16 text.
// W? / W+ negotiate W with normalized pointer x,y followed by signed wheel x,y.
// U? negotiates a six-byte input prefix: U, H (host on client) or L (local),
// and a big-endian generation. Echo it on inputs so late events expire at handoff.
// Lowercase m,w,k,t select directed window input. A acknowledges support after S.
// V=full width,height,preview width,height + JPEG.
// Replies: B=capture pending, N=no pixels, E=error text, F=frame width,height,x,y,w,h + JPEG.
inline unsigned word(const char* p) {
    return (static_cast<uint8_t>(p[0]) << 8) | static_cast<uint8_t>(p[1]);
}
inline void append(std::string& out, unsigned value) {
    out.push_back(static_cast<char>(value >> 8));
    out.push_back(static_cast<char>(value));
}
// Identifies input destined for the host desktop to its own sharing hook.
constexpr uintptr_t windowsInputTag = 0x42584450;
// A host cursor warp when Barrier hands control back from a viewer.
constexpr uintptr_t windowsReturnTag = 0x42585250;
// Quartz converts scroll units for Mac applications. Carry the original
// signed Barrier deltas alongside the event for a Windows viewer round trip.
constexpr uint64_t macWheelTag = UINT64_C(0x4258574800000000);
inline uint64_t macWheelData(int x, int y) {
    return macWheelTag | (uint64_t(uint16_t(x))<<16) | uint16_t(y);
}
// Clients that never send a preferred size expect the original 720p limit.
constexpr unsigned maxDisplays = 4;
// H carries start/end flags, canvas dimensions and a fragment of one Annex B access unit.
constexpr unsigned maxVideoAccessUnit = 2*1024*1024;
constexpr int legacyWidth = 1280;
constexpr int legacyHeight = 720;
// Keep accepting frames already in flight from peers with the older 4K limit.
inline bool validSize(unsigned w, unsigned h) {
    return w && h && w <= 3840 && h <= 3840 && (w <= 2160 || h <= 2160);
}
constexpr int maxLongEdge = 2560;
constexpr int maxShortEdge = 1440;
inline bool supportedResolution(unsigned w, unsigned h) {
    return w && h && std::max<unsigned>(w,h) <= maxLongEdge && std::min<unsigned>(w,h) <= maxShortEdge;
}
inline void limitResolution(int& w, int& h) {
    if (w <= 0 || h <= 0 || supportedResolution(w,h)) return;
    const int maxW = w >= h ? maxLongEdge : maxShortEdge;
    const int maxH = w >= h ? maxShortEdge : maxLongEdge;
    if (int64_t(w) * maxH >= int64_t(h) * maxW) {
        h = std::max<int>(1, int(int64_t(h) * maxW / w));
        w = maxW;
    } else {
        w = std::max<int>(1, int(int64_t(w) * maxH / h));
        h = maxH;
    }
}
constexpr int bytes_per_second = 125000;
constexpr unsigned max_update = 32768; // Receive limit for existing peers.
// An image must leave room for audio and input on the same ordered TLS stream.
constexpr unsigned imageBurstBytes = 6144;
constexpr unsigned imageQueueWatermark = 1024;
inline bool imageMayQueue(unsigned queuedBytes) {
    return queuedBytes <= imageQueueWatermark;
}
}
