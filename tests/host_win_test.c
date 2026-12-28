// Standalone headless C23 unit tests for libs/switchblade_host/win/{http_win,host_win,stubs_win}.c.
// Zero windows, zero audio, zero webcam, zero clipboard, zero registry writes, zero external network.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "switchblade_abi.h"

static volatile LONG g_events = 0;
static volatile LONG g_last_menu = 0;
static volatile LONGLONG g_last_b = 0;
static uint8_t g_saved_png[65536];
static size_t g_saved_png_len = 0u;
static char g_saved_path[512];

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)mods;
    if (kind == SWITCHBLADE_EV_MENU) {
        InterlockedExchange(&g_last_menu, (LONG)a);
        InterlockedExchange64(&g_last_b, (LONGLONG)b);
        InterlockedIncrement(&g_events);
    }
    return 1u;
}

uint64_t switchblade_mac_write_private_file(const uint8_t *path, uint64_t path_len,
                                            const uint8_t *data, uint64_t data_len) {
    if (!path || path_len == 0u || path_len >= sizeof(g_saved_path)) return 0u;
    if (!data || data_len == 0u || data_len > sizeof(g_saved_png)) return 0u;
    memcpy(g_saved_path, path, (size_t)path_len);
    g_saved_path[path_len] = '\0';
    memcpy(g_saved_png, data, (size_t)data_len);
    g_saved_png_len = (size_t)data_len;
    return 1u;
}

extern bool sb_http_win_test_ipv4_public(const uint8_t ip[4]);
extern bool sb_http_win_test_ipv6_public(const uint8_t ip[16]);
extern bool sb_http_win_test_parse_spec(const char *spec, char *method_out, char *url_out, uint64_t *flags_out);
extern bool sb_http_win_test_resolve_redirect(const char *base, const char *loc, char *out, size_t cap);
extern bool sb_http_win_test_wic_to_png(const uint8_t *d, size_t n, uint64_t mw, uint64_t mh, uint8_t **ob, size_t *ol);
extern void blood_win_on_appearance_change(uint64_t host);
extern void switchblade_win_http_shutdown(uint64_t host);
extern int setenv(const char *name, const char *value, int overwrite);
extern int unsetenv(const char *name);

static bool v4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    uint8_t ip[4] = { a, b, c, d };
    return sb_http_win_test_ipv4_public(ip);
}

static bool v6_str(const char *s) {
    struct in6_addr a;
    assert(inet_pton(AF_INET6, s, &a) == 1);
    return sb_http_win_test_ipv6_public((const uint8_t *)&a);
}

static void test_public_ip_guard(void) {
    assert(v4(1, 1, 1, 1));
    assert(v4(8, 8, 8, 8));
    assert(v4(93, 184, 216, 34));
    assert(!v4(0, 0, 0, 0));
    assert(!v4(10, 0, 0, 1));
    assert(!v4(100, 64, 0, 1));
    assert(!v4(100, 127, 255, 254));
    assert(v4(100, 128, 0, 1));
    assert(!v4(127, 0, 0, 1));
    assert(!v4(169, 254, 169, 254));
    assert(!v4(172, 16, 0, 1));
    assert(!v4(172, 31, 255, 255));
    assert(v4(172, 32, 0, 1));
    assert(!v4(192, 0, 2, 1));
    assert(!v4(192, 88, 99, 1));
    assert(!v4(192, 168, 1, 1));
    assert(!v4(198, 18, 0, 1));
    assert(!v4(198, 51, 100, 1));
    assert(!v4(203, 0, 113, 1));
    assert(!v4(224, 0, 0, 1));
    assert(!v4(255, 255, 255, 255));

    assert(v6_str("2606:4700:4700::1111"));
    assert(!v6_str("::"));
    assert(!v6_str("::1"));
    assert(!v6_str("::ffff:127.0.0.1"));
    assert(!v6_str("::ffff:10.0.0.1"));
    assert(v6_str("::ffff:1.1.1.1"));
    assert(!v6_str("64:ff9b::192.168.1.1"));
    assert(v6_str("64:ff9b::1.1.1.1"));
    assert(!v6_str("64:ff9b:1::1"));
    assert(!v6_str("100::1"));
    assert(!v6_str("2001::1"));
    assert(!v6_str("2001:db8::1"));
    assert(!v6_str("2002::1"));
    assert(!v6_str("fc00::1"));
    assert(!v6_str("fd12:3456::1"));
    assert(!v6_str("fe80::1"));
    assert(!v6_str("fec0::1"));
    assert(!v6_str("feff::1"));
    assert(!v6_str("4000::1"));
    assert(!v6_str("ff02::1"));
}

static void test_http_spec_and_redirects(void) {
    char m[16] = {0}, u[256] = {0};
    uint64_t fl = 0u;
    assert(sb_http_win_test_parse_spec(
        "GET\thttps://example.com/a?b=1\t9\t5000\t65536\nAccept: application/json\nUser-Agent: SB\n",
        m, u, &fl));
    assert(strcmp(m, "GET") == 0);
    assert(strcmp(u, "https://example.com/a?b=1") == 0);
    assert(fl == (SWITCHBLADE_HTTP_NO_REDIRECT | SWITCHBLADE_HTTP_PUBLIC_ONLY));

    assert(!sb_http_win_test_parse_spec("TRACE\thttps://example.com/\t0\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\tfile:///C:/Windows/win.ini\t0\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/\t999\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/ bad\t0\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/\t0\t1000\t1024\nBad_Hdr: 1\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/\t0\t1000\t1024\nX-A: hi\r\n", NULL, NULL, NULL));

    char out[256];
    assert(sb_http_win_test_resolve_redirect("https://example.com/dir/page?x=1", "/next", out, sizeof(out)));
    assert(strcmp(out, "https://example.com/next") == 0);
    assert(sb_http_win_test_resolve_redirect("https://example.com/dir/page?x=1", "sib.html", out, sizeof(out)));
    assert(strcmp(out, "https://example.com/dir/sib.html") == 0);
    assert(sb_http_win_test_resolve_redirect("https://example.com/dir/page", "//cdn.example.com/x", out, sizeof(out)));
    assert(strcmp(out, "https://cdn.example.com/x") == 0);
    assert(sb_http_win_test_resolve_redirect("https://example.com/a", "https://other.example/b", out, sizeof(out)));
    assert(strcmp(out, "https://other.example/b") == 0);
}

static void test_http_ssrf_and_drain_grow(void) {
    // PUBLIC_ONLY against 127.0.0.1 must fail closed with "ssrf_blocked" without connecting.
    const char *spec = "GET\thttp://127.0.0.1:1/secret\t8\t1000\t1024\n";
    assert(switchblade_mac_http_send(77u, 42u, (const uint8_t *)spec, strlen(spec), NULL, 0u) == 1u);
    uint8_t tiny[4] = {0};
    uint64_t need = 0u;
    for (int i = 0; i < 100; i++) {
        need = switchblade_mac_http_drain(77u, tiny, sizeof(tiny));
        if (need > 0u) break;
        Sleep(20);
    }
    assert(need == 20u + 12u); // 'E' frame with "ssrf_blocked", not popped when cap < need
    uint8_t buf[128] = {0};
    uint64_t got = switchblade_mac_http_drain(77u, buf, sizeof(buf));
    assert(got == need);
    assert(buf[0] == 'E');
    assert(memcmp(buf + 20, "ssrf_blocked", 12u) == 0);
    assert(switchblade_mac_http_drain(77u, buf, sizeof(buf)) == 0u);
    assert(switchblade_mac_http_send(0u, 1u, (const uint8_t *)spec, strlen(spec), NULL, 0u) == 0u);
    assert(switchblade_mac_http_send(77u, 0u, (const uint8_t *)spec, strlen(spec), NULL, 0u) == 0u);
}

static void test_wic_image_to_png(void) {
    // Minimal 2x2 24-bit uncompressed BMP (54-byte header + 16 bytes padded rows).
    uint8_t bmp[70] = {
        'B','M', 70,0,0,0, 0,0,0,0, 54,0,0,0,
        40,0,0,0, 2,0,0,0, 2,0,0,0, 1,0, 24,0,
        0,0,0,0, 16,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        0,0,255, 0,255,0, 0,0,
        255,0,0, 255,255,255, 0,0,
    };
    const char *dest = "C:\\synthetic\\thumb.png";
    assert(switchblade_mac_image_to_png(88u, 9u, bmp, sizeof(bmp), 1u, 1u, (const uint8_t *)dest, strlen(dest)) == 1u);
    uint8_t frame[128] = {0};
    uint64_t got = 0u;
    for (int i = 0; i < 150; i++) {
        got = switchblade_mac_http_drain(88u, frame, sizeof(frame));
        if (got > 0u) break;
        Sleep(20);
    }
    assert(got == 20u && frame[0] == 'R' && frame[2] == 200u);
    static const uint8_t png_sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    assert(g_saved_png_len > 24u && memcmp(g_saved_png, png_sig, 8u) == 0);
    assert(strcmp(g_saved_path, dest) == 0);

    // Corrupt bytes return 'E' "image_decode".
    const uint8_t bad[6] = { 1, 2, 3, 4, 5, 6 };
    assert(switchblade_mac_image_to_png(88u, 10u, bad, sizeof(bad), 64u, 64u, (const uint8_t *)dest, strlen(dest)) == 1u);
    got = 0u;
    for (int i = 0; i < 150; i++) {
        got = switchblade_mac_http_drain(88u, frame, sizeof(frame));
        if (got > 0u) break;
        Sleep(20);
    }
    assert(got == 32u && frame[0] == 'E' && memcmp(frame + 20, "image_decode", 12u) == 0);
    switchblade_win_http_shutdown(88u);
}

static void test_host_and_stubs(void) {
    assert(setenv("SB_WIN_TEST_VAR", "hello", 1) == 0);
    char val[64] = {0};
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 5 && strcmp(val, "hello") == 0);
    assert(setenv("SB_WIN_TEST_VAR", "nope", 0) == 0);
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 5 && strcmp(val, "hello") == 0);
    assert(setenv("SB_WIN_TEST_VAR", "", 1) == 0);
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 0 && GetLastError() != ERROR_ENVVAR_NOT_FOUND);
    assert(unsetenv("SB_WIN_TEST_VAR") == 0);
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND);
    assert(setenv("BAD=NAME", "1", 1) == -1);
    assert(unsetenv("") == -1);

    uint8_t loc[32] = {0};
    uint64_t ln = switchblade_mac_weather_locale(loc, sizeof(loc));
    assert(ln >= 2u && (loc[0] == 'C' || loc[0] == 'F' || loc[0] == '-') && loc[1] == '\t');

    uint64_t dark = switchblade_mac_system_is_dark();
    assert(dark == 0u || dark == 1u);
    uint64_t rm = switchblade_mac_should_reduce_motion();
    assert(rm == 0u || rm == 1u);
    assert(switchblade_mac_ax_is_trusted() == 1u);

    blood_win_on_appearance_change(99u);
    assert(g_last_menu == SWITCHBLADE_MENU_APPEARANCE_CHANGED);
    assert(g_last_b == (LONGLONG)dark);

    // macOS-only stubs fail closed.
    uint8_t tmp[16] = {0};
    assert(switchblade_mac_ocr_worker(tmp, 0u, 0u) == 0u);
    assert(switchblade_mac_screenshots_search(1u, 1u, tmp, 0u) == 0u);
    assert(switchblade_mac_screenshots_read(1u, tmp, sizeof(tmp)) == 0u);
    assert(switchblade_mac_pick_import(1u, tmp, sizeof(tmp)) == -1);
    assert(switchblade_mac_import_review(1u, tmp, 0u, 0u, 0u, 0u) == 0u);
    assert(switchblade_mac_open_dialog_status(1u) == 0u);
    assert(switchblade_mac_open_dialog_use(1u, 1u, tmp, 0u) == 0u);
    assert(switchblade_mac_set_hotkey_recorder(1u, 1u) == 0u);
    assert(switchblade_mac_storage_scan(1u, tmp, 0u) == 0u);
    assert(switchblade_mac_storage_read(1u, tmp, sizeof(tmp)) == 0u);
    assert(switchblade_mac_storage_trash(1u, tmp, 0u) == 0u);
}

