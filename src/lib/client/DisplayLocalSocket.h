// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef _WIN32
#include <cstdint>
#include <functional>
#include <map>
#include <string>

// One private Unix socket per Barrier client. Each accepted viewer receives an
// independent wire ID for its lifetime, including pending replies after close.
class DisplayLocalSocket {
public:
    using Request = std::function<void(uint32_t, const std::string&)>;
    ~DisplayLocalSocket();
    bool listenAt(const char* path);
    void poll(const Request&);
    void reply(uint32_t id, const std::string&);
private:
    struct Window {
        int fd = -1;
        std::string incoming, outgoing;
    };
    static void flush(Window&);
    static void closeWindow(Window&);
    int listener_ = -1;
    uint32_t nextId_ = 0;
    std::map<uint32_t, Window> windows_;
    std::string path_;
};
#endif
