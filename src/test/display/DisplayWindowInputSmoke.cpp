// SPDX-License-Identifier: GPL-2.0-or-later
#include "server/DisplayWindowInput.h"
#include "barrier/DisplayWire.h"
#include <cstdio>
#include <cwchar>

namespace {
void dispatchMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
HWND createEditor(HWND parent) {
    return CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE, 5, 5, 175, 75,
                           parent, nullptr, nullptr, nullptr);
}
}
int main() {
    // Never switch the visible desktop or send global input during this test.
    const auto name = L"BarrierInputTest" + std::to_wstring(GetCurrentProcessId());
    HDESK testDesktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!testDesktop || !SetThreadDesktop(testDesktop)) return 1;
    HWND host = CreateWindowExW(0, L"STATIC", L"Host", WS_POPUP | WS_VISIBLE, 20, 20, 200, 120,
                                nullptr, nullptr, nullptr, nullptr);
    HWND hostEdit = createEditor(host);
    HWND viewer = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"Viewer", WS_POPUP | WS_VISIBLE,
                                  280, 20, 200, 120, nullptr, nullptr, nullptr, nullptr);
    HWND viewerEdit = createEditor(viewer);
    if (!hostEdit || !viewerEdit) return 2;
    SetActiveWindow(host);
    SetFocus(hostEdit);
    if (GetActiveWindow() != host || GetFocus() != hostEdit) return 3;

    DisplayWindowInput input;
    RECT bounds{280, 20, 480, 140};
    // No preceding pointer move or click. Both messages must hit the editor
    // under the packet coordinates without taking the physical keyboard focus.
    std::string wheel="w";
    for (int value : {10000,10000,-120,240}) display_wire::append(wheel,value);
    input.dispatch(wheel,bounds);
    MSG msg{};
    for (UINT axis : {UINT(WM_MOUSEHWHEEL),UINT(WM_MOUSEWHEEL)}) {
        if (!PeekMessageW(&msg,viewerEdit,axis,axis,PM_REMOVE) ||
            GET_WHEEL_DELTA_WPARAM(msg.wParam)!=(axis==WM_MOUSEWHEEL ? 240 : -120) ||
            msg.lParam!=MAKELPARAM(310,38)) return 6;
    }
    std::string click = "m";
    display_wire::append(click, 10000);
    display_wire::append(click, 10000);
    click.push_back(1);
    input.dispatch(click, bounds);
    click[5] = 0;
    input.dispatch(click, bounds);
    dispatchMessages();
    std::string text = "t";
    display_wire::append(text, 'B');
    input.dispatch(text, bounds);
    PostMessageW(GetFocus(), WM_CHAR, 'A', 1);
    dispatchMessages();
    wchar_t hostText[32]{}, viewerText[32]{};
    GetWindowTextW(hostEdit, hostText, 32);
    GetWindowTextW(viewerEdit, viewerText, 32);
    if (wcscmp(hostText,L"A") || wcscmp(viewerText,L"B") ||
        GetFocus() != hostEdit || GetActiveWindow() != host) return 4;
    input.release();
    input.dispatch(text, bounds);
    dispatchMessages();
    GetWindowTextW(viewerEdit, viewerText, 32);
    if (wcscmp(viewerText, L"B")) return 5;
    std::puts("Host kept its focus and received A while the background editor received B.");
    return 0;
}
