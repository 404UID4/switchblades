// XCB launcher placement and mouse binding, included by shell_linux_display.c.
#pragma once

static xcb_visualid_t find_xcb_argb32_visual(xcb_screen_t *scr) {
    xcb_depth_iterator_t di = xcb_screen_allowed_depths_iterator(scr);
    for (; di.rem; xcb_depth_next(&di)) {
        if (di.data->depth != 32) continue;
        xcb_visualtype_iterator_t vi = xcb_depth_visuals_iterator(di.data);
        for (; vi.rem; xcb_visualtype_next(&vi)) {
            if (vi.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR) return vi.data->visual_id;
        }
    }
    return 0;
}

static bool xcb_dial_anchor(LinuxShell *s, SbDialPoint at) {
    xcb_get_property_reply_t *active = xcb_get_property_reply(s->xcb_conn,
        xcb_get_property(s->xcb_conn, false, s->xcb_root, s->xcb_net_active, XCB_ATOM_WINDOW, 0, 1), NULL);
    xcb_window_t window = XCB_NONE;
    if (active && active->format == 32 && active->value_len == 1) {
        window = *(const xcb_window_t *)xcb_get_property_value(active);
    }
    free(active);
    if (window != s->xcb_win || !s->dial.panel) s->dial.xcb_target = window;
    if (s->dial.xcb_target == s->xcb_win) s->dial.xcb_target = XCB_NONE;
    s->dial.xcb_target_until = 0;
    OsLinMonitor mons[16];
    uint32_t count = os_lin_x11_monitors(s->xcb_conn, s->xcb_root, mons, 16u);
    SbDialBounds work = { 0 };
    for (uint32_t i = 0; i < count; ++i) {
        OsLinMonitor m = mons[i];
        if (at.x >= m.x && at.y >= m.y && at.x < m.x + m.w && at.y < m.y + m.h) {
            work = (SbDialBounds){ m.x, m.y, m.w, m.h };
            break;
        }
    }
    if (work.w <= 0 || work.h <= 0) {
        xcb_get_geometry_reply_t *r = xcb_get_geometry_reply(
            s->xcb_conn, xcb_get_geometry(s->xcb_conn, s->xcb_root), NULL);
        if (!r) return false;
        work = (SbDialBounds){ 0, 0, r->width, r->height };
        free(r);
    }
    xcb_atom_t wa = xcb_intern(s->xcb_conn, "_NET_WORKAREA");
    xcb_atom_t current = xcb_intern(s->xcb_conn, "_NET_CURRENT_DESKTOP");
    uint32_t desktop = 0;
    xcb_get_property_reply_t *d = xcb_get_property_reply(s->xcb_conn,
        xcb_get_property(s->xcb_conn, false, s->xcb_root, current, XCB_ATOM_CARDINAL, 0, 1), NULL);
    if (d && d->format == 32 && d->value_len == 1) desktop = *(const uint32_t *)xcb_get_property_value(d);
    free(d);
    if (wa && desktop < 1024u) {
        xcb_get_property_reply_t *r = xcb_get_property_reply(s->xcb_conn,
            xcb_get_property(s->xcb_conn, false, s->xcb_root, wa, XCB_ATOM_CARDINAL, desktop * 4u, 4), NULL);
        if (r && r->format == 32 && r->value_len == 4) {
            const uint32_t *v = xcb_get_property_value(r);
            double left = fmax(work.x, (int32_t)v[0]);
            double top = fmax(work.y, (int32_t)v[1]);
            double right = fmin(work.x + work.w, (double)(int32_t)v[0] + v[2]);
            double bottom = fmin(work.y + work.h, (double)(int32_t)v[1] + v[3]);
            if (right > left && bottom > top) work = (SbDialBounds){ left, top, right - left, bottom - top };
        }
        free(r);
    }
    s->dial.frame = sb_dial_frame(at.x, at.y, work.x, work.y, work.x + work.w, work.y + work.h, s->scale);
    s->dial.anchored = true;
    return true;
}

static void xcb_dial_ungrab_button(LinuxShell *s) {
    if (!s->dial.xcb_button) return;
    xcb_ungrab_button(s->xcb_conn, s->dial.xcb_button, s->xcb_root, XCB_MOD_MASK_ANY);
    if (s->dial.xcb_held == s->dial.xcb_button && s->dial.anchored) {
        sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CANCEL, (SbDialPoint){0}, sb_sh_mono_ns());
        s->dial.anchored = false;
    }
    s->dial.xcb_button = 0;
}

