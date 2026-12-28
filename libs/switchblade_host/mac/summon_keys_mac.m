// Summon key capture (libs/switchblade_host/mac/summon_keys_mac.m): keys typed right after the
// summon hotkey reach the panel instead of the app the user came from, however long the summon
// takes. summon_keys_core.h decides; this file runs it:
// - an active keyboard event tap at the HID level, on its own thread with its own run loop, so a
//   busy main thread never delays it. It needs Accessibility trust; without it, or in headless
//   mode, nothing is installed and the hotkey works as before;
// - held events are retained CGEvents. The main thread delivers them to the panel by posting them
//   to NSApp as NSEvents, so they take the normal key path (input methods, key equivalents), or
//   posts them back to the system tagged SWITCHBLADE_SYNTH_EVENT_TAG so no tap takes them twice;
// - it never logs which keys were typed, only counts and timings;
// - Hyperkey rides the same tap: while its F18 is held the tap adds ⌃⌥⌘ (⇧) to each event's flags
//   before anything else sees it, and a quick press posts Escape or flips Caps Lock. Installing the
//   tap publishes a heartbeat; the HID worker verifies the keyboard mapping before arming F18.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#import <ApplicationServices/ApplicationServices.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <os/log.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "desktop_internal.h"
#include "summon_keys_core.h"
#include "../../ui/mac/shortcut_mac.h"

static pthread_mutex_t    g_sk_mu = PTHREAD_MUTEX_INITIALIZER;
static SkCore             g_sk = { .hot_key = SK_NO_KEY };
// The detached tap thread alone owns the port. Lifecycle requests never wait on
// WindowServer or join a thread that may itself be waiting for the main queue.
static CFMachPortRef      g_sk_tap = NULL;
static _Atomic bool       g_sk_running = false;
static _Atomic bool       g_sk_live = false;
static _Atomic bool       g_sk_visible = false;
static _Atomic bool       g_sk_hyper_requested = false;
static _Atomic bool       g_sk_shutdown = false;
static id                 g_sk_key_obs = nil;
static id                 g_sk_active_obs = nil;
static _Atomic bool       g_sk_pump_queued = false;
static _Atomic uint16_t   g_sk_hot_key = SK_NO_KEY;
static _Atomic bool       g_sk_cmd_tab_on = false;
static _Atomic bool       g_sk_hyper_on = false;
// CGEventSourceKeyState reported F18 down at a Hyperkey press, so it can also tell a release the tap missed.
static _Atomic bool       g_sk_hyper_state_ok = false;
static _Atomic uint64_t   g_sk_recorder = 0uLL;
static _Atomic uint64_t   g_sk_host = 0uLL;
static mach_timebase_info_data_t g_sk_tb;

static uint64_t sk_now_ns(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (mach_timebase_info(&g_sk_tb) != KERN_SUCCESS || g_sk_tb.numer == 0 || g_sk_tb.denom == 0) {
            g_sk_tb.numer = 1;
            g_sk_tb.denom = 1;
        }
    });
    return mach_absolute_time() * g_sk_tb.numer / g_sk_tb.denom;
}

static os_log_t sk_log(void) {
    static os_log_t log;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ log = os_log_create("com.anomaly.switchblade", "summon-keys"); });
    return log;
}

static uint32_t sk_mods(CGEventFlags flags) {
    uint32_t m = 0u;
    if (flags & kCGEventFlagMaskCommand) m |= SK_MOD_CMD;
    if (flags & kCGEventFlagMaskShift) m |= SK_MOD_SHIFT;
    if (flags & kCGEventFlagMaskAlternate) m |= SK_MOD_OPT;
    if (flags & kCGEventFlagMaskControl) m |= SK_MOD_CTRL;
    return m;
}

// Posts a held event back to the system, in order, marked as Switchblade's own. Takes ownership.
static void sk_repost(CGEventRef ev) {
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, (int64_t)SWITCHBLADE_SYNTH_EVENT_TAG);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

// A quick Hyperkey press set to Escape: one plain Escape down and up, marked as Switchblade's own.
static void sk_post_escape(void) {
    for (int i = 0; i < 2; i++) {
        CGEventRef ev = CGEventCreateKeyboardEvent(NULL, (CGKeyCode)SK_KEY_ESCAPE, i == 0);
        if (!ev) return;
        CGEventSetFlags(ev, 0);
        sk_repost(ev);
    }
}

static void sk_release_all_locked(void) {
    uintptr_t p;
    while (sk_take(&g_sk, &p)) CFRelease((CGEventRef)p);
}

// Move ownership while locked, but never call WindowServer or AppKit with the
// tap mutex held. Events are still posted before returning to the run loop.
static size_t sk_drain_locked(uintptr_t events[SK_CAP]) {
    size_t n = 0;
    while (n < SK_CAP && sk_take(&g_sk, &events[n])) n++;
    return n;
}

static void sk_log_finish_locked(const char *how) {
    uint64_t first = g_sk.first_delivery_ns ? (g_sk.first_delivery_ns - g_sk.start_ns) / 1000000uLL : 0uLL;
    os_log(sk_log(), "summon %llu: %{public}s, %u held, first delivery %llu ms after the hotkey, finished %llu ms after it",
           (unsigned long long)g_sk.gen, how, g_sk.held_total, (unsigned long long)first,
           (unsigned long long)((sk_now_ns() - g_sk.start_ns) / 1000000uLL));
}

// Wraps a held HID CGEvent into an NSEvent bound to `win` so `blood_ui_poll`'s window-keyed
// dispatch routes it through the exact same menu-equivalent, IME, and text path as live keys.
// `[NSEvent eventWithCGEvent:]` alone leaves `window == nil`, which `blood_ui_poll` drops.
static NSEvent *sk_nsevent_for_window(CGEventRef ev, NSWindow *win) {
    NSEvent *raw = [NSEvent eventWithCGEvent:ev];
    if (!raw) return nil;
    if ((raw.type == NSEventTypeKeyDown || raw.type == NSEventTypeKeyUp) && win) {
        return [NSEvent keyEventWithType:raw.type
                                location:NSZeroPoint
                           modifierFlags:raw.modifierFlags
                               timestamp:raw.timestamp
                            windowNumber:win.windowNumber
                                 context:nil
                              characters:raw.characters ?: @""
             charactersIgnoringModifiers:raw.charactersIgnoringModifiers ?: @""
                               isARepeat:raw.isARepeat
                                 keyCode:raw.keyCode];
    }
    return raw;
}

static void sk_request_pump(void);

// Main thread: decide what happens to the held keys now.
static void sk_pump_main(void) {
    if (![NSThread isMainThread]) {
        sk_request_pump();
        return;
    }
    atomic_store(&g_sk_pump_queued, false);
    @autoreleasepool {
        SwitchbladeDesktop *d = desktop_current();
        NSWindow *win = d ? desktop_window(d) : nil;
        bool shown = d && atomic_load(&d->visible) && win && win.isVisible;
        bool panel_key = shown && win.isKeyWindow;
        // A non-activating key panel (#74) owns the keyboard while another app stays active, so key
        // alone ends the capture; waiting for NSApp.isActive would hold keys until SK_MAX_NS.
        bool nonactivating = win && (win.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0;
        bool active = NSApp.isActive || (nonactivating && panel_key);

        pthread_mutex_lock(&g_sk_mu);
        SkPlan plan = sk_plan(&g_sk, sk_now_ns(), shown, panel_key, active);
        uintptr_t events[SK_CAP];
        bool deliver = plan == SK_PLAN_DELIVER || plan == SK_PLAN_DELIVER_FINISH;
        size_t count = deliver || plan == SK_PLAN_REPOST_FINISH ? sk_drain_locked(events) : 0;
        if (plan == SK_PLAN_DELIVER_FINISH) sk_log_finish_locked("delivered");
        if (plan == SK_PLAN_REPOST_FINISH) sk_log_finish_locked("posted back");
        pthread_mutex_unlock(&g_sk_mu);
        for (size_t i = 0; i < count; i++) {
            CGEventRef ev = (CGEventRef)events[i];
            if (deliver) {
                NSEvent *ne = sk_nsevent_for_window(ev, win);
                if (ne) [NSApp postEvent:ne atStart:NO];
                CFRelease(ev);
            } else {
                sk_repost(ev);
            }
        }
    }
}

static void sk_request_pump(void) {
    if (atomic_exchange(&g_sk_pump_queued, true)) return;
    dispatch_async(dispatch_get_main_queue(), ^{ sk_pump_main(); });
}

static void sk_pump_after(uint64_t ns) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)ns), dispatch_get_main_queue(), ^{ sk_pump_main(); });
}

