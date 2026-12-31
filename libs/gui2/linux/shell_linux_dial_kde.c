// A KWin effect reports primary-button edges. Dedicated buttons use Plasma
// ButtonRebinds and the shortcut portal. A temporary QML script supplies position for both.
#define _GNU_SOURCE
#include "shell_linux_internal.h"
#include "shell_linux_hotkeys_portal.h"
#include "dial_kwin_qml.h"
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define DIAL_KWIN "org.kde.KWin"
#define DIAL_KWIN_SCRIPTING "org.kde.kwin.Scripting"
#define DIAL_KWIN_PATH "/Scripting"
#define DIAL_LEFT_EFFECT "switchbladelefthold"
#define DIAL_LEFT_PATH "/org/anomalyco/Switchblade/LeftHold"
#define DIAL_LEFT_IFACE "org.anomalyco.Switchblade.LeftHold"
#define DIAL_PATH "/org/anomalyco/Switchblade/Dial"
#define DIAL_IFACE "org.anomalyco.Switchblade.Dial"
#define DIAL_UNASSIGNED "SwitchbladeUnassignedButton"
#define DIAL_BINDING "Key," SB_HK_DIAL_TRIGGER
#define DIAL_I32 ((int)'i')
#define DIAL_TRIAL_NS 30000000000uLL

extern char **environ;

typedef struct SbDialKde {
    SbDBusApi bus;
    SbDBusConn *conn;
    const char *(*unique_name)(SbDBusConn *);
    const char *(*sender)(SbDBusMsg *);
    SbDBusMsg *(*new_signal)(const char *, const char *, const char *);
    SbDBusMsg *(*new_reply)(SbDBusMsg *);
    SbDBusBool (*set_destination)(SbDBusMsg *, const char *);
    SbDBusBool (*no_reply)(SbDBusMsg *);
    SbDBusBool (*is_method)(SbDBusMsg *, const char *, const char *);
    int fd;
    int lease_fd;
    int guard_fd;
    bool loaded;
    bool helper_ready;
    bool shortcut_bound;
    bool mapped;
    bool watching_left;
    bool handoff_enabled;
    bool loaded_effect;
    bool calibrated;
    bool pressed;
    bool finishing;
    bool presented_press;
    bool moved_in_trial;
    uint64_t button;
    uint64_t begin_deadline;
    uint64_t trial_deadline;
    uint64_t deadline;
    uint64_t press_ns;
    uint64_t release_ns;
    SbDialPoint origin;
    uint32_t request;
    uint32_t window_token;
    uint32_t window_pid;
    uint64_t window_deadline;
    int fullscreen;
    SbDialBounds window;
    SbDialBounds work;
    int frame_ack;
    char handoff_id[21]; // Opaque decimal press id from the effect.
    char temp[PATH_MAX];
    char plugin[80];
    char owner[64];
} SbDialKde;

#include "shell_linux_dial_lease.h"

static const char *button_key(uint64_t button) {
    static const char *const keys[] = { NULL, "MiddleButton", "BackButton", "ForwardButton" };
    return button < sizeof(keys) / sizeof(keys[0]) ? keys[button] : NULL;
}

// Bounded, shell-free KConfig calls. The named tool and all arguments are fixed by the app.
static bool run_config(char *const argv[], char *out, size_t cap) {
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) != 0) return false;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }
    pid_t pid = 0;
    int rc = posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    if (rc == 0) rc = posix_spawnp(&pid, argv[0], &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipefd[1]);
    if (rc != 0) { close(pipefd[0]); return false; }
    int mask = fcntl(pipefd[0], F_GETFL);
    if (mask >= 0) (void)fcntl(pipefd[0], F_SETFL, mask | O_NONBLOCK);
    uint64_t end = sb_sh_mono_ns() + 700000000uLL;
    size_t n = 0;
    int status = 0;
    for (;;) {
        char chunk[256];
        ssize_t nr = read(pipefd[0], chunk, sizeof(chunk));
        if (nr > 0 && out && cap > n + 1u) {
            size_t copy = (size_t)nr < cap - n - 1u ? (size_t)nr : cap - n - 1u;
            memcpy(out + n, chunk, copy);
            n += copy;
        }
        pid_t got = waitpid(pid, &status, WNOHANG);
        if (got == pid) {
            if (out && cap > n + 1u) {
                nr = read(pipefd[0], out + n, cap - n - 1u);
                if (nr > 0) n += (size_t)nr;
            }
            close(pipefd[0]);
            if (out && cap) {
                while (n && (out[n - 1u] == '\n' || out[n - 1u] == '\r')) --n;
                out[n] = '\0';
            }
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        if (got < 0 && errno != EINTR) break;
        if (sb_sh_mono_ns() >= end) {
            (void)kill(pid, SIGKILL);
            while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
            break;
        }
        struct pollfd p = { .fd = pipefd[0], .events = POLLIN };
        if (poll(&p, 1, 10) > 0 && (p.revents & POLLHUP)) {
            struct timespec pause = { .tv_nsec = 1000000 };
            nanosleep(&pause, NULL);
        }
    }
    close(pipefd[0]);
    return false;
}

