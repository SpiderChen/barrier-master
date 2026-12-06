// SPDX-License-Identifier: GPL-2.0-or-later
#include "barrier/AudioAdpcm.h"
#include "barrier/AudioPacketizer.h"
#include "test/global/gtest.h"
#include <cmath>
#include <cstdint>

TEST(AudioAdpcmTests, independentBlocksPreserveChannelsAndCadence)
{
    for (unsigned rate : {16000u, 32000u, 48000u}) {
        unsigned channels = rate == 16000 ? 1 : 2;
        unsigned frames = rate / 50;
        std::string pcm(frames * channels * 2, 0);
        auto silence = audio_adpcm::encode(pcm.data(),pcm.size(),channels);
        ASSERT_EQ("S",silence);
        EXPECT_EQ(pcm,audio_adpcm::decode(silence,frames,channels));

        for (unsigned i = 0; i < frames*channels; ++i) {
            const auto v = static_cast<int16_t>(12000 * std::sin(
                6.2831853 * (440 + 110*(i%channels)) * (i/channels) / rate));
            pcm[2*i] = static_cast<char>(v);
            pcm[2*i+1] = static_cast<char>(static_cast<uint16_t>(v)>>8);
        }
        auto block = audio_adpcm::encode(pcm.data(),pcm.size(),channels);
        auto decoded = audio_adpcm::decode(block,frames,channels);
        ASSERT_EQ(pcm.size(),decoded.size());
        EXPECT_LT(block.size(),pcm.size()/4+8);
        double squaredError = 0;
        for (size_t i=0; i<pcm.size(); i+=2) {
            auto sample = [i](const std::string& s) {
                return static_cast<int16_t>(static_cast<uint8_t>(s[i]) |
                                            (static_cast<uint8_t>(s[i+1]) << 8));
            };
            double diff = sample(decoded)-sample(pcm);
            squaredError += diff*diff;
        }
        EXPECT_LT(std::sqrt(squaredError/(frames*channels)),400.);
        block[3] = static_cast<char>(128);
        EXPECT_TRUE(audio_adpcm::decode(block,frames,channels).empty());
        EXPECT_TRUE(audio_adpcm::decode("A",frames,channels).empty());
    }
}

TEST(AudioPacketizerTests, retainsShortCapturePeriodsAndKeepsThePlaybackClock)
{
    for (int wakeMs : {3, 10, 16}) {
        AudioPacketizer packets(20, 0);
        int captured = 0, delivered = 0;
        for (int ms = wakeMs; ms <= 10000; ms += wakeMs) {
            while (captured+10 <= ms) {
                unsigned char input[10];
                for (auto& byte : input) byte = static_cast<unsigned char>(1 + captured++ % 127);
                packets.append(input, sizeof(input), ms*0.001);
            }
            packets.sendDue(ms*0.001, [&](const unsigned char* data, size_t size) {
                ASSERT_EQ(20u, size);
                for (size_t i = 0; i < size; ++i)
                    ASSERT_EQ(1 + delivered++ % 127, data[i]);
            });
        }
        EXPECT_GE(delivered, 9960);
    }
}
