#include <windows.h>
#include <assert.h>

static uintptr_t current_foreground = 0x1234u;
static bool panel_visible, swapped_buttons;
static int held_key;
static HWND fake_foreground(void) { return (HWND)current_foreground; }
static BOOL fake_visible(HWND window) { return window && panel_visible; }
static int fake_system_metrics(int metric) { return metric == SM_SWAPBUTTON && swapped_buttons; }
static SHORT fake_key_state(int key) { return key == held_key ? (SHORT)0x8000 : 0; }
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
#define IsWindowVisible fake_visible
#define GetSystemMetrics fake_system_metrics
#define GetAsyncKeyState fake_key_state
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

static void test_dedicated_button(void) {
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
    assert(switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground) == SB_WIN_DIAL_PRESS_READY);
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
    assert(switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground) == SB_WIN_DIAL_NO_PRESS);
}

static void raw_mouse(USHORT buttons, LONG dx, HANDLE device, POINT point) {
    RAWINPUT input = { .header = { .dwType = RIM_TYPEMOUSE, .hDevice = device },
                       .data.mouse = { .usButtonFlags = buttons, .lLastX = dx } };
    dial_raw_mouse_locked(&input, point);
}

static void test_left_hold(void) {
    dial.button = SWITCHBLADE_DIAL_BUTTON_LEFT_HOLD;
    dial.panel = (HWND)(uintptr_t)0x8765u;
    queue_full = false;
    count = 0;
    const HANDLE mouse = (HANDLE)(uintptr_t)1u;
    POINT start = { 800, 500 };
    POINT moved = { 818, 480 };
    MSLLHOOKSTRUCT hook_mouse = { .pt = start };
    assert(dial_hook_proc(HC_ACTION, WM_LBUTTONDOWN, (LPARAM)&hook_mouse) == 7);
    assert(dial_hook_proc(HC_ACTION, WM_LBUTTONUP, (LPARAM)&hook_mouse) == 7);
    panel_visible = true;
    raw_mouse(RI_MOUSE_LEFT_BUTTON_DOWN, 0, mouse, start);
    panel_visible = false;
    held_key = VK_SHIFT;
    raw_mouse(RI_MOUSE_LEFT_BUTTON_DOWN, 0, mouse, start);
    held_key = VK_RBUTTON;
    raw_mouse(RI_MOUSE_LEFT_BUTTON_DOWN, 0, mouse, start);
    held_key = 0;
    assert(count == 0);

    raw_mouse(RI_MOUSE_LEFT_BUTTON_DOWN, 0, mouse, start);
    current_foreground = 0x2345u;
    raw_mouse(0, 18, mouse, moved);
    raw_mouse(RI_MOUSE_LEFT_BUTTON_UP, 0, (HANDLE)(uintptr_t)2u, moved);
    assert(count == 2);
    raw_mouse(RI_MOUSE_LEFT_BUTTON_UP, 0, mouse, moved);
    assert(count == 3 && events[0].a == SWITCHBLADE_MENU_DIAL_PRESS && events[0].b == 0);
    assert(events[1].a == SWITCHBLADE_MENU_DIAL_MOVE && events[2].a == SWITCHBLADE_MENU_DIAL_RELEASE);
    assert(events[0].mods == events[1].mods && events[1].mods == events[2].mods);
    assert(events[2].b == sb_dial_pack(9, -10));
    switchblade_win_dial_finish(5u);

    swapped_buttons = true;
    raw_mouse(RI_MOUSE_LEFT_BUTTON_DOWN, 0, mouse, start);
    assert(count == 3);
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_DOWN, 0, mouse, start);
    current_foreground = 0x3456u;
    SbDialFrame frame;
    float dpi;
    HWND foreground;
    held_key = VK_RBUTTON;
    assert(switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground) == SB_WIN_DIAL_PRESS_READY);
    assert(dpi == 2.0f && foreground == fake_foreground());
    current_foreground = (uintptr_t)dial.panel;
    held_key = 0;
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_UP, 0, mouse, start);
    assert(count == 5 && events[4].a == SWITCHBLADE_MENU_DIAL_RELEASE && events[4].b == 0);
    switchblade_win_dial_finish(5u);

    raw_mouse(RI_MOUSE_RIGHT_BUTTON_DOWN, 0, mouse, start);
    raw_mouse(RI_MOUSE_MIDDLE_BUTTON_DOWN, 0, mouse, start);
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_UP, 0, mouse, start);
    assert(count == 7 && events[6].a == SWITCHBLADE_MENU_DIAL_CANCEL);
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_DOWN, 0, mouse, start);
    assert(count == 7);
    assert(switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground) == SB_WIN_DIAL_PRESS_CANCELLED);
    switchblade_win_dial_finish(5u);
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_DOWN, 0, mouse, start);
    switchblade_win_dial_finish(5u);
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_UP, 0, mouse, start);
    assert(count == 8 && events[7].a == SWITCHBLADE_MENU_DIAL_PRESS && dial.gesture.held_button == 0);
    assert(switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground) == SB_WIN_DIAL_NO_PRESS);

    count = 0;
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_DOWN, 0, mouse, start);
    assert(switchblade_win_dial_press_frame(5u, &frame, &dpi, &foreground) == SB_WIN_DIAL_PRESS_CANCELLED);
    raw_mouse(RI_MOUSE_RIGHT_BUTTON_UP, 0, mouse, start);
    assert(count == 2 && events[1].a == SWITCHBLADE_MENU_DIAL_CANCEL);
    switchblade_win_dial_finish(5u);
}

int main(void) {
    test_dedicated_button();
    test_left_hold();
    return 0;
}
