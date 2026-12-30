// Passive XI2 pointer observation, included by shell_linux_display.c.
#pragma once

#include <dlfcn.h>
#include <xcb/xcbext.h>

enum {
    SB_XI_ALL_MASTER = 1,
    SB_XI_RAW_BUTTON_PRESS = 15,
    SB_XI_RAW_BUTTON_RELEASE = 16,
    SB_XI_RAW_MOTION = 17,
    SB_XI_POINTER_EMULATED = 1u << 16,
    SB_XI_BUTTON_EDGES = (1u << SB_XI_RAW_BUTTON_PRESS) | (1u << SB_XI_RAW_BUTTON_RELEASE),
    SB_XI_HELD_MOTION = SB_XI_BUTTON_EDGES | (1u << SB_XI_RAW_MOTION),
};

// The fixed XI2 fields used here let us load libxcb-xinput without its development headers.
typedef struct { unsigned int sequence; } SbXiCookie;
typedef struct { uint32_t header[2]; uint16_t major, minor; } SbXiVersion;
typedef struct { uint16_t device, units; uint32_t bits; } SbXiMask;
typedef struct {
    uint8_t type, extension;
    uint16_t sequence;
    uint32_t length;
    uint16_t event_type, device;
    uint32_t time, detail;
    uint16_t source, valuators_len;
    uint32_t flags;
} SbXiRawEvent;
typedef struct {
    uint32_t header, length;
    xcb_window_t root, child;
    int32_t root_x, root_y, win_x, win_y;
    uint8_t same_screen, pad;
    uint16_t buttons_len;
    uint32_t base_mods, latched_mods, locked_mods, effective_mods;
    uint8_t group[4];
    uint8_t buttons[];
} SbXiPointerReply;

typedef struct SbXcbDialHold {
    void *dl;
    xcb_void_cookie_t (*select_events)(xcb_connection_t *, xcb_window_t, uint16_t, const SbXiMask *);
    SbXiCookie (*query_pointer)(xcb_connection_t *, xcb_window_t, uint16_t);
    uint32_t events, bind_sequence;
    uint16_t device, source;
    uint8_t opcode;
    SbDialPoint last_at;
} SbXcbDialHold;

static bool xcb_dial_anchor(LinuxShell *s, SbDialPoint at);

static void xcb_dial_hold_destroy(LinuxShell *s) {
    SbXcbDialHold *h = s->dial.xcb_hold;
    if (!h) return;
    dlclose(h->dl);
    free(h);
    s->dial.xcb_hold = NULL;
}

static bool xcb_dial_hold_load(LinuxShell *s) {
    if (s->dial.xcb_hold) return true;
    void *dl = dlopen("libxcb-xinput.so.0", RTLD_LOCAL | RTLD_LAZY);
    if (!dl) return false;
    SbXiCookie (*query_version)(xcb_connection_t *, uint16_t, uint16_t) = dlsym(dl, "xcb_input_xi_query_version");
    SbXcbDialHold *h = calloc(1, sizeof(*h));
    if (!h) { dlclose(dl); return false; }
    h->dl = dl;
    s->dial.xcb_hold = h;
    h->select_events = dlsym(dl, "xcb_input_xi_select_events_checked");
    h->query_pointer = dlsym(dl, "xcb_input_xi_query_pointer");
    xcb_extension_t *id = dlsym(dl, "xcb_input_id");
    if (query_version && h->select_events && h->query_pointer && id) {
        const xcb_query_extension_reply_t *ext = xcb_get_extension_data(s->xcb_conn, id);
        if (ext && ext->present) {
            // XI 2.1 keeps raw events available during other clients' implicit button grabs.
            SbXiVersion *v = xcb_wait_for_reply(s->xcb_conn, query_version(s->xcb_conn, 2, 1).sequence, NULL);
            if (v && (v->major > 2 || (v->major == 2 && v->minor >= 1))) h->opcode = ext->major_opcode;
            free(v);
        }
    }
    if (h->opcode) return true;
    xcb_dial_hold_destroy(s);
    return false;
}

static bool xcb_dial_hold_select(LinuxShell *s, uint32_t events) {
    SbXcbDialHold *h = s->dial.xcb_hold;
    if (h->events == events) return true;
    SbXiMask mask = { .device = SB_XI_ALL_MASTER, .units = 1, .bits = events };
    xcb_void_cookie_t cookie = h->select_events(s->xcb_conn, s->xcb_root, 1, &mask);
    xcb_generic_error_t *error = xcb_request_check(s->xcb_conn, cookie);
    if (error) { free(error); return false; }
    if (h->events == 0) h->bind_sequence = cookie.sequence;
    h->events = events;
    return true;
}

