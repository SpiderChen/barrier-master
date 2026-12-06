// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef _WIN32
#include <functional>
#include <string>

// The GUI supplies a Unix socket path inside its private temporary directory.
// The local socket lifetime is the window lifetime, including a GUI crash.
class DisplayLocalSocket {
public:
    ~DisplayLocalSocket();
    bool listenAt(const char* path);
    void poll(const std::function<void(const std::string&)>& request);
    void reply(const std::string& data);
private:
    void closeWindow();
    void flush();
    int listener_ = -1, window_ = -1;
    bool closed_ = false;
    std::string path_, incoming_, outgoing_;
};
#endif
