// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

// WASAPI capture periods can be shorter than one wire packet. Drain the
// capture device first, retain partial PCM and advance the wire clock by
// fixed intervals even when the Windows scheduler wakes the thread late.
class AudioPacketizer {
public:
    AudioPacketizer(std::size_t packetBytes, double now) :
        packetBytes_(packetBytes), next_(now + period()), lastData_(now), silence_(packetBytes,0) {}

    void append(const unsigned char* data, std::size_t size, double now) {
        if (!size) return;
        lastData_ = now;
        pending_.insert(pending_.end(), data, data+size);
        const auto whole = pending_.size()/packetBytes_;
        if (whole > 5) pending_.erase(pending_.begin(), pending_.begin()+(whole-5)*packetBytes_);
    }
    template<class Send>
    void sendDue(double now, Send send) {
        // After suspension, resume from the bounded capture backlog.
        if (next_ < now - 5*period())
            next_ = now - (pending_.size()/packetBytes_)*period();
        while (next_ <= now) {
            if (pending_.size() >= packetBytes_) {
                send(pending_.data(), packetBytes_);
                pending_.erase(pending_.begin(),pending_.begin()+packetBytes_);
            } else if (!pending_.empty()) {
                if (now-lastData_ < 1.5*period()) break;
                std::fill(silence_.begin(),silence_.end(),0);
                std::copy(pending_.begin(),pending_.end(),silence_.begin());
                send(silence_.data(),packetBytes_);
                pending_.clear();
                std::fill(silence_.begin(),silence_.end(),0);
            } else {
                send(silence_.data(),packetBytes_);
            }
            next_ += period();
        }
    }
    double pollDelay(double now) const {
        return (std::max)(0.001, (std::min)(0.010, next_-now));
    }
private:
    static double period() { return 0.020; }
    std::size_t packetBytes_;
    double next_, lastData_;
    std::vector<unsigned char> pending_, silence_;
};
