// Open Browser Tabs (tabs_mac.m): enumerate every tab of every running Chromium or WebKit browser
// with one bulk Apple Event per window, then switch to or close one tab by index.
//
// Nothing here ever launches a browser. A bundle must already appear in NSWorkspace's running
// applications before a script is built, and every script repeats the guard with
// `if application id "<bundle>" is running then` so a browser that quits between the check and the
// send cannot be started by the event. NSAppleScript has no timeout, so each execution is handed to a
// helper thread and the serial worker waits on a semaphore for 1.5 s at most: a stalled browser costs
// one pass and one abandoned thread, never a wedged worker.
#import <Cocoa/Cocoa.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "switchblade_internal.h"
#include "switchblade_mac_util.h"

/// The largest TABS_V1 payload kept for one pass (256 rows of long titles and URLs).
#define TABS_MAX_BYTES (192u * 1024u)
/// How long one browser's Apple Event may run before the pass moves on.
#define TABS_SCRIPT_TIMEOUT_MS 1500
/// Rows kept from one pass; a pathological browser cannot crowd out the buffer.
#define TABS_MAX_ROWS 256u
/// The highest window and tab index a focus or close request may name.
#define TABS_MAX_WINDOW 64u
#define TABS_MAX_TAB 512u
/// Maximum concurrent NSAppleScript worker threads across all browsers and actions so hung
/// Apple Events cannot exhaust libdispatch's global thread pool.
#define TABS_MAX_INFLIGHT 4u

static _Atomic uint32_t g_tabs_total_inflight = 0u;
static _Atomic uint32_t g_tabs_browser_inflight[G2_BROWSER_COUNT];

@interface SwitchbladeTabScriptBox : NSObject
@property (nonatomic, copy) NSString *result;
@property (nonatomic, assign) bool abandoned;
@end

@implementation SwitchbladeTabScriptBox
@end

static char      g_tabs_buf[TABS_MAX_BYTES];
static G2TsvSlot g_tabs_slot = G2_TSV_SLOT_INIT(g_tabs_buf, true);

static dispatch_queue_t g_tabs_work_q = NULL;
static dispatch_queue_t g_tabs_action_q = NULL;
static pthread_once_t   g_tabs_once = PTHREAD_ONCE_INIT;

static void tabs_queues_init(void) {
    g_tabs_work_q = g2_serial_queue("switchblade.tabs.enumerate", QOS_CLASS_USER_INITIATED);
    g_tabs_action_q = g2_serial_queue("switchblade.tabs.action", QOS_CLASS_USER_INITIATED);
}

static dispatch_queue_t tabs_work_queue(void) {
    pthread_once(&g_tabs_once, tabs_queues_init);
    return g_tabs_work_q;
}

static dispatch_queue_t tabs_action_queue(void) {
    pthread_once(&g_tabs_once, tabs_queues_init);
    return g_tabs_action_q;
}

static NSString *tabs_clean_field(NSString *src, size_t max_bytes) {
    return [g2_tsv_field_ns(src, max_bytes) stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
}

/// The bulk enumeration script for one browser: per window one `URL of every tab` and one title or
/// name property get, then one record per tab separated by RS (U+001E), which no title carries.
static NSString *tabs_enum_script(const G2BrowserSpec *b) {
    NSString *bundle = [NSString stringWithUTF8String:b->bundle_id];
    NSString *name = [NSString stringWithUTF8String:b->app_name];
    if (!bundle || !name) return @"";
    NSString *active_get = b->webkit_syntax ? @"(index of current tab of w) as integer" : @"(active tab index of w) as integer";
    NSString *title_get = b->webkit_syntax ? @"(name of every tab of w)" : @"(title of every tab of w)";
    return [NSString stringWithFormat:
        @"set FS to (character id 9)\n"
        @"set RS to (character id 30)\n"
        @"set out to \"\"\n"
        @"if application id \"%@\" is running then\n"
        @"tell application id \"%@\"\n"
        @"set wi to 0\n"
        @"repeat with w in windows\n"
        @"set wi to wi + 1\n"
        @"set ai to 0\n"
        @"try\n"
        @"set ai to %@\n"
        @"end try\n"
        @"set us to (URL of every tab of w)\n"
        @"set ts to %@\n"
        @"if (class of us) is not list then set us to {us}\n"
        @"if (class of ts) is not list then set ts to {ts}\n"
        @"set n to (count of us)\n"
        @"if (count of ts) < n then set n to (count of ts)\n"
        @"repeat with ti from 1 to n\n"
        @"set act to \"0\"\n"
        @"if ti = ai then set act to \"1\"\n"
        @"set u to (item ti of us)\n"
        @"set t to (item ti of ts)\n"
        @"if u is missing value then set u to \"\"\n"
        @"if t is missing value then set t to \"\"\n"
        @"set out to out & \"TAB\" & FS & \"%@\" & FS & \"%@\" & FS & (wi as text) & FS & (ti as text) & FS & act & FS & t & FS & u & RS\n"
        @"end repeat\n"
        @"end repeat\n"
        @"end tell\n"
        @"end if\n"
        @"return out",
        bundle, bundle, active_get, title_get, bundle, name];
}

/// The focus or close script: integer indices only (both are range-checked before they are formatted,
/// so nothing user-supplied reaches the source), plus the running guard and its own bounds checks.
static NSString *tabs_action_script(const G2BrowserSpec *b, uint64_t win_idx, uint64_t tab_idx, bool close_tab) {
    NSString *bundle = [NSString stringWithUTF8String:b->bundle_id];
    if (!bundle) return @"";
    NSString *body = close_tab
        ? @"close tab t of window w"
        : (b->webkit_syntax
            ? @"set current tab of window w to tab t of window w\nset index of window w to 1\nactivate"
            : @"set active tab index of window w to t\nset index of window w to 1\nactivate");
    return [NSString stringWithFormat:
        @"set w to %llu\n"
        @"set t to %llu\n"
        @"if application id \"%@\" is running then\n"
        @"tell application id \"%@\"\n"
        @"if (count of windows) < w then return \"no-window\"\n"
        @"if (count of tabs of window w) < t then return \"no-tab\"\n"
        @"%@\n"
        @"end tell\n"
        @"return \"ok\"\n"
        @"end if\n"
        @"return \"not-running\"",
        (unsigned long long)win_idx, (unsigned long long)tab_idx, bundle, bundle, body];
}

static bool tabs_try_acquire_inflight(void) {
    uint32_t cur = atomic_load(&g_tabs_total_inflight);
    while (cur < TABS_MAX_INFLIGHT) {
        if (atomic_compare_exchange_weak(&g_tabs_total_inflight, &cur, cur + 1u)) {
            return true;
        }
    }
    return false;
}

/// Run one script on a bounded helper thread and wait at most `timeout_ms` for it. Per-browser
/// and global atomic inflight gates ensure a hung browser never leaks unbounded GCD worker threads.
static NSString *tabs_run_script(NSString *source, int timeout_ms, int browser_slot) {
    if (source.length == 0) return nil;
    if (browser_slot >= 0 && (size_t)browser_slot < G2_BROWSER_COUNT) {
        if (atomic_exchange(&g_tabs_browser_inflight[browser_slot], 1u) != 0u) {
            return nil;
        }
    }
    if (!tabs_try_acquire_inflight()) {
        if (browser_slot >= 0 && (size_t)browser_slot < G2_BROWSER_COUNT) {
            atomic_store(&g_tabs_browser_inflight[browser_slot], 0u);
        }
        return nil;
    }

    SwitchbladeTabScriptBox *box = [[SwitchbladeTabScriptBox alloc] init];
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool {
            NSString *copied = nil;
            NSAppleScript *script = [[NSAppleScript alloc] initWithSource:source];
            if (script) {
                NSDictionary *err = nil;
                NSAppleEventDescriptor *desc = [script executeAndReturnError:&err];
                NSString *text = desc.stringValue;
                if (!err && text.length > 0) copied = [text copy];
            }
            @synchronized(box) {
                if (!box.abandoned) box.result = copied;
            }
            if (browser_slot >= 0 && (size_t)browser_slot < G2_BROWSER_COUNT) {
                atomic_store(&g_tabs_browser_inflight[browser_slot], 0u);
            }
            atomic_fetch_sub(&g_tabs_total_inflight, 1u);
            dispatch_semaphore_signal(sem);
        }
    });
    bool finished = (dispatch_semaphore_wait(
        sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout_ms * NSEC_PER_MSEC)) == 0);
    NSString *out = nil;
    @synchronized(box) {
        box.abandoned = true;
        if (finished) out = box.result;
        box.result = nil;
    }
    return out;
}

