// System Monitor sampler for Linux (libs/gui2/linux/os_linux_sysmon.c): streams the raw /proc and /sys
// lines the System Monitor needs (SYSMON_LINUX_V1); src/system_monitor_parse.blood parses them, so the
// rate math and the parsers are shared and unit-tested in Blood. Also tracks per-process CPU time for
// the Processes list (os_lin_proc_cpu_x10).
#define _GNU_SOURCE
#include "os_linux_internal.h"
#include <stdarg.h>
#include <sys/statvfs.h>

#define SYSMON_LIN_MAX_CORES 64

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    bool full;
} SysmonLinOut;

static void sysmon_lin_put(SysmonLinOut *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sysmon_lin_put(SysmonLinOut *o, const char *fmt, ...) {
    if (o->full) return;
    char line[640];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0 || (size_t)n >= sizeof(line) || o->len + (size_t)n > o->cap) {
        o->full = true;
        return;
    }
    memcpy(o->buf + o->len, line, (size_t)n);
    o->len += (size_t)n;
}

static void sysmon_lin_chomp(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) s[--n] = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\t') s[i] = ' ';
    }
}

static bool sysmon_lin_read_line(const char *path, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = fgets(out, (int)cap, f) != NULL;
    fclose(f);
    if (ok) sysmon_lin_chomp(out);
    return ok && out[0];
}

static void sysmon_lin_stat(SysmonLinOut *o) {
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return;
    char line[512];
    int cores = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "cpu", 3) != 0) break;
        if (line[3] < '0' || line[3] > '9') continue;
        if (++cores > SYSMON_LIN_MAX_CORES) break;
        sysmon_lin_chomp(line);
        sysmon_lin_put(o, "STAT\t%s\n", line);
    }
    fclose(f);
}

static void sysmon_lin_meminfo(SysmonLinOut *o) {
    static const char *const keys[] = { "MemTotal:", "MemFree:", "MemAvailable:", "Buffers:", "Cached:", "SReclaimable:", "SwapTotal:", "SwapFree:" };
    FILE *f = fopen("/proc/meminfo", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
                if (strncmp(line, keys[k], strlen(keys[k])) == 0) {
                    sysmon_lin_chomp(line);
                    sysmon_lin_put(o, "MEMINFO\t%s\n", line);
                    break;
                }
            }
        }
        fclose(f);
    }
    FILE *p = fopen("/proc/pressure/memory", "r");
    if (p) {
        char line[256];
        while (fgets(line, sizeof(line), p)) {
            sysmon_lin_chomp(line);
            sysmon_lin_put(o, "PSI\t%s\n", line);
        }
        fclose(p);
    }
}

static void sysmon_lin_disk(SysmonLinOut *o) {
    struct statvfs vfs;
    if (statvfs("/", &vfs) != 0) return;
    uint64_t frag = vfs.f_frsize ? (uint64_t)vfs.f_frsize : (uint64_t)vfs.f_bsize;
    sysmon_lin_put(o, "DISK\t%llu\t%llu\n", (unsigned long long)((uint64_t)vfs.f_bavail * frag), (unsigned long long)((uint64_t)vfs.f_blocks * frag));
}

static void sysmon_lin_net(SysmonLinOut *o) {
    FILE *f = fopen("/proc/net/dev", "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (!strchr(line, ':') || strchr(line, '|')) continue;
        sysmon_lin_chomp(line);
        sysmon_lin_put(o, "NETDEV\t%s\n", line);
    }
    fclose(f);
}

