// Windows panel lifecycle for the DesktopHost extension points macOS implements in ObjC.
// Window placement, glass knobs and camera/QuickLook sync are owned by libs/ui/win; these
// entry points keep the app's lifecycle calls meaningful (height changes, key focus, text
// measurement) instead of falling through to the weak "unavailable" stubs.
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdlib.h>
#include <wchar.h>
#include "switchblade_abi.h"
#include <stdint.h>
#include <string.h>

#include "../../ui/ui_host_abi.h"

extern void *ui_win_hwnd_for_host(uint64_t host);
extern uint64_t blood_ui_set_theme(uint64_t host, uint64_t light);
extern void switchblade_win_http_shutdown(uint64_t host);
extern void switchblade_win_capture_target(HWND panel);
extern uint64_t switchblade_win_camera_sync(uint64_t host);
extern void switchblade_win_camera_shutdown(uint64_t host);
extern void switchblade_win_preview_close(void);
extern void switchblade_win_preview_destroy(void);
extern void switchblade_win_preview_set_panel(void *panel);

static uint64_t g_active_host = 0u;
// The window that was foreground when the panel was last shown: the one app the key retry may
// activate over. NULL means the panel was launched visible (its summon target is unknown).
static HWND g_show_foreground = NULL;
static ULONGLONG g_show_tick_ms = 0u;

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_DONOTROUND
#define DWMWCP_DONOTROUND 1
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFEu
#endif

static void center_panel_on_active_monitor(HWND hwnd, HWND ref_fg) {
    if (!hwnd) return;
    HMONITOR mon = NULL;
    POINT cur = { 0, 0 };
    if (ref_fg && IsWindow(ref_fg)) mon = MonitorFromWindow(ref_fg, MONITOR_DEFAULTTONULL);
    if (!mon && GetCursorPos(&cur)) mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONULL);
    if (!mon) mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi)) return;
    RECT wr = { 0 };
    if (!GetWindowRect(hwnd, &wr)) return;
    int ww = (int)(wr.right - wr.left);
    int wh = (int)(wr.bottom - wr.top);
    int mw = (int)(mi.rcWork.right - mi.rcWork.left);
    int mh = (int)(mi.rcWork.bottom - mi.rcWork.top);
    if (ww <= 0 || wh <= 0 || mw <= 0 || mh <= 0) return;
    int x = (int)mi.rcWork.left + (mw - ww) / 2;
    int y = (int)mi.rcWork.top + (mh * 20) / 100;
    if (y + wh > (int)mi.rcWork.bottom) y = (int)mi.rcWork.bottom - wh;
    if (y < (int)mi.rcWork.top) y = (int)mi.rcWork.top;
    if (x < (int)mi.rcWork.left) x = (int)mi.rcWork.left;
    (void)SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMSBT_MAINWINDOW
#define DWMSBT_MAINWINDOW 2
#define DWMSBT_TRANSIENTWINDOW 3
#define DWMSBT_TABBEDWINDOW 4
#define DWMSBT_NONE 1
#endif

// The last knobs Blood pushed, mirrored for host_read_glass. preset_id bits 14..16 hold the
// Windows backdrop: 0 Auto, 1 Mica, 2 Acrylic, 3 Tabbed, 4 None.
static SwitchbladeGlassKnobs g_last_knobs;
static uint64_t g_knobs_host = 0u;

extern void switchblade_confetti_shutdown(uint64_t host);

// Feed Switchblade's requested capture instead of the generic UI shell's test keystrokes.
typedef struct {
    LPWSTR *argv;
    const wchar_t *query, *filter;
    int downs, ticks, elapsed;
    bool pin, actions;
} Capture;

static Capture capture;

static void capture_reset(void) {
    if (capture.argv) LocalFree(capture.argv);
    capture = (Capture){0};
}

static int capture_count(const wchar_t *s) {
    long n = wcstol(s, NULL, 10);
    return n < 0 ? 0 : n > 100000 ? 100000 : (int)n;
}