extern bool sb_apps_win_test_scheme_denied(const wchar_t *url);
extern bool sb_apps_win_test_pack_fileop_from(const wchar_t *item);
extern size_t sb_apps_win_test_wpath(void);
extern bool sb_apps_win_test_uninstall_rejects_overlong(const wchar_t *item);
extern bool sb_scripts_win_test_build_script_cmd(const wchar_t *script, const wchar_t *arg,
                                                 wchar_t **app_out, wchar_t **cmd_out);
extern bool sb_scripts_win_test_build_argv_cmd(const wchar_t *exe, wchar_t *const *tail, int n,
                                               wchar_t **app_out, wchar_t **cmd_out);
extern bool sb_scripts_win_test_socket_file(const wchar_t *path);

uint64_t switchblade_win_toggle_mic_mute(void) { return 0u; }
PSECURITY_DESCRIPTOR switchblade_win_owner_sd(bool dir) { (void)dir; return NULL; }

static void test_url_scheme_guard(void) {
    // Allowed schemes.
    assert(!sb_apps_win_test_scheme_denied(L"https://example.com/"));
    assert(!sb_apps_win_test_scheme_denied(L"http://127.0.0.1:4096"));
    assert(!sb_apps_win_test_scheme_denied(L"mailto:user@example.com"));
    assert(!sb_apps_win_test_scheme_denied(L"ms-settings:bluetooth"));
    assert(!sb_apps_win_test_scheme_denied(L"ms-settings:"));
    assert(!sb_apps_win_test_scheme_denied(L"vscode://file/demo"));
    assert(!sb_apps_win_test_scheme_denied(L"x-custom+1.0-a://ok"));

    // Drive paths, backslash-after-colon, and malformed RFC 3986 schemes.
    assert(sb_apps_win_test_scheme_denied(L""));
    assert(sb_apps_win_test_scheme_denied(L"C:\\calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"C:\\Windows\\System32\\calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"c:/Windows/System32/calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"C:calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"https:\\\\example.com"));
    assert(sb_apps_win_test_scheme_denied(L" https://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"1http://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"ht_tp://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"no-colon"));

    // Dangerous Windows/browser URI handlers.
    const wchar_t *bad[] = {
        L"file:///C:/Windows/win.ini", L"javascript:alert(1)", L"data:text/html,hi",
        L"shell:AppsFolder\\foo", L"ms-msdt:/id PCWDiagnostic", L"search-ms:query=x",
        L"search:query=x", L"ms-appinstaller:?source=https://example.com/a.msix",
        L"ms-officecmd:foo", L"ms-cxh:localonly", L"ms-its:a.chm", L"its:a.chm",
        L"mk:@MSITStore:a.chm", L"mhtml:https://example.com/a", L"res://ieframe.dll/a",
        L"jnlp://example.com/a.jnlp", L"MS-MSDT:foo", L"SEARCH-MS:foo",
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(sb_apps_win_test_scheme_denied(bad[i]));
    }
}

static void test_batbadbut_and_socket_tag(void) {
    // Poison ComSpec; wb_comspec must ignore it and resolve System32\cmd.exe.
    assert(setenv("ComSpec", "C:\\nonexistent\\evil.exe", 1) == 0);
    wchar_t sys[MAX_PATH];
    UINT sn = GetSystemDirectoryW(sys, MAX_PATH);
    assert(sn > 0u && sn < MAX_PATH);
    wchar_t want_cmd[MAX_PATH + 16];
    swprintf(want_cmd, MAX_PATH + 16, L"%ls\\cmd.exe", sys);

    wchar_t *app = NULL, *cmd = NULL;
    assert(sb_scripts_win_test_build_script_cmd(L"C:\\scripts\\run.cmd", L"a&calc|b;c=1", &app, &cmd));
    assert(_wcsicmp(app, want_cmd) == 0);
    assert(wcsstr(cmd, L" /d /v:off /s /c \"\"C:\\scripts\\run.cmd\" \"a&calc|b;c=1\"\"") != NULL);
    free(app); free(cmd);

    // Fail closed on ", %, \r, \n in .cmd/.bat args and script paths (including trailing dot/space).
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd", L"foo\" & calc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.bat", L"%PATH%", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd", L"a\r\ncalc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd", L"a\ncalc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd.", L"foo\"&calc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\%x%\\run.bat", L"ok", &app, &cmd));

    wchar_t *good_tail[] = { L"", L"plain", L"x;y", L"a,b", L"k=v", L"(z)" };
    assert(sb_scripts_win_test_build_argv_cmd(L"C:\\s\\t.bat", good_tail, 6, &app, &cmd));
    assert(_wcsicmp(app, want_cmd) == 0);
    assert(wcsstr(cmd, L" /d /v:off /s /c \"\"C:\\s\\t.bat\" \"\" plain \"x;y\" \"a,b\" \"k=v\" \"(z)\"\"") != NULL);
    free(app); free(cmd);

    wchar_t *bad_q[] = { L"ok", L"bad\"arg" };
    wchar_t *bad_p[] = { L"%USERNAME%" };
    assert(!sb_scripts_win_test_build_argv_cmd(L"C:\\s\\t.cmd", bad_q, 2, &app, &cmd));
    assert(!sb_scripts_win_test_build_argv_cmd(L"C:\\s\\t.bat", bad_p, 1, &app, &cmd));

    // Restore ComSpec to System32\cmd.exe.
    assert(SetEnvironmentVariableW(L"ComSpec", want_cmd));

    // Regular files, directories, and wildcards are never treated as AF_UNIX socket files.
    assert(!sb_scripts_win_test_socket_file(want_cmd));
    assert(!sb_scripts_win_test_socket_file(sys));
    assert(!sb_scripts_win_test_socket_file(L"C:\\*"));
    assert(!sb_scripts_win_test_socket_file(L""));
}

