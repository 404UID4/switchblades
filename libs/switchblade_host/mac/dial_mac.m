#include "desktop_internal.h"
#include "panel_placement.h"
#include "../dial_core.h"

// The session tap and panel both run on the AppKit thread. A finished click
// keeps its placement until the UI consumes the press and exits the dial.
static struct {
    CFMachPortRef tap;
    CFRunLoopSourceRef source;
    id global_monitor, local_monitor;
    uint32_t monitor_generation;
    uint64_t host;
    uint32_t button;
    bool left_cancelled;
    CGFloat desktop_top;
    pid_t foreground;
    SbDialGesture gesture;
} dial;

static uint32_t dial_mouse_button(CGEventRef event) {
    int64_t number = CGEventGetIntegerValueField(event, kCGMouseEventButtonNumber);
    if (number < kCGMouseButtonCenter || number > kCGMouseButtonCenter + 2) return 0;
    return (uint32_t)(number - kCGMouseButtonCenter) + SWITCHBLADE_DIAL_BUTTON_MIDDLE;
}

static bool dial_post(int32_t code, int32_t offset) {
    return blood_ui_post_event(dial.host, SWITCHBLADE_EV_MENU, dial.gesture.serial, code, offset) != 0u;
}

static pid_t dial_foreground(void) {
    @autoreleasepool {
        return NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    }
}

static void dial_finish_capture(void) {
    if (dial.gesture.held_button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) dial.gesture.held_button = 0;
    dial.left_cancelled = false;
    sb_dial_finish(&dial.gesture);
}

void desktop_dial_cancel_input(uint64_t host) {
    if (dial.host != host || !dial.gesture.pending || dial.left_cancelled) return;
    if (dial.button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) {
        // Keep the frame reserved until the UI acknowledges this cancellation.
        dial.left_cancelled = true;
        dial.gesture.held_button = 0;
        dial.gesture.tracking = false;
    } else {
        dial_finish_capture();
    }
    (void)dial_post(SWITCHBLADE_MENU_DIAL_CANCEL, 0);
}

static void dial_stop(void) {
    ++dial.monitor_generation;
    if (dial.global_monitor) {
        [NSEvent removeMonitor:dial.global_monitor];
        dial.global_monitor = nil;
    }
    if (dial.local_monitor) {
        [NSEvent removeMonitor:dial.local_monitor];
        dial.local_monitor = nil;
    }
    if (dial.source) {
        CFRunLoopRemoveSource(CFRunLoopGetMain(), dial.source, kCFRunLoopCommonModes);
        CFRelease(dial.source);
        dial.source = NULL;
    }
    if (dial.tap) {
        CFMachPortInvalidate(dial.tap);
        CFRelease(dial.tap);
        dial.tap = NULL;
    }
    dial.host = 0;
    dial.button = 0;
    dial.gesture.held_button = 0;
    dial_finish_capture();
}

static bool dial_frame_at(uint64_t host, const CGPoint *global_point, SbDialFrame *frame,
                          CGFloat *desktop_top) {
    NSArray<NSScreen *> *screens = NSScreen.screens;
    NSScreen *primary = screens.firstObject;
    if (!primary) return false;
    *desktop_top = NSMaxY(primary.frame);
    NSPoint mouse = global_point ? NSMakePoint(global_point->x, *desktop_top - global_point->y)
                                 : NSEvent.mouseLocation;
    NSScreen *target = nil;
    for (NSScreen *screen in screens) {
        if (panel_screen_contains_mouse(mouse, screen.frame)) {
            target = screen;
            break;
        }
    }
    if (!target) return false;
    NSRect work = target.visibleFrame;
    *frame = sb_dial_frame(mouse.x, *desktop_top - mouse.y, NSMinX(work), *desktop_top - NSMaxY(work),
                           NSMaxX(work), *desktop_top - NSMinY(work), blood_ui_ui_scale(host));
    return true;
}

static bool dial_begin(SwitchbladeDesktop *d, CGPoint point, uint32_t button) {
    SbDialFrame frame;
    if (!dial_frame_at(d->host, &point, &frame, &dial.desktop_top)) return false;
    dial.foreground = button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD ? 0 : dial_foreground();
    sb_dial_press(&dial.gesture, button, frame);
    if (dial_post(SWITCHBLADE_MENU_DIAL_PRESS, sb_dial_offset(frame, point.x, point.y))) return true;
    dial.gesture.held_button = 0;
    sb_dial_finish(&dial.gesture);
    return false;
}

static void dial_release(SwitchbladeDesktop *d, CGPoint point) {
    SbDialGesture *g = &dial.gesture;
    bool left = g->held_button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
    g->held_button = 0;
    if (!g->tracking) return;
    g->tracking = false;
    pid_t foreground = (!left || dial.foreground > 0) ? dial_foreground() : 0;
    if ((foreground != dial.foreground && (!left || foreground != getpid())) ||
        !dial_post(SWITCHBLADE_MENU_DIAL_RELEASE, sb_dial_offset(g->frame, point.x, point.y))) {
        desktop_dial_cancel_input(d->host);
    }
}

