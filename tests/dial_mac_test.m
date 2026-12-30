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
    return 0;
}