static bool read_mapping(uint64_t button, char *out, size_t cap) {
    char *key = (char *)button_key(button);
    if (!key) return false;
    char *argv[] = { "kreadconfig6", "--file", "kcminputrc", "--group", "ButtonRebinds",
                     "--group", "Mouse", "--key", key, "--default", DIAL_UNASSIGNED, NULL };
    return run_config(argv, out, cap);
}

static bool write_mapping(uint64_t button, bool enable) {
    char *key = (char *)button_key(button);
    if (!key) return false;
    char *argv[] = { "kwriteconfig6", "--file", "kcminputrc", "--group", "ButtonRebinds",
                     "--group", "Mouse", "--key", key, "--notify", enable ? DIAL_BINDING : "--delete", NULL };
    return run_config(argv, NULL, 0);
}

static bool drop_mapping(SbDialKde *k) {
    char journal[32];
    ssize_t n = pread(k->lease_fd, journal, sizeof(journal) - 1u, 0);
    if (n <= 0) return n == 0;
    journal[n] = '\0';
    if (journal[n - 1] != '\n') return false;
    journal[n - 1] = '\0';
    uint64_t owned = 1;
    while (button_key(owned) && strcmp(journal, button_key(owned)) != 0) ++owned;
    if (!button_key(owned)) return false;
    char current[128];
    if (!read_mapping(owned, current, sizeof(current))) return false;
    if (strcmp(current, DIAL_BINDING) == 0 && !write_mapping(owned, false)) return false;
    return ftruncate(k->lease_fd, 0) == 0;
}

static bool put_mapping(SbDialKde *k) {
    char current[128];
    if (!read_mapping(k->button, current, sizeof(current)) || strcmp(current, DIAL_UNASSIGNED) != 0) return false;
    char journal[32];
    int n = snprintf(journal, sizeof(journal), "%s\n", button_key(k->button));
    return n > 0 && (size_t)n < sizeof(journal) && pwrite(k->lease_fd, journal, (size_t)n, 0) == n &&
        fsync(k->lease_fd) == 0 && write_mapping(k->button, true) &&
        read_mapping(k->button, current, sizeof(current)) && strcmp(current, DIAL_BINDING) == 0;
}

static SbDBusMsg *call(SbDialKde *k, const char *bus, const char *path, const char *iface,
                       const char *method, const char *arg, const char *arg2) {
    SbDBusMsg *m = k->bus.msg_new_method_call(bus, path, iface, method);
    if (!m) return NULL;
    SbDBusMessageIter iter;
    k->bus.iter_init_append(m, &iter);
    bool ok = (!arg || k->bus.iter_append_basic(&iter, SB_DBUS_TYPE_STRING, &arg)) &&
              (!arg2 || k->bus.iter_append_basic(&iter, SB_DBUS_TYPE_STRING, &arg2));
    SbDBusError err;
    k->bus.error_init(&err);
    SbDBusMsg *r = ok ? k->bus.conn_send_with_reply_and_block(k->conn, m, 450, &err) : NULL;
    k->bus.msg_unref(m);
    k->bus.error_free(&err);
    return r;
}

static bool bool_reply(SbDialKde *k, SbDBusMsg *reply) {
    if (!reply) return false;
    SbDBusMessageIter iter;
    SbDBusBool value = 0;
    if (k->bus.iter_init(reply, &iter) && k->bus.iter_get_arg_type(&iter) == 'b') {
        k->bus.iter_get_basic(&iter, &value);
    }
    k->bus.msg_unref(reply);
    return value != 0;
}

// Limit the subscription to an explicit list of desktop IDs. Keep malformed
// environment strings out of libdbus, which expects UTF-8.
static bool valid_handoff_apps(const char *apps) {
    static const char allowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.,";
    size_t len = strnlen(apps, 1025u);
    return len && len <= 1024u && apps[0] != ',' && apps[len - 1] != ',' &&
           !strstr(apps, ",,") && strspn(apps, allowed) == len;
}

