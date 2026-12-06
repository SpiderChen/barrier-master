// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <cstdint>

namespace display_wire {
// Each message begins with an operation byte. O=open, C=close, P=poll,
// R=release held inputs, M=pointer (normalized x,y,button mask), W=wheel
// (signed x,y), K=virtual key (code,pressed), T=UTF-16 text.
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
constexpr int width = 1280;
constexpr int height = 720;
constexpr int bytes_per_second = 125000;
constexpr unsigned max_update = 32768;
}
