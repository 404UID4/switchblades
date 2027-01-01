// Headless tests use a synthetic compositor sample stream and isolated KConfig commands.
#include "../libs/gui2/linux/shell_linux_dial_kde.c"
#include <assert.h>

bool os_lin_mkdir_parent_0700(const char *file_path) {
    char dir[PATH_MAX];
    assert(strlen(file_path) < sizeof(dir));
    strcpy(dir, file_path);
    char *last = strrchr(dir, '/');
    assert(last);
    *last = '\0';
    return mkdir(dir, 0700) == 0 || errno == EEXIST;
}

void sb_sh_dial_event(LinuxShell *s, int32_t event, SbDialPoint at, uint64_t time_ns) {
    int32_t offset = s->dial.anchored ? sb_dial_offset(s->dial.frame, at.x, at.y) : 0;
    assert(sb_sh_inbox_push_locked(s, (HostEvent){
        .kind = GUI2_EV_MENU, .a = event, .b = offset, .mods = 1, .t_ns = time_ns,
    }));
}

#define POINTER_DP "\t-1910\t50\tDP-1\t-1920\t0\t1920\t1080\t-1920\t32\t1920\t1048"
#define TARGET_ID "1cfc8b81418149aa830ef07932432cfb"
#define SCREEN_DP "\t-1920\t0\t1920\t1080\t-1920\t32\t1920\t1048"
#define SCREEN_MAIN "\t0\t0\t1920\t1080\t0\t0\t1920\t1040"
#define SCREEN_BELOW "\t0\t1080\t1600\t900\t0\t1100\t1600\t880"

// Cursor on DP-1, captured window on the main output.
static const char press_sample[] = "press\t7" POINTER_DP "\t" TARGET_ID "\t5021\t0\t100\t80\t800\t700"
    SCREEN_BELOW "\t0" SCREEN_DP "\t0" SCREEN_MAIN "\t1";

// Exercise KWin's directed button edges with a synthetic cursor helper, without a bus or grab.
static const char *last_signal;
static char last_frame[128];
static int handoffs;
static bool no_reply;

static SbDBusMsg *mock_handoff(const char *peer, const char *path, const char *iface, const char *method) {
    assert(strcmp(peer, ":1.99") == 0 && strcmp(path, DIAL_LEFT_PATH) == 0);
    assert(strcmp(iface, DIAL_LEFT_IFACE) == 0 && strcmp(method, "Handoff") == 0);
    last_signal = method;
    no_reply = false;
    return (SbDBusMsg *)&last_signal;
}

static void mock_no_reply(SbDBusMsg *msg, SbDBusBool value) {
    assert(msg && value == 1u);
    no_reply = true;
}

static SbDBusMsg *mock_signal(const char *path, const char *iface, const char *name) {
    assert(strcmp(path, DIAL_PATH) == 0 && strcmp(iface, DIAL_IFACE) == 0);
    last_signal = name;
    return (SbDBusMsg *)&last_signal;
}

static SbDBusBool mock_peer(SbDBusMsg *msg, const char *peer) {
    assert(msg && strcmp(peer, ":1.99") == 0);
    return 1;
}

static void mock_begin(SbDBusMsg *msg, SbDBusMessageIter *iter) { (void)msg; (void)iter; }
static SbDBusBool mock_append(SbDBusMessageIter *iter, int type, const void *value) {
    (void)iter;
    if (strcmp(last_signal, "Handoff") == 0) {
        assert(strcmp(*(const char *const *)value, "123") == 0);
    } else if (strcmp(last_signal, "Frame") == 0) {
        snprintf(last_frame, sizeof(last_frame), "%s", *(const char *const *)value);
    }
    return value && type == SB_DBUS_TYPE_STRING;
}
static SbDBusBool mock_send(SbDBusConn *conn, SbDBusMsg *msg, uint32_t *serial) {
    (void)conn; (void)serial;
    if (strcmp(last_signal, "Handoff") == 0) {
        assert(no_reply);
        ++handoffs;
    }
    return msg != NULL;
}
static void mock_flush(SbDBusConn *conn) { (void)conn; }
static void mock_unref(SbDBusMsg *msg) { (void)msg; }

