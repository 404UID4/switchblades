#include "../libs/switchblade_host/mac/dial_mac.m"
#include <assert.h>

int main(void) {
    // Exercise Core Graphics' native button field without posting an event or installing a tap.
    CGEventRef e = CGEventCreate(NULL);
    assert(e);
    CGEventSetType(e, kCGEventOtherMouseDown);
    for (uint32_t button = SWITCHBLADE_DIAL_BUTTON_MIDDLE;
         button <= SWITCHBLADE_DIAL_BUTTON_FORWARD; ++button) {
        CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber,
                                    kCGMouseButtonCenter + button - SWITCHBLADE_DIAL_BUTTON_MIDDLE);
        assert(dial_mouse_button(e) == button);
    }
    CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber, kCGMouseButtonLeft);
    assert(dial_mouse_button(e) == 0);
    CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber, kCGMouseButtonCenter + 3);
    assert(dial_mouse_button(e) == 0);
    CFRelease(e);

    assert(!dial_left_modified(NSEventModifierFlagCapsLock));
    assert(dial_left_modified(NSEventModifierFlagCommand));
    assert(dial_left_modified(NSEventModifierFlagControl | NSEventModifierFlagShift));

    sb_dial_press(&dial.gesture, SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD, (SbDialFrame){0});
    dial_finish_capture();
    assert(!dial.gesture.pending && !dial.gesture.tracking && !dial.gesture.held_button);
    sb_dial_press(&dial.gesture, SWITCHBLADE_DIAL_BUTTON_FORWARD, (SbDialFrame){0});
    dial_finish_capture();
    assert(!dial.gesture.pending && !dial.gesture.tracking);
    assert(dial.gesture.held_button == SWITCHBLADE_DIAL_BUTTON_FORWARD);
    return 0;
}
