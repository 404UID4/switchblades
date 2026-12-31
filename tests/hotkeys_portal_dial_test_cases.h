// Dedicated Dial shortcut regressions, included by hotkeys_portal_linux_test.c.

static void dial_edge(void *ctx, uint32_t id, bool pressed) {
    assert(id == SB_HK_DIAL_ID);
    on_fire(ctx, pressed ? 10u : 20u);
}

static void test_dial_portal_edges(void) {
    ClientLog cl = { 0 };
    pthread_mutex_init(&cl.mu, NULL);
    pthread_cond_init(&cl.cv, NULL);
    SbHkPortal p = { .gen = 3, .n_desired = 2, .desired = { { .id = SB_HK_DIAL_ID }, { .id = 100u } },
                     .on_fire = on_fire, .on_fire_ctx = &cl, .on_dial_edge = dial_edge,
                     .on_status = on_status, .on_status_ctx = &cl };
    pthread_mutex_init(&p.mu, NULL);
    assert(sb_hk_dbus_load(&p.api, "libdbus-1.so.3"));
    sb_hk_portal_dial_status(&p, 3, "Strg+Umschalt+F9");
    sb_hk_portal_dial_status(&p, 3, "Ctrl+Alt+F9");
    assert(cl.n_evs == 2 && cl.evs[0].bound && !cl.evs[1].bound);
    char session[] = "/org/freedesktop/portal/desktop/session/test/1";
    const char *path = session, *sid = "sb-2";
    const char *edge[] = { "Activated", "Deactivated" };
    SbHkPortalPending pend = { .bind_gen = 3, .bind_has_dial = true };
    SbHkPortalEvents effects = { 0 };
    bool bound = true;
    for (int i = 0; i < 2; ++i) {
        DBusMessage *m = dbus_message_new_signal(SB_PORTAL_OBJ_PATH, SB_PORTAL_GS_IFACE, edge[i]);
        assert(dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_STRING, &sid, DBUS_TYPE_INVALID));
        sb_hk_portal_handle_msg(&p, (SbDBusMsg *)m, &pend, session, sizeof(session), &bound, &effects);
        dbus_message_unref(m);
    }
    assert(cl.n_fired == 2 && cl.fired[0] == 10u && cl.fired[1] == 20u);

    SbHotkeyMgr mgr = { .portal = &p };
    DBusMessage *m = make_shortcuts_changed(session, "sb-100", "Meta+F", true);
    sb_hk_portal_handle_msg(&p, (SbDBusMsg *)m, &pend, session, sizeof(session), &bound, &effects);
    dbus_message_unref(m);
    assert(cl.n_evs == 3 && cl.evs[2].id == 100u && cl.evs[2].bound);
    assert_id_trigger_eq(&mgr, 100u, "Meta+F");

    m = make_shortcuts_changed(session, sid, "Strg+Umschalt+F9", true);
    sb_hk_portal_handle_msg(&p, (SbDBusMsg *)m, &pend, session, sizeof(session), &bound, &effects);
    dbus_message_unref(m);
    assert(cl.n_evs == 4 && cl.evs[3].id == SB_HK_DIAL_ID && cl.evs[3].bound);
    assert_id_trigger_eq(&mgr, SB_HK_DIAL_ID, "");
    assert_id_trigger_eq(&mgr, 100u, "Meta+F");

    pthread_mutex_destroy(&p.mu);
    pthread_cond_destroy(&cl.cv);
    pthread_mutex_destroy(&cl.mu);
}
