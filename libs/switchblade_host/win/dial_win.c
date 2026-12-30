#include "dial_win.h"
#include <hidusage.h>
#include "../../ui/ui_host_abi.h"

extern void *ui_win_hwnd_for_host(uint64_t host);

// Dedicated buttons use a low-level hook on a separate message pump. Left Hold
// observes Raw Input on that pump without taking part in system mouse dispatch.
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
    HANDLE raw_mouse;
    USHORT raw_primary_up;
    bool left_cancelled;
    bool listening;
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

static void dial_finish_locked(void) {
    if (dial.gesture.held_button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) dial.gesture.held_button = 0;
    dial.left_cancelled = false;
    sb_dial_finish(&dial.gesture);
}

static void dial_cancel_locked(void) {
    if (!dial.gesture.pending || dial.left_cancelled) return;
    if (dial.button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) {
        // Keep the frame reserved until the UI acknowledges this cancellation.
        dial.left_cancelled = true;
        dial.gesture.held_button = 0;
        dial.gesture.tracking = false;
    } else {
        dial_finish_locked();
    }
    (void)dial_post_locked(SWITCHBLADE_MENU_DIAL_CANCEL, 0);
}

static bool dial_begin_locked(POINT point, uint32_t button) {
    SbDialFrame frame;
    if (!switchblade_win_dial_frame_at(point, 1.0f, dial.ui_scale, &frame, &dial.dpi_scale)) return false;
    dial.foreground = button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD ? NULL : GetForegroundWindow();
    sb_dial_press(&dial.gesture, button, frame);
    if (dial_post_locked(SWITCHBLADE_MENU_DIAL_PRESS, sb_dial_offset(frame, point.x, point.y))) return true;
    dial.gesture.held_button = 0;
    sb_dial_finish(&dial.gesture);
    return false;
}

static void dial_release_locked(POINT point) {
    SbDialGesture *g = &dial.gesture;
    bool left = g->held_button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
    g->held_button = 0;
    if (!g->tracking) return;
    g->tracking = false;
    HWND foreground = GetForegroundWindow();
    if (((!left || dial.foreground) && foreground != dial.foreground && foreground != dial.panel) ||
        !dial_post_locked(SWITCHBLADE_MENU_DIAL_RELEASE, sb_dial_offset(g->frame, point.x, point.y))) {
        dial_cancel_locked();
    }
}

