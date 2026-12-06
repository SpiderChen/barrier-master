// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#include <memory>
#include <string>

class DisplayCapture {
public:
    DisplayCapture();
    ~DisplayCapture();
    // Read only the named, previously verified display. The buffer is valid
    // until the next read. A null result means the output is not ready.
    unsigned char* read(const std::wstring& device, int sourceWidth, int sourceHeight, int width, int height);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif
