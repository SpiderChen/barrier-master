// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstddef>
#include <string>

// Independent 20 ms IMA ADPCM blocks. Each channel starts with its own
// little-endian PCM predictor. A lost realtime packet cannot affect the next.
namespace audio_adpcm {
std::string encode(const char* pcm, size_t bytes, unsigned channels);
std::string decode(const std::string& block, unsigned frames, unsigned channels);
}