// Tap thread. Keep it short: macOS switches off a tap whose callback is slow.
static CGEventRef sk_tap_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef event, void *refcon) {
    (void)proxy;
    (void)refcon;
    SkInput in = { .t_ns = sk_now_ns() };
    switch (type) {
    case kCGEventTapDisabledByTimeout:
    case kCGEventTapDisabledByUserInput:
        in.kind = SK_IN_TAP_DISABLED;
        atomic_store(&g_sk_live, false);
        switchblade_hyperkey_on_tap(false);
        if (g_sk_tap && !atomic_load(&g_sk_shutdown)) CGEventTapEnable(g_sk_tap, true);
        break;
    case kCGEventKeyDown: in.kind = SK_IN_KEY_DOWN; break;
    case kCGEventKeyUp: in.kind = SK_IN_KEY_UP; break;
    case kCGEventFlagsChanged: in.kind = SK_IN_FLAGS; break;
    case kCGEventLeftMouseDown:
    case kCGEventRightMouseDown:
    case kCGEventOtherMouseDown:
        in.kind = SK_IN_MOUSE_DOWN;
        break;
    default:
        return event;
    }
    if (event && in.kind != SK_IN_TAP_DISABLED) {
        in.synthetic = (uint64_t)CGEventGetIntegerValueField(event, kCGEventSourceUserData) == SWITCHBLADE_SYNTH_EVENT_TAG;
        in.mods = sk_mods(CGEventGetFlags(event));
        if (in.kind == SK_IN_KEY_DOWN || in.kind == SK_IN_KEY_UP || in.kind == SK_IN_FLAGS) {
            int64_t kc = CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
            in.keycode = (kc >= 0 && kc < 128) ? (uint16_t)kc : (uint16_t)SK_NO_KEY;
            in.autorepeat = in.kind == SK_IN_KEY_DOWN && CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0;
            // A remapped modifier can arrive as flagsChanged rather than down/up.
            if (!in.synthetic && in.kind == SK_IN_FLAGS && in.keycode == SK_KEY_F18 && atomic_load(&g_sk_hyper_on)) {
                in.hyper_down = CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, SK_KEY_F18);
            }
        }
    }
    if (atomic_load(&g_sk_shutdown)) return event;
    bool visible = atomic_load(&g_sk_visible);
    // Avoid Carbon IPC on every system keystroke: only check secure input when the summon hotkey
    // or an enabled Cmd+Tab / Cmd+` chord is pressed.
    bool maybe_hotkey = in.kind == SK_IN_KEY_DOWN && !in.synthetic && !in.autorepeat
        && in.keycode == atomic_load(&g_sk_hot_key);
    bool maybe_cmd_tab = atomic_load(&g_sk_cmd_tab_on) && in.kind == SK_IN_KEY_DOWN && !in.synthetic
        && (in.mods & SK_MOD_CMD) != 0u && (in.keycode == SK_KEY_TAB || in.keycode == SK_KEY_GRAVE);
    bool maybe_hyper = atomic_load(&g_sk_hyper_on) && (in.kind == SK_IN_KEY_DOWN || in.hyper_down) && !in.synthetic && !in.autorepeat
        && in.keycode == SK_KEY_F18;
    bool secure = (maybe_hotkey || maybe_cmd_tab || maybe_hyper) && IsSecureEventInputEnabled();
    if (maybe_hyper && !secure) {
        atomic_store(&g_sk_hyper_state_ok, CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, (CGKeyCode)SK_KEY_F18));
    }

    uint32_t fx = SK_FX_NONE;
    SkQuick quick = SK_QUICK_NONE;
    if (in.kind == SK_IN_KEY_DOWN && in.keycode != SK_KEY_F18 && !in.synthetic && atomic_load(&g_sk_hyper_state_ok)) {
        in.hyper_released = !CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, SK_KEY_F18);
    }
    if (in.keycode == SK_KEY_F18 && (in.kind == SK_IN_KEY_UP || (in.kind == SK_IN_FLAGS && !in.hyper_down))) atomic_store(&g_sk_hyper_state_ok, false);
    pthread_mutex_lock(&g_sk_mu);
    bool was_held = g_sk.hyper_held;
    if (g_sk.hyper_on && !switchblade_hyperkey_consuming()) sk_set_hyper(&g_sk, false, false, SK_QUICK_NONE);
    SkVerdict v = sk_on_input(&g_sk, &in, visible, secure, 0u, &fx);
    // Before any copy below, so held and spilled events carry the Hyper flags too.
    if ((fx & SK_FX_HYPER_MODS) && event) CGEventSetFlags(event, CGEventGetFlags(event) | ui_shortcut_flags(sk_hyper_mods(&g_sk)));
    uint64_t recorder = visible ? atomic_load(&g_sk_recorder) : 0;
    uint32_t held_mods = 0;
    bool edge = recorder && sk_recorder_edge(&g_sk, was_held, &in, &held_mods);
    if (!recorder && (fx & SK_FX_HYPER_QUICK)) quick = g_sk.hyper_quick;
    if (fx & SK_FX_CANCELED) {
        sk_release_all_locked();
        sk_log_finish_locked("dismissed by the hotkey");
    }
    if (fx & SK_FX_SPILL) {
        uintptr_t events[SK_CAP];
        size_t count = sk_drain_locked(events);
        sk_log_finish_locked("posted back by the tap");
        pthread_mutex_unlock(&g_sk_mu);
        for (size_t i = 0; i < count; i++) sk_repost((CGEventRef)events[i]);
        CGEventRef copy = CGEventCreateCopy(event);
        if (copy) sk_repost(copy);
        return NULL;
    } else if (sk_queued_payload(v, fx)) {
        // Copy rather than CFRetain: WindowServer may reuse or mutate the live tap event once we
        // return NULL.
        CGEventRef copy = CGEventCreateCopy(event);
        if (copy) {
            sk_set_last_payload(&g_sk, (uintptr_t)copy);
        } else {
            sk_drop_last(&g_sk);
            v = SK_PASS;
        }
    }
    pthread_mutex_unlock(&g_sk_mu);

    if (edge) (void)blood_ui_post_event(recorder, SWITCHBLADE_EV_MODS, held_mods, 0, 0);
    uint64_t target_host = atomic_load(&g_sk_host);
    // No desktop pointer crosses shutdown; the main queue resolves the host.
    if (target_host && (fx & (SK_FX_CMD_TAB_SWALLOW | SK_FX_CMD_TAB_COMMIT))) dispatch_async(dispatch_get_main_queue(), ^{
        if (fx & SK_FX_CMD_TAB_NEXT)     switchblade_desktop_notify_host(target_host, SWITCHBLADE_MENU_CMD_TAB_NEXT);
        if (fx & SK_FX_CMD_TAB_PREV)     switchblade_desktop_notify_host(target_host, SWITCHBLADE_MENU_CMD_TAB_PREV);
        if (fx & SK_FX_CMD_TAB_APP)      switchblade_desktop_notify_host(target_host, SWITCHBLADE_MENU_CMD_TAB_APP);
        if (fx & SK_FX_CMD_TAB_APP_PREV) switchblade_desktop_notify_host(target_host, SWITCHBLADE_MENU_CMD_TAB_APP_PREV);
        if (fx & SK_FX_CMD_TAB_COMMIT)   switchblade_desktop_notify_host(target_host, SWITCHBLADE_MENU_CMD_TAB_COMMIT);
        if (fx & SK_FX_CMD_TAB_CANCEL)   switchblade_desktop_notify_host(target_host, SWITCHBLADE_MENU_CMD_TAB_CANCEL);
    });

    if (fx & SK_FX_STARTED) {
        sk_pump_after(SK_SOFT_NS);
        sk_pump_after(SK_HARD_NS);
    }
    if (fx & SK_FX_PUMP) sk_request_pump();
    if (quick == SK_QUICK_ESCAPE) sk_post_escape();
    if (quick == SK_QUICK_CAPS_LOCK) switchblade_hyperkey_toggle_caps_lock();
    return v == SK_SWALLOW ? NULL : event;
}

