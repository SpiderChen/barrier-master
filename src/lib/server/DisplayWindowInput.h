// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#include <windows.h>
#include <map>
#include <string>

// Directed input for applications on the leased display. Keep the viewer's
// pointer, drag target and typing target separate from the desktop input queue.
class DisplayWindowInput {
public:
    void dispatch(const std::string&, const RECT& monitor);
    void release();
    bool hasTypingTarget() const { return typing_.valid(); }
    bool hasPressedButtons() const { return held_ != 0; }
private:
    struct Target {
        HWND window = nullptr;
        DWORD process = 0;
        bool valid() const;
    };
    static Target hitTest(POINT, const RECT&);
    static bool onDisplay(Target, const RECT&);
    void buttons(Target, unsigned mask);
    POINT point_{};
    Target drag_, typing_;
    unsigned held_ = 0;
    int editAnchor_ = -1;
    bool pushButton_ = false;
    std::map<unsigned, Target> keys_;
};
#endif