static void sysmon_lin_battery(SysmonLinOut *o) {
    static const char *const files[] = {
        "status", "capacity", "cycle_count", "energy_now", "energy_full", "energy_full_design", "power_now",
        "charge_now", "charge_full", "charge_full_design", "current_now",
    };
    DIR *d = opendir("/sys/class/power_supply");
    if (!d) return;
    char bat_dir[320] = { 0 };
    bool ac_online = false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[384], val[64];
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s/type", de->d_name);
        if (!sysmon_lin_read_line(path, val, sizeof(val))) continue;
        if (strcmp(val, "Mains") == 0) {
            snprintf(path, sizeof(path), "/sys/class/power_supply/%s/online", de->d_name);
            if (sysmon_lin_read_line(path, val, sizeof(val)) && strcmp(val, "1") == 0) ac_online = true;
        } else if (strcmp(val, "Battery") == 0 && !bat_dir[0]) {
            snprintf(path, sizeof(path), "/sys/class/power_supply/%s/scope", de->d_name);
            if (sysmon_lin_read_line(path, val, sizeof(val)) && strcmp(val, "Device") == 0) continue;
            snprintf(bat_dir, sizeof(bat_dir), "/sys/class/power_supply/%s", de->d_name);
        }
    }
    closedir(d);
    if (ac_online) sysmon_lin_put(o, "PSU\tac_online\t1\n");
    if (!bat_dir[0]) return;
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char path[400], val[64];
        snprintf(path, sizeof(path), "%s/%s", bat_dir, files[i]);
        if (sysmon_lin_read_line(path, val, sizeof(val))) sysmon_lin_put(o, "PSU\t%s\t%s\n", files[i], val);
    }
}

uint64_t switchblade_mac_sysmon_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host;
    if (!buf || cap == 0) return 0;
    SysmonLinOut o = { (char *)buf, (size_t)cap, 0, false };
    sysmon_lin_put(&o, "SYSMON_LINUX_V1\t%llu\n", (unsigned long long)os_lin_mono_ns());
    sysmon_lin_stat(&o);
    sysmon_lin_meminfo(&o);
    sysmon_lin_disk(&o);
    sysmon_lin_battery(&o);
    sysmon_lin_net(&o);
    return (uint64_t)o.len;
}

// Per-process CPU share between two Processes reads, from /proc/<pid>/stat utime + stime.
#define PROC_CPU_SLOTS 2048u
typedef struct {
    uint64_t pid;
    uint64_t cpu_ns;
    uint64_t wall_ns;
} ProcCpuSlot;
static ProcCpuSlot g_proc_cpu[PROC_CPU_SLOTS];

uint32_t os_lin_proc_cpu_x10(uint64_t pid, uint64_t now_ns) {
    char path[64], sbuf[640];
    snprintf(path, sizeof(path), "/proc/%llu/stat", (unsigned long long)pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(sbuf, 1, sizeof(sbuf) - 1, f);
    fclose(f);
    sbuf[n] = 0;
    const char *p = strrchr(sbuf, ')');
    if (!p) return 0;
    p++;
    for (int field = 0; field < 11 && *p; field++) {
        while (*p == ' ') p++;
        while (*p && *p != ' ') p++;
    }
    const char *after = p;
    uint64_t utime = gui2_parse_u64(p, &after);
    uint64_t stime = gui2_parse_u64(after, NULL);
    long tck = sysconf(_SC_CLK_TCK);
    if (tck <= 0) tck = 100;
    uint64_t cpu_ns = (utime + stime) * (1000000000uLL / (uint64_t)tck);
    ProcCpuSlot *s = &g_proc_cpu[(pid * 2654435761uLL) & (PROC_CPU_SLOTS - 1u)];
    uint32_t out = 0;
    if (s->pid == pid && now_ns > s->wall_ns && cpu_ns >= s->cpu_ns) {
        uint64_t dw = now_ns - s->wall_ns;
        if (dw < 50000000uLL) return 0;
        uint64_t pct = ((cpu_ns - s->cpu_ns) * 1000uLL) / dw;
        out = pct > 9999uLL ? 9999u : (uint32_t)pct;
    }
    s->pid = pid;
    s->cpu_ns = cpu_ns;
    s->wall_ns = now_ns;
    return out;
}
