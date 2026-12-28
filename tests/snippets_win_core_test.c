// clang -std=c23 -Wall -Wextra -Werror tests/snippets_win_core_test.c -o .build/snippets_win_core_test.exe
// Pure policy checks for the Windows global snippet expander: supported editors, password-manager
// skips, bounded caret-local matching, and TSV escaping. No Win32, UIA, desktop or live input.
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#include "../libs/switchblade_host/win/snippets_win_core.h"

static void test_exe_policy(void) {
    assert(snip_exe_class("notepad.exe") == SNIP_EXE_SUPPORTED);
    assert(snip_exe_class("C:\\Program Files\\Microsoft VS Code\\Code.exe") == SNIP_EXE_SUPPORTED);
    assert(snip_exe_class("chrome.exe") == SNIP_EXE_SUPPORTED);
    assert(snip_exe_class("winword.exe") == SNIP_EXE_SUPPORTED);
    assert(snip_exe_class("windowsterminal.exe") == SNIP_EXE_UNSUPPORTED);
    assert(snip_multiline_editor("notepad.exe"));
    assert(!snip_multiline_editor("chrome.exe") && !snip_multiline_editor("slack.exe"));
    assert(snip_exe_class("1password.exe") == SNIP_EXE_PASSWORD_MANAGER);
    assert(snip_exe_class("KeePassXC.exe") == SNIP_EXE_PASSWORD_MANAGER);
    assert(snip_exe_class("bitwarden.exe") == SNIP_EXE_PASSWORD_MANAGER);
    assert(snip_exe_class("switchblade.exe") == SNIP_EXE_SELF);
    assert(snip_exe_class("C:\\Apps\\Switchblade-Dev.exe") == SNIP_EXE_SELF);
    assert(snip_exe_class("evil.exe") == SNIP_EXE_UNSUPPORTED);
    assert(snip_exe_class("conhost.exe") == SNIP_EXE_UNSUPPORTED);
    assert(snip_exe_class("credentialui.exe") == SNIP_EXE_UNSUPPORTED);
}

static void test_keyword_ascii(void) {
    assert(snip_keyword_ascii(L";sig", 4));
    assert(snip_keyword_ascii(L"omw", 3));
    assert(!snip_keyword_ascii(L"x", 1));
    assert(!snip_keyword_ascii(L";sig\n", 5));
    assert(!snip_keyword_ascii(L";s\u00e9g", 4));
}

static void test_tail_match(void) {
    // Punctuation-led keywords match wherever they end, including after a word.
    assert(snip_tail_matches(L"hello ;sig", 10, L";sig", 4, false));
    assert(snip_tail_matches(L"x;sig", 5, L";sig", 4, false));
    assert(!snip_tail_matches(L"hello ;sigx", 11, L";sig", 4, false));
    assert(!snip_tail_matches(L"sig", 3, L";sig", 4, false));

    // Alphanumeric keywords need a word boundary before them.
    assert(snip_tail_matches(L"omw", 3, L"omw", 3, true));
    assert(snip_tail_matches(L"say omw", 7, L"omw", 3, false));
    assert(!snip_tail_matches(L"sayomw", 6, L"omw", 3, false));
    assert(!snip_tail_matches(L"xomw", 4, L"omw", 3, false));
    assert(!snip_tail_matches(L"omw!", 4, L"omw", 3, false));

    // The bounded tail only ever matches at the caret, never in the middle.
    assert(snip_tail_matches(L"prefix ;sig", 11, L";sig", 4, false));
    assert(snip_tail_matches(L";sig", 4, L";sig", 4, true));
    assert(snip_tail_matches(L";sig", 4, L";sig", 4, false));
    assert(!snip_tail_matches(L"omw", 3, L"omw", 3, false));
}

static void test_unescape(void) {
    char out[64];
    size_t n = 0u;
    assert(snip_unescape("a\\tb\\nc\\\\d\\r", 12u, out, sizeof(out), &n));
    assert(n == 8u);
    assert(memcmp(out, "a\tb\nc\\d\r", 8u) == 0);
    assert(snip_unescape("no escapes", 10u, out, sizeof(out), &n) && n == 10u && memcmp(out, "no escapes", 10u) == 0);
    assert(snip_unescape("bad\\q", 5u, out, sizeof(out), &n) && n == 5u && memcmp(out, "bad\\q", 5u) == 0);
    assert(!snip_unescape("abc", 3u, out, 2u, &n));
}

static void test_text_supported(void) {
    assert(snip_text_supported("plain text", 10u, false));
    assert(snip_text_supported("plain text", 10u, true));
    assert(!snip_text_supported("line\nbreak", 10u, false));
    assert(snip_text_supported("line\nbreak", 10u, true));
    assert(!snip_text_supported("line\rbreak", 10u, false));
    assert(snip_text_supported("line\rbreak", 10u, true));
    assert(!snip_text_supported("tab\there", 8u, true));
    assert(!snip_text_supported("bell\a", 5u, true));
    assert(!snip_text_supported("del\x7f", 4u, true));
    assert(snip_text_supported(NULL, 0u, false));
    assert(!snip_text_supported(NULL, 1u, false));
}

static void test_template_needle(void) {
    assert(snip_mem_contains("x {clipboard} y", 15u, "{clipboard}"));
    assert(!snip_mem_contains("x {cursor} y", 12u, "{clipboard}"));
    assert(!snip_mem_contains("", 0u, "{clipboard}"));
}

int main(void) {
    test_exe_policy();
    test_keyword_ascii();
    test_tail_match();
    test_unescape();
    test_text_supported();
    test_template_needle();
    return 0;
}