// Only load the installed, version-matched effect. Left Hold never writes KConfig.
static bool watch_left(SbDialKde *k) {
    if (!bool_reply(k, call(k, k->owner, "/Effects", "org.kde.kwin.Effects", "isEffectLoaded", DIAL_LEFT_EFFECT, NULL))) {
        k->loaded_effect = bool_reply(k, call(k, k->owner, "/Effects", "org.kde.kwin.Effects", "loadEffect", DIAL_LEFT_EFFECT, NULL));
        if (!k->loaded_effect) return false;
    }
    const char *apps = getenv("SWITCHBLADE_KDE_CANCEL_CLICK_APPS");
    if (apps && *apps) {
        k->handoff_enabled = valid_handoff_apps(apps) && bool_reply(k, call(k, k->owner,
            DIAL_LEFT_PATH, DIAL_LEFT_IFACE, "WatchWithHandoff", apps, NULL));
        if (!k->handoff_enabled) {
            fprintf(stderr, "switchblade: KDE Dial: click cancellation unavailable, trying passive Left Hold\n");
        }
    }
    k->watching_left = k->handoff_enabled ||
        bool_reply(k, call(k, k->owner, DIAL_LEFT_PATH, DIAL_LEFT_IFACE, "Watch", NULL, NULL));
    return k->watching_left;
}

static void stop_watching_left(SbDialKde *k) {
    if (k->watching_left) {
        SbDBusMsg *r = call(k, k->owner, DIAL_LEFT_PATH, DIAL_LEFT_IFACE, "Unwatch", NULL, NULL);
        if (r) k->bus.msg_unref(r);
    }
    if (k->loaded_effect) {
        SbDBusMsg *r = call(k, k->owner, "/Effects", "org.kde.kwin.Effects", "unloadEffect", DIAL_LEFT_EFFECT, NULL);
        if (r) k->bus.msg_unref(r);
    }
}

static bool signal_helper(SbDialKde *k, const char *name, const char *value) {
    SbDBusMsg *msg = k->new_signal(DIAL_PATH, DIAL_IFACE, name);
    if (!msg) return false;
    SbDBusMessageIter iter;
    k->bus.iter_init_append(msg, &iter);
    // Keep gesture edges private to the compositor that loaded our cursor script.
    bool ok = k->set_destination(msg, k->owner) &&
              (!value || k->bus.iter_append_basic(&iter, SB_DBUS_TYPE_STRING, &value)) &&
              k->bus.conn_send(k->conn, msg, NULL);
    k->bus.msg_unref(msg);
    // The main loop polls the bus connection for replies and flushes its output queue.
    if (ok) k->bus.conn_flush(k->conn);
    return ok;
}

static bool send_token(SbDialKde *k, const char *name) {
    char token[24];
    snprintf(token, sizeof(token), "%u", k->request);
    return signal_helper(k, name, token);
}

static bool start_gesture(SbDialKde *k) {
    char payload[48];
    snprintf(payload, sizeof(payload), "%u\t%d", k->request, (int)getpid());
    return signal_helper(k, "Start", payload);
}

static bool open_bus(SbDialKde *k) {
    if (!sb_hk_dbus_load(&k->bus, "libdbus-1.so.3")) return false;
    void *dl = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!dl) return false;
#define SB_DIAL_LOAD(field, symbol) sb_hk_dbus_sym(dl, symbol, &k->field, sizeof(k->field))
    bool has = SB_DIAL_LOAD(unique_name, "dbus_bus_get_unique_name") &&
        SB_DIAL_LOAD(sender, "dbus_message_get_sender") && SB_DIAL_LOAD(new_signal, "dbus_message_new_signal") &&
        SB_DIAL_LOAD(new_reply, "dbus_message_new_method_return") &&
        SB_DIAL_LOAD(set_destination, "dbus_message_set_destination") &&
        SB_DIAL_LOAD(no_reply, "dbus_message_get_no_reply") &&
        SB_DIAL_LOAD(is_method, "dbus_message_is_method_call");
#undef SB_DIAL_LOAD
    dlclose(dl); // The shared portal loader keeps the library mapped.
    if (!has) return false;
    SbDBusError err;
    k->bus.error_init(&err);
    k->conn = k->bus.bus_get_private(SB_DBUS_BUS_SESSION, &err);
    k->bus.error_free(&err);
    if (!k->conn) return false;
    k->bus.conn_set_exit_on_disconnect(k->conn, false);
    if (!k->bus.conn_get_unix_fd(k->conn, &k->fd)) return false;
    SbDBusMsg *r = call(k, SB_DBUS_IFACE, SB_DBUS_OBJ_PATH, SB_DBUS_IFACE, "GetNameOwner", DIAL_KWIN, NULL);
    if (!r) return false;
    SbDBusMessageIter iter;
    const char *owner = NULL;
    if (k->bus.iter_init(r, &iter) && k->bus.iter_get_arg_type(&iter) == SB_DBUS_TYPE_STRING) {
        k->bus.iter_get_basic(&iter, &owner);
    }
    if (owner && owner[0] == ':') snprintf(k->owner, sizeof(k->owner), "%s", owner);
    k->bus.msg_unref(r);
    if (!k->owner[0]) return false;
    k->bus.error_init(&err);
    k->bus.bus_add_match(k->conn, "type='signal',sender='org.freedesktop.DBus',"
        "interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.kde.KWin'", &err);
    k->bus.error_free(&err);
    return true;
}

static bool load_helper(SbDialKde *k, const char *runtime) {
    int n = snprintf(k->temp, sizeof(k->temp), "%s/switchblade-dial.XXXXXX", runtime);
    if (n < 0 || (size_t)n >= sizeof(k->temp) || !mkdtemp(k->temp)) {
        k->temp[0] = '\0';
        return false;
    }
    char path[PATH_MAX];
    n = snprintf(path, sizeof(path), "%s/Dial.qml", k->temp);
    if (n < 0 || (size_t)n >= sizeof(path)) return false;
    FILE *file = fopen(path, "wx");
    if (!file) return false;
    const char bus_marker[] = "@SWITCHBLADE_BUS@";
    const char plugin_marker[] = "@SWITCHBLADE_PLUGIN@";
    const char *bus = strstr(sb_dial_kwin_qml, bus_marker);
    const char *rest = bus ? bus + sizeof(bus_marker) - 1u : "";
    const char *plugin = strstr(rest, plugin_marker);
    const char *peer = k->unique_name(k->conn);
    const char *token = strrchr(k->temp, '/');
    snprintf(k->plugin, sizeof(k->plugin), "%s", token ? token + 1 : "switchblade-dial");
    bool written = bus && plugin && peer && peer[0] == ':' &&
        fprintf(file, "%.*s%s%.*s%s%s", (int)(bus - sb_dial_kwin_qml), sb_dial_kwin_qml,
                peer, (int)(plugin - rest), rest, k->plugin, plugin + sizeof(plugin_marker) - 1u) >= 0;
    if (fclose(file) != 0 || !written) return false;
    SbDBusMsg *r = call(k, k->owner, DIAL_KWIN_PATH, DIAL_KWIN_SCRIPTING,
                        "loadDeclarativeScript", path, k->plugin);
    if (!r) return false;
    SbDBusMessageIter iter;
    int32_t id = -1;
    if (k->bus.iter_init(r, &iter) && k->bus.iter_get_arg_type(&iter) == DIAL_I32) {
        k->bus.iter_get_basic(&iter, &id);
    }
    k->bus.msg_unref(r);
    if (id < 0) return false;
    k->loaded = true;
    char object[64];
    snprintf(object, sizeof(object), "/Scripting/Script%d", id);
    r = call(k, k->owner, object, "org.kde.kwin.Script", "run", NULL, NULL);
    if (!r) return false;
    k->bus.msg_unref(r);
    return true;
}

static void diagnose(const char *reason) {
    fprintf(stderr, "switchblade: KDE Dial: %s\n", reason);
}

uint64_t sb_sh_kde_dial_button(const LinuxShell *s) { return s->dial.kde ? s->dial.kde->button : 0u; }
bool sb_sh_kde_dial_ready(const LinuxShell *s) { return s->dial.kde && s->dial.kde->calibrated; }
int sb_sh_kde_dial_fd(const LinuxShell *s) { return s->dial.kde ? s->dial.kde->fd : -1; }
bool sb_sh_kde_dial_deadline(const LinuxShell *s) {
    const SbDialKde *k = s->dial.kde;
    return k && (k->deadline || k->trial_deadline);
}

bool sb_sh_kde_dial_open(LinuxShell *s, uint64_t button) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || runtime[0] != '/' || !s->daemon_mode || !s->wl_layer_shell) return false;
    bool left = button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
    if (!left && !button_key(button)) return false;
    const char *mode = getenv("SWITCHBLADE_WAYLAND_LAYER_SHELL");
    if (!sb_sh_wayland_use_layer_shell(true, s->daemon_mode, mode)) return false;
    SbDialKde *k = calloc(1, sizeof(*k));
    if (!k) return false;
    k->fd = k->lease_fd = k->guard_fd = -1;
    k->button = button;
    s->dial.kde = k;
    const char *reason = "could not open the current KWin D-Bus session";
    if (!open_bus(k)) goto failed;
    if (left) {
        reason = "Left Hold requires the matching Switchblade KWin effect; see docs/DIAL-KDE.md";
        if (!watch_left(k)) goto failed;
    } else {
        reason = "could not acquire the session mouse-binding lease";
        k->lease_fd = open_lease();
        if (k->lease_fd < 0 || !drop_mapping(k)) goto failed;
        char current[128];
        reason = "the selected button already has a Plasma mapping, or kreadconfig6 is unavailable";
        if (!read_mapping(button, current, sizeof(current)) || strcmp(current, DIAL_UNASSIGNED) != 0) goto failed;
        reason = "could not start the mouse-button restoration guard";
        if (!start_guard(k)) goto failed;
    }
    reason = "could not load the bundled KWin cursor helper";
    if (!load_helper(k, runtime)) goto failed;
    k->begin_deadline = sb_sh_mono_ns() + 2500000000uLL;
    k->deadline = sb_sh_mono_ns() + 60000000000uLL;
    return true;

failed:
    diagnose(reason);
    sb_sh_kde_dial_close(s);
    return false;
}

void sb_sh_kde_dial_cancel(LinuxShell *s) {
    SbDialKde *k = s->dial.kde;
    if (!k || (!k->pressed && !k->finishing)) return;
    if (k->presented_press && k->calibrated) {
        sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CANCEL, (SbDialPoint){0}, sb_sh_mono_ns());
    }
    k->handoff_id[0] = '\0';
    k->pressed = k->finishing = k->presented_press = false;
    if (k->window_deadline <= sb_sh_mono_ns()) k->window_token = 0;
    if (k->mapped || k->watching_left) k->deadline = 0;
    if (k->loaded) (void)signal_helper(k, "Cancel", NULL);
}

// Blood has recognized the hold and the Wayland panel has a usable GPU surface.
// Never wait for a reply. A release racing this request wins at the compositor.
void sb_sh_kde_dial_shown(LinuxShell *s) {
    SbDialKde *k = s->dial.kde;
    if (!k || !k->handoff_id[0] || !k->pressed || !k->presented_press ||
        !s->dial.anchored || !s->dial.panel || !s->visible) return;

    const char *id = k->handoff_id;
    SbDBusMsg *msg = k->bus.msg_new_method_call(k->owner, DIAL_LEFT_PATH, DIAL_LEFT_IFACE, "Handoff");
    if (msg) {
        SbDBusMessageIter iter;
        k->bus.msg_set_no_reply(msg, 1u);
        k->bus.iter_init_append(msg, &iter);
        if (k->bus.iter_append_basic(&iter, SB_DBUS_TYPE_STRING, &id)) {
            (void)k->bus.conn_send(k->conn, msg, NULL);
        }
        k->bus.msg_unref(msg);
    }
    k->handoff_id[0] = '\0';
}

void sb_sh_kde_dial_panel_closed(LinuxShell *s) {
    SbDialKde *k = s->dial.kde;
    // Blood closes the dial before invoking a selected command. Keep only that brief
    // dispatch's foreground snapshot available to the generic window command.
    if (s->dial.panel && k && k->window_token) {
        k->window_deadline = sb_sh_mono_ns() + 250000000uLL;
    }
}

void sb_sh_kde_dial_close(LinuxShell *s) {
    SbDialKde *k = s->dial.kde;
    if (!k) return;
    sb_sh_kde_dial_cancel(s);
    s->dial.kde = NULL;
    stop_watching_left(k);
    if (k->lease_fd >= 0) {
        if (!drop_mapping(k)) diagnose("could not restore the button mapping; see docs/DIAL-KDE.md");
        close(k->lease_fd);
    }
    if (k->guard_fd >= 0) close(k->guard_fd);
    if (k->loaded) {
        SbDBusMsg *r = call(k, k->owner, DIAL_KWIN_PATH, DIAL_KWIN_SCRIPTING, "unloadScript", k->plugin, NULL);
        if (r) k->bus.msg_unref(r);
    }
    if (k->conn) { k->bus.conn_close(k->conn); k->bus.conn_unref(k->conn); }
    if (k->temp[0]) {
        char path[PATH_MAX];
        int n = snprintf(path, sizeof(path), "%s/Dial.qml", k->temp);
        if (n > 0 && (size_t)n < sizeof(path)) (void)unlink(path);
        (void)rmdir(k->temp);
    }
    free(k);
}

static void fail_calibration(LinuxShell *s, const char *reason) {
    diagnose(reason);
    bool left = sb_sh_kde_dial_button(s) == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
    sb_sh_kde_dial_close(s);
    if (!left && s->hk) (void)sb_hk_portal_unregister(s->hk, SB_HK_DIAL_ID);
    sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CALIBRATION_FAILED, (SbDialPoint){0}, sb_sh_mono_ns());
}

uint64_t sb_sh_kde_dial_rebind(LinuxShell *s, uint64_t button) {
    SbDialKde *k = s->dial.kde;
    if (!k || k->watching_left || !button_key(button)) return 0u;
    sb_sh_kde_dial_cancel(s);
    if (!drop_mapping(k)) {
        fail_calibration(s, "could not remove the old mouse-button mapping");
        return 0u;
    }
    k->button = button;
    k->window_token = 0;
    if (!k->mapped) return 2u;
    if (!put_mapping(k)) {
        fail_calibration(s, "the newly selected mouse button is unavailable");
        return 0u;
    }
    k->calibrated = false;
    k->trial_deadline = sb_sh_mono_ns() + DIAL_TRIAL_NS;
    return 2u;
}

static void button_edge(LinuxShell *s, bool pressed, uint64_t time_ns) {
    SbDialKde *k = s->dial.kde;
    if (pressed && s->hk_recording) return;
    if (pressed) {
        if (k->pressed || k->finishing) return;
        if (++k->request == 0) ++k->request;
        k->pressed = true;
        k->presented_press = false;
        k->moved_in_trial = false;
        k->press_ns = time_ns;
        k->deadline = sb_sh_mono_ns() + 1500000000uLL;
        if (!start_gesture(k)) sb_sh_kde_dial_cancel(s);
    } else if (k->pressed) {
        k->pressed = false;
        k->finishing = true;
        k->release_ns = time_ns;
        k->deadline = sb_sh_mono_ns() + 450000000uLL;
        if (!send_token(k, "Finish")) sb_sh_kde_dial_cancel(s);
    }
}

void sb_sh_kde_dial_edge(LinuxShell *s, bool pressed, uint64_t time_ns) {
    if (s->dial.kde && s->dial.kde->mapped) button_edge(s, pressed, time_ns);
}

void sb_sh_kde_dial_bound(LinuxShell *s, bool bound) {
    if (!s->dial.kde || s->dial.kde->watching_left) return;
    if (!bound) {
        fail_calibration(s, "Plasma denied the dial shortcut or its assignment changed");
        return;
    }
    s->dial.kde->shortcut_bound = true;
}

static uint32_t find_output(const LinuxShell *s, const char *connector) {
    uint32_t sole = 0, count = 0;
    for (uint32_t i = 0; i < SB_MAX_WL_OUTPUTS; ++i) {
        const SbWlOutput *o = &s->wl_outputs[i];
        if (!o->proxy) continue;
        if (strcmp(o->connector, connector) == 0) return o->name;
        sole = o->name;
        ++count;
    }
    return count == 1u ? sole : 0u;
}

static void report_sample(LinuxShell *s, const char *payload) {
    SbDialKde *k = s->dial.kde;
    if (strcmp(payload, "ready") == 0) {
        k->helper_ready = true;
        if (k->watching_left && !k->calibrated) {
            k->calibrated = true;
            k->deadline = 0;
            sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CALIBRATED, (SbDialPoint){0}, sb_sh_mono_ns());
        }
        return;
    }
    if (k->watching_left && k->helper_ready) {
        static const char prefix[] = "left-down\t";
        bool tagged = k->handoff_enabled && strncmp(payload, prefix, sizeof(prefix) - 1) == 0;
        if (tagged || strcmp(payload, "left-down") == 0) {
            if (s->visible || s->dial.panel || k->pressed || k->finishing) return;
            button_edge(s, true, sb_sh_mono_ns());
            if (tagged && k->pressed) {
                const char *id = payload + sizeof(prefix) - 1;
                size_t n = strspn(id, "0123456789");
                if (n && !id[n] && n < sizeof(k->handoff_id)) memcpy(k->handoff_id, id, n + 1);
            }
            return;
        }
        if (strcmp(payload, "left-up") == 0) {
            k->handoff_id[0] = '\0';
            // Don't let a slow final cursor sample turn an ordinary click into a hold.
            if (!s->dial.panel) sb_sh_kde_dial_cancel(s);
            else button_edge(s, false, sb_sh_mono_ns());
            return;
        }
        if (strcmp(payload, "left-cancel") == 0) { sb_sh_kde_dial_cancel(s); return; }
    }
    char phase[12];
    unsigned token;
    int cursor_x, cursor_y;
    int offset = 0;
    int count = sscanf(payload, "%11[^\t]\t%u\t%d\t%d%n", phase, &token, &cursor_x, &cursor_y, &offset);
    if (count < 2) return;
    if (strcmp(phase, "frame") == 0) {
        if (count == 3 && token == k->window_token) k->frame_ack = cursor_x == 1 ? 1 : -1;
        return;
    }
    if (token != k->request || (!k->pressed && !k->finishing)) return;
    if (strcmp(phase, "cancel") == 0) { sb_sh_kde_dial_cancel(s); return; }
    if (count != 4) return;
    SbDialPoint at = { cursor_x, cursor_y };
    if (strcmp(phase, "press") == 0 && !k->presented_press) {
        char connector[128];
        int o[4], area[4], f[4], w[4], full;
        unsigned pid;
        if (sscanf(payload + offset, "\t%127[^\t]\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%u\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d",
                   connector, &o[0], &o[1], &o[2], &o[3], &area[0], &area[1], &area[2], &area[3], &pid, &full,
                   &f[0], &f[1], &f[2], &f[3], &w[0], &w[1], &w[2], &w[3]) != 19) return;
        uint32_t output = find_output(s, connector);
        if (!output || o[2] <= 0 || o[3] <= 0 || area[2] <= 0 || area[3] <= 0) {
            diagnose("could not match the pointer monitor to a Wayland output");
            sb_sh_kde_dial_cancel(s);
            return;
        }
        k->presented_press = true;
        k->origin = at;
        if (!k->finishing) k->deadline = sb_sh_mono_ns() + 30000000000uLL;
        if (!k->calibrated) return;
        s->dial.output = (SbDialBounds){ o[0], o[1], o[2], o[3] };
        s->dial.output_name = output;
        s->dial.frame = sb_dial_frame(at.x, at.y, area[0], area[1],
            (double)area[0] + area[2], (double)area[1] + area[3], s->ui_scale);
        s->dial.anchored = true;
        k->window_token = token;
        k->window_deadline = 0;
        k->window_pid = pid;
        k->fullscreen = full;
        k->window = (SbDialBounds){ f[0], f[1], f[2], f[3] };
        k->work = (SbDialBounds){ w[0], w[1], w[2], w[3] };
        sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_PRESS, at, k->press_ns);
    } else if (k->presented_press && strcmp(phase, "move") == 0) {
        if (k->calibrated) {
            sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_MOVE, at, sb_sh_mono_ns());
        } else if (fabs(at.x - k->origin.x) >= 8.0 || fabs(at.y - k->origin.y) >= 8.0) {
            k->moved_in_trial = true;
        }
    } else if (strcmp(phase, "release") == 0 && k->finishing) {
        if (k->presented_press && k->calibrated) {
            sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_RELEASE, at, k->release_ns);
        } else if (k->presented_press && k->moved_in_trial && sb_sh_mono_ns() < k->trial_deadline) {
            k->calibrated = true;
            k->trial_deadline = 0;
            sb_sh_dial_event(s, SWITCHBLADE_MENU_DIAL_CALIBRATED, (SbDialPoint){0}, k->release_ns);
        }
        k->finishing = k->presented_press = false;
        k->deadline = 0;
    }
}

static bool drain_bus(LinuxShell *s, int wait_ms) {
    SbDialKde *k = s->dial.kde;
    if (!k->bus.conn_read_write(k->conn, wait_ms)) return false;
    for (size_t i = 0; i < 128; ++i) {
        SbDBusMsg *m = k->bus.conn_pop_message(k->conn);
        if (!m) break;
        const char *sender = k->sender(m);
        if (sender && strcmp(sender, SB_DBUS_IFACE) == 0 &&
            k->bus.msg_is_signal(m, SB_DBUS_IFACE, "NameOwnerChanged")) {
            k->bus.msg_unref(m);
            return false;
        }
        const char *path = k->bus.msg_get_path(m);
        if (sender && path && strcmp(sender, k->owner) == 0 && strcmp(path, DIAL_PATH) == 0 &&
            k->is_method(m, DIAL_IFACE, "Report")) {
            SbDBusMessageIter iter;
            const char *payload = NULL;
            if (k->bus.iter_init(m, &iter) && k->bus.iter_get_arg_type(&iter) == SB_DBUS_TYPE_STRING) {
                k->bus.iter_get_basic(&iter, &payload);
            }
            if (payload && strlen(payload) < 512u) report_sample(s, payload);
            SbDBusMsg *r = k->no_reply(m) ? NULL : k->new_reply(m);
            if (r) { (void)k->bus.conn_send(k->conn, r, NULL); k->bus.msg_unref(r); }
        }
        k->bus.msg_unref(m);
    }
    return true;
}

