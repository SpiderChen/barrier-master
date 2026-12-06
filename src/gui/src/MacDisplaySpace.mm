// SPDX-License-Identifier: GPL-2.0-or-later
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <QList>
#include <QSize>
#include <QtGui/qwindowdefs.h>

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