bool sb_sh_xcb_dial_bind(LinuxShell *s, uint64_t button) {
    static const uint8_t x_buttons[] = { 0, 2, 8, 9 };
    if (!s->daemon_mode || !s->xcb_conn || !s->xcb_root || button > SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) return false;
    if (button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) {
        if (s->dial.xcb_hold && s->dial.xcb_hold->events) return true;
        xcb_dial_ungrab_button(s);
        xcb_flush(s->xcb_conn);
        return xcb_dial_hold_load(s) && xcb_dial_hold_select(s, SB_XI_BUTTON_EDGES);
    }
    xcb_dial_hold_disable(s);
    uint8_t target = x_buttons[button];
    if (s->dial.xcb_button == target) return true;
    // Retire the old trigger even if the replacement grab fails.
    xcb_dial_ungrab_button(s);
    if (target) {
        uint16_t mask = XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION;
        xcb_void_cookie_t cookie = xcb_grab_button_checked(s->xcb_conn, false, s->xcb_root, mask,
            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, XCB_NONE, XCB_NONE, target, XCB_MOD_MASK_ANY);
        xcb_generic_error_t *error = xcb_request_check(s->xcb_conn, cookie);
        if (error) { free(error); return false; }
    }
    s->dial.xcb_button = target;
    xcb_flush(s->xcb_conn);
    return true;
}

static bool xcb_dial_button(LinuxShell *s, const xcb_button_press_event_t *ev, bool pressed) {
    if (ev->event != s->xcb_root) return false;
    SbDialPoint at = { ev->root_x, ev->root_y };
    if (pressed && s->dial.xcb_button && ev->detail == s->dial.xcb_button) {
        if (!s->dial.xcb_held) {
            s->dial.xcb_held = ev->detail;
            if (!s->hk_recording && xcb_dial_anchor(s, at)) {
                sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_PRESS, at, sb_sh_mono_ns());
            }
        }
        return true;
    }
    if (!pressed && s->dial.xcb_held && ev->detail == s->dial.xcb_held) {
        s->dial.xcb_held = 0;
        if (s->dial.anchored && s->dial.xcb_button == ev->detail)
            sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_RELEASE, at, sb_sh_mono_ns());
        return true;
    }
    return false;
}

static void xcb_recenter_window(LinuxShell *s) {
    uint16_t pw = (uint16_t)lroundf((float)s->w_pt * s->scale);
    uint16_t ph = (uint16_t)lroundf((float)s->h_pt * s->scale);
    int16_t cx = 0, cy = 0;
    if (s->dial.panel && s->dial.anchored) {
        cx = (int16_t)s->dial.frame.x;
        cy = (int16_t)s->dial.frame.y;
    } else {
        sb_sh_xcb_compute_panel_pos(s->xcb_conn, s->xcb_root, s->xcb_win, s->xcb_net_active, pw, ph, 0, 0, &cx, &cy);
    }
    if (pw >= 16u && ph >= 16u) sb_sh_xcb_set_normal_hints(s->xcb_conn, s->xcb_win, cx, cy, pw, ph, true);
    uint32_t pos[2] = { (uint32_t)(int32_t)cx, (uint32_t)(int32_t)cy };
    xcb_configure_window(s->xcb_conn, s->xcb_win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, pos);
}

bool sb_sh_display_prepare_dial(LinuxShell *s, bool enabled) {
    if (!enabled) xcb_dial_hold_stop(s, SB_XI_BUTTON_EDGES);
    if (!enabled && !s->dial.panel) return true;
    if (!s->daemon_mode) return false;
    if (enabled && s->kind == GUI2_LINUX_SURFACE_XCB && !s->dial.panel && !xcb_dial_hold_confirm(s)) return false;
    if (s->kind == GUI2_LINUX_SURFACE_XCB && enabled && !s->dial.anchored) {
        xcb_query_pointer_reply_t *p = xcb_query_pointer_reply(s->xcb_conn,
            xcb_query_pointer(s->xcb_conn, s->xcb_root), NULL);
        bool anchored = p && p->same_screen && xcb_dial_anchor(s, (SbDialPoint){ p->root_x, p->root_y });
        free(p);
        if (!anchored) return false;
    }
    if (s->kind == GUI2_LINUX_SURFACE_WAYLAND && enabled &&
        (!sb_sh_wl_wants_layer_shell(s) || !s->dial.anchored)) return false;
    if (enabled && !s->dial.panel) s->dial.normal_height = s->h_pt;
    if (!enabled && s->kind == GUI2_LINUX_SURFACE_XCB && s->dial.xcb_target) {
        s->dial.xcb_target_until = sb_sh_mono_ns() + 250000000uLL;
    }
    s->h_pt = enabled ? SWITCHBLADE_DIAL_HEIGHT : s->dial.normal_height;
    s->dial.panel = enabled;
    if (!enabled) s->dial.anchored = false;
    if (s->kind == GUI2_LINUX_SURFACE_XCB) {
        sb_sh_display_apply_size(s, true, false);
        if (s->visible && s->gpu) gui2_linux_gpu_resize(s->gpu, s->w_pt, s->h_pt, s->scale);
    } else if (s->kind == GUI2_LINUX_SURFACE_WAYLAND && s->visible) {
        // A layer's output is immutable. Rebind the same GPU/host to a new surface.
        sb_sh_display_hide(s);
        // The next present restores the launcher surface if the dial action leaves it visible.
        if (!enabled) return true;
        if (!sb_sh_display_show(s)) {
            s->dial.panel = false;
            s->h_pt = s->dial.normal_height;
            s->visible = sb_sh_display_show(s);
            return false;
        }
    }
    return true;
}