static bool dial_left_modified(NSEventModifierFlags flags) {
    return (flags & (NSEventModifierFlagShift | NSEventModifierFlagControl | NSEventModifierFlagOption |
                     NSEventModifierFlagCommand | NSEventModifierFlagFunction)) != 0;
}

static CGPoint dial_left_point(NSEvent *event) {
    CGEventRef quartz = event.CGEvent;
    if (quartz) return CGEventGetLocation(quartz);
    NSPoint point = NSEvent.mouseLocation;
    return CGPointMake(point.x, NSMaxY(NSScreen.screens.firstObject.frame) - point.y);
}

static void dial_left_event(NSEvent *event) {
    SwitchbladeDesktop *d = desktop_for(dial.host);
    if (!d || dial.button != SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) return;

    SbDialGesture *g = &dial.gesture;
    NSEventType type = event.type;
    bool modified = dial_left_modified(event.modifierFlags);
    if (type == NSEventTypeLeftMouseDown) {
        if (!g->held_button && !g->pending && !atomic_load(&d->visible) && !d->dial_panel &&
            !modified && (NSEvent.pressedMouseButtons & ~(NSUInteger)1) == 0) {
            (void)dial_begin(d, dial_left_point(event), SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD);
        }
        return;
    }
    if (g->held_button != SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) return;
    if (modified || type == NSEventTypeRightMouseDown || type == NSEventTypeOtherMouseDown) {
        desktop_dial_cancel_input(d->host);
        return;
    }
    if (type == NSEventTypeLeftMouseUp) {
        dial_release(d, dial_left_point(event));
    } else if (type == NSEventTypeLeftMouseDragged && sb_dial_move_due(g, desktop_now_ns(d))) {
        CGPoint point = dial_left_point(event);
        (void)dial_post(SWITCHBLADE_MENU_DIAL_MOVE, sb_dial_offset(g->frame, point.x, point.y));
    }
}

static bool dial_start_left(void) {
    // AppKit delivers copies of global mouse events without an event-tap permission request.
    // The local monitor covers a release delivered to the launcher after the dial opens.
    NSEventMask mask = NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp | NSEventMaskLeftMouseDragged |
                       NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown;
    uint32_t generation = dial.monitor_generation;
    dial.global_monitor = [NSEvent addGlobalMonitorForEventsMatchingMask:mask handler:^(NSEvent *event) {
        if (dial.monitor_generation == generation) dial_left_event(event);
    }];
    dial.local_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask | NSEventMaskFlagsChanged
                                                              handler:^NSEvent *(NSEvent *event) {
        if (dial.monitor_generation == generation) dial_left_event(event);
        return event;
    }];
    return dial.global_monitor && dial.local_monitor;
}

static CGEventRef dial_event(CGEventTapProxy proxy, CGEventType type, CGEventRef event, void *ctx) {
    (void)proxy;
    (void)ctx;
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        desktop_dial_cancel_input(dial.host);
        if (type == kCGEventTapDisabledByTimeout && dial.tap) {
            CGEventTapEnable(dial.tap, true);
            if (CGEventTapIsEnabled(dial.tap)) {
                uint32_t held = dial.gesture.held_button;
                if (held && !CGEventSourceButtonState(kCGEventSourceStateHIDSystemState,
                                                      kCGMouseButtonCenter + held - SWITCHBLADE_DIAL_BUTTON_MIDDLE)) {
                    dial.gesture.held_button = 0;
                }
                return event;
            }
        }
        (void)blood_ui_post_event(dial.host, SWITCHBLADE_EV_MENU, 0,
                                  SWITCHBLADE_MENU_DIAL_CALIBRATION_FAILED, dial.button);
        dial_stop();
        return event;
    }
    SwitchbladeDesktop *d = desktop_for(dial.host);
    if (!d || !dial.button || !event) return event;
    SbDialGesture *g = &dial.gesture;
    uint32_t button = type == kCGEventMouseMoved ? 0u : dial_mouse_button(event);

    if (type == kCGEventOtherMouseDown && button == dial.button && !g->held_button && !g->pending) {
        @autoreleasepool {
            return dial_begin(d, CGEventGetLocation(event), button) ? NULL : event;
        }
    }
    if (type == kCGEventOtherMouseUp && button != 0 && button == g->held_button) {
        dial_release(d, CGEventGetLocation(event));
        return NULL;
    }
    if (type == kCGEventMouseMoved || type == kCGEventOtherMouseDragged) {
        if (sb_dial_move_due(g, desktop_now_ns(d))) {
            CGPoint point = CGEventGetLocation(event);
            (void)dial_post(SWITCHBLADE_MENU_DIAL_MOVE, sb_dial_offset(g->frame, point.x, point.y));
        }
        if (button && button == g->held_button) return NULL;
    }
    if (type == kCGEventOtherMouseDown && button && button == g->held_button) return NULL;
    return event;
}

