// Windows shortcut hooks: Hyperkey and the opt-in Alt+Tab window switcher.
//
// One WH_KEYBOARD_LL hook serves both features and exists only while at least one is on:
// - Hyperkey turns Caps Lock (or Right Ctrl / Right Alt) into Ctrl+Alt+Win (optionally +Shift).
//   Its own key is swallowed; pressing it injects the missing modifiers so the chord
//   reaches the focused app, and releasing the Hyper key lifts them again. A quick tap can send
//   Escape or toggle Caps Lock. Nothing is logged.
// - The app switcher is off by default. When the user turns it on, plain Alt+Tab and Alt+Shift+Tab
//   are swallowed and posted to the Blood loop as SWITCHBLADE_MENU_CMD_TAB_*; Alt release commits,
//   Escape cancels. Ctrl+Alt+Tab and every other shortcut pass through untouched, and the hook is
//   removed entirely when the setting is off again.
//
// Low-level hooks do not see input aimed at higher-integrity (elevated) processes, so both features
// follow the same limitation as other non-elevated Windows shortcut helpers.
#define WIN32_LEAN_AND_MEAN 1
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "switchblade_abi.h"

extern uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b);

#define SB_HK_KEY_OFFSET 4u
#define SB_HK_KEY_MASK 3u
#define SB_HK_QUICK_ESCAPE 1u
#define SB_HK_QUICK_CAPS 2u
#define SB_HK_QUICK_NS 1000000000ull

#define SB_HK_MSG_RESET_HYPER (WM_APP + 21)
#define SB_HK_MSG_RESET_CMD_TAB (WM_APP + 22)

#define SB_HK_MOD_CTRL 1u
#define SB_HK_MOD_ALT 2u
#define SB_HK_MOD_WIN 4u
#define SB_HK_MOD_SHIFT 8u

static SRWLOCK g_hk_lock = SRWLOCK_INIT;
static SRWLOCK g_hk_lifecycle = SRWLOCK_INIT;

static HANDLE g_hk_thread;
static DWORD g_hk_thread_id;
static HANDLE g_hk_ready;
static HHOOK g_hk_hook;
static uint64_t g_hk_host;
static bool g_hk_hyper_on;
static bool g_hk_cmd_tab_on;
static uint32_t g_hk_hyper_shift;
static uint32_t g_hk_hyper_quick;
static uint32_t g_hk_hyper_key;

// Hook-thread-only state. Reset messages let the UI thread clear a held key before stopping.
static bool h_hyper_held;
static bool h_hyper_chorded;
static ULONGLONG h_hyper_down_ms;
static uint32_t h_mods_down;
static bool h_cmd_tab_active;
static bool h_tab_down;

typedef struct {
    bool on;
    bool cmd_tab;
    uint32_t shift;
    uint32_t quick;
    uint32_t key;
    uint64_t host;
} HkConfig;

static HkConfig hk_config(void) {
    HkConfig c;
    AcquireSRWLockShared(&g_hk_lock);
    c.on = g_hk_hyper_on;
    c.cmd_tab = g_hk_cmd_tab_on;
    c.shift = g_hk_hyper_shift;
    c.quick = g_hk_hyper_quick;
    c.key = g_hk_hyper_key;
    c.host = g_hk_host;
    ReleaseSRWLockShared(&g_hk_lock);
    return c;
}

static bool hk_phys_down(WORD vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static void hk_send(WORD vk, bool up) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0u;
    (void)SendInput(1u, &in, sizeof(in));
}

static WORD hk_mod_vk(uint32_t bit) {
    if (bit == SB_HK_MOD_CTRL) return VK_LCONTROL;
    if (bit == SB_HK_MOD_ALT) return VK_LMENU;
    if (bit == SB_HK_MOD_WIN) return VK_LWIN;
    return VK_LSHIFT;
}

// Inject the modifiers the chord needs unless that physical key already provides them.
static void hk_ensure_mods(uint32_t shift) {
    uint32_t want = SB_HK_MOD_CTRL | SB_HK_MOD_ALT | SB_HK_MOD_WIN;
    if (shift != 0u) want |= SB_HK_MOD_SHIFT;
    for (uint32_t bit = 1u; bit <= SB_HK_MOD_SHIFT; bit <<= 1u) {
        if ((want & bit) == 0u || (h_mods_down & bit) != 0u) continue;
        WORD vk = hk_mod_vk(bit);
        if (!hk_phys_down(vk)) {
            hk_send(vk, false);
            h_mods_down |= bit;
        }
    }
}

static void hk_release_mods(void) {
    for (uint32_t bit = SB_HK_MOD_SHIFT; bit; bit >>= 1u) {
        if ((h_mods_down & bit) != 0u) hk_send(hk_mod_vk(bit), true);
    }
    h_mods_down = 0u;
}

static WORD hk_hyper_vk(uint32_t key) {
    if (key == 1u) return VK_RCONTROL;
    if (key == 2u) return VK_RMENU;
    return VK_CAPITAL;
}

static void hk_quick_action(uint32_t quick) {
    if (quick == SB_HK_QUICK_ESCAPE) {
        hk_send(VK_ESCAPE, false);
        hk_send(VK_ESCAPE, true);
    } else if (quick == SB_HK_QUICK_CAPS) {
        hk_send(VK_CAPITAL, false);
        hk_send(VK_CAPITAL, true);
    }
}

static void hk_post(uint64_t host, int64_t menu) {
    if (host != 0u) (void)blood_ui_post_event(host, SWITCHBLADE_EV_MENU, 0u, menu, 0);
}

static LRESULT CALLBACK hk_proc(int code, WPARAM wp, LPARAM lp) {
    if (code < 0) return CallNextHookEx(g_hk_hook, code, wp, lp);
    if (wp != WM_KEYDOWN && wp != WM_KEYUP && wp != WM_SYSKEYDOWN && wp != WM_SYSKEYUP) {
        return CallNextHookEx(g_hk_hook, code, wp, lp);
    }
    const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)lp;
    if (!k || (k->flags & LLKHF_INJECTED) != 0u) return CallNextHookEx(g_hk_hook, code, wp, lp);

    bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    HkConfig c = hk_config();

    if (c.cmd_tab) {
        if (down && k->vkCode == VK_TAB) {
            bool alt = (k->flags & LLKHF_ALTDOWN) != 0u || hk_phys_down(VK_MENU);
            bool ctrl = hk_phys_down(VK_CONTROL);
            bool win = hk_phys_down(VK_LWIN) || hk_phys_down(VK_RWIN);
            if (alt && !ctrl && !win) {
                bool shift = hk_phys_down(VK_SHIFT);
                if (h_hyper_held) h_hyper_chorded = true;
                h_cmd_tab_active = true;
                h_tab_down = true;
                hk_post(c.host, shift ? SWITCHBLADE_MENU_CMD_TAB_PREV : SWITCHBLADE_MENU_CMD_TAB_NEXT);
                return 1;
            }
        } else if (!down && k->vkCode == VK_TAB && h_tab_down) {
            h_tab_down = false;
            return 1;
        } else if (down && k->vkCode == VK_ESCAPE && h_cmd_tab_active) {
            h_cmd_tab_active = false;
            h_tab_down = false;
            hk_post(c.host, SWITCHBLADE_MENU_CMD_TAB_CANCEL);
            return 1;
        } else if (!down && (k->vkCode == VK_MENU || k->vkCode == VK_LMENU || k->vkCode == VK_RMENU)
                   && h_cmd_tab_active) {
            h_cmd_tab_active = false;
            h_tab_down = false;
            hk_post(c.host, SWITCHBLADE_MENU_CMD_TAB_COMMIT);
            // Let Alt-up reach the app so its menu state closes normally.
        }
    }

    if (c.on) {
        WORD hvk = hk_hyper_vk(c.key);
        // Suppressed keydowns are not reflected in GetAsyncKeyState. Track the
        // physical down/up pair here, ignoring repeats for the quick-tap timer.
        if (k->vkCode == hvk) {
            if (down) {
                if (h_hyper_held) return 1;
                h_hyper_held = true;
                h_hyper_chorded = false;
                h_hyper_down_ms = GetTickCount64();
                hk_ensure_mods(c.shift);
                return 1;
            }
            if (h_hyper_held) {
                ULONGLONG now = GetTickCount64();
                bool quick = !h_hyper_chorded && c.quick != 0u
                    && (now - h_hyper_down_ms) * 1000000ull < SB_HK_QUICK_NS;
                h_hyper_held = false;
                h_hyper_chorded = false;
                hk_release_mods();
                if (quick) hk_quick_action(c.quick);
                return 1;
            }
        } else if (h_hyper_held && down) {
            h_hyper_chorded = true;
            hk_ensure_mods(c.shift);
        }
    }
    return CallNextHookEx(g_hk_hook, code, wp, lp);
}

static DWORD WINAPI hk_thread_proc(LPVOID param) {
    (void)param;
    MSG msg;
    // Force this thread's input queue before the UI thread may PostThreadMessage WM_QUIT.
    (void)PeekMessageW(&msg, NULL, 0u, 0u, PM_NOREMOVE);
    g_hk_hook = SetWindowsHookExW(WH_KEYBOARD_LL, hk_proc, GetModuleHandleW(NULL), 0u);
    (void)SetEvent(g_hk_ready);
    if (!g_hk_hook) return 0u;
    while (GetMessageW(&msg, NULL, 0u, 0u) > 0) {
        if (msg.message == SB_HK_MSG_RESET_HYPER) {
            h_hyper_held = false;
            h_hyper_chorded = false;
            hk_release_mods();
            continue;
        }
        if (msg.message == SB_HK_MSG_RESET_CMD_TAB) {
            h_cmd_tab_active = false;
            h_tab_down = false;
            continue;
        }
        (void)TranslateMessage(&msg);
        (void)DispatchMessageW(&msg);
    }
    if (g_hk_hook) (void)UnhookWindowsHookEx(g_hk_hook);
    g_hk_hook = NULL;
    h_hyper_held = h_hyper_chorded = h_cmd_tab_active = h_tab_down = false;
    hk_release_mods();
    return 0u;
}

// Caller holds g_hk_lifecycle.
static bool hk_start_locked(void) {
    if (g_hk_thread) return g_hk_hook != NULL;
    g_hk_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_hk_ready) return false;
    g_hk_thread = CreateThread(NULL, 0u, hk_thread_proc, NULL, 0u, &g_hk_thread_id);
    if (!g_hk_thread) {
        (void)CloseHandle(g_hk_ready);
        g_hk_ready = NULL;
        return false;
    }
    (void)WaitForSingleObject(g_hk_ready, 5000u);
    if (!g_hk_hook) {
        (void)CloseHandle(g_hk_ready);
        g_hk_ready = NULL;
        (void)CloseHandle(g_hk_thread);
        g_hk_thread = NULL;
        g_hk_thread_id = 0u;
        return false;
    }
    return true;
}

// Caller holds g_hk_lifecycle.
static void hk_stop_locked(void) {
    if (!g_hk_thread) return;
    if (g_hk_hook) (void)PostThreadMessageW(g_hk_thread_id, WM_QUIT, 0u, 0u);
    (void)WaitForSingleObject(g_hk_thread, 5000u);
    (void)CloseHandle(g_hk_thread);
    g_hk_thread = NULL;
    g_hk_thread_id = 0u;
    if (g_hk_ready) {
        (void)CloseHandle(g_hk_ready);
        g_hk_ready = NULL;
    }
    g_hk_hook = NULL;
}

static bool hk_refresh(void) {
    bool want;
    bool live = false;
    AcquireSRWLockShared(&g_hk_lock);
    want = g_hk_hyper_on || g_hk_cmd_tab_on;
    ReleaseSRWLockShared(&g_hk_lock);
    AcquireSRWLockExclusive(&g_hk_lifecycle);
    if (want) {
        live = hk_start_locked();
    } else {
        hk_stop_locked();
    }
    ReleaseSRWLockExclusive(&g_hk_lifecycle);
    return live;
}

static void hk_post_reset(bool hyper, bool cmd_tab) {
    DWORD tid;
    AcquireSRWLockShared(&g_hk_lifecycle);
    tid = g_hk_thread_id;
    bool running = g_hk_thread != NULL && g_hk_hook != NULL;
    ReleaseSRWLockShared(&g_hk_lifecycle);
    if (!running || tid == 0u) return;
    if (hyper) (void)PostThreadMessageW(tid, SB_HK_MSG_RESET_HYPER, 0u, 0u);
    if (cmd_tab) (void)PostThreadMessageW(tid, SB_HK_MSG_RESET_CMD_TAB, 0u, 0u);
}

uint64_t switchblade_mac_hyperkey_set(uint64_t host, uint64_t config, const uint8_t *apply,
                                      uint64_t apply_len, const uint8_t *restore,
                                      uint64_t restore_len, const uint8_t *marker,
                                      uint64_t marker_len) {
    (void)apply;
    (void)apply_len;
    (void)restore;
    (void)restore_len;
    (void)marker;
    (void)marker_len;
    bool on = (config & SWITCHBLADE_HYPERKEY_ON) != 0u;
    uint32_t shift = (config & SWITCHBLADE_HYPERKEY_SHIFT) != 0u ? 1u : 0u;
    uint32_t quick = (uint32_t)((config >> 2) & SB_HK_KEY_MASK);
    uint32_t key = (uint32_t)((config >> SB_HK_KEY_OFFSET) & SB_HK_KEY_MASK);
    if (quick > SB_HK_QUICK_CAPS) quick = 0u;
    if (key > 2u) key = 0u;
    AcquireSRWLockExclusive(&g_hk_lock);
    g_hk_hyper_on = on;
    g_hk_hyper_shift = shift;
    g_hk_hyper_quick = quick;
    g_hk_hyper_key = key;
    if (host != 0u) g_hk_host = host;
    ReleaseSRWLockExclusive(&g_hk_lock);
    // A key change while Hyperkey is held lets go of the old chord before the new key takes over.
    hk_post_reset(true, false);
    bool live = hk_refresh();
    if (!on) return 0u;
    return live ? SWITCHBLADE_HYPERKEY_ACTIVE : SWITCHBLADE_HYPERKEY_FAILED;
}

uint64_t switchblade_mac_hyperkey_read_mapping(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host;
    (void)buf;
    (void)cap;
    return 0u;
}

uint64_t switchblade_win_keys_set_cmd_tab(uint64_t host, uint64_t enabled) {
    bool on = enabled != 0u;
    AcquireSRWLockExclusive(&g_hk_lock);
    g_hk_cmd_tab_on = on;
    if (host != 0u) g_hk_host = host;
    ReleaseSRWLockExclusive(&g_hk_lock);
    if (!on) hk_post_reset(false, true);
    bool live = hk_refresh();
    return on && live ? 1u : 0u;
}
