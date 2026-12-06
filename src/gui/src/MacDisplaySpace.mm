// SPDX-License-Identifier: GPL-2.0-or-later
#import <AppKit/AppKit.h>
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
