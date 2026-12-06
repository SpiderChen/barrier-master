// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef _WIN32
#include "client/DisplayLocalSocket.h"
#include "barrier/DisplayWire.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <cerrno>
#include <arpa/inet.h>

namespace {
bool configure(int fd) {
    if (fd < 0 || fcntl(fd,F_SETFD,FD_CLOEXEC) < 0 || fcntl(fd,F_SETFL,O_NONBLOCK) < 0) return false;
#ifdef SO_NOSIGPIPE
    int on = 1;
    if (setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&on,sizeof(on))) return false;
#endif
    return true;
}
}
DisplayLocalSocket::~DisplayLocalSocket() {
    for (auto& entry : windows_) closeWindow(entry.second);
    if (listener_ >= 0) close(listener_);
    if (!path_.empty()) unlink(path_.c_str());
}
bool DisplayLocalSocket::listenAt(const char* path) {
    sockaddr_un addr{};
    if (!path || !*path || std::strlen(path) >= sizeof(addr.sun_path)) return false;
    addr.sun_family = AF_UNIX;
    std::strcpy(addr.sun_path, path);
    listener_ = socket(AF_UNIX,SOCK_STREAM,0);
    if (!configure(listener_) || bind(listener_,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))) return false;
    path_ = path;
    return listen(listener_,display_wire::maxDisplays) == 0;
}
void DisplayLocalSocket::closeWindow(Window& window) {
    if (window.fd >= 0) close(window.fd);
    window.fd = -1;
}
void DisplayLocalSocket::reply(uint32_t id, const std::string& data) {
    auto it = windows_.find(id);
    if (it == windows_.end() || it->second.fd < 0 || data.empty()) return;
    auto& window = it->second;
    if (data.size() > display_wire::max_update || window.outgoing.size() > 2 * display_wire::max_update) {
        closeWindow(window);
        return;
    }
    uint32_t len = htonl(static_cast<uint32_t>(data.size()));
    window.outgoing.append(reinterpret_cast<const char*>(&len),4);
    window.outgoing += data;
    flush(window);
}
void DisplayLocalSocket::poll(const Request& request) {
    int fd = accept(listener_, nullptr, nullptr);
    if (fd >= 0) {
        if (windows_.size() >= display_wire::maxDisplays || !configure(fd)) close(fd);
        else {
            do { ++nextId_; } while (!nextId_ || windows_.count(nextId_));
            windows_[nextId_].fd = fd;
        }
    }
    for (auto it = windows_.begin(); it != windows_.end();) {
        const auto id = it->first;
        auto& window = it->second;
        if (window.fd >= 0) {
            char buf[4096];
            ssize_t n = recv(window.fd,buf,sizeof(buf),0);
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
                closeWindow(window);
            if (n > 0) window.incoming.append(buf,static_cast<size_t>(n));
        }
        while (window.fd >= 0 && window.incoming.size() >= 4) {
            uint32_t len;
            std::memcpy(&len, window.incoming.data(), 4);
            len = ntohl(len);
            if (!len || len > 128) { closeWindow(window); break; }
            if (window.incoming.size() < len+4) break;
            auto payload = window.incoming.substr(4,len);
            window.incoming.erase(0,4+len);
            request(id,payload);
        }
        if (window.fd < 0) {
            request(id,"C");
            it = windows_.erase(it);
        } else {
            flush(window);
            ++it;
        }
    }
}
void DisplayLocalSocket::flush(Window& window) {
    if (window.outgoing.empty() || window.fd < 0) return;
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    ssize_t n = send(window.fd,window.outgoing.data(),window.outgoing.size(),flags);
    if (n > 0) window.outgoing.erase(0,static_cast<size_t>(n));
    else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) closeWindow(window);
}
#endif
