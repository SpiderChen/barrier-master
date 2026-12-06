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
    closeWindow();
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
    return listen(listener_,1) == 0;
}
void DisplayLocalSocket::closeWindow() {
    if (window_ >= 0) {
        close(window_);
        closed_ = true;
    }
    window_ = -1;
    incoming_.clear();
    outgoing_.clear();
}
void DisplayLocalSocket::reply(const std::string& data) {
    if (window_ < 0 || data.empty()) return;
    if (data.size() > display_wire::max_update || outgoing_.size() > 2 * display_wire::max_update) {
        closeWindow();
        return;
    }
    uint32_t len = htonl(static_cast<uint32_t>(data.size()));
    outgoing_.append(reinterpret_cast<const char*>(&len),4);
    outgoing_ += data;
    flush();
}
void DisplayLocalSocket::poll(const std::function<void(const std::string&)>& request) {
    if (closed_) { closed_ = false; request("C"); }
    if (window_ < 0) {
        window_ = accept(listener_,nullptr,nullptr);
        if (window_ < 0) return;
        if (!configure(window_)) { closeWindow(); return; }
    }
    char buf[4096];
    ssize_t n = recv(window_,buf,sizeof(buf),0);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        closeWindow(); return;
    }
    if (n > 0) incoming_.append(buf,static_cast<size_t>(n));
    while (incoming_.size() >= 4) {
        uint32_t len;
        std::memcpy(&len,incoming_.data(),4);
        len = ntohl(len);
        if (!len || len > 128) { closeWindow(); return; }
        if (incoming_.size() < len+4) break;
        auto payload = incoming_.substr(4,len);
        incoming_.erase(0,4+len);
        request(payload);
    }
    flush();
}
void DisplayLocalSocket::flush() {
    if (!outgoing_.empty() && window_ >= 0) {
#ifdef MSG_NOSIGNAL
        const int flags = MSG_NOSIGNAL;
#else
        const int flags = 0;
#endif
        ssize_t n = send(window_,outgoing_.data(),outgoing_.size(),flags);
        if (n > 0) outgoing_.erase(0,static_cast<size_t>(n));
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) closeWindow();
    }
}
#endif