static void capture_init(void) {
    capture_reset();
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;
    Capture c = { .query = L"", .filter = L"", .ticks = 36 };
    for (int i = 1; i < argc; i++) {
        const wchar_t *arg = argv[i];
        if (!wcscmp(arg, L"--headless-daemon")) { LocalFree(argv); return; }
        if (!wcscmp(arg, L"--headless-pin")) c.pin = true;
        else if (!wcscmp(arg, L"--headless-actions")) c.actions = true;
        else if (i + 1 < argc) {
            if (!wcscmp(arg, L"--headless-render")) { c.argv = argv; i++; }
            else if (!wcscmp(arg, L"--headless-query")) c.query = argv[++i];
            else if (!wcscmp(arg, L"--headless-downs")) c.downs = capture_count(argv[++i]);
            else if (!wcscmp(arg, L"--headless-ticks")) c.ticks = capture_count(argv[++i]);
            else if (!wcscmp(arg, L"--headless-actions-query")) {
                c.actions = true;
                c.filter = argv[++i];
            }
        }
    }
    if (c.argv) capture = c;
    else LocalFree(argv);
}

static uint64_t capture_char(uint64_t host, const wchar_t **text) {
    uint32_t ch = *(*text)++;
    if (IS_HIGH_SURROGATE(ch) && IS_LOW_SURROGATE(**text)) {
        ch = 0x10000u + ((ch - 0xD800u) << 10) + (*(*text)++ - 0xDC00u);
    } else if (IS_HIGH_SURROGATE(ch) || IS_LOW_SURROGATE(ch)) {
        ch = 0xFFFDu;
    }
    if (ch == ' ') return blood_ui_post_event(host, SWITCHBLADE_EV_KEY, 0, UI_KEY_SPACE, 49);
    return blood_ui_post_event(host, SWITCHBLADE_EV_TEXT, 0, 0, ch);
}

/// One main-runloop turn after a show, ask the app to confirm the panel took key (the Windows
/// counterpart of macOS's desktop_schedule_focus_check).
static void schedule_focus_check(uint64_t host) {
    if (host == 0u || !ui_win_hwnd_for_host(host)) return;
    (void)blood_ui_post_event(host, SWITCHBLADE_EV_MENU, 0, SWITCHBLADE_MENU_FOCUS_CHECK, 0);
}

static bool window_is_ours(HWND hwnd) {
    DWORD pid = 0u;
    if (!hwnd) return false;
    (void)GetWindowThreadProcessId(hwnd, &pid);
    return pid != 0u && pid == GetCurrentProcessId();
}

uint64_t switchblade_mac_attach_panel(uint64_t host, uint64_t corner_radius_q4, uint64_t start_hidden) {
    (void)corner_radius_q4;
    if (host != 0u) {
        g_active_host = host;
        capture_init();
        // A visible launch is already on screen; a hidden one schedules its check from
        // on_set_visible (the Windows show_after_attach path opens the shell hidden first).
        HWND hwnd = ui_win_hwnd_for_host(host);
        if ((start_hidden & 1u) == 0u && hwnd && IsWindowVisible(hwnd)) schedule_focus_check(host);
        switchblade_win_preview_set_panel(ui_win_hwnd_for_host(host));
    }
    return 1u;
}

uint64_t switchblade_mac_on_set_visible(uint64_t host, uint64_t visible) {
    if (host != 0u) {
        if (visible != 0u) {
            g_active_host = host;
            HWND hwnd = ui_win_hwnd_for_host(host);
            if (hwnd) {
                // Capture before the Win32 show activates: this is the window the user summoned
                // the panel over, and the only foreign window the key retry may activate over.
                // A show over an already visible panel has no fresh summon target, so never retry.
                if (!IsWindowVisible(hwnd)) {
                    g_show_foreground = GetForegroundWindow();
                    center_panel_on_active_monitor(hwnd, g_show_foreground);
                } else if (GetForegroundWindow() != hwnd) {
                    g_show_foreground = NULL;
                }
                g_show_tick_ms = GetTickCount64();
                switchblade_win_capture_target(hwnd);
                schedule_focus_check(host);
            }
        } else if (g_active_host == host) {
            HWND prev = g_show_foreground;
            HWND hwnd = ui_win_hwnd_for_host(host);
            g_show_foreground = NULL;
            g_show_tick_ms = 0u;
            switchblade_win_preview_close();
            switchblade_win_camera_shutdown(host);
            HWND cur_fg = GetForegroundWindow();
            if (prev && IsWindow(prev) && !window_is_ours(prev) &&
                (cur_fg == NULL || cur_fg == hwnd || window_is_ours(cur_fg))) {
                (void)SetForegroundWindow(prev);
            }
        }
    }
    return 1u;
}

// Switchblade's panel width is constant in logical points; the host only resizes the height.
#define SB_PANEL_W_PT 750u

uint64_t switchblade_mac_set_panel_height(uint64_t host, uint64_t h_pt, uint64_t sync_tx) {
    (void)sync_tx;
    if (h_pt < 56u) h_pt = 56u;
    if (h_pt > 460u) h_pt = 460u;
    blood_ui_set_logical_size(host, SB_PANEL_W_PT, (uint32_t)h_pt);
    return 1u;
}

uint64_t switchblade_mac_detach_panel(uint64_t host) {
    switchblade_win_camera_shutdown(host);
    switchblade_win_preview_destroy();
    switchblade_confetti_shutdown(host);
    switchblade_win_http_shutdown(host);
    if (g_active_host == host) {
        capture_reset();
        switchblade_win_capture_target(NULL);
        g_active_host = 0u;
        g_show_foreground = NULL;
    }
    return 1u;
}

uint64_t switchblade_mac_should_suppress_blur(uint64_t host) {
    if (host == 0u || host != g_active_host || g_show_tick_ms == 0u) return 0u;
    ULONGLONG now = GetTickCount64();
    return (now >= g_show_tick_ms && (now - g_show_tick_ms) < 180u) ? 1u : 0u;
}

// Retry key once for a shown panel, like makeKeyAndOrderFront: on macOS. Win32 cannot take key
// without the foreground, so only activate while the foreground is still the window the panel was
// summoned over (or one of our own windows): a user who moved to an unrelated app between the show
// and this check keeps it, and the panel's own blur handling dismisses instead.
uint64_t switchblade_mac_reassert_panel_key(uint64_t host) {
    if (host == 0u) return 0u;
    HWND hwnd = ui_win_hwnd_for_host(host);
    if (!hwnd || !IsWindowVisible(hwnd)) return 0u;
    HWND fg = GetForegroundWindow();
    if (fg == hwnd) return 1u;
    if (fg != NULL && fg != g_show_foreground && !window_is_ours(fg)) return 0u;
    (void)SetForegroundWindow(hwnd);
    if (GetForegroundWindow() == hwnd) return 1u;
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, NULL) : 0u;
    DWORD self_tid = GetCurrentThreadId();
    if (fg_tid != 0u && fg_tid != self_tid && AttachThreadInput(self_tid, fg_tid, TRUE)) {
        (void)SetForegroundWindow(hwnd);
        (void)AttachThreadInput(self_tid, fg_tid, FALSE);
    }
    return GetForegroundWindow() == hwnd ? 1u : 0u;
}

// Client-area drag for the header/footer bands: hand the current left-button press to the
// DefWindowProc caption move loop, which owns snapping, DPI and the modal mouse handling.
uint64_t switchblade_mac_start_drag(uint64_t host) {
    if (host == 0u) return 0u;
    HWND hwnd = ui_win_hwnd_for_host(host);
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return 0u;
    if ((GetKeyState(VK_LBUTTON) & 0x8000) == 0) return 0u;
    POINT pt;
    if (!GetCursorPos(&pt)) return 0u;
    if (GetCapture() == hwnd) ReleaseCapture();
    (void)SendMessageW(hwnd, WM_NCLBUTTONDOWN, (WPARAM)HTCAPTION, MAKELPARAM(pt.x, pt.y));
    return 1u;
}