static void test_fo_delete_bounds(void) {
    size_t lim = sb_apps_win_test_wpath();
    assert(lim >= 260u);
    assert(!sb_apps_win_test_pack_fileop_from(NULL));
    assert(!sb_apps_win_test_pack_fileop_from(L""));
    assert(sb_apps_win_test_pack_fileop_from(L"C:\\synthetic\\item.txt"));

    wchar_t *buf = (wchar_t *)malloc((lim + 8u) * sizeof(wchar_t));
    assert(buf != NULL);
    for (size_t i = 0u; i < lim - 1u; i++) buf[i] = L'a';
    buf[lim - 1u] = L'\0';
    assert(sb_apps_win_test_pack_fileop_from(buf));

    buf[lim - 1u] = L'a';
    buf[lim] = L'\0';
    assert(!sb_apps_win_test_pack_fileop_from(buf));
    assert(sb_apps_win_test_uninstall_rejects_overlong(buf));

    buf[lim] = L'a';
    buf[lim + 1u] = L'a';
    buf[lim + 2u] = L'\0';
    assert(!sb_apps_win_test_pack_fileop_from(buf));
    assert(sb_apps_win_test_uninstall_rejects_overlong(buf));
    free(buf);
}
int main(void) {
    WSADATA wsa;
    assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    test_public_ip_guard();
    test_http_spec_and_redirects();
    test_http_ssrf_and_drain_grow();
    test_wic_image_to_png();
    test_host_and_stubs();
    test_url_scheme_guard();
    test_batbadbut_and_socket_tag();
    test_fo_delete_bounds();
    printf("host_win_test: all checks passed\n");
    return 0;
}
