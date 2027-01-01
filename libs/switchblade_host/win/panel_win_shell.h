// Classify launcher, shell and input-method windows for focus restoration.
#pragma once

#include <windows.h>
#include <wchar.h>
#include "panel_win_core.h"

static bool window_is_ours(HWND hwnd) {
    DWORD pid = 0u;
    if (!hwnd) return false;
    (void)GetWindowThreadProcessId(hwnd, &pid);
    return pid != 0u && pid == GetCurrentProcessId();
}

static bool is_shell_desktop_window(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64];
    cls[0] = 0;
    if (GetClassNameW(hwnd, cls, (int)(sizeof(cls) / sizeof(cls[0]))) <= 0) return false;
    return _wcsicmp(cls, L"Progman") == 0 ||
           _wcsicmp(cls, L"WorkerW") == 0 ||
           _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
           _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

static bool is_shell_launcher_window(HWND hwnd) {
    if (!hwnd) return false;
    DWORD pid = 0u;
    (void)GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0u) return false;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    wchar_t path[512];
    DWORD len = (DWORD)(sizeof(path) / sizeof(path[0]));
    BOOL ok = QueryFullProcessImageNameW(proc, 0u, path, &len);
    CloseHandle(proc);
    if (!ok || len == 0u) return false;
    const wchar_t *base = path;
    for (DWORD i = 0u; i < len; i++) {
        if (path[i] == L'\\' || path[i] == L'/') base = path + i + 1u;
    }
    char ascii[64];
    size_t n = 0u;
    while (base[n] != 0) {
        if (n + 1u >= sizeof(ascii) || base[n] > 0x7Fu) return false;
        ascii[n] = (char)base[n];
        n++;
    }
    ascii[n] = '\0';
    return sb_panel_is_shell_launcher_exe(ascii);
}

static bool is_ime_window(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64];
    cls[0] = 0;
    if (GetClassNameW(hwnd, cls, (int)(sizeof(cls) / sizeof(cls[0]))) <= 0) return false;
    return _wcsicmp(cls, L"IME") == 0 ||
           _wcsicmp(cls, L"MSCTFIME UI") == 0 ||
           _wcsicmp(cls, L"Microsoft.IME.UIManager.CandidateWindow.Host") == 0;
}
