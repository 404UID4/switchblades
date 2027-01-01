// Window data travels only on a KWin press. Cursor placement uses a separate output.
#pragma once

#include <inttypes.h>

// Each output carries two logical rectangles and a flag for the target's assigned output.
#define DIAL_SCREEN_FIELDS 9u
#define DIAL_REPORT_CAP (512u + SB_MAX_WL_OUTPUTS * DIAL_SCREEN_FIELDS * 12u)

typedef struct {
    uint64_t id;
    int pid;
    int fullscreen;
    int frame[4];
    size_t screen_count;
    int screens[SB_MAX_WL_OUTPUTS][DIAL_SCREEN_FIELDS];
} SbDialWindow;

static bool dial_read_ints(const char **cursor, int *fields, size_t count) {
    const char *p = *cursor;
    for (size_t i = 0; i < count; ++i) {
        if (*p != '\t') return false;
        ++p;
        if (*p != '-' && (*p < '0' || *p > '9')) return false;
        char *end;
        errno = 0;
        long n = strtol(p, &end, 10);
        if (end == p || errno || n < INT_MIN || n > INT_MAX) return false;
        fields[i] = (int)n;
        p = end;
    }
    *cursor = p;
    return true;
}

// The planner keys history by (pid, wid). Fold all 128 bits of KWin's UUID into
// the existing nonzero 64-bit key. Only the current gesture token authorizes Frame.
static bool dial_read_window(SbDialWindow *target, const char *p) {
    if (*p != '\t') return false;
    ++p;
    if (strspn(p, "0123456789abcdef") != 32 || p[32] != '\t' || strspn(p, "0") == 32) return false;
    SbDialWindow win = { .id = os_lin_fnv1a_bytes((const uint8_t *)p, 32) };
    p += 32;
    if (!dial_read_ints(&p, &win.pid, 1) || win.pid < 0) return false;
    if (!dial_read_ints(&p, &win.fullscreen, 1) || (win.fullscreen != 0 && win.fullscreen != 1)) return false;
    if (!dial_read_ints(&p, win.frame, 4) || win.frame[2] <= 0 || win.frame[3] <= 0) return false;
    while (*p) {
        if (win.screen_count == SB_MAX_WL_OUTPUTS) return false;
        int *screen = win.screens[win.screen_count];
        if (!dial_read_ints(&p, screen, DIAL_SCREEN_FIELDS)) return false;
        if (screen[2] <= 0 || screen[3] <= 0 || screen[6] <= 0 || screen[7] <= 0) return false;
        if (screen[8] != 0 && screen[8] != 1) return false;
        ++win.screen_count;
    }
    if (!win.screen_count) return false;
    *target = win;
    return true;
}

// The x11 tag selects V1's positional TSV format, shared with the Linux planner.
static uint64_t dial_write_metrics(const SbDialWindow *win, uint8_t *buf, size_t cap) {
    if (!buf || !cap || !win->id || !win->screen_count) return 0;
    char *out = (char *)buf;
    int n = snprintf(out, cap, "WINFRAME_LINUX_V1\nBACKEND\tx11\nSELF\t%d\n", (int)getpid());
    if (n < 0 || (size_t)n >= cap) return 0;
    size_t used = (size_t)n;
    for (size_t i = 0; i < win->screen_count; ++i) {
        const int *d = win->screens[i];
        n = snprintf(out + used, cap - used, "SCR\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%" PRIu64 "\n",
                     d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8] ? win->id : UINT64_C(0));
        if (n < 0 || (size_t)n >= cap - used) return 0;
        used += (size_t)n;
    }
    const int *f = win->frame;
    n = snprintf(out + used, cap - used,
                 "ACTIVE\t%" PRIu64 "\nWIN\t%" PRIu64 "\t%d\t%d\t%d\t%d\t%d\t%d\t0\n",
                 win->id, win->id, win->pid, f[0], f[1], f[2], f[3], win->fullscreen);
    if (n < 0 || (size_t)n >= cap - used) return 0;
    return used + (size_t)n;
}
