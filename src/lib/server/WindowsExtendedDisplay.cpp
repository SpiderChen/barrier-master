// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "server/WindowsExtendedDisplay.h"
#include "platform/WindowsAbsolutePointer.h"
#include "server/DisplayWindowInput.h"
#include "server/DisplayCapture.h"
#include "server/DisplayVideoEncoder.h"
#include "server/DisplayMotion.h"
#include <map>
#include "barrier/DisplayWire.h"
#include <windows.h>
#include <setupapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <cwctype>
#include <cstring>
#include <limits>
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
// All leased monitors share a single burst allowance and sustained image budget.
class ImageBudget {
public:
    void setVideoRate(int slot,unsigned rate) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (rate) rates_[slot]=rate;
        else { rates_.erase(slot); active_.erase(slot); }
        rate_=display_wire::bytes_per_second;
        for (const auto& entry : rates_) rate_=std::max(rate_,entry.second/8);
    }
    unsigned share(int slot,unsigned requested) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now=Clock::now();
        active_[slot]=now;
        size_t count=0;
        for (const auto& entry : rates_)
            if (now-active_[entry.first]<std::chrono::milliseconds(300)) ++count;
        return std::min(requested,unsigned(8*rate_/std::max<size_t>(1,count)));
    }
    size_t withdraw(size_t wanted,size_t minimum) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now = Clock::now();
        credit_ = std::min<double>(display_wire::imageBurstBytes, credit_ +
            std::chrono::duration<double>(now - updated_).count() * rate_);
        updated_ = now;
        const size_t bytes=std::min(wanted,static_cast<size_t>(credit_));
        if (bytes<minimum) return 0;
        credit_-=bytes;
        return bytes;
    }
    bool consume(size_t bytes) { return withdraw(bytes,bytes)==bytes; }
private:
    std::mutex mutex_;
    std::map<int,unsigned> rates_;
    std::map<int,Clock::time_point> active_;
    unsigned rate_=display_wire::bytes_per_second;
    double credit_ = display_wire::imageBurstBytes;
    Clock::time_point updated_ = Clock::now();
};
ImageBudget imageBudget;
std::mutex leasesMutex;
std::set<int> leasedSlots;
struct MonitorLayout {
    std::set<int> slots;
    RECT others{};
};
BOOL CALLBACK collectOtherMonitors(HMONITOR monitor, HDC, LPRECT, LPARAM context) {
    auto& layout = *reinterpret_cast<MonitorLayout*>(context);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;
    DISPLAY_DEVICEW target{};
    target.cb = sizeof(target);
    for (DWORD i = 0; EnumDisplayDevicesW(info.szDevice, i, &target, EDD_GET_DEVICE_INTERFACE_NAME); ++i) {
        if (!(target.StateFlags & DISPLAY_DEVICE_ACTIVE)) continue;
        std::wstring id(target.DeviceID);
        for (auto& ch : id) ch = towupper(ch);
        if (id.find(L"#PSCCDD0#") == id.npos) continue;
        for (int slot : layout.slots)
            if (id.find(L"&UID" + std::to_wstring(256+slot) + L"#") != id.npos) return TRUE;
    }
    UnionRect(&layout.others, &layout.others, &info.rcMonitor);
    return TRUE;
}
RECT physicalBounds() {
    MonitorLayout layout;
    {
        std::lock_guard<std::mutex> lock(leasesMutex);
        layout.slots = leasedSlots;
    }
    EnumDisplayMonitors(nullptr, nullptr, collectOtherMonitors, reinterpret_cast<LPARAM>(&layout));
    return layout.others;
}

