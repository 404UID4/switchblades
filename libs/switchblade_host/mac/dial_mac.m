#include "desktop_internal.h"
#include "panel_placement.h"
#include "../dial_core.h"

// The session tap and panel both run on the AppKit thread. A finished click
// keeps its placement until the UI consumes the press and exits the dial.
static struct {
    CFMachPortRef tap;
    CFRunLoopSourceRef source;
    uint64_t host;
    uint32_t button;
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

void desktop_dial_cancel_input(uint64_t host) {
    if (dial.host != host || !dial.gesture.pending) return;
    sb_dial_finish(&dial.gesture);
    (void)dial_post(SWITCHBLADE_MENU_DIAL_CANCEL, 0);
}

static void dial_stop(void) {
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
    sb_dial_finish(&dial.gesture);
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
    dial.foreground = dial_foreground();
    sb_dial_press(&dial.gesture, button, frame);
    if (dial_post(SWITCHBLADE_MENU_DIAL_PRESS, sb_dial_offset(frame, point.x, point.y))) return true;
    dial.gesture.held_button = 0;
    sb_dial_finish(&dial.gesture);
    return false;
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
        g->held_button = 0;
        if (g->tracking) {
            g->tracking = false;
            CGPoint point = CGEventGetLocation(event);
            if (dial_foreground() != dial.foreground ||
                !dial_post(SWITCHBLADE_MENU_DIAL_RELEASE, sb_dial_offset(g->frame, point.x, point.y))) {
                desktop_dial_cancel_input(d->host);
            }
        }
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
    if (!d || d->headless || !NSThread.isMainThread || button > SWITCHBLADE_DIAL_BUTTON_FORWARD) return 0;
    if (button == SWITCHBLADE_DIAL_BUTTON_OFF) {
        desktop_dial_cancel_input(host);
        dial_stop();
        return 1;
    }
    if (dial.tap && CGEventTapIsEnabled(dial.tap)) {
        if (dial.button != button) desktop_dial_cancel_input(host);
        dial.button = (uint32_t)button;
        return 1;
    }
    dial_stop();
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
        if (dial.host == host) sb_dial_finish(&dial.gesture);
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
        frame = dial.gesture.frame;
        desktop_top = dial.desktop_top;
        if (dial_foreground() != dial.foreground || fabs(frame.scale - blood_ui_ui_scale(host)) > 0.001) {
            desktop_dial_cancel_input(host);
            return 0;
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
