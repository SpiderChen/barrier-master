// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

// SendInput absolute coordinates cover the entire virtual desktop, including
// monitors with negative origins. Aim at the middle of the target pixel.
inline bool absolutePointerMove(POINT target, ULONG_PTR tag, INPUT& move)
{
    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (width <= 0 || height <= 0) return false;
    move = {};
    move.type = INPUT_MOUSE;
    move.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    move.mi.dwExtraInfo = tag;
    move.mi.dx = ((target.x - GetSystemMetrics(SM_XVIRTUALSCREEN)) * 65536LL + 32768) / width;
    move.mi.dy = ((target.y - GetSystemMetrics(SM_YVIRTUALSCREEN)) * 65536LL + 32768) / height;
    return true;
}
