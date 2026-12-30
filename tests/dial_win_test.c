#include <windows.h>
#include <assert.h>

static uintptr_t current_foreground = 0x1234u;
static HWND fake_foreground(void) { return (HWND)current_foreground; }
static HMONITOR fake_monitor(POINT pt, DWORD flags) {
    (void)pt;
    assert(flags == MONITOR_DEFAULTTONEAREST);
    return (HMONITOR)(uintptr_t)1u;
}
static BOOL fake_monitor_info(HMONITOR monitor, LPMONITORINFO info) {
    assert(monitor && info->cbSize == sizeof(*info));
    info->rcWork = (RECT){ 0, 0, 1920, 1080 };
    return TRUE;
}
static LRESULT fake_next(HHOOK hook, int code, WPARAM msg, LPARAM data) {
    (void)hook; (void)code; (void)msg; (void)data;
    return 7;
}

#define GetForegroundWindow fake_foreground
#define MonitorFromPoint fake_monitor
#define GetMonitorInfoW fake_monitor_info
#define CallNextHookEx fake_next
#include "../libs/switchblade_host/win/dial_win.c"

static HostEvent events[8];
static size_t count;
static bool queue_full;

void *ui_win_hwnd_for_host(uint64_t host) { (void)host; return NULL; }
float blood_ui_ui_scale(uint64_t host) { (void)host; return 1.0f; }
float switchblade_win_panel_monitor_scale(HMONITOR monitor, float fallback) {
    (void)fallback;
    assert(monitor);
    return 2.0f;
}
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    assert(host == 5u && kind == SWITCHBLADE_EV_MENU && mods > 0u);
    if (queue_full) return 0u;
    assert(count < sizeof(events) / sizeof(events[0]));
    events[count++] = (HostEvent){ .kind = (uint32_t)kind, .mods = (uint32_t)mods, .a = (int32_t)a, .b = (int32_t)b };
    return 1u;
}

int main(void) {
    dial.host = 5u;
    dial.button = SWITCHBLADE_DIAL_BUTTON_FORWARD;
    dial.ui_scale = 1.0f;
    MSLLHOOKSTRUCT mouse = { .pt = { 800, 500 } };
    LPARAM data = (LPARAM)&mouse;
    assert(dial_hook_proc(HC_ACTION, WM_MBUTTONDOWN, data) == 7);
    mouse.mouseData = (DWORD)XBUTTON1 << 16;
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONDOWN, data) == 7);
    mouse.mouseData = (DWORD)XBUTTON2 << 16;
    mouse.flags = LLMHF_INJECTED;
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONDOWN, data) == 7 && count == 0);
    mouse.flags = 0;
    assert(dial_hook_proc(-1, WM_XBUTTONDOWN, data) == 7);
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONDOWN, data) == 1);
    assert(count == 1 && events[0].a == SWITCHBLADE_MENU_DIAL_PRESS && events[0].b == 0);

    mouse.pt = (POINT){ 818, 480 };
    assert(dial_hook_proc(HC_ACTION, WM_MOUSEMOVE, data) == 7);
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONUP, data) == 1);
    assert(count == 3 && events[1].a == SWITCHBLADE_MENU_DIAL_MOVE && events[2].a == SWITCHBLADE_MENU_DIAL_RELEASE);
    assert(events[0].mods == events[1].mods && events[1].mods == events[2].mods);
    assert(events[2].b == sb_dial_pack(9, -10));
    SbDialFrame frame;
    float dpi;
    HWND foreground;
    assert(switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground));
    assert(dpi == 2.0f && foreground == fake_foreground());

    switchblade_win_dial_finish(5u);
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONDOWN, data) == 1);
    switchblade_win_dial_cancel(5u);
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONUP, data) == 1);
    assert(count == 5 && events[4].a == SWITCHBLADE_MENU_DIAL_CANCEL);
    assert(events[3].mods == events[4].mods && events[3].mods != events[0].mods);

    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONDOWN, data) == 1);
    current_foreground = 0x4321u;
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONUP, data) == 1);
    assert(count == 7 && events[6].a == SWITCHBLADE_MENU_DIAL_CANCEL);

    queue_full = true;
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONDOWN, data) == 7);
    assert(dial_hook_proc(HC_ACTION, WM_XBUTTONUP, data) == 7);
    assert(!switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground));
    return 0;
}