static void test_left_hold(void) {
    assert(valid_handoff_apps("org.example.A,com.example.app-2"));
    assert(!valid_handoff_apps("") && !valid_handoff_apps("*") && !valid_handoff_apps("foo,,bar"));
    assert(!valid_handoff_apps("org.example.App,") && !valid_handoff_apps("bad\xff"));
    SbDialKde k = {
        .owner = ":1.99", .button = SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD, .request = 6,
        .loaded = true, .watching_left = true, .new_signal = mock_signal, .set_destination = mock_peer,
        .bus = { .msg_new_method_call = mock_handoff, .msg_set_no_reply = mock_no_reply,
                 .iter_init_append = mock_begin, .iter_append_basic = mock_append, .conn_send = mock_send,
                 .conn_flush = mock_flush, .msg_unref = mock_unref },
    };
    LinuxShell s = { .ui_scale = 1.0, .dial.kde = &k };
    s.wl_outputs[0] = (SbWlOutput){ .name = 8, .proxy = (struct wl_output *)(uintptr_t)1, .connector = "DP-1" };
    assert(!button_key(k.button)); // KConfig must never be asked to remap the primary button.
    report_sample(&s, "left-down");
    assert(!k.pressed);
    report_sample(&s, "ready");
    assert(!k.mapped && !k.shortcut_bound && k.calibrated && s.inbox[0].a == SWITCHBLADE_MENU_DIAL_CALIBRATED);
    sb_sh_kde_dial_edge(&s, true, 100); // Stale portal event.
    sb_sh_kde_dial_bound(&s, false);
    s.visible = true;
    report_sample(&s, "left-down");
    assert(!k.pressed && s.tail == 1);
    s.visible = false;
    report_sample(&s, "left-down");
    assert(k.pressed && k.request == 7 && strcmp(last_signal, "Start") == 0);
    report_sample(&s, press_sample);
    assert(s.inbox[1].a == SWITCHBLADE_MENU_DIAL_PRESS);
    report_sample(&s, "left-up");
    assert(!k.pressed && !k.finishing && s.inbox[2].a == SWITCHBLADE_MENU_DIAL_CANCEL);
    assert(strcmp(last_signal, "Cancel") == 0);
    report_sample(&s, "move\t7\t-1800\t73");
    assert(s.tail == 3);

    k.request = 6;
    report_sample(&s, "left-down");
    report_sample(&s, press_sample);
    s.dial.panel = true;
    s.visible = true;
    sb_sh_kde_dial_shown(&s);
    assert(!handoffs); // Passive subscriptions send no handoff request.
    report_sample(&s, "left-up");
    assert(k.finishing && strcmp(last_signal, "Finish") == 0);
    report_sample(&s, "release\t7\t-1910\t50");
    assert(!k.finishing && s.inbox[4].a == SWITCHBLADE_MENU_DIAL_RELEASE);
    report_sample(&s, "left-up");
    assert(s.tail == 5);
    s.visible = s.dial.panel = false;
    report_sample(&s, "left-down");
    report_sample(&s, "left-cancel");
    assert(!k.pressed && !k.finishing && s.tail == 5);

    k.handoff_enabled = true;
    report_sample(&s, "left-down\t121");
    report_sample(&s, "left-up");
    assert(!k.handoff_id[0] && !k.pressed && !handoffs);
    report_sample(&s, "left-down\t122");
    report_sample(&s, "left-cancel");
    assert(!k.handoff_id[0] && !k.pressed && !handoffs);

    k.request = 6;
    report_sample(&s, "left-down\t123");
    report_sample(&s, "left-down\t124"); // Duplicate edge cannot replace a pending press.
    report_sample(&s, press_sample);
    sb_sh_kde_dial_shown(&s);
    assert(!handoffs);
    s.visible = s.dial.panel = true;
    sb_sh_kde_dial_shown(&s);
    sb_sh_kde_dial_shown(&s);
    assert(handoffs == 1 && !k.handoff_id[0]);
    report_sample(&s, "left-up");
    assert(k.finishing && strcmp(last_signal, "Finish") == 0);
    report_sample(&s, "release\t7\t-1910\t50");
    assert(!k.finishing && s.inbox[s.tail - 1].a == SWITCHBLADE_MENU_DIAL_RELEASE);
}

