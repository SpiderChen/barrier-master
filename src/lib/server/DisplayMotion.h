// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstring>

namespace display_motion {
// Count the area of changed tiles. Disjoint clocks or carets shouldn't
// invalidate the unchanged desktop between them. Skip clean bands in one read.
inline bool widespread(const unsigned char* pixels, const unsigned char* previous, int width, int height) {
    const int tileWidth=(width+15)/16, tileHeight=(height+15)/16;
    const int stride=width*4;
    int changedArea=0;
    for (int y=0; y<height; y+=tileHeight) {
        const int rows=std::min(tileHeight,height-y);
        const int start=y*stride;
        if (!std::memcmp(pixels+start,previous+start,rows*stride)) continue;
        for (int x=0; x<width; x+=tileWidth) {
            const int columns=std::min(tileWidth,width-x);
            for (int row=0; row<rows; ++row) {
                const int offset=start+row*stride+x*4;
                if (!std::memcmp(pixels+offset,previous+offset,columns*4)) continue;
                changedArea+=columns*rows;
                if (changedArea>width*height/8) return true;
                break;
            }
        }
    }
    return false;
}
}