uint64_t switchblade_mac_headless_step(uint64_t host) {
    if (!capture.argv || !host || host != g_active_host) return 0;
    if (*capture.query) return capture_char(host, &capture.query);
    if (capture.downs > 0) {
        capture.downs--;
        return blood_ui_post_event(host, SWITCHBLADE_EV_KEY, 0, UI_KEY_DOWN, 125);
    }
    if (capture.pin) {
        capture.pin = false;
        return blood_ui_post_event(host, SWITCHBLADE_EV_KEY, UI_MOD_CMD, 'p', 35);
    }
    if (capture.actions) {
        capture.actions = false;
        return blood_ui_post_event(host, SWITCHBLADE_EV_KEY, UI_MOD_CMD, 'k', 40);
    }
    if (*capture.filter) return capture_char(host, &capture.filter);
    if (capture.elapsed < capture.ticks) {
        int tick = capture.elapsed++ < 2 ? SWITCHBLADE_TICK_ANIMATION : 0;
        return blood_ui_post_event(host, SWITCHBLADE_EV_TICK, 0, tick, 0);
    }
    return blood_ui_post_event(host, SWITCHBLADE_EV_QUIT, 0, 0, 0);
}

uint64_t switchblade_mac_sync_frame(uint64_t host) {
    return switchblade_win_camera_sync(host);
}

uint64_t switchblade_mac_set_glass_knobs(uint64_t host, const SwitchbladeGlassKnobs *knobs, uint64_t count) {
    if (!knobs || count < 1u) return 0u;
    g_last_knobs = knobs[0];
    g_knobs_host = host;
    uint32_t rgb = g_last_knobs.fill_rgb;
    if (rgb != 0u) {
        uint32_t r = (rgb >> 16) & 0xFFu, g = (rgb >> 8) & 0xFFu, b = rgb & 0xFFu;
        uint32_t luma = (r * 2126u + g * 7152u + b * 722u) / 10000u;
        (void)blood_ui_set_theme(host, luma >= 140u ? 1u : 0u);
    }
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (!hwnd) return 1u;
    // Auto (0) uses transparent DComp (DWMSBT_NONE) so the 22 pt continuous-corner squircle
    // floats cleanly without DWM's 8 px corner box; explicit Mica/Acrylic/Tabbed opts into DWM.
    uint32_t mode = (g_last_knobs.preset_id >> 14) & 7u;
    int backdrop = DWMSBT_NONE;
    switch (mode) {
        case 0u: backdrop = DWMSBT_NONE; break;
        case 1u: backdrop = DWMSBT_MAINWINDOW; break;
        case 2u: backdrop = DWMSBT_TRANSIENTWINDOW; break;
        case 3u: backdrop = DWMSBT_TABBEDWINDOW; break;
        case 4u: backdrop = DWMSBT_NONE; break;
        default: return 1u;
    }
    int corner = (backdrop == DWMSBT_NONE) ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    COLORREF no_border = (COLORREF)DWMWA_COLOR_NONE;
    (void)DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    (void)DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &no_border, sizeof(no_border));
    MARGINS m = (backdrop == DWMSBT_NONE) ? (MARGINS){ 0, 0, 0, 0 } : (MARGINS){ -1, -1, -1, -1 };
    (void)DwmExtendFrameIntoClientArea(hwnd, &m);
    return SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop))) ? 1u : 0u;
}

uint64_t switchblade_mac_read_glass_knobs(uint64_t host, SwitchbladeGlassKnobs *knobs, uint64_t count) {
    if (!knobs || count < 1u || g_knobs_host != host) return 0u;
    knobs[0] = g_last_knobs;
    return 1u;
}

uint64_t switchblade_mac_toggle_knobs(uint64_t host, uint64_t mode) {
    (void)host;
    (void)mode;
    return 0u;
}

float switchblade_mac_measure_text_active(const uint8_t *text, uint64_t text_len, float size_pt, uint64_t weight) {
    if (g_active_host == 0u || !text) return 0.0f;
    return blood_ui_measure_text(g_active_host, text, text_len, size_pt, weight, NULL, 0u);
}

uint64_t switchblade_mac_hot_request(uint64_t id, const uint8_t *path, uint64_t path_len) {
    (void)id;
    (void)path;
    (void)path_len;
    return 0u;
}
