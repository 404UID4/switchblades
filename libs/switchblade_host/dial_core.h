#pragma once

#include "mac/switchblade_abi.h"
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define SWITCHBLADE_DIAL_WIDTH 750u
#define SWITCHBLADE_DIAL_HEIGHT 460u
#define SWITCHBLADE_DIAL_RADIUS 188u
#define SWITCHBLADE_DIAL_BUTTON_OFF 0u
#define SWITCHBLADE_DIAL_BUTTON_MIDDLE 1u
#define SWITCHBLADE_DIAL_BUTTON_BACK 2u
#define SWITCHBLADE_DIAL_BUTTON_FORWARD 3u
// Left Hold observes the primary button. Never map or grab button 1 for this mode.
#define SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD 4u

typedef struct {
    double x, y, w, h;
    double scale;
} SbDialFrame;

static inline double sb_dial_clamp_center(double pos, double lo, double hi, double radius) {
    if ((hi - lo) < 2.0 * radius) return (lo + hi) * 0.5;
    return fmax(lo + radius, fmin(hi - radius, pos));
}

// Desktop coordinates have a top-left origin. Clamp the visible ring to the
// work area while allowing the transparent margins of the window to extend past it.
static inline SbDialFrame sb_dial_frame(double x, double y, double left, double top,
                                       double right, double bottom, double scale) {
    double radius = (double)SWITCHBLADE_DIAL_RADIUS * scale;
    double cx = sb_dial_clamp_center(x, left, right, radius);
    double cy = sb_dial_clamp_center(y, top, bottom, radius);
    double w = round((double)SWITCHBLADE_DIAL_WIDTH * scale);
    double h = round((double)SWITCHBLADE_DIAL_HEIGHT * scale);
    return (SbDialFrame){ round(cx - w * 0.5), round(cy - h * 0.5), w, h, scale };
}

static inline int32_t sb_dial_pack(double x, double y) {
    int32_t dx = (int32_t)round(fmax(INT16_MIN, fmin(INT16_MAX, x)));
    int32_t dy = (int32_t)round(fmax(INT16_MIN, fmin(INT16_MAX, y)));
    // Sign-extend the high half without converting an out-of-range unsigned value to int32_t.
    return dy * 65536 + (int32_t)(uint16_t)dx;
}

static inline int32_t sb_dial_offset(SbDialFrame frame, double x, double y) {
    return sb_dial_pack((x - frame.x - frame.w * 0.5) / frame.scale,
                        (y - frame.y - frame.h * 0.5) / frame.scale);
}

typedef struct {
    uint32_t serial;
    uint32_t held_button;
    bool pending;
    bool tracking;
    uint64_t last_move_ns;
    SbDialFrame frame;
} SbDialGesture;

static inline void sb_dial_press(SbDialGesture *g, uint32_t button, SbDialFrame frame) {
    if (++g->serial == 0u) ++g->serial;
    g->held_button = button;
    g->pending = true;
    g->tracking = true;
    g->last_move_ns = 0;
    g->frame = frame;
}

static inline void sb_dial_finish(SbDialGesture *g) {
    g->pending = false;
    g->tracking = false;
    // The captured button's matching up remains ours even after Escape/blur.
}

static inline bool sb_dial_move_due(SbDialGesture *g, uint64_t now_ns) {
    // A high-polling-rate mouse must not fill the host inbox with intermediate
    // points. Release always carries its exact final point.
    const uint64_t interval_ns = 8000000u;
    if (!g->tracking || (g->last_move_ns != 0 && now_ns - g->last_move_ns < interval_ns)) return false;
    g->last_move_ns = now_ns;
    return true;
}