static bool sk_needed(void) {
    if (atomic_load(&g_sk_shutdown)) return false;
    return atomic_load(&g_sk_hot_key) != SK_NO_KEY || atomic_load(&g_sk_cmd_tab_on) || atomic_load(&g_sk_hyper_requested);
}

static void sk_start(void);

static void *sk_thread_main(void *arg) {
    (void)arg;
    pthread_setname_np("switchblade.summon-keys");
    if (!AXIsProcessTrusted() || !sk_needed()) {
        atomic_store(&g_sk_running, false);
        return NULL;
    }
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) |
                       CGEventMaskBit(kCGEventFlagsChanged) | CGEventMaskBit(kCGEventLeftMouseDown) |
                       CGEventMaskBit(kCGEventRightMouseDown) | CGEventMaskBit(kCGEventOtherMouseDown);
    // The HID tap sees the hotkey before macOS dispatches it; a session tap is the fallback.
    CFMachPortRef tap = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, sk_tap_cb, NULL);
    if (!tap) tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, sk_tap_cb, NULL);
    CFRunLoopSourceRef src = tap ? CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0) : NULL;
    if (tap && !src) {
        CFMachPortInvalidate(tap);
        CFRelease(tap);
        tap = NULL;
    }
    if (!tap) {
        atomic_store(&g_sk_running, false);
        os_log(sk_log(), "summon key capture unavailable: event tap refused");
        return NULL;
    }
    g_sk_tap = tap;
    CFRunLoopAddSource(CFRunLoopGetCurrent(), src, kCFRunLoopCommonModes);
    CGEventTapEnable(g_sk_tap, true);
    while (sk_needed() && CFMachPortIsValid(tap) && CGEventTapIsEnabled(tap)) {
        atomic_store(&g_sk_live, true);
        switchblade_hyperkey_on_tap(true);
        CFRunLoopRunResult res;
        @autoreleasepool {
            res = CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
        }
        if (res == kCFRunLoopRunFinished) break;
    }
    bool stopped = !sk_needed();
    atomic_store(&g_sk_live, false);
    switchblade_hyperkey_on_tap(false);
    CGEventTapEnable(g_sk_tap, false);
    CFRunLoopRemoveSource(CFRunLoopGetCurrent(), src, kCFRunLoopCommonModes);
    CFRelease(src);
    CFMachPortInvalidate(tap);
    CFRelease(tap);
    g_sk_tap = NULL;
    atomic_store(&g_sk_running, false);
    if (stopped) sk_start(); // A new request may have landed during teardown.
    return NULL;
}