static void test_samples(void) {
    SbDialKde k = { .request = 7, .pressed = true, .mapped = true, .press_ns = 4000 };
    LinuxShell s = { .ui_scale = 1.0, .dial.kde = &k };
    s.wl_outputs[0] = (SbWlOutput){ .name = 3, .proxy = (struct wl_output *)(uintptr_t)1, .connector = "eDP-1" };
    s.wl_outputs[1] = (SbWlOutput){ .name = 8, .proxy = (struct wl_output *)(uintptr_t)1, .connector = "DP-1" };
    assert(find_output(&s, "HDMI-A-1") == 0);
    assert(find_output(&s, "DP-1") == 8);

    k.trial_deadline = sb_sh_mono_ns() + DIAL_TRIAL_NS;
    report_sample(&s, press_sample);
    report_sample(&s, "move\t6\t-1740\t220"); // Stale generation.
    report_sample(&s, "move\t7\t-1907\t48");  // Below the trial threshold.
    k.pressed = false;
    k.finishing = true;
    report_sample(&s, "release\t7\t-1870\t80");
    assert(!k.calibrated && !s.dial.anchored && s.tail == 0);

    k.pressed = true;
    k.moved_in_trial = false;
    report_sample(&s, press_sample);
    report_sample(&s, "move\t7\t-1890\t54");
    report_sample(&s, "release\t7\t-1870\t80"); // Release edge has not arrived.
    assert(k.pressed && !k.calibrated && s.tail == 0);
    k.pressed = false;
    k.finishing = true;
    k.release_ns = 7500;
    report_sample(&s, "release\t7\t-1870\t80");
    assert(k.calibrated && k.trial_deadline == 0 && !s.dial.anchored);
    assert(s.tail == 1 && s.inbox[0].a == SWITCHBLADE_MENU_DIAL_CALIBRATED);

    k.pressed = true;
    report_sample(&s, press_sample);
    assert(s.dial.anchored && s.dial.output_name == 8);
    assert(s.inbox[1].a == SWITCHBLADE_MENU_DIAL_PRESS && s.inbox[1].t_ns == 4000);
    assert(s.inbox[1].b == sb_dial_pack(-178, -170));
    report_sample(&s, "move\t7\t-1750\t180");
    report_sample(&s, "move\t7\t-1730\t200");
    assert(s.tail == 3 && s.inbox[2].a == SWITCHBLADE_MENU_DIAL_MOVE);
    assert(s.inbox[2].b == sb_dial_pack(2, -20));
    k.pressed = false;
    k.finishing = true;
    k.release_ns = 9000;
    report_sample(&s, "release\t8\t-1840\t97");
    report_sample(&s, "release\t7\t-1840\t97");
    assert(s.tail == 4 && s.inbox[3].a == SWITCHBLADE_MENU_DIAL_RELEASE && s.inbox[3].t_ns == 9000);
    assert(s.inbox[3].b == sb_dial_pack(-108, -123));
    uint8_t metrics[512];
    s.dial.panel = true;
    assert(sb_sh_kde_dial_window_metrics(&s, metrics, sizeof(metrics)));
    assert(k.window.id && k.window.id != k.window_token);
    char expected[320];
    snprintf(expected, sizeof(expected), "SCR" SCREEN_BELOW "\t0\nSCR" SCREEN_DP "\t0\nSCR" SCREEN_MAIN "\t%" PRIu64
             "\nACTIVE\t%" PRIu64 "\nWIN\t%" PRIu64 "\t5021\t100\t80\t800\t700\t0\t0\n",
             k.window.id, k.window.id, k.window.id);
    assert(strstr((char *)metrics, expected));
    sb_sh_kde_dial_panel_closed(&s);
    s.dial.panel = false;
    assert(sb_sh_kde_dial_window_metrics(&s, metrics, sizeof(metrics)));
    k.window_deadline = 1;
    assert(!sb_sh_kde_dial_window_metrics(&s, metrics, sizeof(metrics)));
}

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static SbDBusBool mock_frame_reply(SbDBusConn *conn, int timeout) {
    LinuxShell *s = (LinuxShell *)conn;
    CHECK(timeout > 0);
    report_sample(s, "frame\t7\t1"); // A previous gesture cannot acknowledge this one.
    CHECK(s->dial.kde->frame_ack == 0);
    report_sample(s, "frame\t8\t1");
    return 1;
}

