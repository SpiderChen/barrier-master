// SPDX-License-Identifier: GPL-2.0-or-later
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <QList>
#include <QSize>
#include <QtGui/qwindowdefs.h>
#include "ExtendedDisplayWindow.h"
#include "barrier/DisplayWire.h"

void configureDisplaySpace(WId viewId) {
    NSWindow* window = [(NSView*)viewId window];
    if (!window) return;
    window.collectionBehavior = (window.collectionBehavior & ~NSWindowCollectionBehaviorFullScreenAuxiliary)
                                | NSWindowCollectionBehaviorFullScreenPrimary;
    if (@available(macOS 10.12, *)) window.tabbingMode = NSWindowTabbingModeDisallowed;
}

bool displaySpaceVisible(WId viewId) {
    NSWindow* window = [(NSView*)viewId window];
    return window && (window.occlusionState & NSWindowOcclusionStateVisible);
}

void ExtendedDisplayWindow::installMacWheelMonitor() {
    macWheelMonitor_=[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskScrollWheel
        handler:^NSEvent*(NSEvent* event) {
            CGEventRef cg=[event CGEvent];
            if (!cg) return event;
            const uint64_t data=CGEventGetIntegerValueField(cg,kCGEventSourceUserData);
            if ((data>>32)!=(display_wire::macWheelTag>>32)) return event;
            NSView* view=(NSView*)effectiveWinId();
            NSWindow* window=[view window];
            if (!window) return event;
            NSPoint location=[event locationInWindow];
            if ([event window]) {
                if ([event window]!=window) return event;
            } else {
                if ([NSWindow windowNumberAtPoint:location belowWindowWithWindowNumber:0]!=[window windowNumber]) return event;
                location=[window convertPointFromScreen:location];
            }
            const NSPoint point=[view convertPoint:location fromView:nil];
            if (!NSPointInRect(point,[view bounds])) return event;
            const int y=[view isFlipped] ? int(point.y) : height()-1-int(point.y);
            const QPoint delta(int16_t((data>>16)&0xffff),int16_t(data&0xffff));
            return scrollAt(QPoint(int(point.x),y),delta,true) ? nil : event;
        }];
}

void ExtendedDisplayWindow::removeMacWheelMonitor() {
    if (macWheelMonitor_) [NSEvent removeMonitor:(id)macWheelMonitor_];
}

QList<QSize> macDisplayModes(WId viewId) {
    NSScreen* screen = [[(NSView*)viewId window] screen];
    if (!screen) screen = [NSScreen mainScreen];
    if (!screen) return {};
    const NSSize logical = [screen frame].size;
    QList<QSize> sizes = {QSize(qRound(logical.width),qRound(logical.height))};
    NSNumber* number = [[screen deviceDescription] objectForKey:@"NSScreenNumber"];
    if (!number) return sizes;
    CFArrayRef modes = CGDisplayCopyAllDisplayModes([number unsignedIntValue],nullptr);
    if (!modes) return sizes;
    for (CFIndex i=0; i<CFArrayGetCount(modes); ++i) {
        auto mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(modes,i);
        if (CGDisplayModeIsUsableForDesktopGUI(mode)) {
            // Width and height are the "looks like" desktop dimensions on Retina.
            sizes.append(QSize(int(CGDisplayModeGetWidth(mode)),int(CGDisplayModeGetHeight(mode))));
        }
    }
    CFRelease(modes);
    return sizes;
}
