// Shared conversion for the keyboard tap, the panel and Carbon registrations.
// No keyboard state queries: modifiers belong to the individual event.
#pragma once
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include "ui_abi.h"

uint64_t blood_mac_set_shortcut_capture(uint64_t host, uint64_t enabled);

static inline uint32_t translate_mods(NSEventModifierFlags flags) {
    uint32_t m = 0;
    if (flags & NSEventModifierFlagCommand) m |= UI_MOD_CMD;
    if (flags & NSEventModifierFlagShift)   m |= UI_MOD_SHIFT;
    if (flags & NSEventModifierFlagOption)  m |= UI_MOD_OPT;
    if (flags & NSEventModifierFlagControl) m |= UI_MOD_CTRL;
    return m;
}

static inline CGEventFlags ui_shortcut_flags(uint32_t mods) {
    CGEventFlags f = 0;
    if (mods & UI_MOD_CMD) f |= kCGEventFlagMaskCommand;
    if (mods & UI_MOD_SHIFT) f |= kCGEventFlagMaskShift;
    if (mods & UI_MOD_OPT) f |= kCGEventFlagMaskAlternate;
    if (mods & UI_MOD_CTRL) f |= kCGEventFlagMaskControl;
    return f;
}

static inline UInt32 ui_shortcut_carbon(uint32_t mods) {
    UInt32 carbon = 0;
    if (mods & UI_MOD_CMD) carbon |= cmdKey;
    if (mods & UI_MOD_SHIFT) carbon |= shiftKey;
    if (mods & UI_MOD_OPT) carbon |= optionKey;
    if (mods & UI_MOD_CTRL) carbon |= controlKey;
    return carbon;
}

// Preserve the hardware key even for a chord with no printable character.
// A held key must never become a second binding or a bare Return confirmation.
static inline bool ui_shortcut_event(NSEvent *e, int32_t named, uint64_t ts, HostEvent *out) {
    if (e.isARepeat) return false;
    NSString *plain = named ? nil : [e charactersByApplyingModifiers:0];
    if (!plain.length) plain = e.charactersIgnoringModifiers;
    int32_t ch = plain.length ? [plain characterAtIndex:0] : 0;
    *out = (HostEvent){ .kind = 7u, .mods = translate_mods(e.modifierFlags),
                        .a = named ? named : ch, .b = e.keyCode, .t_ns = ts };
    return true;
}