static SbDBusMsg *mock_empty_queue(SbDBusConn *conn) { (void)conn; return NULL; }

static void test_window_identity(void) {
    SbDialKde k = {
        .owner = ":1.99", .calibrated = true, .mapped = true, .request = 6,
        .new_signal = mock_signal, .set_destination = mock_peer,
        .bus = { .iter_init_append = mock_begin, .iter_append_basic = mock_append, .conn_send = mock_send,
                 .conn_flush = mock_flush, .msg_unref = mock_unref, .conn_read_write = mock_frame_reply,
                 .conn_pop_message = mock_empty_queue },
    };
    LinuxShell s = { .ui_scale = 1.0, .dial.kde = &k };
    k.conn = (SbDBusConn *)&s;
    s.wl_outputs[0] = (SbWlOutput){ .name = 8, .proxy = (struct wl_output *)(uintptr_t)1, .connector = "DP-1" };
    sb_sh_kde_dial_edge(&s, true, 1);
    report_sample(&s, press_sample);
    s.dial.panel = true;
    const uint64_t first = k.window.id;
    CHECK(first && k.window_token == 7);
    sb_sh_kde_dial_edge(&s, false, 2);
    report_sample(&s, "release\t7\t-1910\t50");
    sb_sh_kde_dial_panel_closed(&s);
    s.dial.panel = false;

    sb_sh_kde_dial_edge(&s, true, 3);
    CHECK(!window_available(&s));
    report_sample(&s, "press\t8" POINTER_DP "\t" TARGET_ID "\t5021\t0\t0\t0\t1920\t1040" SCREEN_DP "\t0" SCREEN_MAIN "\t1");
    s.dial.panel = true;
    CHECK(k.window.id == first && k.window_token == 8);
    CHECK(!sb_sh_kde_dial_window_frame(&s, 8, 5021, 100, 80, 800, 700, 0));
    CHECK(!sb_sh_kde_dial_window_frame(&s, first, 5022, 100, 80, 800, 700, 0));
    CHECK(last_frame[0] == '\0');
    CHECK(sb_sh_kde_dial_window_frame(&s, first, 5021, 100, 80, 800, 700, 0));
    CHECK(strcmp(last_frame, "8\t0\t100\t80\t800\t700") == 0);
    CHECK(!window_available(&s));

    sb_sh_kde_dial_cancel(&s);
    sb_sh_kde_dial_edge(&s, true, 4);
    report_sample(&s, "press\t9" POINTER_DP "\t2cfc8b81418149aa830ef07932432cfb\t5021\t0\t0\t0\t1920\t1040" SCREEN_MAIN "\t1");
    CHECK(k.window.id != first && k.window_token == 9);
    CHECK(!sb_sh_kde_dial_window_frame(&s, first, 5021, 100, 80, 800, 700, 0));
}

