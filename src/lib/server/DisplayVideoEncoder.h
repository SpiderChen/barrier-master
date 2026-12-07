// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#include <memory>
#include <string>

// One low-delay Media Foundation encoder on the capture thread, per monitor.
class DisplayVideoEncoder {
public:
    DisplayVideoEncoder();
    ~DisplayVideoEncoder();
    bool encode(const unsigned char* bgra, int width, int height, unsigned bitrate, std::string& annexB);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif
