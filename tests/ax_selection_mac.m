// clang -fobjc-arc -Wall -Wextra -Werror -framework Foundation -framework ApplicationServices \
//   tests/ax_selection_mac.m -o .build/test-ax && .build/test-ax
#import "../libs/switchblade_host/mac/ax_selection.h"
#include <assert.h>

@implementation SBAXSelection
@end

static id range_at(CFIndex offset, CFIndex length) {
    CFRange r = CFRangeMake(offset, length);
    return CFBridgingRelease(AXValueCreate(kAXValueCFRangeType, &r));
}

static id markers_at(uint8_t start, uint8_t end) {
    return CFBridgingRelease(AXTextMarkerRangeCreateWithBytes(NULL, &start, 1, &end, 1));
}

// Each dictionary is an AX object. Only the outer (node -> attributes) map
// is mutable; the fake clock can replace whole nodes between observations.
static SBAXSelection *probe_capture(NSMutableDictionary *tree, SBAXSelection *prior, AxResult expected,
                                    bool cold, void (^advance)(unsigned elapsed), AxProbe *probe) {
    __block unsigned elapsed = 0, warmups = 0, reads = 0;
    AxRead read = ^AXError(id node, CFStringRef attr, id param, id *value) {
        NSString *key = (__bridge NSString *)attr;
        // A nil node represents the system-wide focus query. The native
        // adapter validates the returned AXUIElement's PID before use.
        if (!node) {
            assert([key isEqual:@"AXFocusedUIElement"]);
            *value = tree[@"system"];
            if ([*value isEqual:@"foreign"]) return kAXErrorInvalidUIElement;
            return *value ? kAXErrorSuccess : kAXErrorNoValue;
        }
        assert(tree[node] && ++reads < 500);
        assert(![key isEqual:@"AXValue"] && ![key isEqual:@"AXChildren"]);
        if ([key isEqual:@"AXStringForRange"] || [key isEqual:@"AXAttributedStringForRange"]) {
            assert(param && ax_equal(param, tree[node][@"AXSelectedTextRange"]));
        } else if ([key isEqual:@"AXStringForTextMarkerRange"]) {
            assert(param && ax_equal(param, tree[node][@"AXSelectedTextMarkerRange"]));
        } else if ([key isEqual:@"AXUIElementForTextMarker"]) {
            assert(param);
            if (AXTextMarkerGetBytePtr((__bridge AXTextMarkerRef)param)[0] == 9) key = @"end";
        } else assert(!param);
        *value = tree[node][key];
        if (*value == NSNull.null) {
            *value = nil;
            return kAXErrorCannotComplete;
        }
        assert(![*value isEqual:@"forbidden"]); // forbidden content read
        return *value ? kAXErrorSuccess : kAXErrorAttributeUnsupported;
    };
    SBAXSelection *result = nil;
    AxResult actual = ax_capture_selection(read, @"app", prior, 128, ^bool{
        assert(++warmups == 1 && !prior.bytes);
        return cold;
    }, ^bool(unsigned ms) {
        elapsed += ms;
        assert(elapsed <= 2500);
        if (advance) advance(elapsed);
        return true;
    }, probe, &result);
    if (actual != expected) fprintf(stderr, "expected %u; got %u after %ums\n", expected, actual, elapsed);
    assert(actual == expected && (result != nil) == (expected == AxReady));
    if (cold) assert(warmups == 1 && elapsed >= 2000);
    if (expected == AxSecure) assert(!elapsed && !warmups);
    return result;
}

static SBAXSelection *capture(NSMutableDictionary *tree, SBAXSelection *prior, AxResult expected,
                              bool cold, void (^advance)(unsigned elapsed)) {
    AxProbe probe = {0};
    return probe_capture(tree, prior, expected, cold, advance, &probe);
}

static NSDictionary *field(id range, id text) {
    NSMutableDictionary *attrs = [@{@"AXRole": @"AXTextArea"} mutableCopy];
    if (range) attrs[@"AXSelectedTextRange"] = range;
    if (text) attrs[@"AXSelectedText"] = text;
    return attrs;
}

static void handoff(void) {
    // The nonactivating panel initially has key with the source app still
    // frontmost. Then the shell hides. Only the original PID may resume.
    __block unsigned ms = 0;
    __block bool visible = true;
    __block pid_t front = 10;
    __block bool current = true;
    AxResult (^check)(void) = ^AxResult{
        return ax_front_state(10, front, 20, 10, visible, true, current);
    };
    assert(ax_wait_for_front(check, ^(unsigned delay) {
        ms += delay;
        visible = false;
        front = ms == 20 ? 20 : ms == 40 ? 0 : 10;
    }) == AxReady && ms == 60);
    visible = true;
    assert(ax_wait_for_front(check, ^(unsigned delay) {
        (void)delay;
        front = 30;
    }) == AxChanged);
    front = 10;
    assert(ax_wait_for_front(check, ^(unsigned delay) {
        (void)delay;
        current = false;
    }) == AxChanged);
    current = true;
    ms = 0;
    assert(ax_wait_for_front(check, ^(unsigned delay) { ms += delay; }) == AxNoFocus && ms == 200);
    assert(ax_front_state(10, 10, 20, 10, false, true, false) == AxChanged);
    assert(ax_front_state(10, 20, 20, 10, true, false, true) == AxReady);
}

static void focus_recovery(void) {
    handoff();
    id range = range_at(4, 5);
    NSDictionary *editor = @{@"AXRole": @"AXTextArea", @"AXWindow": @"w", @"AXSelectedTextRange": range,
                             @"AXSelectedText": @"hello"};
    NSMutableDictionary *tree = [@{@"app": @{@"AXMainWindow": @"w"}, @"w": @{}, @"editor": editor,
                                    @"leaf": @{@"AXRole": @"AXStaticText", @"AXParent": @"editor"}} mutableCopy];
    // No editor existed before makeKeyAndOrderFront. Keep the window as a
    // constraint. Return hands key back, then the focus link recovers.
    AxProbe summon = {0};
    probe_capture(tree, nil, AxNoFocus, false, nil, &summon);
    assert([summon.anchor.window isEqual:@"w"] && !summon.anchor.editor && !summon.anchor.bytes);
    assert(!strcmp(summon.stage, "system-focus"));
    SBAXSelection *pin = capture(tree, summon.anchor, AxReady, false, ^(unsigned elapsed) {
        if (elapsed >= 90) tree[@"app"] = @{@"AXFocusedWindow": @"w", @"AXFocusedUIElement": @"editor"};
    });
    assert([pin.editor isEqual:@"editor"] && pin.bytes.length == 5);
    // Hotkey: only system-wide focus resolves the leaf. The app/window
    // return themselves as stubs. Paste later has no focused window at all.
    tree[@"app"] = @{@"AXFocusedWindow": @"w", @"AXFocusedUIElement": @"app"};
    tree[@"w"] = @{@"AXFocusedUIElement": @"w"};
    tree[@"system"] = @"leaf";
    SBAXSelection *key = capture(tree, nil, AxReady, false, nil);
    assert(ax_same_selection(pin, key));
    tree[@"app"] = @{};
    assert(ax_same_selection(key, capture(tree, key, AxReady, false, nil)));
    tree[@"app"] = @{@"AXFocusedUIElement": @"editor"};
    [tree removeObjectForKey:@"system"];
    assert(ax_same_selection(key, capture(tree, key, AxReady, false, nil)));

    // A main window alone can still carry a stale first responder.
    tree[@"app"] = @{@"AXMainWindow": @"w"};
    tree[@"w"] = @{@"AXFocusedUIElement": @"editor"};
    capture(tree, key, AxNoFocus, false, nil);
    tree[@"system"] = @"leaf";
    tree[@"leaf"] = @{@"AXRole": @"AXStaticText", @"AXParent": @"editor", @"AXWindow": @"w"};
    tree[@"editor"] = field(range, @"hello");
    assert(ax_same_selection(key, capture(tree, key, AxReady, false, nil)));
    [tree removeObjectForKey:@"system"];
    tree[@"editor"] = @{@"AXRole": @"AXTextArea", @"AXWindow": @"w", @"AXFocused": @YES,
                        @"AXSelectedTextRange": range, @"AXSelectedText": @"hello"};
    assert(ax_same_selection(key, capture(tree, key, AxReady, false, nil)));
    tree[@"w"] = @{};
    // Loss between the first and second reads cannot publish the first.
    // The command must prove that candidate again after hiding.
    tree[@"app"] = @{@"AXFocusedWindow": @"w", @"AXFocusedUIElement": @"editor"};
    AxProbe interrupted = {0};
    probe_capture(tree, nil, AxNoFocus, false, ^(unsigned elapsed) {
        (void)elapsed;
        tree[@"app"] = @{};
    }, &interrupted);
    assert([interrupted.anchor.editor isEqual:@"editor"]);
    tree[@"system"] = @"editor";
    assert(ax_same_selection(key, capture(tree, interrupted.anchor, AxReady, false, nil)));

    // Refuse a changed target before reading any selected bytes.
    tree[@"app"] = @{};
    tree[@"system"] = @"foreign";
    capture(tree, key, AxChanged, false, nil);
    tree[@"system"] = @"other";
    tree[@"other"] = @{@"AXRole": @"AXTextArea", @"AXWindow": @"w", @"AXSelectedText": @"forbidden"};
    capture(tree, key, AxChanged, false, nil);
    tree[@"other"] = @{@"AXRole": @"AXTextArea", @"AXWindow": @"w2", @"AXSelectedText": @"forbidden"};
    capture(tree, summon.anchor, AxChanged, false, nil);
    tree[@"other"] = @{@"AXRole": @"AXTextArea", @"AXSelectedText": @"forbidden"};
    capture(tree, nil, AxNoFocus, false, nil);
    tree[@"other"] = @{@"AXRole": @"AXTextField", @"AXSubrole": @"AXSecureTextField",
                       @"AXWindow": @"w", @"AXSelectedText": @"forbidden"};
    capture(tree, nil, AxSecure, false, nil);
    tree[@"app"] = @{@"AXMainWindow": @"w2"};
    tree[@"system"] = @"editor";
    capture(tree, key, AxChanged, false, nil);
    tree[@"app"] = @{@"AXMainWindow": @"w"};
    tree[@"editor"] = @{@"AXRole": @"AXTextArea", @"AXWindow": @"w", @"AXSelectedTextRange": range,
                        @"AXSelectedText": @"world"};
    capture(tree, key, AxChanged, false, nil);
    capture(tree, interrupted.anchor, AxChanged, false, nil);
    puts("AX focus handoff, delayed first editor, system-only hotkey, paste and cancellation: PASS");
}

int main(void) {
    @autoreleasepool {
        focus_recovery();
        assert(CFEqual(ax_activation_attribute(@"com.tinyspeck.slackmacgap"), CFSTR("AXManualAccessibility")));
        assert(CFEqual(ax_activation_attribute(@"com.google.Chrome"), CFSTR("AXEnhancedUserInterface")));
        assert(!ax_activation_attribute(@"com.apple.TextEdit"));
        NSString *exact = @"  don't 👩🏽‍💻\nI’m\tready!  ";
        NSAttributedString *rich = [[NSAttributedString alloc] initWithString:exact attributes:@{@"link": @"fixture"}];
        NSData *expected = [exact dataUsingEncoding:NSUTF8StringEncoding];
        id caret = range_at(7, 0), range = range_at(2, exact.length);
        NSMutableDictionary *tree = [@{
            @"app": @{@"AXFocusedWindow": @"window"},
            @"window": @{},
            @"wrapper": @{@"AXRole": @"AXGroup", @"AXFocusedUIElement": @"leaf"},
            @"leaf": @{@"AXRole": @"AXStaticText", @"AXParent": @"composer"},
            @"composer": field(range, rich),
        } mutableCopy];
        NSDictionary *focused = @{@"AXFocusedWindow": @"window", @"AXFocusedUIElement": @"composer"};
        // Hidden hotkey: Slack's lazy tree doesn't materialize for two seconds.
        SBAXSelection *pin = capture(tree, nil, AxReady, true, ^(unsigned elapsed) {
            if (elapsed >= 2000) tree[@"window"] = @{@"AXFocusedUIElement": @"wrapper"};
        });
        assert([pin.bytes isEqual:expected] && [pin.editor isEqual:@"composer"]);
        // Paste-back may see the canonical editor instead of the original leaf.
        tree[@"window"] = @{};
        tree[@"app"] = focused;
        assert([capture(tree, pin, AxReady, false, nil).bytes isEqual:expected]);

        // Palette: application focus disappears, but the same focused editor
        // and window still independently confirm a live parameterized selection.
        tree[@"app"] = @{@"AXFocusedWindow": @"window"};
        tree[@"composer"] = @{@"AXRole": @"AXTextArea", @"AXWindow": @"window", @"AXFocused": @YES,
                              @"AXSelectedTextRange": range, @"AXStringForRange": exact};
        assert([capture(tree, pin, AxReady, false, nil).bytes isEqual:expected]);
        // The palette can take key without changing the app's PID. Even
        // AXFocusedWindow disappears, leaving the verified main window.
        tree[@"app"] = @{@"AXMainWindow": @"window"};
        assert([capture(tree, pin, AxReady, false, nil).bytes isEqual:expected]);
        tree[@"app"] = @{@"AXFocusedWindow": @"window"};
        tree[@"composer"] = field(range, exact);
        capture(tree, pin, AxNoFocus, false, nil);
        tree[@"app"] = focused;
        tree[@"composer"] = @{@"AXRole": @"AXTextArea", @"AXSelectedTextRange": range,
                              @"AXAttributedStringForRange": rich};
        assert([capture(tree, nil, AxReady, false, nil).bytes isEqual:expected]);

        // Same bytes, pid and window, different field or X tab. Don't even
        // read the second field's content. Also change focus mid-capture.
        tree[@"other"] = field(range, @"forbidden");
        NSDictionary *other = @{@"AXFocusedWindow": @"window", @"AXFocusedUIElement": @"other"};
        capture(tree, nil, AxChanged, false, ^(unsigned ms) { (void)ms; tree[@"app"] = other; });
        capture(tree, pin, AxChanged, false, nil);
        tree[@"app"] = @{@"AXFocusedWindow": @"otherWindow", @"AXFocusedUIElement": @"composer"};
        capture(tree, pin, AxChanged, false, nil);
        tree[@"app"] = focused;
        tree[@"composer"] = field(range_at(3, exact.length), exact);
        capture(tree, pin, AxChanged, false, nil);
        tree[@"composer"] = field(range, [exact uppercaseString]);
        capture(tree, pin, AxChanged, false, nil);
        tree[@"composer"] = field(caret, @"");
        capture(tree, pin, AxChanged, false, nil);

        // X web selection exposed only through AX text markers. Pin the
        // document and marker positions, including same-text tab switches.
        NSDictionary *web = @{@"AXRole": @"AXWebArea", @"AXSelectedTextMarkerRange": markers_at(2, 9),
                              @"AXUIElementForTextMarker": @"start", @"end": @"end",
                              @"AXStringForTextMarkerRange": exact};
        tree[@"start"] = tree[@"end"] = @{@"AXRole": @"AXStaticText", @"AXParent": @"tab"};
        tree[@"tab"] = tree[@"secondTab"] = web;
        tree[@"app"] = @{@"AXFocusedWindow": @"window", @"AXFocusedUIElement": @"tab"};
        pin = capture(tree, nil, AxReady, false, nil);
        assert([pin.bytes isEqual:expected]);
        NSMutableDictionary *updated = [web mutableCopy];
        updated[@"AXSelectedTextMarkerRange"] = markers_at(2, 9);
        tree[@"tab"] = updated;
        capture(tree, pin, AxReady, false, nil);
        updated[@"AXSelectedTextMarkerRange"] = markers_at(3, 9);
        capture(tree, pin, AxChanged, false, nil);
        tree[@"app"] = @{@"AXFocusedWindow": @"window", @"AXFocusedUIElement": @"secondTab"};
        capture(tree, pin, AxChanged, false, nil);
        tree[@"app"] = @{@"AXFocusedWindow": @"window", @"AXFocusedUIElement": @"tab"};
        tree[@"end"] = @{@"AXRole": @"AXSecureTextField"};
        capture(tree, nil, AxSecure, false, nil);
        tree[@"end"] = @{@"AXRole": @"AXTextArea"};
        capture(tree, nil, AxChanged, false, nil);

        tree[@"tab"] = @{@"AXRole": @"AXWebArea", @"AXSelectedTextRange": range, @"AXSelectedText": exact};
        tree[@"firstControl"] = tree[@"secondControl"] = @{@"AXRole": @"AXGroup", @"AXParent": @"tab"};
        tree[@"app"] = @{@"AXFocusedUIElement": @"firstControl"};
        pin = capture(tree, nil, AxReady, false, nil);
        tree[@"app"] = @{@"AXFocusedUIElement": @"secondControl"};
        capture(tree, pin, AxChanged, false, nil);

        tree[@"app"] = focused;
        tree[@"composer"] = @{@"AXRole": @"AXTextArea", @"AXSelectedTextRange": range,
                              @"AXSelectedTextRanges": @[range_at(2, exact.length)], @"AXSelectedText": rich};
        assert([capture(tree, nil, AxReady, false, nil).bytes isEqual:expected]);
        tree[@"composer"] = field(caret, rich);
        assert([capture(tree, nil, AxReady, false, nil).bytes isEqual:expected]);
        tree[@"composer"] = field(nil, exact);
        assert([capture(tree, nil, AxReady, false, nil).bytes isEqual:expected]);
        for (id initial in @[NSNull.null, @"", @"part"]) {
            tree[@"composer"] = field([initial isEqual:@""] ? caret : range, initial);
            pin = capture(tree, nil, AxReady, false, ^(unsigned ms) {
                if (ms >= 90) tree[@"composer"] = field(range, rich);
            });
            assert([pin.bytes isEqual:expected]);
        }
        tree[@"composer"] = field(caret, @"");
        capture(tree, nil, AxEmpty, false, nil);
        tree[@"composer"] = field(range, @"");
        capture(tree, nil, AxIncomplete, false, nil);
        tree[@"composer"] = field(range, @"part");
        capture(tree, nil, AxIncomplete, false, nil);
        capture(tree, nil, AxChanged, false, ^(unsigned ms) {
            (void)ms;
            tree[@"composer"] = field(range_at(3, exact.length), rich);
        });
        tree[@"composer"] = field(range, @42);
        capture(tree, nil, AxIncomplete, false, nil);
        tree[@"composer"] = field(nil, NSNull.null);
        capture(tree, nil, AxTimeout, false, nil);
        tree[@"composer"] = field(nil, nil);
        capture(tree, nil, AxUnsupported, false, nil);
        tree[@"composer"] = @{@"AXRole": @"AXTextField", @"AXSelectedTextRanges": @[range, caret],
                              @"AXSelectedText": @"forbidden"};
        capture(tree, nil, AxIncomplete, false, nil);
        tree[@"composer"] = @{@"AXRole": @"AXTextField", @"AXSubrole": @"AXSecureTextField",
                              @"AXSelectedText": @"forbidden"};
        capture(tree, nil, AxSecure, false, nil);
        tree[@"app"] = @{@"AXFocusedUIElement": @"leaf"};
        capture(tree, nil, AxSecure, false, nil);
        tree[@"composer"] = field(nil, [@"" stringByPaddingToLength:80 withString:@"é" startingAtIndex:0]);
        capture(tree, nil, AxTooLarge, false, nil);
        puts("AX selection fixtures: PASS");
    }
}