static void test_window_snapshot_bounds(void) {
    SbDialKde k = { .calibrated = true, .request = 7, .pressed = true };
    LinuxShell s = { .ui_scale = 1.0, .dial.kde = &k, .dial.panel = true };
    s.wl_outputs[0] = (SbWlOutput){ .name = 8, .proxy = (struct wl_output *)(uintptr_t)1, .connector = "DP-1" };
    char sample[DIAL_REPORT_CAP] = "press\t7" POINTER_DP "\t" TARGET_ID "\t5021\t0\t100\t80\t800\t700";
    size_t n = strlen(sample);
    for (int i = 0; i < (int)SB_MAX_WL_OUTPUTS; ++i) {
        int x = (i - 1) * 1920;
        int added = snprintf(sample + n, sizeof(sample) - n, "\t%d\t0\t1920\t1080\t%d\t32\t1920\t1048\t%d", x, x, i == 1);
        CHECK(added > 0 && (size_t)added < sizeof(sample) - n);
        n += (size_t)added;
    }
    CHECK(n > 512);
    report_sample(&s, sample);
    CHECK(k.window.screen_count == SB_MAX_WL_OUTPUTS);
    uint8_t metrics[DIAL_REPORT_CAP];
    uint64_t written = sb_sh_kde_dial_window_metrics(&s, metrics, sizeof(metrics));
    CHECK(written > 512 && written == strlen((char *)metrics));
    CHECK(sb_sh_kde_dial_window_metrics(&s, metrics, written) == 0);
    CHECK(sb_sh_kde_dial_window_metrics(&s, metrics, written + 1) == written);

    // Missing identity or incomplete topology must leave the wheel usable but no target.
    const char *invalid[] = { "press\t7" POINTER_DP, "press\t7" POINTER_DP "\tunknown\t5021",
        "press\t7" POINTER_DP "\t" TARGET_ID "\t5021\t0\t0\t0\t1920\t1040" SCREEN_DP "\t0\t0\t0" };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        k.presented_press = false;
        report_sample(&s, invalid[i]);
        CHECK(k.presented_press && s.dial.anchored);
        CHECK(!sb_sh_kde_dial_window_metrics(&s, metrics, sizeof(metrics)));
    }
}