void sb_sh_kde_dial_poll(LinuxShell *s) {
    SbDialKde *k = s->dial.kde;
    if (!k) return;
    if (!drain_bus(s, 0)) {
        fail_calibration(s, "KWin disconnected");
        return;
    }
    if (k->calibrated && k->presented_press && !s->dial.anchored) sb_sh_kde_dial_cancel(s);
    uint64_t now = sb_sh_mono_ns();
    if (k->watching_left) {
        if (!k->helper_ready && now >= k->begin_deadline) fail_calibration(s, "KWin cursor helper did not answer");
        else if (k->deadline && now >= k->deadline) sb_sh_kde_dial_cancel(s);
        return;
    }
    if (!k->mapped && k->helper_ready && k->shortcut_bound) {
        if (!put_mapping(k)) {
            fail_calibration(s, "could not assign the mouse button with kwriteconfig6");
            return;
        }
        k->mapped = true;
        k->deadline = 0;
        k->trial_deadline = sb_sh_mono_ns() + DIAL_TRIAL_NS;
    } else if (!k->mapped && ((!k->helper_ready && now >= k->begin_deadline) || now >= k->deadline)) {
        fail_calibration(s, "KWin helper or global shortcut did not answer");
    } else if (k->trial_deadline && now >= k->trial_deadline) {
        fail_calibration(s, "the selected button did not report both edges and pointer movement during the trial");
    } else if (k->mapped && k->deadline && now >= k->deadline) {
        sb_sh_kde_dial_cancel(s);
    }
}

static bool window_available(const LinuxShell *s) {
    const SbDialKde *k = s->dial.kde;
    return k && k->window_token && (s->dial.panel || sb_sh_mono_ns() < k->window_deadline);
}

uint64_t sb_sh_kde_dial_window_metrics(const LinuxShell *s, uint8_t *buf, uint64_t cap) {
    if (!window_available(s)) return 0;
    const SbDialKde *k = s->dial.kde;
    if (!buf || cap == 0 || k->window.w <= 0 || k->window.h <= 0 ||
        k->work.w <= 0 || k->work.h <= 0) return 0;
    // V1 calls its generic positional TSV representation x11. KWin supplies the same
    // records and needs no compositor-specific JSON decoder in the planner.
    int n = snprintf((char *)buf, (size_t)cap,
        "WINFRAME_LINUX_V1\nBACKEND\tx11\nSELF\t%d\nSCR\t%.0f\t%.0f\t%.0f\t%.0f\nACTIVE\t%u\n"
        "WIN\t%u\t%u\t%.0f\t%.0f\t%.0f\t%.0f\t%d\t0\n", (int)getpid(),
        k->work.x, k->work.y, k->work.w, k->work.h, k->window_token, k->window_token, k->window_pid,
        k->window.x, k->window.y, k->window.w, k->window.h, k->fullscreen);
    return n > 0 && (uint64_t)n < cap ? (uint64_t)n : 0;
}

uint64_t sb_sh_kde_dial_window_frame(LinuxShell *s, uint64_t wid, uint64_t pid,
                                     float x, float y, float w, float h, uint64_t op) {
    if (!window_available(s)) return 0;
    SbDialKde *k = s->dial.kde;
    if (wid != k->window_token || pid != k->window_pid || op > 2u) return 0;
    char payload[128];
    int n = snprintf(payload, sizeof(payload), "%u\t%u\t%.0f\t%.0f\t%.0f\t%.0f",
                     k->window_token, (unsigned)op, x, y, w, h);
    k->frame_ack = 0;
    if (n < 0 || (size_t)n >= sizeof(payload) || !signal_helper(k, "Frame", payload)) return 0;
    uint64_t end = sb_sh_mono_ns() + 180000000uLL;
    while (k->frame_ack == 0 && sb_sh_mono_ns() < end && drain_bus(s, 15)) {}
    k->window_token = 0;
    return k->frame_ack == 1;
}
