// Compile with clang -std=c23 -Ilibs/switchblade_host/mac tests/keys_win.c -luser32 -o .build/keys_test.exe
// Run the hook state machine directly. No hook is installed and no real input is read or sent.
#define WIN32_LEAN_AND_MEAN 1
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
static UINT held, taps;
static SHORT fake_state(int vk) { (void)vk; return 0; }
static UINT fake_send(UINT count, INPUT *in, int size) {
    assert(count == 1 && size == sizeof(INPUT));
    if (in->ki.wVk == VK_ESCAPE && !(in->ki.dwFlags & KEYEVENTF_KEYUP)) taps++;
    if (in->ki.dwFlags & KEYEVENTF_KEYUP) { assert(held); held--; }
    else held++;
    return 1;
}
static LRESULT fake_next(HHOOK h, int code, WPARAM wp, LPARAM lp) {
    (void)h; (void)code; (void)wp; (void)lp;
    return 0;
}
#define SendInput fake_send
#define GetAsyncKeyState fake_state
#define CallNextHookEx fake_next
#include "../libs/switchblade_host/win/keys_win.c"

static int64_t last;
uint64_t blood_ui_post_event(uint64_t h, uint64_t k, uint64_t m, int64_t a, int64_t b) {
    (void)h; (void)k; (void)m; (void)b;
    last = a;
    return 1;
}

static LRESULT press(WORD key, WPARAM event, DWORD flags) {
    KBDLLHOOKSTRUCT k = { .vkCode = key, .flags = flags };
    return hk_proc(HC_ACTION, event, (LPARAM)&k);
}

int main(void) {
    g_hk_host = 1;
    g_hk_hyper_on = true;
    g_hk_hyper_quick = SB_HK_QUICK_ESCAPE;
    assert(!press(VK_CAPITAL, WM_KEYDOWN, LLKHF_INJECTED) && held == 0);
    assert(press(VK_CAPITAL, WM_KEYDOWN, 0) && held == 3);
    assert(!press('T', WM_KEYDOWN, 0) && held == 3);
    assert(press(VK_CAPITAL, WM_KEYDOWN, 0) && held == 3);
    assert(press(VK_CAPITAL, WM_KEYUP, 0) && held == 0 && taps == 0);
    assert(press(VK_CAPITAL, WM_KEYDOWN, 0));
    assert(press(VK_CAPITAL, WM_KEYUP, 0) && taps == 1 && held == 0);
    assert(!press(VK_TAB, WM_SYSKEYDOWN, LLKHF_ALTDOWN));
    g_hk_cmd_tab_on = true;
    assert(press(VK_TAB, WM_SYSKEYDOWN, LLKHF_ALTDOWN) && last == SWITCHBLADE_MENU_CMD_TAB_NEXT);
    assert(!press(VK_LMENU, WM_SYSKEYUP, 0) && last == SWITCHBLADE_MENU_CMD_TAB_COMMIT);
    puts("PASS: Hyperkey chords, repeat, tap, injected input and Alt+Tab opt-in");
}
