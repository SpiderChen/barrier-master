// SPDX-License-Identifier: GPL-2.0-or-later
#include "barrier/AudioAdpcm.h"
#include <algorithm>
#include <cstdint>

namespace {
const int steps[] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,
    60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,
    337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,
    1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,
    5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,
    16818,18500,20350,22385,24623,27086,29794,32767
};
const int adjust[] = {-1,-1,-1,-1,2,4,6,8};
int sample(const char* p) {
    return static_cast<int16_t>(static_cast<uint8_t>(p[0]) | (static_cast<uint8_t>(p[1]) << 8));
}
struct State {
    int value = 0, index = 0;
    void apply(unsigned code) {
        int step = steps[index];
        int change = (step >> 3) + ((code & 4) ? step : 0) +
                     ((code & 2) ? step >> 1 : 0) + ((code & 1) ? step >> 2 : 0);
        value = std::max(-32768, std::min(32767, value + ((code & 8) ? -change : change)));
        index = std::max(0, std::min(88, index + adjust[code & 7]));
    }
};
}
std::string audio_adpcm::encode(const char* pcm, size_t bytes, unsigned channels) {
    if (!pcm || channels < 1 || channels > 2 || bytes < 4 * channels ||
        bytes > 3840 || bytes % (2 * channels)) return {};
    if (std::all_of(pcm, pcm + bytes, [](char c) { return c == 0; })) return "S";
    State states[2];
    std::string result("A");
    for (unsigned c = 0; c < channels; ++c) {
        auto& s = states[c];
        s.value = sample(pcm + c * 2);
        const int delta = std::abs(sample(pcm + (channels + c) * 2) - s.value);
        while (s.index < 88 && steps[s.index] < delta) ++s.index;
        result.append(pcm + c * 2, 2);
        result.push_back(static_cast<char>(s.index));
    }
    const size_t header = result.size();
    result.resize(header + (bytes / 2 - channels + 1) / 2);
    for (size_t i = channels; i < bytes / 2; ++i) {
        auto& s = states[i % channels];
        int delta = sample(pcm + i * 2) - s.value;
        int code = delta < 0 ? 8 : 0;
        delta = std::abs(delta);
        int step = steps[s.index];
        for (int bit = 4; bit; bit >>= 1, step >>= 1) {
            if (delta >= step) { code |= bit; delta -= step; }
        }
        s.apply(code);
        size_t n = i - channels;
        result[header + n / 2] |= static_cast<char>(code << ((n % 2) * 4));
    }
    return result;
}
std::string audio_adpcm::decode(const std::string& block, unsigned frames, unsigned channels) {
    if (channels < 1 || channels > 2 || frames < 2 || frames > 960) return {};
    if (block == "S") return std::string(frames * channels * 2, 0);
    const size_t header = 1 + 3 * channels;
    if (block.size() != header + ((frames - 1) * channels + 1) / 2 || block[0] != 'A') return {};
    State states[2];
    std::string result(frames * channels * 2, 0);
    for (unsigned i = 0; i < frames * channels; ++i) {
        State& s = states[i % channels];
        if (i < channels) {
            s.value = sample(&block[1 + 3 * i]);
            s.index = static_cast<uint8_t>(block[3 + 3 * i]);
            if (s.index > 88) return {};
        } else {
            unsigned n = i - channels;
            s.apply((static_cast<uint8_t>(block[header + n / 2]) >> (4 * (n % 2))) & 15);
        }
        result[2 * i] = static_cast<char>(s.value);
        result[2 * i + 1] = static_cast<char>(static_cast<uint16_t>(s.value) >> 8);
    }
    return result;
}