// Choose from modes actually advertised by this monitor. Keep the current
// mode on a tie so moving a window by a few pixels does not reset the output.
double modeDistance(int w, int h, int wantedW, int wantedH) {
    const double x = std::log(double(w) / wantedW);
    const double y = std::log(double(h) / wantedH);
    return x*x + y*y + (x-y)*(x-y);
}
bool selectMonitorMode(const std::wstring& device, int wantedW, int wantedH) {
    DEVMODEW current{};
    current.dmSize = sizeof(current);
    if (!EnumDisplaySettingsW(device.c_str(), ENUM_CURRENT_SETTINGS, &current)) return false;
    DWORD w = current.dmPelsWidth, h = current.dmPelsHeight;
    double best = display_wire::supportedResolution(w,h) ? modeDistance(w, h, wantedW, wantedH)
                                                        : std::numeric_limits<double>::infinity();
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    for (DWORD i = 0; best > 0 && EnumDisplaySettingsW(device.c_str(), i, &mode); ++i) {
        if (!display_wire::supportedResolution(mode.dmPelsWidth, mode.dmPelsHeight) ||
            mode.dmDisplayOrientation != current.dmDisplayOrientation) continue;
        double score = modeDistance(mode.dmPelsWidth, mode.dmPelsHeight, wantedW, wantedH);
        if (score < best) {
            best = score;
            w = mode.dmPelsWidth;
            h = mode.dmPelsHeight;
        }
    }
    if (w == current.dmPelsWidth && h == current.dmPelsHeight) return false;
    current.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    current.dmPelsWidth = w;
    current.dmPelsHeight = h;
    return ChangeDisplaySettingsExW(device.c_str(), &current, nullptr, 0, nullptr) == DISP_CHANGE_SUCCESSFUL;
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
INPUT mouseInput(DWORD flags, LONG data = 0) {
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dwExtraInfo = display_wire::windowsInputTag;
    event.mi.dwFlags = flags;
    event.mi.mouseData = data;
    return event;
}
void mouseEvent(DWORD flags, LONG data = 0) {
    INPUT event = mouseInput(flags,data);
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
    std::string completed, wireFrame;
    size_t wireOffset=0;
    std::atomic<unsigned> requestedRate{0};
    unsigned currentRate=0;
    std::unique_ptr<DisplayVideoEncoder> video;
    std::vector<unsigned char> lastVideoPixels;
    Clock::time_point lastBroadMotion{};
    static std::chrono::milliseconds settleDelay() { return std::chrono::milliseconds(100); }
    bool videoFailed=false;
    unsigned videoWarmup=0;
    int motionEdge=0;
    Clock::time_point nextUpscale{};
    Clock::time_point opened, nextFrame{}, refreshLayout{};
    RECT bounds{};
    std::wstring device;
    bool located = false;
    RECT routingBounds{}, viewerBounds{};
    int requestedW = 0, requestedH = 0;
    int streamW = display_wire::legacyWidth, streamH = display_wire::legacyHeight;
    Clock::time_point lastModeRequest{}, settleUntil{};
    DisplayCapture surface;
    DisplayWindowInput directed;
    HWND clickedRoot=nullptr;
    DWORD clickedProcess=0;
    bool versionedInput = false;
    uint32_t inputGeneration = 0;
    std::string inputRoute(bool hostControlsClient) const {
        std::string header = hostControlsClient ? "UH" : "UL";
        display_wire::append(header, inputGeneration >> 16);
        display_wire::append(header, inputGeneration);
        return header;
    }
    unsigned buttons = 0;
    bool returnPointer = false;
    POINT pointerOrigin{}, lastTarget{};
    std::string hoverPosition; // old viewers send the wheel position separately
    std::set<unsigned> keys;
    int width = 0, height = 0, scanRow = 0;
    int refinementStripRows = 192;
    std::vector<unsigned char> previous;
    std::vector<bool> initialized;
    std::vector<unsigned char> sample, thumbnail;
    Clock::time_point lastPreview{};
    bool adaptive = false;
    unsigned previewTier = 0;
    void restorePointer() {
        POINT current{};
        INPUT move{};
        if (returnPointer && GetCursorPos(&current) &&
            current.x == lastTarget.x && current.y == lastTarget.y && absolutePointerMove(pointerOrigin, display_wire::windowsInputTag, move))
            SendInput(1, &move, sizeof(move));
        returnPointer = false;
    }
    void release() {
        clickedRoot=nullptr;
        clickedProcess=0;
        hoverPosition.clear();
        directed.release();
        const DWORD up[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};
        for (unsigned i = 0; i < 3; ++i) {
            if (buttons & (1u << i)) mouseEvent(up[i]);
        }
        buttons = 0;
        restorePointer();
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
        if (slot >= 0) {
            imageBudget.setVideoRate(slot,0);
            driverCommand(driver, removeMonitor, slot);
            std::lock_guard<std::mutex> lock(leasesMutex);
            leasedSlots.erase(slot);
        }
        if (driver != INVALID_HANDLE_VALUE) CloseHandle(driver);
        if (gdiplus) Gdiplus::GdiplusShutdown(gdiplus);
    }
    std::string pollFrame();
    void captureLoop();
    std::string frame();
    std::string videoFrame(unsigned char*);
    std::string preview(unsigned char* pixels);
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
    s.routingBounds = physicalBounds();
    s.slot = driverCommand(s.driver, addMonitor);
    if (s.slot < 0) return "EWindows could not create the virtual monitor.";
    {
        std::lock_guard<std::mutex> lock(leasesMutex);
        leasedSlots.insert(s.slot);
    }
    s.running = true;
    s.heartbeat = std::thread([&s] {
        while (s.running) {
            driverCommand(s.driver, refreshMonitor);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    s.opened = Clock::now();
    s.captureWorker = std::thread([&s]{ s.captureLoop(); });
    return "N";
}
// GDI readback and JPEG encoding can take several audio packet periods.
// Keep one requested update in flight and leave the Barrier event loop free.
void WindowsExtendedDisplay::Impl::captureLoop() {
    int appliedW = 0, appliedH = 0;
    std::unique_lock<std::mutex> lock(captureMutex);
    while (running) {
        captureWake.wait(lock,[this]{return !running || captureRequested;});
        if (!running) break;
        const int wantedW = requestedW, wantedH = requestedH;
        lock.unlock();
        std::string packet;
        const auto pollTime = Clock::now();
        if (pollTime < nextFrame) {
            // Use spare polls between captures to finish the current full-width
            // pass. The next capture can still interrupt it for real motion.
            if (currentRate && requestedRate.load()==currentRate && !videoWarmup &&
                !videoFailed && !lastVideoPixels.empty() && !initialized[scanRow] &&
                pollTime-lastBroadMotion >= settleDelay())
                packet = encode(lastVideoPixels.data());
            else packet = adaptive ? "B" : "N";
        }
        else if (!interactiveDesktop()) packet = "EThe Windows desktop is locked.";
        else if (lookupMonitor(slot,bounds,device)) {
            located = true;
            RECT physical{};
            if (Clock::now() >= refreshLayout) {
                physical = physicalBounds();
                refreshLayout = Clock::now() + std::chrono::milliseconds(400);
            }
            {
                std::lock_guard<std::mutex> guard(captureMutex);
                viewerBounds = bounds;
                if (!IsRectEmpty(&physical)) routingBounds = physical;
            }
            const auto now = Clock::now();
            if (wantedW && wantedH && (wantedW != appliedW || wantedH != appliedH) &&
                now - lastModeRequest >= std::chrono::milliseconds(650)) {
                adaptive = true;
                appliedW = streamW = wantedW;
                appliedH = streamH = wantedH;
                lastModeRequest = now;
                if (selectMonitorMode(device, wantedW, wantedH)) {
                    settleUntil = now + std::chrono::seconds(3);
                    packet = "B";
                }
            }
            if (packet.empty()) packet = frame();
        } else if ((!located && Clock::now()-opened < std::chrono::seconds(10)) ||
                   Clock::now() < settleUntil) packet = "N";
        else packet = "EThe virtual monitor is unavailable or cloned. Select Extend in Windows display settings.";
        lock.lock();
        completed = std::move(packet);
        captureRequested = false;
    }
    // Destroy Media Foundation and its COM apartment on the capture thread.
    video.reset();
}
std::string WindowsExtendedDisplay::Impl::pollFrame() {
    std::lock_guard<std::mutex> lock(captureMutex);
    if (wireFrame.empty() && !completed.empty() && completed[0]=='H') {
        wireFrame.swap(completed);
        wireOffset=5;
    }
    std::string result="B";
    if (!wireFrame.empty()) {
        const size_t wanted=std::min<size_t>(display_wire::imageBurstBytes,wireFrame.size()-wireOffset+6);
        const size_t granted=imageBudget.withdraw(wanted,std::min<size_t>(wanted,1200));
        if (!granted) return "B";
        const size_t count=granted-6;
        const bool last=wireOffset+count==wireFrame.size();
        result="H";
        result.push_back(char((wireOffset==5 ? 1 : 0) | (last ? 2 : 0)));
        result.append(wireFrame,1,4);
        result.append(wireFrame,wireOffset,count);
        wireOffset+=count;
        if (last) wireFrame.clear();
    } else if (!completed.empty()) {
        result.swap(completed);
        completed.clear();
    }
    if (!captureRequested && completed.empty()) {
        captureRequested = true;
        captureWake.notify_one();
    }
    return result;
}
std::string WindowsExtendedDisplay::Impl::frame() {
    const auto now = Clock::now();
    if (now < nextFrame) return adaptive ? "B" : "N";
    const unsigned rate=requestedRate.load();
    if (rate!=currentRate) {
        currentRate=rate;
        motionEdge=0;
        video.reset();
        lastVideoPixels.clear();
        videoFailed=false;
        videoWarmup=0;
        scanRow=0;
        sample.clear();
        std::fill(initialized.begin(),initialized.end(),false);
    }
    nextFrame = now + std::chrono::milliseconds(currentRate && !videoFailed ? 16 : adaptive ? 32 : 65);
    const int sw = bounds.right - bounds.left, sh = bounds.bottom - bounds.top;
    double scale = std::min(1., std::min(double(streamW)/sw, double(streamH)/sh));
    int w = std::max(1, int(sw*scale)), h = std::max(1, int(sh*scale));
    if (w != width || h != height) {
        width = w; height = h; scanRow = 0;
        refinementStripRows=192;
        sample.clear();
        video.reset();
        motionEdge=0;
        lastVideoPixels.clear();
        previous.assign(w*h*4, 0);
        initialized.assign(h, false);
    }
    auto* pixels = surface.read(device, sw, sh, width, height);
    if (!pixels) return "N";
    if (currentRate && !videoFailed) {
        auto packet=videoFrame(pixels);
        if (!packet.empty()) return packet;
        if (!videoFailed) return encode(pixels);
    }
    std::string result = adaptive ? preview(pixels) : std::string();
    return result.empty() ? encode(pixels) : result;
}
std::string WindowsExtendedDisplay::Impl::videoFrame(unsigned char* pixels) {
    const auto now=Clock::now();
    const size_t bytes=size_t(width)*height*4;
    const bool first=lastVideoPixels.size()!=bytes;
    bool motion=first;
    if (first || std::memcmp(lastVideoPixels.data(),pixels,bytes)!=0) {
        motion=first || display_motion::widespread(pixels,lastVideoPixels.data(),width,height);
        lastVideoPixels.assign(pixels,pixels+bytes);
    }
    if (motion) lastBroadMotion=now;
    else if (!videoWarmup) {
        // Once the picture settles restore full-resolution text using the
        // existing region encoder, without streaming repeated video frames.
        return now-lastBroadMotion<settleDelay() ? "N" : std::string();
    }
    const unsigned bitrate=imageBudget.share(slot,currentRate);
    const int limit=bitrate<=1500000 ? 800 : bitrate<=8000000 ? 1280 : 1920;
    motionEdge=motionEdge ? std::min(motionEdge,limit) : limit;
    if (!video) video.reset(new DisplayVideoEncoder);
    std::string data;
    // No discarded access unit may be referenced by a later P frame.
    // Restart at a lower size if a busy frame would stall input feedback.
    for (;;) {
        const double scale=std::min(1.,double(motionEdge)/std::max(width,height));
        const int w=std::max(16,int(width*scale)/2*2), h=std::max(16,int(height*scale)/2*2);
        if (!video->encode(pixels,width,height,w,h,bitrate,data)) {
            videoFailed=true;
            return {};
        }
        if (data.size()<=bitrate/8/14 || motionEdge<=256) break;
        video->restart();
        motionEdge=std::max(256,motionEdge*2/3);
        nextUpscale=now+std::chrono::seconds(3);
    }
    if (!data.empty() && motionEdge<limit && data.size()<bitrate/8/120 && now>nextUpscale) {
        motionEdge=std::min(limit,motionEdge*3/2);
        nextUpscale=now+std::chrono::seconds(3);
    }
    if (data.empty()) { videoWarmup=1; return "B"; }
    videoWarmup=0;
    std::fill(initialized.begin(),initialized.end(),false);
    scanRow=0;
    std::string result="H";
    display_wire::append(result,width);
    display_wire::append(result,height);
    result+=data;
    return result;
}
namespace {
std::string jpeg(unsigned char* pixels, int w, int h, int stride, ULONG quality) {
    Gdiplus::Bitmap bitmap(w, h, stride, PixelFormat32bppRGB, pixels);
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return {};
    Gdiplus::EncoderParameters params{};
    params.Count = 1;
    params.Parameter[0] = {Gdiplus::EncoderQuality, 1, Gdiplus::EncoderParameterValueTypeLong, &quality};
    STATSTG stat{};
    HGLOBAL memory = nullptr;
    std::string data;
    if (bitmap.Save(stream, &jpegEncoder, &params) == Gdiplus::Ok &&
        SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0 &&
        stat.cbSize.QuadPart <= display_wire::max_update && SUCCEEDED(GetHGlobalFromStream(stream, &memory))) {
        if (auto* bytes = static_cast<const char*>(GlobalLock(memory))) {
            data.assign(bytes, static_cast<size_t>(stat.cbSize.QuadPart));
            GlobalUnlock(memory);
        }
    }
    stream->Release();
    return data;
}
}
// Compare a spatial sample with the last transmitted view. During scrolling
// send one complete view. Restore native-resolution regions once motion stops.
std::string WindowsExtendedDisplay::Impl::preview(unsigned char* pixels) {
    std::vector<unsigned char> current;
    current.reserve(32 * 24 * 3);
    unsigned changed = 0;
    for (int row = 0; row < 24; ++row) {
        for (int col = 0; col < 32; ++col) {
            const auto* p = pixels + 4*((height*(2*row+1)/48)*width + width*(2*col+1)/64);
            const auto i = current.size();
            current.insert(current.end(), p, p+3);
            if (!sample.empty() && (std::abs(int(sample[i])-p[0]) +
                std::abs(int(sample[i+1])-p[1]) + std::abs(int(sample[i+2])-p[2])) > 48) ++changed;
        }
    }
    const auto now = Clock::now();
    if (!sample.empty() && changed < 30) {
        if (now-lastPreview < std::chrono::milliseconds(110)) return "B";
        sample.swap(current);
        return {};
    }
    // Aim for 20 motion updates per second within the common byte budget.
    // Reduce spatial detail when a busy scene costs too much to encode.
    constexpr int edges[] = {640, 448, 320, 224, 160};
    for (unsigned tier = previewTier; tier < sizeof(edges)/sizeof(edges[0]); ++tier) {
        const int edge = edges[tier];
        const double scale = std::min(1., double(edge)/std::max(width,height));
        const int w = std::max(1, int(width*scale)), h = std::max(1, int(height*scale));
        thumbnail.resize(w*h*4);
        for (int y = 0; y < h; ++y) {
            const auto* line = pixels + (y*height/h)*width*4;
            for (int x = 0; x < w; ++x)
                std::memcpy(&thumbnail[(y*w+x)*4], line+(x*width/w)*4, 4);
        }
        auto data = jpeg(thumbnail.data(), w, h, w*4, 50);
        if (data.empty() || data.size()+9 > display_wire::imageBurstBytes) continue;
        previewTier = tier && data.size() < display_wire::bytes_per_second/45 ? tier-1 : tier;
        if (!imageBudget.consume(data.size()+9)) return "B";
        std::string result = "V";
        for (int n : {width,height,w,h}) display_wire::append(result,n);
        result += data;
        lastPreview = now;
        sample.swap(current);
        std::fill(initialized.begin(), initialized.end(), false);
        scanRow = 0;
        return result;
    }
    return {};
}
std::string WindowsExtendedDisplay::Impl::encode(unsigned char* pixels) {
    const int stride = width * 4;
    int y = scanRow;
    for (int count = 0; count < height; ++count, y = (y + 1) % height) {
        if (!initialized[y] || std::memcmp(pixels+y*stride, previous.data()+y*stride, stride)) break;
        if (count + 1 == height) return "N";
    }
    const bool refining=!initialized[y];
    int rows = std::min(height-y, refining ? refinementStripRows : 192), left = width-1, right = 0;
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
        auto data = jpeg(pixels+y*stride+4*left, w, rows, stride, 65);
        if (rows == 1 && !data.empty() && data.size()+13 > display_wire::imageBurstBytes)
            data = jpeg(pixels+y*stride+4*left, w, rows, stride, 25);
        if (data.empty() || data.size()+13 > display_wire::imageBurstBytes) continue;
        if (!imageBudget.consume(data.size()+13)) return "N";
        if (refining) {
            // Fit the next strip to the existing packet budget without first
            // recompressing the same rows at several oversized heights.
            const int estimate=int(rows*(display_wire::imageBurstBytes-512)/(data.size()+13));
            refinementStripRows=std::max(1,std::min({192,rows*2,estimate}));
        }
        std::string result = "F";
        for (int n : {width,height,left,y,w,rows}) display_wire::append(result,n);
        result += data;
        for (int row = y; row < y+rows; ++row) {
            std::memcpy(previous.data()+row*stride, pixels+row*stride, stride);
            initialized[row] = true;
        }
        scanRow = (y+rows) % height;
        return result;
    }
    return "N";
}
bool WindowsExtendedDisplay::routingShape(int& x, int& y, int& w, int& h) const {
    std::lock_guard<std::mutex> lock(impl_->captureMutex);
    const RECT& r = impl_->routingBounds;
    if (IsRectEmpty(&r)) return false;
    x = r.left; y = r.top; w = r.right-r.left; h = r.bottom-r.top;
    return true;
}

bool WindowsExtendedDisplay::draggingAtViewerEdge(int x, int y, int zone) const {
    if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return false;
    std::lock_guard<std::mutex> lock(impl_->captureMutex);
    RECT r = impl_->viewerBounds;
    if (IsRectEmpty(&r)) return false;
    InflateRect(&r, zone, zone);
    return PtInRect(&r, POINT{x,y});
}
void WindowsExtendedDisplay::releaseInput() {
    impl_->release();
}
std::string WindowsExtendedDisplay::changeInputRoute(bool hostControlsClient) {
    ++impl_->inputGeneration;
    return impl_->versionedInput ? impl_->inputRoute(hostControlsClient) : std::string();
}
std::string WindowsExtendedDisplay::request(const std::string& packet, bool hostControlsClient) {
    auto& s = *impl_;
    if (packet == "U?") {
        s.versionedInput = true;
        return s.inputRoute(hostControlsClient);
    }
    const bool stamped = packet.size() > 6 && packet[0] == 'U';
    if (stamped && (!s.versionedInput || packet.compare(0,6,s.inputRoute(hostControlsClient)) != 0)) return {};
    const std::string m = stamped ? packet.substr(6) : packet;
    if (m.empty()) return {};
    const bool input = std::strchr("MmWwKkTtR",m[0]) && m!="W?";
    if ((stamped && !input) || (input && s.versionedInput && !stamped)) return {};
    if (m=="G1" || m=="G8" || m=="G20" || m=="J") {
        const unsigned rate=m=="J" ? 0 : m=="G1" ? 1000000 : m=="G8" ? 8000000 : 20000000;
        imageBudget.setVideoRate(s.slot,rate);
        s.requestedRate=rate;
        return {};
    }
    if (m.size() == 5 && m[0] == 'S') {
        int w = display_wire::word(&m[1]), h = display_wire::word(&m[3]);
        if (display_wire::validSize(w,h)) {
            display_wire::limitResolution(w,h);
            std::lock_guard<std::mutex> lock(s.captureMutex);
            s.requestedW = w;
            s.requestedH = h;
            return "A";
        }
        return {};
    }
    if (m == "W?") return "W+";
    if (m == "R") { s.release(); return {}; }
    if (m == "P") return s.pollFrame();
    const bool pointer = m[0] == 'M' && m.size() == 6;
    const unsigned mask = pointer ? static_cast<unsigned char>(m[5]) & 7 : 0;
    if (pointer && !hostControlsClient && !mask && !s.buttons) {
        // Native Mac hover must leave the physical Windows pointer on its desktop.
        s.hoverPosition = m.substr(1,4);
        return {};
    }
    if (m.size()==5 && m[0]=='W' && !hostControlsClient && !s.hoverPosition.empty())
        return request((stamped ? packet.substr(0,6) : std::string()) + "W" + s.hoverPosition + m.substr(1), false);
    // A release must also work during a display reconfiguration.
    if (m.size()==3 && m[0]=='K' && !m[2]) {
        const unsigned key = static_cast<unsigned char>(m[1]);
        if (s.keys.erase(key)) keyEvent(key,false);
        return {};
    }
    if (!interactiveDesktop()) return "EThe Windows desktop is locked.";
    RECT bounds{};
    std::wstring device;
    if (!lookupMonitor(s.slot, bounds, device)) {
        s.release();
        return {};
    }
    if (m[0] == 'm' || m[0] == 'k' || m[0] == 't' || m[0] == 'w') {
        const bool press=m.size()==6 && m[0]=='m' && m[5] && !s.directed.hasPressedButtons();
        s.directed.dispatch(m, bounds);
        if (press && s.requestedRate && !s.directed.hasTypingTarget()) return "I";
        return {};
    }
    const bool positionedWheel=m[0]=='W' && m.size()==9;
    if (pointer || positionedWheel) {
        const POINT target{
            bounds.left + LONG(display_wire::word(&m[1]) * (bounds.right-bounds.left-1LL) / 65535),
            bounds.top + LONG(display_wire::word(&m[3]) * (bounds.bottom-bounds.top-1LL) / 65535)
        };
        POINT current{};
        const bool havePosition = GetCursorPos(&current);
        INPUT inputs[5]{}; // move, up to three button transitions, restore
        UINT count = 0;
        if (positionedWheel || !havePosition || current.x != target.x || current.y != target.y) {
            if (!absolutePointerMove(target, display_wire::windowsInputTag, inputs[count])) return {};
            ++count;
        }
        if (!hostControlsClient && havePosition && !s.returnPointer && !PtInRect(&bounds,current)) {
            s.pointerOrigin = current;
            s.returnPointer = true;
        }
        if (positionedWheel) {
            const int dx=int16_t(display_wire::word(m.data()+5)), dy=int16_t(display_wire::word(m.data()+7));
            if (dx) inputs[count++]=mouseInput(MOUSEEVENTF_HWHEEL,dx);
            if (dy) inputs[count++]=mouseInput(MOUSEEVENTF_WHEEL,dy);
        } else {
            if (mask & ~s.buttons) {
                s.clickedRoot=GetAncestor(WindowFromPhysicalPoint(target),GA_ROOT);
                s.clickedProcess=0;
                if (s.clickedRoot) GetWindowThreadProcessId(s.clickedRoot,&s.clickedProcess);
            }
            const DWORD down[] = {MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_MIDDLEDOWN};
            const DWORD up[] = {MOUSEEVENTF_LEFTUP,MOUSEEVENTF_RIGHTUP,MOUSEEVENTF_MIDDLEUP};
            for (unsigned i=0; i<3; ++i) {
                const unsigned bit = 1u << i;
                if ((s.buttons ^ mask) & bit) inputs[count++] = mouseInput(mask & bit ? down[i] : up[i]);
            }
        }
        const unsigned held = pointer ? mask : s.buttons;
        const bool restore = !held && s.returnPointer && absolutePointerMove(s.pointerOrigin, display_wire::windowsInputTag, inputs[count]);
        if (restore) ++count;
        if (count && SendInput(count,inputs,sizeof(INPUT)) != count) {
            // A partial batch may have delivered a down without its matching up.
            s.buttons |= held;
            s.lastTarget = target;
            s.release();
            return {};
        }
        s.lastTarget = target;
        s.buttons = held;
        if (restore) s.returnPointer = false;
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
    if (!focused && foreground && foreground==s.clickedRoot) {
        DWORD process=0;
        RECT window{}, overlap{};
        GetWindowThreadProcessId(foreground,&process);
        focused=process==s.clickedProcess && GetWindowRect(foreground,&window) &&
                IntersectRect(&overlap,&window,&bounds);
    }
    if (m[0] == 'K' && m.size() == 3) {
        unsigned key = static_cast<unsigned char>(m[1]);
        bool down = m[2] != 0;
        if (down && focused) { keyEvent(key,true); s.keys.insert(key); }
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
