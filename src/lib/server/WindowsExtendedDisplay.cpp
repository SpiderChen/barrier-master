// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "server/WindowsExtendedDisplay.h"
#include "barrier/DisplayWire.h"
#include <windows.h>
#include <setupapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cwctype>
#include <cstring>
#include <set>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
// Parsec VDD's public device-control interface. Monitor address = 0x100 + slot.
// https://github.com/nomi-san/parsec-vdd/blob/main/core/parsec-vdd.h
const GUID adapter = {0x00b41627,0x04c4,0x429e,{0xa2,0x6e,0x02,0x65,0xcf,0x50,0xc8,0xfa}};
const DWORD addMonitor = 0x22e004, removeMonitor = 0x22a008, refreshMonitor = 0x22a00c;
const CLSID jpegEncoder = {0x557cf401,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};

HANDLE openAdapter() {
    HDEVINFO devices = SetupDiGetClassDevsW(&adapter, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    HANDLE handle = INVALID_HANDLE_VALUE;
    if (SetupDiEnumDeviceInterfaces(devices, nullptr, &adapter, 0, &iface)) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(devices, &iface, nullptr, 0, &size, nullptr);
        std::vector<BYTE> buffer(size);
        if (size >= sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) {
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
            detail->cbSize = sizeof(*detail);
            if (SetupDiGetDeviceInterfaceDetailW(devices, &iface, detail, size, nullptr, nullptr))
                handle = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        }
    }
    SetupDiDestroyDeviceInfoList(devices);
    return handle;
}
int driverCommand(HANDLE h, DWORD command, unsigned slot = 0) {
    BYTE in[32]{};
    in[0] = static_cast<BYTE>(slot >> 8);
    in[1] = static_cast<BYTE>(slot);
    DWORD out = 0, size = 0;
    return DeviceIoControl(h, command, in, sizeof(in), &out, sizeof(out), &size, nullptr)
        ? static_cast<int>(out) : -1;
}
bool interactiveDesktop() {
    HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desk) return false;
    wchar_t name[64]{};
    DWORD size = 0;
    bool ok = GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &size) &&
              _wcsicmp(name, L"Default") == 0;
    CloseDesktop(desk);
    return ok;
}
// Only accept the leased target on its own display source. A cloned monitor
// must never expose the physical desktop through this window.
bool lookupMonitor(int slot, RECT& bounds, std::wstring& device) {
    DISPLAY_DEVICEW source{};
    source.cb = sizeof(source);
    const auto uid = L"&UID" + std::to_wstring(256 + slot) + L"#";
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &source, 0); ++i) {
        if (!(source.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) ||
            (source.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) continue;
        DISPLAY_DEVICEW target{};
        target.cb = sizeof(target);
        unsigned active = 0;
        bool matches = false;
        for (DWORD j = 0; EnumDisplayDevicesW(source.DeviceName, j, &target, EDD_GET_DEVICE_INTERFACE_NAME); ++j) {
            if (!(target.StateFlags & DISPLAY_DEVICE_ACTIVE)) continue;
            ++active;
            auto id = std::wstring(target.DeviceID);
            for (auto& ch : id) ch = towupper(ch);
            matches |= id.find(L"#PSCCDD0#") != id.npos && id.find(uid) != id.npos;
        }
        if (!matches || active != 1) continue;
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(source.DeviceName, ENUM_CURRENT_SETTINGS, &mode) ||
            !mode.dmPelsWidth || !mode.dmPelsHeight) continue;
        bounds = {mode.dmPosition.x, mode.dmPosition.y,
                  mode.dmPosition.x + static_cast<LONG>(mode.dmPelsWidth),
                  mode.dmPosition.y + static_cast<LONG>(mode.dmPelsHeight)};
        device = source.DeviceName;
        return true;
    }
    return false;
}
void keyEvent(WORD code, bool down, bool unicode = false) {
    INPUT event{};
    event.type = INPUT_KEYBOARD;
    event.ki.dwExtraInfo = display_wire::windowsInputTag;
    event.ki.wVk = unicode ? 0 : code;
    event.ki.wScan = unicode ? code : static_cast<WORD>(MapVirtualKeyW(code, MAPVK_VK_TO_VSC));
    event.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (unicode ? KEYEVENTF_UNICODE : 0);
    if (!unicode && (code >= VK_PRIOR && code <= VK_DOWN || code == VK_DELETE || code == VK_INSERT))
        event.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    SendInput(1, &event, sizeof(event));
}
void mouseEvent(DWORD flags, LONG data = 0) {
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dwExtraInfo = display_wire::windowsInputTag;
    event.mi.dwFlags = flags;
    event.mi.mouseData = data;
    SendInput(1, &event, sizeof(event));
}
}
struct WindowsExtendedDisplay::Impl {
    HANDLE driver = INVALID_HANDLE_VALUE;
    int slot = -1;
    ULONG_PTR gdiplus = 0;
    std::atomic<bool> running{false};
    std::thread heartbeat, captureWorker;
    std::mutex captureMutex;
    std::condition_variable captureWake;
    bool captureRequested = false;
    std::string completed;
    Clock::time_point opened, nextFrame{}, creditTime{};
    double credit = display_wire::max_update;
    RECT bounds{};
    std::wstring device;
    bool located = false;
    unsigned buttons = 0;
    std::set<unsigned> keys;
    int width = 0, height = 0, scanRow = 0;
    std::vector<unsigned char> previous;
    std::vector<bool> initialized;
    void setButtons(unsigned mask) {
        const DWORD down[] = {MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_MIDDLEDOWN};
        const DWORD up[] = {MOUSEEVENTF_LEFTUP,MOUSEEVENTF_RIGHTUP,MOUSEEVENTF_MIDDLEUP};
        for (unsigned i = 0; i < 3; ++i) {
            unsigned bit = 1u << i;
            if ((mask ^ buttons) & bit) mouseEvent((mask & bit) ? down[i] : up[i]);
        }
        buttons = mask;
    }
    void release() {
        setButtons(0);
        for (auto key : keys) keyEvent(key, false);
        keys.clear();
    }
    ~Impl() {
        release();
        {
            std::lock_guard<std::mutex> lock(captureMutex);
            running = false;
        }
        captureWake.notify_one();
        if (captureWorker.joinable()) captureWorker.join();
        if (heartbeat.joinable()) heartbeat.join();
        if (slot >= 0) driverCommand(driver, removeMonitor, slot);
        if (driver != INVALID_HANDLE_VALUE) CloseHandle(driver);
        if (gdiplus) Gdiplus::GdiplusShutdown(gdiplus);
    }
    std::string pollFrame();
    void captureLoop();
    std::string frame();
    std::string encode(unsigned char* pixels);
};
WindowsExtendedDisplay::WindowsExtendedDisplay() : impl_(new Impl) {}
WindowsExtendedDisplay::~WindowsExtendedDisplay() = default;
std::string WindowsExtendedDisplay::open() {
    auto& s = *impl_;
    if (!interactiveDesktop()) return "EUnlock the Windows desktop before opening a display.";
    s.driver = openAdapter();
    if (s.driver == INVALID_HANDLE_VALUE) return "EInstall the standalone Parsec Virtual Display Driver on Windows, then reopen this window.";
    Gdiplus::GdiplusStartupInput init;
    if (Gdiplus::GdiplusStartup(&s.gdiplus, &init, nullptr) != Gdiplus::Ok) return "EWindows JPEG encoder initialization failed.";
    s.slot = driverCommand(s.driver, addMonitor);
    if (s.slot < 0) return "EWindows could not create the virtual monitor.";
    s.running = true;
    s.heartbeat = std::thread([&s] {
        while (s.running) {
            driverCommand(s.driver, refreshMonitor);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    s.opened = s.creditTime = Clock::now();
    s.captureWorker = std::thread([&s]{ s.captureLoop(); });
    return "N";
}
// GDI readback and JPEG encoding can take several audio packet periods.
// Keep one requested update in flight and leave the Barrier event loop free.
void WindowsExtendedDisplay::Impl::captureLoop() {
    std::unique_lock<std::mutex> lock(captureMutex);
    while (running) {
        captureWake.wait(lock,[this]{return !running || captureRequested;});
        if (!running) break;
        lock.unlock();
        std::string packet;
        if (!interactiveDesktop()) packet = "EThe Windows desktop is locked.";
        else if (lookupMonitor(slot,bounds,device)) {
            located = true;
            packet = frame();
        } else if (!located && Clock::now()-opened < std::chrono::seconds(10)) packet = "N";
        else packet = "EThe virtual monitor is unavailable or cloned. Select Extend in Windows display settings.";
        lock.lock();
        completed = std::move(packet);
        captureRequested = false;
    }
}
std::string WindowsExtendedDisplay::Impl::pollFrame() {
    std::lock_guard<std::mutex> lock(captureMutex);
    if (captureRequested) return "B";
    std::string result = "B";
    if (!completed.empty()) result.swap(completed);
    completed.clear();
    captureRequested = true;
    captureWake.notify_one();
    return result;
}
std::string WindowsExtendedDisplay::Impl::frame() {
    const auto now = Clock::now();
    if (now < nextFrame) return "N";
    nextFrame = now + std::chrono::milliseconds(65);
    credit = std::min<double>(display_wire::max_update, credit +
        std::chrono::duration<double>(now - creditTime).count() * display_wire::bytes_per_second);
    creditTime = now;
    if (credit < 1024) return "N";
    const int sw = bounds.right - bounds.left, sh = bounds.bottom - bounds.top;
    double scale = std::min(1., std::min(double(display_wire::width)/sw, double(display_wire::height)/sh));
    int w = std::max(1, int(sw*scale)), h = std::max(1, int(sh*scale));
    if (w != width || h != height) {
        width = w; height = h; scanRow = 0;
        previous.assign(w*h*4, 0);
        initialized.assign(h, false);
    }
    // Capture the named monitor DC, never a desktop-wide screen rectangle.
    HDC source = CreateDCW(L"DISPLAY", device.c_str(), nullptr, nullptr);
    if (!source) return "EThe Windows extended display is unavailable.";
    HDC dest = CreateCompatibleDC(source);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(source, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    std::string result = "ECannot capture the Windows extended display.";
    if (dest && bitmap && pixels) {
        HGDIOBJ old = SelectObject(dest, bitmap);
        SetStretchBltMode(dest, HALFTONE);
        SetBrushOrgEx(dest, 0, 0, nullptr);
        if (StretchBlt(dest, 0, 0, width, height, source, 0, 0, sw, sh, SRCCOPY | CAPTUREBLT)) {
            GdiFlush();
            result = encode(static_cast<unsigned char*>(pixels));
        }
        SelectObject(dest, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dest) DeleteDC(dest);
    DeleteDC(source);
    return result;
}
std::string WindowsExtendedDisplay::Impl::encode(unsigned char* pixels) {
    const int stride = width * 4;
    int y = scanRow;
    for (int count = 0; count < height; ++count, y = (y + 1) % height) {
        if (!initialized[y] || std::memcmp(pixels+y*stride, previous.data()+y*stride, stride)) break;
        if (count + 1 == height) return "N";
    }
    int rows = std::min(height-y, 192), left = width-1, right = 0;
    int last = y;
    for (int row = y; row < y+rows; ++row) {
        if (!initialized[row]) { left = 0; right = width-1; last = row; continue; }
        const auto* current = pixels + row*stride;
        const auto* old = previous.data() + row*stride;
        if (!std::memcmp(current, old, stride)) continue;
        last = row;
        int a = 0, b = width-1;
        while (a < left && !std::memcmp(current+a*4, old+a*4, 4)) ++a;
        while (b > right && !std::memcmp(current+b*4, old+b*4, 4)) --b;
        left = std::min(left,a); right = std::max(right,b);
    }
    rows = last - y + 1;
    const int w = right-left+1;
    for (; rows > 0; rows /= 2) {
        Gdiplus::Bitmap patch(w, rows, stride, PixelFormat32bppRGB, pixels+y*stride+4*left);
        IStream* stream = nullptr;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return "EJPEG buffer allocation failed.";
        ULONG quality = 65;
        Gdiplus::EncoderParameters params{};
        params.Count = 1;
        params.Parameter[0] = {Gdiplus::EncoderQuality, 1, Gdiplus::EncoderParameterValueTypeLong, &quality};
        STATSTG stat{};
        bool ok = patch.Save(stream, &jpegEncoder, &params) == Gdiplus::Ok &&
                  SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME));
        std::string result;
        const auto bytes = stat.cbSize.QuadPart;
        if (ok && bytes > 0 && bytes + 13 <= display_wire::max_update) {
            if (bytes + 13 > credit) { stream->Release(); return "N"; }
            HGLOBAL memory = nullptr;
            if (SUCCEEDED(GetHGlobalFromStream(stream, &memory))) {
                if (auto* data = static_cast<const char*>(GlobalLock(memory))) {
                    result = "F";
                    for (int n : {width,height,left,y,w,rows}) display_wire::append(result,n);
                    result.append(data, static_cast<size_t>(bytes));
                    GlobalUnlock(memory);
                }
            }
        }
        stream->Release();
        if (!ok) return "EWindows failed to encode the display.";
        if (result.empty()) continue;
        for (int row = y; row < y+rows; ++row) {
            std::memcpy(previous.data()+row*stride, pixels+row*stride, stride);
            initialized[row] = true;
        }
        scanRow = (y+rows) % height;
        credit -= result.size();
        return result;
    }
    return "N";
}
std::string WindowsExtendedDisplay::request(const std::string& m) {
    auto& s = *impl_;
    if (m == "R") { s.release(); return {}; }
    if (m == "P") return s.pollFrame();
    if (!interactiveDesktop()) return "EThe Windows desktop is locked.";
    RECT bounds{};
    std::wstring device;
    if (!lookupMonitor(s.slot, bounds, device)) return {};
    if (m[0] == 'M' && m.size() == 6) {
        int x = bounds.left + (static_cast<long long>(display_wire::word(&m[1]))*(bounds.right-bounds.left-1))/65535;
        int y = bounds.top + (static_cast<long long>(display_wire::word(&m[3]))*(bounds.bottom-bounds.top-1))/65535;
        POINT current{};
        if (!GetCursorPos(&current) || current.x != x || current.y != y) {
            const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
            if (vw <= 0 || vh <= 0) return {};
            INPUT move{};
            move.type = INPUT_MOUSE;
            move.mi.dwExtraInfo = display_wire::windowsInputTag;
            move.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
            move.mi.dx = ((x - GetSystemMetrics(SM_XVIRTUALSCREEN)) * 65536LL + 32768) / vw;
            move.mi.dy = ((y - GetSystemMetrics(SM_YVIRTUALSCREEN)) * 65536LL + 32768) / vh;
            if (SendInput(1,&move,sizeof(move)) != 1) return {};
        }
        s.setButtons(static_cast<unsigned char>(m[5]) & 7);
        return {};
    }
    POINT cursor{};
    if (m[0] == 'W' && m.size() == 5 && GetCursorPos(&cursor) && PtInRect(&bounds,cursor)) {
        int dx = static_cast<int16_t>(display_wire::word(&m[1])), dy = static_cast<int16_t>(display_wire::word(&m[3]));
        if (dx) mouseEvent(MOUSEEVENTF_HWHEEL, dx);
        if (dy) mouseEvent(MOUSEEVENTF_WHEEL, dy);
        return {};
    }
    HWND foreground = GetForegroundWindow();
    MONITORINFOEXW display{};
    display.cbSize = sizeof(display);
    bool focused = foreground && GetMonitorInfoW(MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL),
        &display) && device == display.szDevice;
    if (m[0] == 'K' && m.size() == 3) {
        unsigned key = static_cast<unsigned char>(m[1]);
        bool down = m[2] != 0;
        if (down && focused) { keyEvent(key,true); s.keys.insert(key); }
        if (!down && s.keys.erase(key)) keyEvent(key,false);
    }
    if (m[0] == 'T' && focused && m.size()%2 == 1) {
        for (size_t i=1; i+1<m.size(); i+=2) {
            WORD unit = display_wire::word(&m[i]);
            keyEvent(unit,true,true); keyEvent(unit,false,true);
        }
    }
    return {};
}
#endif