static bool dial_key_down(int key) {
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

static bool dial_modified(void) {
    return dial_key_down(VK_SHIFT) || dial_key_down(VK_CONTROL) || dial_key_down(VK_MENU) ||
           dial_key_down(VK_LWIN) || dial_key_down(VK_RWIN);
}

static void dial_move_locked(POINT point) {
    if (!sb_dial_move_due(&dial.gesture, GetTickCount64() * 1000000uLL)) return;
    if (dial.gesture.held_button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD && dial_modified()) {
        dial_cancel_locked();
    } else {
        (void)dial_post_locked(SWITCHBLADE_MENU_DIAL_MOVE, sb_dial_offset(dial.gesture.frame, point.x, point.y));
    }
}

static bool dial_mouse_locked(WPARAM msg, const MSLLHOOKSTRUCT *mouse) {
    SbDialGesture *g = &dial.gesture;
    uint32_t button = dial_message_button(msg, mouse->mouseData);
    POINT point = mouse->pt;
    if (msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN) {
        if (button && button == g->held_button) return true;
        if (!button || button != dial.button || g->held_button || g->pending) return false;
        return dial_begin_locked(point, button);
    } else if ((msg == WM_MBUTTONUP || msg == WM_XBUTTONUP) && button && button == g->held_button) {
        dial_release_locked(point);
        return true;
    } else if (msg == WM_MOUSEMOVE) {
        dial_move_locked(point);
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

static bool dial_primary_chord(bool swapped) {
    return dial_modified() || dial_key_down(swapped ? VK_LBUTTON : VK_RBUTTON) || dial_key_down(VK_MBUTTON) ||
           dial_key_down(VK_XBUTTON1) || dial_key_down(VK_XBUTTON2);
}

static bool dial_primary_held_locked(void) {
    bool swapped = dial.raw_primary_up == RI_MOUSE_RIGHT_BUTTON_UP;
    return dial.gesture.tracking && dial_key_down(swapped ? VK_RBUTTON : VK_LBUTTON) && !dial_primary_chord(swapped);
}

static void dial_raw_mouse_locked(const RAWINPUT *input, POINT point) {
    if (dial.button != SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) return;
    const RAWMOUSE *mouse = &input->data.mouse;
    const USHORT down_mask = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN |
                             RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN;
    USHORT buttons = mouse->usButtonFlags;
    SbDialGesture *g = &dial.gesture;
    if (g->held_button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) {
        if (buttons & down_mask) {
            dial_cancel_locked();
        } else if ((buttons & dial.raw_primary_up) && input->header.hDevice == dial.raw_mouse) {
            if (dial_modified()) dial_cancel_locked();
            else dial_release_locked(point);
        } else if (mouse->lLastX || mouse->lLastY || (mouse->usFlags & MOUSE_MOVE_ABSOLUTE)) {
            dial_move_locked(point);
        }
        return;
    }
    if (!(buttons & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN)) || g->pending ||
        IsWindowVisible(dial.panel)) return;

    bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    USHORT primary_down = swapped ? RI_MOUSE_RIGHT_BUTTON_DOWN : RI_MOUSE_LEFT_BUTTON_DOWN;
    if ((buttons & down_mask) != primary_down || dial_primary_chord(swapped)) return;
    if (dial_begin_locked(point, SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD)) {
        dial.raw_mouse = input->header.hDevice;
        dial.raw_primary_up = swapped ? RI_MOUSE_RIGHT_BUTTON_UP : RI_MOUSE_LEFT_BUTTON_UP;
        if (buttons & dial.raw_primary_up) dial_release_locked(point);
    }
}

static bool dial_register_raw(HWND window, DWORD flags) {
    RAWINPUTDEVICE mouse = { HID_USAGE_PAGE_GENERIC, HID_USAGE_GENERIC_MOUSE, flags, window };
    return RegisterRawInputDevices(&mouse, 1u, sizeof(mouse)) != FALSE;
}

static HWND dial_open_raw(void) {
    HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
                                  HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
    if (!window) return NULL;
    if (dial_register_raw(window, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY)) return window;
    (void)DestroyWindow(window);
    return NULL;
}

static void dial_on_raw_message(const MSG *message) {
    if (message->message == WM_INPUT) {
        RAWINPUT input;
        UINT size = sizeof(input);
        if (GetRawInputData((HRAWINPUT)message->lParam, RID_INPUT, &input, &size, sizeof(input.header)) != sizeof(input) ||
            input.header.dwType != RIM_TYPEMOUSE) return;
        AcquireSRWLockExclusive(&dial_lock);
        dial_raw_mouse_locked(&input, message->pt);
        ReleaseSRWLockExclusive(&dial_lock);
    } else if (message->message == WM_INPUT_DEVICE_CHANGE && message->wParam == GIDC_REMOVAL) {
        AcquireSRWLockExclusive(&dial_lock);
        if (dial.gesture.held_button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD &&
            (HANDLE)message->lParam == dial.raw_mouse) dial_cancel_locked();
        ReleaseSRWLockExclusive(&dial_lock);
    }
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
    HWND raw = NULL;
    HHOOK hook = NULL;
    if (dial.button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) {
        raw = dial_open_raw();
    } else {
        hook = SetWindowsHookExW(WH_MOUSE_LL, dial_hook_proc, GetModuleHandleW(NULL), 0u);
    }
    dial.listening = raw || hook;
    (void)SetEvent(dial.ready);
    if (!dial.listening) return 0;
    HWINEVENTHOOK desktop = SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH,
                                           NULL, dial_on_desktop_switch, 0u, 0u, WINEVENT_OUTOFCONTEXT);
    for (;;) {
        DWORD wait = MsgWaitForMultipleObjects(1u, &dial.stop, FALSE, INFINITE, QS_ALLINPUT);
        if (wait != WAIT_OBJECT_0 + 1u) break;
        while (PeekMessageW(&msg, NULL, 0u, 0u, PM_REMOVE)) {
            if (raw && msg.hwnd == raw) {
                dial_on_raw_message(&msg);
                (void)DefWindowProcW(raw, msg.message, msg.wParam, msg.lParam);
            } else {
                (void)TranslateMessage(&msg);
                (void)DispatchMessageW(&msg);
            }
        }
    }
    if (desktop) (void)UnhookWinEvent(desktop);
    if (hook) (void)UnhookWindowsHookEx(hook);
    if (raw) {
        (void)dial_register_raw(NULL, RIDEV_REMOVE);
        (void)DestroyWindow(raw);
    }
    return 0;
}

static void dial_stop(void) {
    AcquireSRWLockExclusive(&dial_lock);
    dial_cancel_locked();
    dial_finish_locked();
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
    dial.listening = false;
}

uint64_t switchblade_mac_dial_bind(uint64_t host, uint64_t button) {
    if (!host || button > SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) return 0u;
    if (button == SWITCHBLADE_DIAL_BUTTON_OFF) {
        if (dial.host == host) dial_stop();
        return 1u;
    }
    HWND hwnd = ui_win_hwnd_for_host(host);
    if (!hwnd || GetWindowThreadProcessId(hwnd, NULL) != GetCurrentThreadId() ||
        (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) == 0) return 0u;
    float scale = blood_ui_ui_scale(host);
    if (dial.host != host ||
        (dial.button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD) != (button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD)) dial_stop();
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
    if (dial.thread && WaitForSingleObject(dial.ready, INFINITE) == WAIT_OBJECT_0 && dial.listening) {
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
    if (dial.host == host) dial_finish_locked();
    ReleaseSRWLockExclusive(&dial_lock);
}

SbWinDialPressStatus switchblade_win_dial_press_frame(uint64_t host, SbDialFrame *frame,
                                                      float *dpi_scale, HWND *foreground) {
    AcquireSRWLockExclusive(&dial_lock);
    SbWinDialPressStatus status = SB_WIN_DIAL_NO_PRESS;
    if (dial.host == host && dial.gesture.pending) {
        bool left = dial.button == SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
        if (left && !dial_primary_held_locked()) {
            dial_cancel_locked();
            ReleaseSRWLockExclusive(&dial_lock);
            return SB_WIN_DIAL_PRESS_CANCELLED;
        }
        // An ordinary primary down may focus another app before the hold completes.
        if (left) dial.foreground = GetForegroundWindow();
        *frame = dial.gesture.frame;
        *dpi_scale = dial.dpi_scale;
        *foreground = dial.foreground;
        status = SB_WIN_DIAL_PRESS_READY;
    }
    ReleaseSRWLockExclusive(&dial_lock);
    return status;
}