static void mock_config(const char *work) {
    static const char script[] =
        "#!/bin/sh\n"
        "key='' value='' missing=''\n"
        "while [ $# -gt 0 ]; do\n"
        "  case \"$1\" in\n"
        "    --file|--group) shift;;\n"
        "    --key) key=$2; shift;;\n"
        "    --default) missing=$2; shift;;\n"
        "    --notify) ;;\n"
        "    *) value=$1;;\n"
        "  esac\n"
        "  shift\n"
        "done\n"
        "case \"$key\" in MiddleButton|BackButton|ForwardButton) ;; *) exit 1;; esac\n"
        "file=$SB_DIAL_TEST_DIR/$key\n"
        "case \"$0\" in\n"
        "  *kreadconfig6) if [ -f \"$file\" ]; then cat \"$file\"; else printf '%s\\n' \"$missing\"; fi;;\n"
        "  *kwriteconfig6) if [ \"$value\" = --delete ]; then rm -f \"$file\"; else printf '%s\\n' \"$value\" > \"$file\"; fi;;\n"
        "esac\n";
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s/kreadconfig6", work);
    CHECK(n >= 0 && (size_t)n < sizeof(path));
    FILE *file = fopen(path, "wx");
    CHECK(file != NULL);
    CHECK(fputs(script, file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(chmod(path, 0700) == 0);
    char write_path[PATH_MAX];
    n = snprintf(write_path, sizeof(write_path), "%s/kwriteconfig6", work);
    CHECK(n >= 0 && (size_t)n < sizeof(write_path));
    CHECK(link(path, write_path) == 0);
    n = snprintf(path, sizeof(path), "%s:/usr/bin:/bin", work);
    CHECK(n >= 0 && (size_t)n < sizeof(path));
    CHECK(setenv("PATH", path, 1) == 0);

    // The lease uses XDG_STATE_HOME only when it is an absolute path.
    CHECK(realpath(work, path) != NULL);
    CHECK(setenv("XDG_STATE_HOME", path, 1) == 0);
    CHECK(setenv("SB_DIAL_TEST_DIR", path, 1) == 0);
}

static void test_restoration(void) {
    CHECK(mkdir(".build", 0700) == 0 || errno == EEXIST);
    char work[] = ".build/switchblade-dial-test.XXXXXX";
    CHECK(mkdtemp(work) != NULL);
    mock_config(work);
    int lease = open_lease();
    CHECK(lease >= 0);
    CHECK(open_lease() == -1);
    SbDialKde k = { .lease_fd = lease, .button = 1, .guard_fd = -1 };
    CHECK(put_mapping(&k));
    char value[128];
    CHECK(read_mapping(1, value, sizeof(value)));
    CHECK(strcmp(value, DIAL_BINDING) == 0);
    CHECK(!put_mapping(&k)); // Already owned, so no second write.
    char button_path[PATH_MAX];
    snprintf(button_path, sizeof(button_path), "%s/MiddleButton", work);
    FILE *file = fopen(button_path, "w");
    CHECK(file != NULL);
    CHECK(fputs("Disabled\n", file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(drop_mapping(&k)); // A user edit after assignment takes precedence.
    CHECK(read_mapping(1, value, sizeof(value)));
    CHECK(strcmp(value, "Disabled") == 0);
    CHECK(!put_mapping(&k));
    CHECK(unlink(button_path) == 0);
    close(lease);

    int ready[2];
    CHECK(pipe2(ready, O_CLOEXEC) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        close(ready[0]);
        SbDialKde owner = { .lease_fd = open_lease(), .button = 1, .guard_fd = -1 };
        CHECK(owner.lease_fd >= 0);
        CHECK(start_guard(&owner));
        CHECK(put_mapping(&owner));
        CHECK(write(ready[1], "y", 1) == 1);
        pause();
        _exit(1);
    }
    close(ready[1]);
    char signal_byte = '\0';
    CHECK(read(ready[0], &signal_byte, 1) == 1);
    CHECK(signal_byte == 'y');
    close(ready[0]);
    CHECK(kill(child, SIGKILL) == 0);
    CHECK(waitpid(child, NULL, 0) == child);
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        lease = open_lease();
        if (lease >= 0) break;
        struct timespec interval = { .tv_nsec = 10000000 };
        nanosleep(&interval, NULL);
    }
    CHECK(lease >= 0);
    struct stat st;
    CHECK(fstat(lease, &st) == 0);
    CHECK(st.st_size == 0);
    CHECK(read_mapping(1, value, sizeof(value)));
    CHECK(strcmp(value, DIAL_UNASSIGNED) == 0);
    close(lease);

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/switchblade/dial-kde.lock", work);
    CHECK(unlink(path) == 0);
    snprintf(path, sizeof(path), "%s/switchblade", work);
    CHECK(rmdir(path) == 0);
    snprintf(path, sizeof(path), "%s/kreadconfig6", work);
    CHECK(unlink(path) == 0);
    snprintf(path, sizeof(path), "%s/kwriteconfig6", work);
    CHECK(unlink(path) == 0);
    CHECK(rmdir(work) == 0);
}

static void test_trial_chord(void) {
    char chord[64];
    assert(sb_hk_format_xdg_trigger(SB_HK_DIAL_KEY_CODE, SB_HK_DIAL_MODS, chord, sizeof(chord)));
    assert(strcmp(chord, "CTRL+SHIFT+F9") == 0);
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    assert(ctx);
    struct xkb_rule_names names = { .rules = "evdev", .model = "pc105", .layout = "us" };
    struct xkb_keymap *keymap = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    assert(keymap);
    xkb_keycode_t key = xkb_keymap_key_by_name(keymap, "FK09");
    struct xkb_state *state = xkb_state_new(keymap);
    assert(state && key != XKB_KEYCODE_INVALID);
    xkb_mod_index_t ctrl = xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_CTRL);
    xkb_mod_index_t shift = xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_SHIFT);
    assert(ctrl < 32 && shift < 32);
    xkb_state_update_mask(state, (1u << ctrl) | (1u << shift), 0, 0, 0, 0, 0);
    assert(xkb_state_key_get_one_sym(state, key) == XKB_KEY_F9);
    xkb_state_unref(state);
    xkb_keymap_unref(keymap);
    xkb_context_unref(ctx);
}

int main(void) {
    test_trial_chord();
    test_samples();
    test_window_identity();
    test_window_snapshot_bounds();
    test_left_hold();
    test_restoration();
    puts("dial_linux_test: PASS");
    return 0;
}
