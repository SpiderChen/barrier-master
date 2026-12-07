// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#include <memory>
#include <string>

class WindowsExtendedDisplay {
public:
    WindowsExtendedDisplay();
    ~WindowsExtendedDisplay();
    bool routingShape(int& x, int& y, int& w, int& h) const;
    bool draggingAtViewerEdge(int x, int y, int zone) const;
    std::string open();
    void releaseInput();
    std::string changeInputRoute(bool hostControlsClient);
    std::string request(const std::string& message, bool hostControlsClient);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif
