#include "../libs/switchblade_host/dial_core.h"
#include <assert.h>

int main(void) {
    SbDialFrame preferred = sb_dial_frame(850, 480, 0, 0, 1920, 1080, 2.0);
    assert(preferred.x == 100 && preferred.y == 20);
    assert(preferred.w == 1500 && preferred.h == 920);
    assert(sb_dial_offset(preferred, 850, 480) == 0);
    assert(sb_dial_offset(preferred, 844, 468) == sb_dial_pack(-3, -6));

    SbDialFrame edge = sb_dial_frame(-1919, 12, -1920, 10, 0, 1070, 1.0);
    assert(edge.x == -2107 && edge.y == -32);
    assert(sb_dial_offset(edge, -1919, 12) == sb_dial_pack(-187, -186));

    SbDialFrame small = sb_dial_frame(1, 1, 0, 0, 300, 200, 1.0);
    assert(small.x + small.w * 0.5 == 150 && small.y + small.h * 0.5 == 100);
    assert((uint32_t)sb_dial_pack(-9, -7) == 0xfff9fff7u);
    assert((uint32_t)sb_dial_pack(-1e9, 1e9) == 0x7fff8000u);
    assert(sb_dial_pack(-1, INT16_MIN) == INT32_MIN + UINT16_MAX);

    SbDialGesture g = { .serial = UINT32_MAX };
    assert(!sb_dial_move_due(&g, 1000000u));
    sb_dial_press(&g, SWITCHBLADE_DIAL_BUTTON_BACK, preferred);
    assert(g.serial == 1 && g.pending && g.tracking);
    assert(sb_dial_move_due(&g, 1000000u));
    assert(!sb_dial_move_due(&g, 2000000u));
    assert(sb_dial_move_due(&g, 9000000u));
    sb_dial_finish(&g);
    assert(!g.pending && !g.tracking && g.held_button == SWITCHBLADE_DIAL_BUTTON_BACK);
    assert(!sb_dial_move_due(&g, 20000000u));
    return 0;
}
