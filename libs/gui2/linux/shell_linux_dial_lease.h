// KDE button leases, shared by the native dial host and its headless tests.
#pragma once

static int open_lease(void) {
    const char *state = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    char path[PATH_MAX];
    int n;
    if (state && state[0] == '/') n = snprintf(path, sizeof(path), "%s/switchblade/dial-kde.lock", state);
    else if (home && home[0] == '/') n = snprintf(path, sizeof(path), "%s/.local/state/switchblade/dial-kde.lock", home);
    else return -1;
    if (n < 0 || (size_t)n >= sizeof(path) || !os_lin_mkdir_parent_0700(path)) return -1;
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    struct stat st;
    if (fd >= 0 && (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
                    (st.st_mode & 077u) || flock(fd, LOCK_EX | LOCK_NB) != 0)) {
        close(fd);
        return -1;
    }
    return fd;
}

// The detached child owns a duplicate of the same flock. When the launcher exits, the
// write end closes and the child can safely restore the exact binding in its lease.
static bool start_guard(SbDialKde *k) {
    static const char script[] =
        "(\n"
        "  IFS= read -r ignored <&9\n"
        "  IFS= read -r key <&8 || exit 0\n"
        "  case \"$key\" in MiddleButton|BackButton|ForwardButton) ;; *) exit 0;; esac\n"
        "  current=$(kreadconfig6 --file kcminputrc --group ButtonRebinds --group Mouse --key \"$key\") || exit 1\n"
        "  if [ \"$current\" = \"$1\" ]; then\n"
        "    kwriteconfig6 --file kcminputrc --group ButtonRebinds --group Mouse --key \"$key\" --delete --notify || exit 1\n"
        "  fi\n"
        "  : >/proc/self/fd/8\n"
        ") </dev/null >/dev/null &\n";
    int watch[2];
    if (pipe2(watch, O_CLOEXEC) != 0) return false;
    int lease_child = fcntl(k->lease_fd, F_DUPFD_CLOEXEC, 10);
    int watch_child = fcntl(watch[0], F_DUPFD_CLOEXEC, 10);
    close(watch[0]);
    posix_spawn_file_actions_t actions;
    bool initialized = posix_spawn_file_actions_init(&actions) == 0;
    bool ok = initialized && lease_child >= 0 && watch_child >= 0 &&
        posix_spawn_file_actions_adddup2(&actions, lease_child, 8) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, watch_child, 9) == 0;
    pid_t child = 0;
    char *args[] = { "sh", "-c", (char *)script, "switchblade-dial-guard", DIAL_BINDING, NULL };
    ok = ok && posix_spawn(&child, "/bin/sh", &actions, NULL, args, environ) == 0;
    if (initialized) posix_spawn_file_actions_destroy(&actions);
    if (lease_child >= 0) close(lease_child);
    if (watch_child >= 0) close(watch_child);
    if (ok) {
        int status = 0;
        pid_t got;
        do { got = waitpid(child, &status, 0); } while (got < 0 && errno == EINTR);
        ok = got == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    if (ok) k->guard_fd = watch[1];
    else close(watch[1]);
    return ok;
}
