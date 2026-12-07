// SPDX-License-Identifier: GPL-2.0-or-later
#include "server/DisplayMotion.h"
#include <gtest/gtest.h>
#include <vector>

TEST(DisplayMotion, KeepsRefiningDuringSeparatedLocalChanges) {
    const int w=641, h=359;
    const std::vector<unsigned char> baseline(w*h*4,0);
    auto pixels=baseline;
    for (int y=12; y<32; ++y)
        std::fill_n(pixels.data()+(y*w+8)*4,2*4,255);
    std::fill_n(pixels.end()-20*4,20*4,255);
    EXPECT_FALSE(display_motion::widespread(pixels.data(),baseline.data(),w,h));
}

TEST(DisplayMotion, ResumesVideoForScrollingTextEvenWithMostlyUnchangedPixels) {
    const int w=641, h=359;
    const std::vector<unsigned char> baseline(w*h*4,0);
    auto pixels=baseline;
    for (int y=0; y<h; y+=12)
        for (int x=0; x<w; x+=17)
            pixels[(y*w+x)*4]=255;
    EXPECT_TRUE(display_motion::widespread(pixels.data(),baseline.data(),w,h));
}
