// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef _WIN32
#include "server/DisplayWindowInput.h"
#include "barrier/DisplayWire.h"
#include <cstdint>
#include <cwchar>

namespace {
WPARAM buttonFlags(unsigned mask) {
    return ((mask & 1) ? MK_LBUTTON : 0) | ((mask & 2) ? MK_RBUTTON : 0) |
           ((mask & 4) ? MK_MBUTTON : 0);
}
bool isEdit(HWND window) {
    wchar_t name[32]{};
    return GetClassNameW(window, name, 32) && _wcsicmp(name, L"Edit") == 0;
}
bool isPushButton(HWND window) {
    wchar_t name[32]{};
    const auto type = GetWindowLongPtrW(window, GWL_STYLE) & BS_TYPEMASK;
    return (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) &&
           GetClassNameW(window, name, 32) && _wcsicmp(name, L"Button") == 0;
}
LPARAM coordinates(POINT point) { return MAKELPARAM(point.x, point.y); }
LPARAM keyFlags(unsigned key, bool down, bool repeat = false) {
    const DWORD scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
    return 1u | ((scan & 255u) << 16) | ((scan >> 8) ? (1u << 24) : 0u) |
           (down ? (repeat ? 0x40000000u : 0u) : 0xc0000000u);
}
}
bool DisplayWindowInput::Target::valid() const {
    DWORD current = 0;
    return window && GetWindowThreadProcessId(window, &current) && current == process;
}
bool DisplayWindowInput::onDisplay(Target t, const RECT& monitor) {
    if (!t.valid() || !IsWindowVisible(t.window) || !IsWindowEnabled(t.window)) return false;
    HWND root = GetAncestor(t.window, GA_ROOT);
    RECT rect{}, overlap{};
    return root && root != GetDesktopWindow() && root != GetShellWindow() &&
           !IsIconic(root) && GetWindowRect(t.window,&rect) && IntersectRect(&overlap,&rect,&monitor);
}
DisplayWindowInput::Target DisplayWindowInput::hitTest(POINT point, const RECT& monitor) {
    Target t;
    if (!PtInRect(&monitor, point)) return t;
    t.window = WindowFromPhysicalPoint(point);
    if (!t.window) return {};
    // Descend into ordinary child controls without activating the application.
    for (;;) {
        POINT client = point;
        if (!ScreenToClient(t.window, &client)) return {};
        RECT r{};
        if (!GetClientRect(t.window, &r) || !PtInRect(&r, client)) return {};
        HWND child = ChildWindowFromPointEx(t.window, client, CWP_SKIPDISABLED | CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
        if (!child || child == t.window) break;
        t.window = child;
    }
    GetWindowThreadProcessId(t.window, &t.process);
    return onDisplay(t, monitor) ? t : Target{};
}
void DisplayWindowInput::buttons(Target target, unsigned mask) {
    const UINT down[] = { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN };
    const UINT up[] = { WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP };
    POINT local = point_;
    bool usable = target.valid() && ScreenToClient(target.window, &local);
    for (unsigned i = 0; i < 3; ++i) {
        unsigned bit = 1u << i;
        if (!((held_ ^ mask) & bit)) continue;
        held_ ^= bit;
        if (usable && i == 0 && pushButton_) {
            PostMessageW(target.window, BM_SETSTATE, (held_ & bit) != 0, 0);
        } else if (usable && !(i == 0 && editAnchor_ >= 0))
            PostMessageW(target.window, held_ & bit ? down[i] : up[i],
                                 buttonFlags(held_), coordinates(local));
    }
}
void DisplayWindowInput::release() {
    buttons(drag_, 0);
    for (const auto& entry : keys_)
        if (entry.second.valid())
            PostMessageW(entry.second.window, WM_KEYUP, entry.first, keyFlags(entry.first, false));
    keys_.clear();
    editAnchor_ = -1;
    pushButton_ = false;
    drag_ = typing_ = {};
}
void DisplayWindowInput::dispatch(const std::string& m, const RECT& monitor) {
    const bool positionedWheel=m.size()==9 && m[0]=='w';
    if ((m.size()==6 && m[0]=='m') || positionedWheel) {
        point_.x = monitor.left + static_cast<int64_t>(display_wire::word(&m[1])) * (monitor.right-monitor.left-1) / 65535;
        point_.y = monitor.top + static_cast<int64_t>(display_wire::word(&m[3])) * (monitor.bottom-monitor.top-1) / 65535;
    }
    if (m.size()==6 && m[0]=='m') {
        const unsigned mask = static_cast<unsigned char>(m[5]) & 7;
        Target target = held_ ? drag_ : hitTest(point_, monitor);
        if (!held_ && mask) {
            release();
            typing_ = drag_ = target;
            pushButton_ = target.valid() && isPushButton(target.window);
        }
        if (onDisplay(target, monitor)) {
            POINT local = point_;
            if (ScreenToClient(target.window, &local)) {
                // EDIT activates its top-level window on a left-button press.
                // Update its selection directly to preserve the host user's focus.
                if (((mask | held_) & 1) && isEdit(target.window)) {
                    DWORD_PTR location = 0;
                    if (SendMessageTimeoutW(target.window, EM_CHARFROMPOS, 0, coordinates(local),
                                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 25, &location)) {
                        int index = LOWORD(location);
                        if (editAnchor_ < 0) editAnchor_ = index;
                        PostMessageW(target.window, EM_SETSEL, editAnchor_, index);
                    } else if (editAnchor_ < 0) editAnchor_ = 0;
                } else PostMessageW(target.window, WM_MOUSEMOVE, buttonFlags(held_), coordinates(local));
            }
        } else target = {};
        const bool clickedButton = pushButton_ && (held_ & 1) && !(mask & 1);
        buttons(target, mask);
        if (clickedButton && target.valid() && hitTest(point_, monitor).window == target.window) {
            HWND parent = GetParent(target.window);
            if (parent) PostMessageW(parent, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(target.window), BN_CLICKED),
                                     reinterpret_cast<LPARAM>(target.window));
        }
        if (!(held_ & 1)) editAnchor_ = -1;
        if (!held_) { drag_ = {}; pushButton_ = false; }
    } else if (positionedWheel || (m.size() == 5 && m[0] == 'w')) {
        Target target = hitTest(point_, monitor);
        if (!target.valid()) return;
        for (int axis = 0; axis < 2; ++axis) {
            unsigned delta = display_wire::word(m.data()+(positionedWheel ? 5 : 1)+axis*2);
            if (delta) PostMessageW(target.window, axis ? WM_MOUSEWHEEL : WM_MOUSEHWHEEL,
                                    MAKEWPARAM(buttonFlags(held_), delta), coordinates(point_));
        }
    } else if (m.size() == 3 && m[0] == 'k') {
        const unsigned key = static_cast<unsigned char>(m[1]);
        if (m[2] && onDisplay(typing_, monitor)) {
            if (PostMessageW(typing_.window, WM_KEYDOWN, key, keyFlags(key, true, keys_.count(key))))
                keys_[key] = typing_;
        } else if (!m[2]) {
            auto it = keys_.find(key);
            if (it != keys_.end()) {
                if (it->second.valid())
                    PostMessageW(it->second.window, WM_KEYUP, key, keyFlags(key, false));
                keys_.erase(it);
            }
        }
    } else if (m.size()%2 == 1 && m[0] == 't' && onDisplay(typing_, monitor)) {
        for (size_t i = 1; i+1 < m.size(); i += 2)
            PostMessageW(typing_.window, WM_CHAR, display_wire::word(&m[i]), 1);
    }
}
#endif