static void sk_start(void) {
    if (!sk_needed() || atomic_exchange(&g_sk_running, true)) return;
    pthread_t thread;
    if (pthread_create(&thread, NULL, sk_thread_main, NULL) == 0) pthread_detach(thread);
    else atomic_store(&g_sk_running, false);
}

static void sk_uninstall_on_main(void) {
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    if (g_sk_key_obs) { [nc removeObserver:g_sk_key_obs]; g_sk_key_obs = nil; }
    if (g_sk_active_obs) { [nc removeObserver:g_sk_active_obs]; g_sk_active_obs = nil; }
    pthread_mutex_lock(&g_sk_mu);
    if (sk_cancel(&g_sk)) sk_log_finish_locked("dropped: capture uninstalled");
    sk_release_all_locked();
    pthread_mutex_unlock(&g_sk_mu);
}

static void sk_install_on_main(void) {
    if (switchblade_desktop_is_headless() || !sk_needed()) return;
    sk_start();
    if (g_sk_key_obs) return;
    // `queue:nil` delivers synchronously on the main thread inside `makeKeyAndOrderFront:` so held
    // keys land in NSApp's queue before the next `blood_ui_poll` without an extra runloop hop.
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    g_sk_key_obs = [nc addObserverForName:NSWindowDidBecomeKeyNotification
                                   object:nil
                                    queue:nil
                               usingBlock:^(NSNotification * _Nonnull note) { (void)note; sk_pump_main(); }];
    g_sk_active_obs = [nc addObserverForName:NSApplicationDidBecomeActiveNotification
                                      object:NSApp
                                       queue:nil
                                  usingBlock:^(NSNotification * _Nonnull note) { (void)note; sk_pump_main(); }];
}

static void sk_on_main(void (^block)(void)) {
    if ([NSThread isMainThread]) block();
    else dispatch_sync(dispatch_get_main_queue(), block);
}

