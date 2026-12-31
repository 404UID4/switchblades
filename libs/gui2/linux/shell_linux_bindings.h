// Global bindings and their native host entry points, included by shell_linux.c.
#pragma once

static void on_portal_hotkey(void *ctx, uint32_t id) {
    LinuxShell *s = (LinuxShell *)ctx;
    if (!s || id == 0u) return;
    push_ev(s, (HostEvent){ .kind = GUI2_EV_HOTKEY, .a = (int32_t)id, .t_ns = sb_sh_mono_ns() });
    sb_sh_wake(s);
}
static void on_portal_dial_edge(void *ctx, uint32_t id, bool pressed) {
    LinuxShell *s = ctx;
    if (id == SB_HK_DIAL_ID) {
        push_ev(s, (HostEvent){ .kind = GUI2_EV_MENU, .a = SB_LINUX_DIAL_EDGE,
            .b = pressed, .t_ns = sb_sh_mono_ns() });
        sb_sh_wake(s);
    }
}
static void on_portal_hotkey_status(void *ctx, uint32_t id, bool bound) {
    LinuxShell *s = (LinuxShell *)ctx;
    if (!s || id == 0u || id > (uint32_t)INT32_MAX) return;
    int32_t event = id == SB_HK_DIAL_ID ? SB_LINUX_DIAL_BOUND : SWITCHBLADE_MENU_HOTKEY_STATUS;
    int32_t status = id == 1u || id == SB_HK_DIAL_ID ? (int32_t)bound : (bound ? (int32_t)id : -(int32_t)id);
    push_ev(s, (HostEvent){ .kind = GUI2_EV_MENU, .a = event, .b = status, .t_ns = sb_sh_mono_ns() });
    sb_sh_wake(s);
}

static SbHotkeyMgr *ensure_hotkey_mgr(LinuxShell *s) {
    if (!s->hk) {
        s->hk = (SbHotkeyMgr *)calloc(1, sizeof(SbHotkeyMgr));
        if (s->hk) s->hk->recording = s->hk_recording;
    }
    return s->hk;
}

uint64_t switchblade_mac_dial_bind(uint64_t host, uint64_t button) {
    BORROW_SHELL(s, host);
    if (!s || s->headless || button > SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) return 0u;
    if (s->kind == GUI2_LINUX_SURFACE_XCB) return sb_sh_xcb_dial_bind(s, button) ? 1u : 0u;
    if (s->kind != GUI2_LINUX_SURFACE_WAYLAND) return button == 0u;
    uint64_t old = sb_sh_kde_dial_button(s);
    if (old == button && button) return sb_sh_kde_dial_ready(s) ? 1u : 2u;
    bool left = button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
    if (old && button && !left && old != SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) {
        return sb_sh_kde_dial_rebind(s, button);
    }
    if (old) {
        sb_sh_kde_dial_close(s);
        if (old != SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD && s->hk) (void)sb_hk_portal_unregister(s->hk, SB_HK_DIAL_ID);
    }
    if (!button) return 1u;
    if (left) return sb_sh_kde_dial_open(s, button) ? 2u : 0u;
    SbHotkeyMgr *mgr = ensure_hotkey_mgr(s);
    if (!mgr || !sb_sh_kde_dial_open(s, button)) return 0u;
    if (!sb_hk_portal_register_ex(mgr, NULL, on_portal_hotkey, s, on_portal_hotkey_status, s,
                                  SB_HK_DIAL_ID, SB_HK_DIAL_KEY_CODE, SB_HK_DIAL_MODS)) {
        sb_sh_kde_dial_close(s);
        return 0u;
    }
    pthread_mutex_lock(&mgr->portal->mu);
    mgr->portal->on_dial_edge = on_portal_dial_edge;
    pthread_mutex_unlock(&mgr->portal->mu);
    return 2u;
}

uint64_t switchblade_mac_dial_panel(uint64_t host, uint64_t enabled) {
    BORROW_SHELL(s, host);
    if (!s || s->headless) return 0u;
    if (!enabled) {
        sb_sh_kde_dial_panel_closed(s);
        sb_sh_kde_dial_cancel(s);
        s->dial.anchored = false;
    }
    return sb_sh_display_prepare_dial(s, enabled != 0u) ? 1u : 0u;
}

uint64_t gui2_linux_kde_dial_window_metrics(uint64_t host, uint8_t *buf, uint64_t cap) {
    BORROW_SHELL(s, host);
    return s ? sb_sh_kde_dial_window_metrics(s, buf, cap) : 0;
}