/// Append one browser's RS-separated records to `out` as TABS_V1 rows, returning the new row count.
static NSUInteger tabs_append_records(NSMutableString *out, NSString *raw, const G2BrowserSpec *b, NSUInteger rows) {
    NSString *bundle = [NSString stringWithUTF8String:b->bundle_id];
    NSString *name = [NSString stringWithUTF8String:b->app_name];
    if (!bundle || !name || raw.length == 0) return rows;
    NSArray<NSString *> *records = [raw componentsSeparatedByString:@"\x1e"];
    for (NSString *rec in records) {
        if (rows >= (NSUInteger)TABS_MAX_ROWS) break;
        if (rec.length == 0) continue;
        NSArray<NSString *> *f = [rec componentsSeparatedByString:@"\t"];
        if (f.count < 8) continue;
        if (![f[0] isEqualToString:@"TAB"]) continue;
        if (![f[1] isEqualToString:bundle]) continue;
        NSInteger win = f[3].integerValue;
        NSInteger tab = f[4].integerValue;
        if (win < 1 || win > (NSInteger)TABS_MAX_WINDOW) continue;
        if (tab < 1 || tab > (NSInteger)TABS_MAX_TAB) continue;
        NSString *url = tabs_clean_field(f.lastObject, 2048u);
        if (url.length == 0) continue;
        NSString *title = @"";
        if (f.count == 8) {
            title = tabs_clean_field(f[6], 300u);
        } else {
            NSMutableArray<NSString *> *middle = [NSMutableArray arrayWithCapacity:(f.count - 7u)];
            for (NSUInteger i = 6; i + 1u < f.count; i++) [middle addObject:f[i]];
            title = tabs_clean_field([middle componentsJoinedByString:@" "], 300u);
        }
        BOOL active = [f[5] isEqualToString:@"1"];
        [out appendFormat:@"TAB\t%@\t%@\t%ld\t%ld\t%d\t%@\t%@\n",
            bundle, name, (long)win, (long)tab, active ? 1 : 0, title, url];
        rows++;
    }
    return rows;
}

/// Every open tab of every running browser, one bulk script per browser.
static void tabs_pass(uint64_t my_seq, uint64_t host) {
    @autoreleasepool {
        NSMutableString *body = [NSMutableString stringWithCapacity:8192];
        NSUInteger rows = 0;
        const G2BrowserSpec *table = g2_browsers();
        for (size_t i = 0; i < G2_BROWSER_COUNT && rows < (NSUInteger)TABS_MAX_ROWS; i++) {
            const G2BrowserSpec *b = &table[i];
            NSString *bundle = [NSString stringWithUTF8String:b->bundle_id];
            if (!bundle || !g2_bundle_is_running(bundle)) continue;
            NSString *raw = tabs_run_script(tabs_enum_script(b), TABS_SCRIPT_TIMEOUT_MS, (int)i);
            if (raw.length == 0) continue;
            rows = tabs_append_records(body, raw, b, rows);
        }
        NSString *wire = [NSString stringWithFormat:@"TABS_V1\n%@", body];
        if (g2_tsv_slot_store(&g_tabs_slot, my_seq, wire)) {
            switchblade_desktop_notify_host(host, SWITCHBLADE_MENU_TABS_READY);
        }
    }
}

uint64_t switchblade_mac_tabs_request(uint64_t host) {
    uint64_t h = switchblade_desktop_live_host(host);
    if (!h) return 0;
    uint64_t my_seq = g2_tsv_slot_next_seq(&g_tabs_slot);
    dispatch_async(tabs_work_queue(), ^{
        tabs_pass(my_seq, h);
    });
    return 1;
}

uint64_t switchblade_mac_tabs_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host;
    return g2_tsv_slot_read(&g_tabs_slot, buf, cap, false);
}

/// Validate a focus or close request and queue it. 1 means a known, running browser accepted it.
static uint64_t tabs_queue_action(uint64_t host, const uint8_t *bundle, uint64_t bundle_len,
                                  uint64_t win_idx, uint64_t tab_idx, bool close_tab) {
    if (!switchblade_desktop_live_host(host) || !bundle || bundle_len == 0 || bundle_len >= 256) return 0;
    if (win_idx < 1 || win_idx > (uint64_t)TABS_MAX_WINDOW) return 0;
    if (tab_idx < 1 || tab_idx > (uint64_t)TABS_MAX_TAB) return 0;
    NSString *bid = g2_ns_from_utf8(bundle, bundle_len);
    const G2BrowserSpec *b = g2_browser_spec_for_bundle(bid);
    if (!b || !g2_bundle_is_running(bid)) return 0;
    NSString *script = tabs_action_script(b, win_idx, tab_idx, close_tab);
    if (script.length == 0) return 0;
    dispatch_async(tabs_action_queue(), ^{
        (void)tabs_run_script(script, TABS_SCRIPT_TIMEOUT_MS, -1);
    });
    return 1;
}

uint64_t switchblade_mac_tab_focus(uint64_t host, const uint8_t *bundle, uint64_t bundle_len, uint64_t win_idx, uint64_t tab_idx) {
    return tabs_queue_action(host, bundle, bundle_len, win_idx, tab_idx, false);
}

uint64_t switchblade_mac_tab_close(uint64_t host, const uint8_t *bundle, uint64_t bundle_len, uint64_t win_idx, uint64_t tab_idx) {
    return tabs_queue_action(host, bundle, bundle_len, win_idx, tab_idx, true);
}
