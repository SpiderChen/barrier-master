// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <cstdint>

namespace display_wire {
// Each message begins with an operation byte. O=open, C=close, P=poll,
// S=preferred pixel width,height, R=release held inputs, M=pointer (normalized x,y,button mask), W=wheel
// (signed x,y), K=virtual key (code,pressed), T=UTF-16 text.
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
// Clients that never send a preferred size expect the original 720p limit.
constexpr unsigned maxDisplays = 4;
// H carries start/end flags, canvas dimensions and a fragment of one Annex B access unit.
constexpr unsigned maxVideoAccessUnit = 2*1024*1024;
constexpr int legacyWidth = 1280;
constexpr int legacyHeight = 720;
constexpr int maxLongEdge = 3840;
constexpr int maxShortEdge = 2160;
inline bool validSize(unsigned w, unsigned h) {
    return w && h && w <= maxLongEdge && h <= maxLongEdge &&
           (w <= maxShortEdge || h <= maxShortEdge);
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