static bool xcb_dial_hold_pointer(LinuxShell *s, uint16_t device, SbDialPoint *at, bool *plain_left) {
    SbXcbDialHold *h = s->dial.xcb_hold;
    SbXiCookie cookie = h->query_pointer(s->xcb_conn, s->xcb_root, device);
    SbXiPointerReply *p = xcb_wait_for_reply(s->xcb_conn, cookie.sequence, NULL);
    if (!p) return false;
    bool valid = p->length >= (sizeof(*p) - 32u) / 4u && p->same_screen && p->root == s->xcb_root;
    if (valid) {
        *at = (SbDialPoint){ p->root_x / 65536.0, p->root_y / 65536.0 };
        bool modified = (p->base_mods | p->latched_mods) != 0 || sb_hk_xcb_state_to_mods((uint16_t)p->effective_mods) != 0;
        *plain_left = p->buttons_len != 0 && p->length >= (sizeof(*p) - 32u) / 4u + p->buttons_len
            && p->buttons[0] == (1u << 1) && !modified;
        for (size_t i = 1; *plain_left && i < (size_t)p->buttons_len * 4u; ++i) *plain_left = p->buttons[i] == 0;
    }
    free(p);
    return valid;
}

static void xcb_dial_hold_stop(LinuxShell *s, uint32_t events) {
    SbXcbDialHold *h = s->dial.xcb_hold;
    if (!h || h->events == 0) return;
    h->device = 0;
    h->source = 0;
    if (!xcb_dial_hold_select(s, events) && events == 0) h->events = 0;
}

static void xcb_dial_hold_disable(LinuxShell *s) {
    if (s->dial.xcb_hold && s->dial.xcb_hold->device && s->dial.anchored) {
        sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CANCEL, (SbDialPoint){0}, sb_sh_mono_ns());
        s->dial.anchored = false;
    }
    xcb_dial_hold_stop(s, 0);
}

static bool xcb_dial_hold_confirm(LinuxShell *s) {
    SbXcbDialHold *h = s->dial.xcb_hold;
    if (!h || !h->events || !s->dial.anchored) return true;
    SbDialPoint at;
    bool plain_left;
    return h->device && xcb_dial_hold_pointer(s, h->device, &at, &plain_left) && plain_left &&
        sb_dial_offset(s->dial.frame, at.x, at.y) == sb_dial_offset(s->dial.frame, h->last_at.x, h->last_at.y);
}

static void xcb_dial_hold_event(LinuxShell *s, const xcb_generic_event_t *ev) {
    SbXcbDialHold *h = s->dial.xcb_hold;
    const SbXiRawEvent *raw = (const SbXiRawEvent *)ev;
    if (!h || !h->events || raw->type != XCB_GE_GENERIC || raw->extension != h->opcode ||
        ev->full_sequence - h->bind_sequence >= (1u << 31) || raw->flags & SB_XI_POINTER_EMULATED) return;
    if (!h->device) {
        if (raw->event_type != SB_XI_RAW_BUTTON_PRESS || raw->detail != 1 || raw->device <= SB_XI_ALL_MASTER ||
            s->visible || s->hk_recording || s->dial.panel || s->dial.xcb_held) return;
        uint64_t now = sb_sh_mono_ns();
        SbDialPoint at;
        bool plain_left;
        if (!xcb_dial_hold_pointer(s, raw->device, &at, &plain_left) || !plain_left ||
            !xcb_dial_hold_select(s, SB_XI_HELD_MOTION)) return;
        if (!xcb_dial_anchor(s, at)) { xcb_dial_hold_stop(s, SB_XI_BUTTON_EDGES); return; }
        h->device = raw->device;
        h->source = raw->source;
        h->last_at = at;
        sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_PRESS, at, now);
        return;
    }
    if (raw->device != h->device) return;
    if (!s->dial.anchored) { xcb_dial_hold_stop(s, SB_XI_BUTTON_EDGES); return; }
    uint64_t now = sb_sh_mono_ns();
    if (raw->event_type == SB_XI_RAW_BUTTON_RELEASE && raw->detail == 1 && raw->source == h->source) {
        SbDialPoint at;
        bool plain_left;
        bool valid = xcb_dial_hold_pointer(s, h->device, &at, &plain_left) && !plain_left;
        sb_sh_dial_event(s, valid ? SWITCHBLADE_MENU_DIAL_RELEASE : SWITCHBLADE_MENU_DIAL_CANCEL,
                          valid ? at : h->last_at, now);
        xcb_dial_hold_stop(s, SB_XI_BUTTON_EDGES);
    } else if (raw->event_type == SB_XI_RAW_BUTTON_PRESS) {
        sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CANCEL, h->last_at, now);
        xcb_dial_hold_stop(s, SB_XI_BUTTON_EDGES);
    } else if (raw->event_type == SB_XI_RAW_MOTION &&
               (!s->dial.last_move || now - s->dial.last_move >= 8000000uLL)) {
        SbDialPoint at;
        bool plain_left;
        if (xcb_dial_hold_pointer(s, h->device, &at, &plain_left) && plain_left) {
            h->last_at = at;
            sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_MOVE, at, now);
        } else {
            sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CANCEL, h->last_at, now);
            xcb_dial_hold_stop(s, SB_XI_BUTTON_EDGES);
        }
    }
}
