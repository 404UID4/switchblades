#include "dial_win.h"
#include "../../ui/ui_host_abi.h"

extern void *ui_win_hwnd_for_host(uint64_t host);

// The low-level hook uses its own message pump so a slow present can't stall system input.
// Press, movement and release carry one snapshot of the monitor and UI scale.
static SRWLOCK dial_lock = SRWLOCK_INIT;
static struct {
    uint64_t host;
    uint32_t button;
    float ui_scale;
    float dpi_scale;
    HWND panel;
    HWND foreground;
    SbDialGesture gesture;
    HHOOK hook;
    HANDLE thread, ready, stop;
} dial;

static uint32_t dial_message_button(WPARAM msg, DWORD data) {
    if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) return SWITCHBLADE_DIAL_BUTTON_MIDDLE;
    if (msg != WM_XBUTTONDOWN && msg != WM_XBUTTONUP) return 0;
    switch (HIWORD(data)) {
    case XBUTTON1: return SWITCHBLADE_DIAL_BUTTON_BACK;
    case XBUTTON2: return SWITCHBLADE_DIAL_BUTTON_FORWARD;
    default: return 0;
    }
}

bool switchblade_win_dial_frame_at(POINT point, float dpi_fallback, float ui_scale,
                                  SbDialFrame *frame, float *dpi_scale) {
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
    *dpi_scale = switchblade_win_panel_monitor_scale(monitor, dpi_fallback);
    RECT work = info.rcWork;
    *frame = sb_dial_frame(point.x, point.y, work.left, work.top, work.right, work.bottom,
                           (double)*dpi_scale * ui_scale);
    return true;
}

static bool dial_post_locked(int32_t code, int32_t offset) {
    return blood_ui_post_event(dial.host, SWITCHBLADE_EV_MENU, dial.gesture.serial, code, offset) != 0u;
}

static void dial_cancel_locked(void) {
    if (!dial.gesture.pending) return;
    sb_dial_finish(&dial.gesture);
    (void)dial_post_locked(SWITCHBLADE_MENU_DIAL_CANCEL, 0);
}

static bool dial_mouse_locked(WPARAM msg, const MSLLHOOKSTRUCT *mouse) {
    SbDialGesture *g = &dial.gesture;
    uint32_t button = dial_message_button(msg, mouse->mouseData);
    POINT point = mouse->pt;
    if (msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN) {
        if (button && button == g->held_button) return true;
        if (!button || button != dial.button || g->held_button || g->pending) return false;
        SbDialFrame frame;
        if (!switchblade_win_dial_frame_at(point, 1.0f, dial.ui_scale, &frame, &dial.dpi_scale)) return false;
        dial.foreground = GetForegroundWindow();
        sb_dial_press(g, button, frame);
        if (dial_post_locked(SWITCHBLADE_MENU_DIAL_PRESS, sb_dial_offset(frame, point.x, point.y))) return true;
        g->held_button = 0;
        sb_dial_finish(g);
    } else if ((msg == WM_MBUTTONUP || msg == WM_XBUTTONUP) && button && button == g->held_button) {
        g->held_button = 0;
        if (g->tracking) {
            g->tracking = false;
            HWND foreground = GetForegroundWindow();
            if ((foreground != dial.foreground && foreground != dial.panel) ||
                !dial_post_locked(SWITCHBLADE_MENU_DIAL_RELEASE, sb_dial_offset(g->frame, point.x, point.y))) {
                dial_cancel_locked();
            }
        }
        return true;
    } else if (msg == WM_MOUSEMOVE && sb_dial_move_due(g, GetTickCount64() * 1000000uLL)) {
        (void)dial_post_locked(SWITCHBLADE_MENU_DIAL_MOVE, sb_dial_offset(g->frame, point.x, point.y));
    }
    return false;
}

static LRESULT CALLBACK dial_hook_proc(int code, WPARAM msg, LPARAM data) {
    const MSLLHOOKSTRUCT *mouse = (const MSLLHOOKSTRUCT *)data;
    if (code == HC_ACTION && mouse && (mouse->flags & LLMHF_INJECTED) == 0u) {
        AcquireSRWLockExclusive(&dial_lock);
        bool swallow = dial.host && dial_mouse_locked(msg, mouse);
        ReleaseSRWLockExclusive(&dial_lock);
        if (swallow) return 1;
    }
    return CallNextHookEx(NULL, code, msg, data);
}

static void CALLBACK dial_on_desktop_switch(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                            LONG object, LONG child, DWORD thread, DWORD when) {
    (void)hook; (void)event; (void)hwnd; (void)object; (void)child; (void)thread; (void)when;
    AcquireSRWLockExclusive(&dial_lock);
    dial_cancel_locked();
    dial.gesture.held_button = 0;
    ReleaseSRWLockExclusive(&dial_lock);
}