static void sk_sync_tap_on_main(void) {
    pthread_mutex_lock(&g_sk_mu);
    bool needed = g_sk.armed || g_sk.cmd_tab_enabled || g_sk.hyper_on;
    pthread_mutex_unlock(&g_sk_mu);
    if (needed || atomic_load(&g_sk_hyper_requested)) sk_install_on_main();
    else sk_uninstall_on_main();
}

uint64_t switchblade_mac_set_summon_keys(uint64_t host, uint64_t key_code, uint64_t mods) {
    if (host) atomic_store(&g_sk_host, host);
    bool arm = key_code < 128uLL;
    uint16_t hk = arm ? (uint16_t)key_code : (uint16_t)SK_NO_KEY;
    atomic_store(&g_sk_hot_key, hk);
    pthread_mutex_lock(&g_sk_mu);
    sk_arm(&g_sk, hk, (uint32_t)(mods & SK_MOD_MASK));
    pthread_mutex_unlock(&g_sk_mu);
    if (host == 0uLL && !arm && !atomic_load(&g_sk_live) && atomic_load(&g_sk_host) == 0uLL) return 0uLL;
    __block bool live = false;
    @autoreleasepool {
        sk_on_main(^{
            sk_sync_tap_on_main();
            live = atomic_load(&g_sk_live);
        });
    }
    return live ? 1uLL : 0uLL;
}

// No system registration changes here. The recorder suspends the custom
// Carbon slots, while the tap keeps translating the configured physical key.
uint64_t switchblade_mac_set_hotkey_recorder(uint64_t host, uint64_t enabled) {
    if (!blood_mac_set_shortcut_capture(host, enabled)) return 0;
    atomic_store(&g_sk_recorder, enabled ? host : 0);
    return 1;
}

uint64_t switchblade_mac_set_cmd_tab_switcher(uint64_t host, uint64_t enabled) {
    if (host) atomic_store(&g_sk_host, host);
    bool on = enabled != 0uLL;
    atomic_store(&g_sk_cmd_tab_on, on);
    pthread_mutex_lock(&g_sk_mu);
    sk_set_cmd_tab(&g_sk, on);
    pthread_mutex_unlock(&g_sk_mu);
    __block bool live = false;
    @autoreleasepool {
        sk_on_main(^{
            sk_sync_tap_on_main();
            live = on && (atomic_load(&g_sk_live) || (atomic_load(&g_sk_running) && AXIsProcessTrusted()));
        });
    }
    return live ? 1uLL : 0uLL;
}

void switchblade_summon_keys_request_hyper(bool on) {
    atomic_store(&g_sk_hyper_requested, on);
    if (on) sk_start();
}

bool switchblade_summon_keys_set_hyper(bool on, bool shift, uint32_t quick) {
    on = on && atomic_load(&g_sk_live) && !atomic_load(&g_sk_shutdown);
    if (!on) atomic_store(&g_sk_hyper_state_ok, false);
    atomic_store(&g_sk_hyper_on, on);
    pthread_mutex_lock(&g_sk_mu);
    sk_set_hyper(&g_sk, on, shift, quick <= (uint32_t)SK_QUICK_CAPS_LOCK ? (SkQuick)quick : SK_QUICK_NONE);
    pthread_mutex_unlock(&g_sk_mu);
    return on;
}

void switchblade_summon_keys_on_visible(bool visible) {
    atomic_store(&g_sk_visible, visible);
    if (visible) {
        sk_pump_main();
        // `on_set_visible(1)` runs just before `ui.WindowHost.set_visible(1)`; schedule one pump
        // right after it so even a window that was already key drains held keys immediately.
        sk_request_pump();
        return;
    }
    pthread_mutex_lock(&g_sk_mu);
    sk_cmd_tab_reset(&g_sk);
    if (sk_cancel(&g_sk)) sk_log_finish_locked("dropped: panel hid first");
    sk_release_all_locked();
    pthread_mutex_unlock(&g_sk_mu);
    // Accessibility may have been granted since boot.
    sk_install_on_main();
}

void switchblade_summon_keys_shutdown(void) {
    atomic_store(&g_sk_shutdown, true);
    switchblade_hyperkey_shutdown();
    @autoreleasepool {
        sk_on_main(^{ sk_uninstall_on_main(); });
    }
}