uint64_t switchblade_mac_dial_bind(uint64_t host, uint64_t button) {
    SwitchbladeDesktop *d = host ? desktop_for(host) : NULL;
    if (!d || d->headless || !NSThread.isMainThread || button > SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) return 0;
    if (button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) {
        if (dial.host == host && dial.global_monitor && dial.local_monitor) return 1;
        desktop_dial_cancel_input(dial.host);
        dial_stop();
        dial.host = host;
        dial.button = (uint32_t)button;
        if (dial_start_left()) return 1;
        dial_stop();
        return 0;
    }
    if (button != SWITCHBLADE_DIAL_BUTTON_OFF && dial.host == host && dial.tap && CGEventTapIsEnabled(dial.tap)) {
        if (dial.button != button) desktop_dial_cancel_input(host);
        dial.button = (uint32_t)button;
        return 1;
    }
    desktop_dial_cancel_input(dial.host);
    dial_stop();
    if (button == SWITCHBLADE_DIAL_BUTTON_OFF) return 1;
    if (!CGPreflightPostEventAccess()) return 0;
    CGEventMask mask = CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventOtherMouseUp) |
                       CGEventMaskBit(kCGEventOtherMouseDragged) | CGEventMaskBit(kCGEventMouseMoved);
    dial.tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
                                mask, dial_event, NULL);
    if (!dial.tap) return 0;
    dial.source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, dial.tap, 0);
    if (!dial.source) {
        dial_stop();
        return 0;
    }
    dial.host = host;
    dial.button = (uint32_t)button;
    CFRunLoopAddSource(CFRunLoopGetMain(), dial.source, kCFRunLoopCommonModes);
    CGEventTapEnable(dial.tap, true);
    if (CGEventTapIsEnabled(dial.tap)) return 1;
    dial_stop();
    return 0;
}

uint64_t switchblade_mac_dial_panel(uint64_t host, uint64_t enabled) {
    SwitchbladeDesktop *d = host ? desktop_for(host) : NULL;
    if (!d || d->headless || !NSThread.isMainThread) return 0;
    NSWindow *win = desktop_window(d);
    if (!win) return 0;
    if (enabled == 0) {
        if (dial.host == host) dial_finish_capture();
        if (d->dial_panel) {
            d->dial_panel = false;
            float scale = blood_ui_ui_scale(host);
            NSRect frame = d->dial_restore_frame;
            CGFloat h = round((double)d->h_pt * scale);
            frame.origin.y = NSMaxY(frame) - h;
            frame.size = NSMakeSize(round((double)d->w_pt * scale), h);
            blood_ui_set_logical_size(host, d->w_pt, d->h_pt);
            [win setFrame:frame display:NO];
            (void)blood_mac_set_panel_backdrop_hidden(host, false);
            win.hasShadow = d->dial_restore_shadow;
            [win invalidateShadow];
        }
        return 1;
    }
    SbDialFrame frame;
    CGFloat desktop_top;
    if (host == dial.host && dial.gesture.pending) {
        if (dial.left_cancelled) return 0;
        frame = dial.gesture.frame;
        desktop_top = dial.desktop_top;
        bool left = dial.button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
        pid_t foreground = dial_foreground();
        if ((!left && foreground != dial.foreground) || fabs(frame.scale - blood_ui_ui_scale(host)) > 0.001) {
            desktop_dial_cancel_input(host);
            return 0;
        }
        if (left) {
            if (!dial.gesture.tracking || NSEvent.pressedMouseButtons != 1u || dial_left_modified(NSEvent.modifierFlags)) {
                desktop_dial_cancel_input(host);
                return 0;
            }
            // The original click can focus the app under the pointer before the hold completes.
            dial.foreground = foreground;
        }
    } else if (!dial_frame_at(host, NULL, &frame, &desktop_top)) {
        return 0;
    }
    if (!d->dial_panel) {
        if (!blood_mac_set_panel_backdrop_hidden(host, true)) {
            desktop_dial_cancel_input(host);
            return 0;
        }
        d->dial_panel = true;
        d->dial_restore_frame = win.frame;
        d->dial_restore_shadow = win.hasShadow;
        win.hasShadow = NO;
    }
    desktop_cancel_summon_motion(win, true);
    blood_ui_set_logical_size(host, SWITCHBLADE_DIAL_WIDTH, SWITCHBLADE_DIAL_HEIGHT);
    [win setFrame:NSMakeRect(frame.x, desktop_top - frame.y - frame.h, frame.w, frame.h) display:NO];
    return 1;
}