static DWORD WINAPI dial_run(void *arg) {
    (void)arg;
    MSG msg;
    (void)PeekMessageW(&msg, NULL, 0u, 0u, PM_NOREMOVE);
    dial.hook = SetWindowsHookExW(WH_MOUSE_LL, dial_hook_proc, GetModuleHandleW(NULL), 0u);
    (void)SetEvent(dial.ready);
    if (!dial.hook) return 0;
    HWINEVENTHOOK desktop = SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH,
                                           NULL, dial_on_desktop_switch, 0u, 0u, WINEVENT_OUTOFCONTEXT);
    for (;;) {
        DWORD wait = MsgWaitForMultipleObjects(1u, &dial.stop, FALSE, INFINITE, QS_ALLINPUT);
        if (wait != WAIT_OBJECT_0 + 1u) break;
        while (PeekMessageW(&msg, NULL, 0u, 0u, PM_REMOVE)) {
            (void)TranslateMessage(&msg);
            (void)DispatchMessageW(&msg);
        }
    }
    if (desktop) (void)UnhookWinEvent(desktop);
    (void)UnhookWindowsHookEx(dial.hook);
    return 0;
}

static void dial_stop(void) {
    AcquireSRWLockExclusive(&dial_lock);
    dial_cancel_locked();
    dial.host = 0;
    dial.button = 0;
    dial.panel = NULL;
    dial.gesture.held_button = 0;
    ReleaseSRWLockExclusive(&dial_lock);
    if (dial.thread) {
        (void)SetEvent(dial.stop);
        (void)WaitForSingleObject(dial.thread, INFINITE);
        CloseHandle(dial.thread);
    }
    if (dial.ready) CloseHandle(dial.ready);
    if (dial.stop) CloseHandle(dial.stop);
    dial.thread = dial.ready = dial.stop = NULL;
    dial.hook = NULL;
}

uint64_t switchblade_mac_dial_bind(uint64_t host, uint64_t button) {
    if (!host || button > SWITCHBLADE_DIAL_BUTTON_FORWARD) return 0u;
    if (button == SWITCHBLADE_DIAL_BUTTON_OFF) {
        if (dial.host == host) dial_stop();
        return 1u;
    }
    HWND hwnd = ui_win_hwnd_for_host(host);
    if (!hwnd || GetWindowThreadProcessId(hwnd, NULL) != GetCurrentThreadId() ||
        (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) == 0) return 0u;
    float scale = blood_ui_ui_scale(host);
    if (dial.host != host) dial_stop();
    AcquireSRWLockExclusive(&dial_lock);
    if (dial.button != button) dial_cancel_locked();
    dial.host = host;
    dial.button = (uint32_t)button;
    dial.panel = hwnd;
    dial.ui_scale = scale;
    ReleaseSRWLockExclusive(&dial_lock);
    if (dial.thread) return 1u;

    // Resolve the DPI API on the UI thread before the first low-level callback.
    (void)switchblade_win_panel_monitor_scale(NULL, 1.0f);
    dial.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    dial.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (dial.ready && dial.stop) dial.thread = CreateThread(NULL, 0, dial_run, NULL, 0, NULL);
    if (dial.thread && WaitForSingleObject(dial.ready, INFINITE) == WAIT_OBJECT_0 && dial.hook) {
        CloseHandle(dial.ready);
        dial.ready = NULL;
        return 1u;
    }
    dial_stop();
    return 0u;
}

void switchblade_win_dial_ui_scale(uint64_t host, float scale) {
    if (!dial.thread) return;
    AcquireSRWLockExclusive(&dial_lock);
    if (dial.host == host) dial.ui_scale = scale;
    ReleaseSRWLockExclusive(&dial_lock);
}

void switchblade_win_dial_cancel(uint64_t host) {
    AcquireSRWLockExclusive(&dial_lock);
    if (dial.host == host) dial_cancel_locked();
    ReleaseSRWLockExclusive(&dial_lock);
}

void switchblade_win_dial_finish(uint64_t host) {
    AcquireSRWLockExclusive(&dial_lock);
    if (dial.host == host) sb_dial_finish(&dial.gesture);
    ReleaseSRWLockExclusive(&dial_lock);
}

bool switchblade_win_dial_press_frame(uint64_t host, SbDialFrame *frame,
                                     float *dpi_scale, HWND *foreground) {
    AcquireSRWLockShared(&dial_lock);
    bool pending = dial.host == host && dial.gesture.pending;
    if (pending) {
        *frame = dial.gesture.frame;
        *dpi_scale = dial.dpi_scale;
        *foreground = dial.foreground;
    }
    ReleaseSRWLockShared(&dial_lock);
    return pending;
}