uint32_t gui2_linux_xcb_dial_window_target(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s || s->kind != GUI2_LINUX_SURFACE_XCB ||
        (!s->dial.panel && s->dial.xcb_target_until <= sb_sh_mono_ns())) return XCB_NONE;
    return s->dial.xcb_target;
}

uint64_t gui2_linux_kde_dial_window_frame(uint64_t host, uint64_t wid, uint64_t pid,
                                         float x, float y, float w, float h, uint64_t op) {
    BORROW_SHELL(s, host);
    return s ? sb_sh_kde_dial_window_frame(s, wid, pid, x, y, w, h, op) : 0;
}

static void shutdown_hotkeys(LinuxShell *s) {
    if (!s || !s->hk) return;
    if (s->hk->portal) {
        sb_hk_portal_destroy(s->hk->portal);
        s->hk->portal = NULL;
    }
    if (s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn && s->xcb_root) {
        SbHkXcbCtx ctx = { .conn = s->xcb_conn, .root = s->xcb_root };
        SbHkX11Ops ops = sb_hk_xcb_ops(&ctx);
        sb_hk_x11_ungrab_all(s->hk, &ops);
    }
    free(s->hk);
    s->hk = NULL;
}

uint64_t blood_ui_register_hotkey(uint64_t host, uint64_t id, uint64_t key_code, uint64_t mods) {
    BORROW_SHELL(s, host);
    if (!s || s->headless) return 0uLL;
    SbHotkeyMgr *mgr = ensure_hotkey_mgr(s);
    if (!mgr) return 0uLL;
    if (s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn && s->xcb_root && s->xkb_map) {
        SbHkXcbCtx ctx = { .conn = s->xcb_conn, .root = s->xcb_root };
        SbHkX11Ops ops = sb_hk_xcb_ops(&ctx);
        return sb_hk_x11_register(mgr, &ops, s->xkb_map, id, key_code, mods) ? 1uLL : 0uLL;
    }
    if (s->kind == GUI2_LINUX_SURFACE_WAYLAND) {
        return sb_hk_portal_register_ex(mgr, NULL, on_portal_hotkey, s, on_portal_hotkey_status, s, id, key_code, mods) ? 1uLL : 0uLL;
    }
    return 0uLL;
}

uint64_t blood_ui_unregister_hotkey(uint64_t host, uint64_t id) {
    BORROW_SHELL(s, host);
    if (!s || !s->hk) return 0uLL;
    if (s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn && s->xcb_root) {
        SbHkXcbCtx ctx = { .conn = s->xcb_conn, .root = s->xcb_root };
        SbHkX11Ops ops = sb_hk_xcb_ops(&ctx);
        return sb_hk_x11_unregister(s->hk, &ops, id) ? 1uLL : 0uLL;
    }
    if (s->kind == GUI2_LINUX_SURFACE_WAYLAND) {
        return sb_hk_portal_unregister(s->hk, id) ? 1uLL : 0uLL;
    }
    return 0uLL;
}

uint64_t switchblade_mac_set_hotkey_recorder(uint64_t host, uint64_t enabled) {
    BORROW_SHELL(s, host);
    if (!s || s->headless) return 0uLL;
    bool rec = enabled != 0uLL;
    s->hk_recording = rec;
    if (rec) sb_sh_kde_dial_cancel(s);
    if (s->hk) {
        if (s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn && s->xcb_root) {
            SbHkXcbCtx ctx = { .conn = s->xcb_conn, .root = s->xcb_root };
            SbHkX11Ops ops = sb_hk_xcb_ops(&ctx);
            sb_hk_x11_set_recording(s->hk, &ops, s->xkb_map, rec);
        } else if (s->kind == GUI2_LINUX_SURFACE_WAYLAND) {
            sb_hk_portal_set_recording(s->hk, rec);
        } else {
            s->hk->recording = rec;
        }
    }
    return 1uLL;
}

uint64_t switchblade_mac_read_hotkey_trigger(uint64_t host, uint64_t id, uint8_t *buf, uint64_t cap) {
    BORROW_SHELL(s, host);
    if (!s || s->headless || s->kind != GUI2_LINUX_SURFACE_WAYLAND || !s->hk || id > UINT32_MAX) return 0uLL;
    return sb_hk_portal_read_trigger(s->hk, (uint32_t)id, buf, cap);
}

uint64_t switchblade_mac_read_summon_hotkey(uint64_t host, uint8_t *buf, uint64_t cap) {
    return switchblade_mac_read_hotkey_trigger(host, 1u, buf, cap);
}
