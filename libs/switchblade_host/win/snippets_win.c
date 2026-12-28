// Windows global snippet auto-expansion over UI Automation (libs/switchblade_host/win/snippets_win.c).
// - Opt-in through Settings > General > Auto-Expand Snippets; an empty TSV tears every listener down.
// - Watches UIA value/text-change events, reads only a bounded caret-local tail (<= 96 UTF-16 units)
//   and never installs a keyboard hook or keeps general typed text.
// - Skips Switchblade itself, password managers, password/read-only/unknown fields, non-editors and
//   headless runs; re-checks foreground focus and the caret selection immediately before replacing.
// - Hands the matched template to Blood (snippets_take -> snippet_pending_expand -> snippets_apply),
//   so placeholder, date/time and {cursor} formatting stay in src/snippet_format.blood.
// - Types the expansion with SendInput Unicode, so the real clipboard is never written or snapped.
// - Cache-bust marker for the native object graph: 2026-12-12 hardening pass.
#define WINVER 0x0601
#define _WIN32_WINNT 0x0601
#ifndef CINTERFACE
#define CINTERFACE
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include <windows.h>
#include <basetyps.h>
// UIAutomationClient.h declares its ID tables as file-scope `const long` objects. In C those have
// external linkage, so a second translation unit including the SDK header would duplicate them.
// Skip every SDK ID module and keep a private copy of the handful this file uses.
#define __UIA_OtherConstants_MODULE_DEFINED__
#define __UIA_PatternIds_MODULE_DEFINED__
#define __UIA_EventIds_MODULE_DEFINED__
#define __UIA_PropertyIds_MODULE_DEFINED__
#define __UIA_TextAttributeIds_MODULE_DEFINED__
#define __UIA_ControlTypeIds_MODULE_DEFINED__
#define __UIA_AnnotationTypes_MODULE_DEFINED__
#define __UIA_StyleIds_MODULE_DEFINED__
#define __UIA_LandmarkTypeIds_MODULE_DEFINED__
#define __UIA_HeadingLevelIds_MODULE_DEFINED__
#define __UIA_ChangeIds_MODULE_DEFINED__
#define __UIA_MetadataIds_MODULE_DEFINED__
#include <UIAutomationCore.h>
#include <UIAutomationClient.h>
#include <oleauto.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "snippets_win_core.h"

// Private copies of the UIA IDs this file needs (see the module guard above).
enum {
    SNIP_UIA_TEXTPATTERN_ID = 10014,
    SNIP_UIA_TEXT_CHANGED_EVENT_ID = 20015,
    SNIP_UIA_VALUE_PROPERTY_ID = 30045,
    SNIP_UIA_VALUE_IS_READONLY_PROPERTY_ID = 30046,
    SNIP_UIA_EDIT_CONTROL_TYPE_ID = 50004,
    SNIP_UIA_DOCUMENT_CONTROL_TYPE_ID = 50030,
};

#define SNIP_AUTOEXPAND_MAX 16384u
#define SNIP_CURSOR_MAX 512u
#define SNIP_SUPPRESS_MS 800u
#define SNIP_PENDING_MS 2000u
#define SNIP_INPUT_CAP 128u

typedef struct {
    wchar_t *kw;
    uint32_t kw_len;
    char *tpl;
    uint32_t tpl_len;
} SnipRule;

typedef struct {
    SnipRule *items;
    uint32_t count;
} SnipRuleSet;

typedef struct {
    IUIAutomationEventHandlerVtbl *lpVtbl;
    LONG refs;
} SnipTextHandler;

typedef struct {
    IUIAutomationPropertyChangedEventHandlerVtbl *lpVtbl;
    LONG refs;
} SnipPropHandler;

typedef struct {
    bool active;
    uint64_t at_ms;
    DWORD pid;
    HWND target;
    bool multiline;
    uint32_t kw_len;
    wchar_t kw[SNIP_MAX_KEYWORD_UTF16 + 1u];
    char *tpl;
    uint32_t tpl_len;
    IUIAutomationElement *focus;
    IUIAutomationTextPattern *tp;
} SnipPending;

// A bounded tail hash of the text we just typed. UIA may deliver our own SendInput events after the
// short time-based suppression; while the tail is still exactly this, ignore them so an expansion
// that ends in a keyword cannot expand again.
typedef struct {
    bool active;
    DWORD pid;
    uint64_t at_ms;
    uint64_t hash;
    uint32_t len;
    IUIAutomationElement *focus;
} SnipSelf;

static IUIAutomation *g_uia = NULL;
static IUIAutomationElement *g_root = NULL;
static SnipRuleSet *g_rules = NULL;
static SnipPending g_pending;
static SnipSelf g_self;
// UIA may deliver callbacks on its own threads. Only signal the owner; never
// dereference its rule table, pending template or apartment-bound UIA objects here.
static volatile LONG64 g_host;
static volatile LONG g_changed_pid;
static DWORD g_owner_thread = 0u;
static bool g_com_init = false;
static bool g_applying = false;
static uint64_t g_suppress_until_ms = 0u;
static SnipTextHandler g_text_handler;
static SnipPropHandler g_prop_handler;

extern uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b);
extern uint64_t switchblade_mac_ax_is_trusted(void);

static void snip_stop(void);
static bool snip_still_target(DWORD pid, HWND target);

static bool snip_headless(void) {
    wchar_t v[16];
    DWORD n = GetEnvironmentVariableW(L"SWITCHBLADE_HEADLESS", v, (DWORD)(sizeof(v) / sizeof(v[0])));
    if (n == 0u || n >= (DWORD)(sizeof(v) / sizeof(v[0]))) return false;
    return v[0] != L'\0' && wcscmp(v, L"0") != 0;
}

static bool snip_owner_thread(void) {
    DWORD tid = GetCurrentThreadId();
    if (g_owner_thread == 0u) {
        g_owner_thread = tid;
        return true;
    }
    return g_owner_thread == tid;
}

static bool snip_exe_for_pid(DWORD pid, char *out, size_t cap) {
    if (!out || cap < 2u) return false;
    out[0] = '\0';
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    wchar_t path[1024];
    DWORD n = (DWORD)(sizeof(path) / sizeof(path[0]));
    BOOL ok = QueryFullProcessImageNameW(h, 0u, path, &n);
    CloseHandle(h);
    if (!ok) return false;
    return WideCharToMultiByte(CP_UTF8, 0, path, -1, out, (int)cap, NULL, NULL) > 1;
}

static void snip_free_rules(SnipRuleSet *set) {
    if (!set) return;
    for (uint32_t i = 0u; i < set->count; i++) {
        free(set->items[i].kw);
        free(set->items[i].tpl);
    }
    free(set->items);
    free(set);
}

static int snip_rule_cmp(const void *a, const void *b) {
    const SnipRule *ra = (const SnipRule *)a;
    const SnipRule *rb = (const SnipRule *)b;
    if (ra->kw_len < rb->kw_len) return 1;
    if (ra->kw_len > rb->kw_len) return -1;
    return 0;
}

static SnipRuleSet *snip_parse_rules(const uint8_t *tsv, uint64_t tsv_len) {
    if (!tsv || tsv_len == 0u || tsv_len > (4u * 1024u * 1024u)) return NULL;
    char *raw = (char *)malloc((size_t)tsv_len + 1u);
    if (!raw) return NULL;
    memcpy(raw, tsv, (size_t)tsv_len);
    raw[tsv_len] = '\0';

    SnipRuleSet *set = (SnipRuleSet *)calloc(1u, sizeof(*set));
    if (!set) {
        free(raw);
        return NULL;
    }
    set->items = (SnipRule *)calloc(SNIP_MAX_RULES, sizeof(SnipRule));
    if (!set->items) {
        free(raw);
        free(set);
        return NULL;
    }

    char *line = raw;
    while (line && set->count < SNIP_MAX_RULES) {
        char *next = strchr(line, '\n');
        if (next) *next++ = '\0';
        size_t len = strlen(line);
        if (len > 0u && line[len - 1u] == '\r') line[--len] = '\0';
        char *trim = line;
        while (*trim == ' ' || *trim == '\t') trim++;
        if (*trim == '\0' || *trim == '#' ||
            strcmp(trim, "SWITCHBLADE_SNIPPETS_V1") == 0 ||
            strcmp(trim, "KNIFE_SNIPPETS_V1") == 0) {
            line = next;
            continue;
        }
        char *tab = strchr(line, '\t');
        if (!tab) {
            line = next;
            continue;
        }
        *tab = '\0';
        const char *kw_raw = line;
        size_t kw_raw_len = strlen(kw_raw);
        const char *tpl_raw = tab + 1;
        size_t tpl_raw_len = strlen(tpl_raw);

        char kwbuf[512];
        size_t kw_len8 = 0u;
        if (!snip_unescape(kw_raw, kw_raw_len, kwbuf, sizeof(kwbuf) - 1u, &kw_len8)) {
            line = next;
            continue;
        }
        kwbuf[kw_len8] = '\0';
        char *kw_trim = kwbuf;
        while (*kw_trim == ' ' || *kw_trim == '\t') kw_trim++;
        size_t kw_trim_len = strlen(kw_trim);
        while (kw_trim_len > 0u && (kw_trim[kw_trim_len - 1u] == ' ' || kw_trim[kw_trim_len - 1u] == '\t')) {
            kw_trim[--kw_trim_len] = '\0';
        }
        if (kw_trim_len < 2u || kw_trim_len > 240u) {
            line = next;
            continue;
        }
        wchar_t wkw[SNIP_MAX_KEYWORD_UTF16 + 1u];
        int wkw_len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, kw_trim, (int)kw_trim_len, wkw, SNIP_MAX_KEYWORD_UTF16);
        if (wkw_len < 2 || !snip_keyword_ascii(wkw, (uint32_t)wkw_len)) {
            line = next;
            continue;
        }

        char *tpl = (char *)malloc(SNIP_MAX_TEMPLATE_UTF8 + 1u);
        if (!tpl) {
            line = next;
            continue;
        }
        size_t tpl_len8 = 0u;
        if (!snip_unescape(tpl_raw, tpl_raw_len, tpl, SNIP_MAX_TEMPLATE_UTF8, &tpl_len8) || tpl_len8 == 0u) {
            free(tpl);
            line = next;
            continue;
        }
        tpl[tpl_len8] = '\0';

        wchar_t *kw = (wchar_t *)malloc(((size_t)wkw_len + 1u) * sizeof(wchar_t));
        if (!kw) {
            free(tpl);
            line = next;
            continue;
        }
        memcpy(kw, wkw, (size_t)wkw_len * sizeof(wchar_t));
        kw[wkw_len] = 0;

        SnipRule *r = &set->items[set->count];
        r->kw = kw;
        r->kw_len = (uint32_t)wkw_len;
        r->tpl = tpl;
        r->tpl_len = (uint32_t)tpl_len8;
        set->count++;
        line = next;
    }
    free(raw);
    if (set->count == 0u) {
        snip_free_rules(set);
        return NULL;
    }
    qsort(set->items, set->count, sizeof(SnipRule), snip_rule_cmp);
    return set;
}

static IUIAutomationTextPattern *snip_text_pattern(IUIAutomationElement *el) {
    if (!el) return NULL;
    IUIAutomationTextPattern *tp = NULL;
    if (FAILED(IUIAutomationElement_GetCurrentPattern(el, SNIP_UIA_TEXTPATTERN_ID, (IUnknown **)&tp))) return NULL;
    return tp;
}

// Read at most SNIP_SCAN_MAX_UTF16 + 1 code units before a collapsed caret. The extra unit is the
// lookbehind for an alphanumeric keyword boundary; a short read means the document start was reached.
static bool snip_selection_tail(IUIAutomationTextPattern *tp, wchar_t *tail, uint32_t cap,
                                uint32_t *tail_len, bool *boundary_known) {
    if (!tp || !tail || cap < 2u || !tail_len || !boundary_known) return false;
    *tail_len = 0u;
    *boundary_known = false;
    IUIAutomationTextRangeArray *sel = NULL;
    if (FAILED(IUIAutomationTextPattern_GetSelection(tp, &sel)) || !sel) return false;
    int count = 0;
    if (FAILED(IUIAutomationTextRangeArray_get_Length(sel, &count)) || count != 1) {
        IUIAutomationTextRangeArray_Release(sel);
        return false;
    }
    IUIAutomationTextRange *range = NULL;
    if (FAILED(IUIAutomationTextRangeArray_GetElement(sel, 0, &range)) || !range) {
        IUIAutomationTextRangeArray_Release(sel);
        return false;
    }
    IUIAutomationTextRangeArray_Release(sel);

    BSTR selected = NULL;
    if (FAILED(IUIAutomationTextRange_GetText(range, -1, &selected))) {
        IUIAutomationTextRange_Release(range);
        return false;
    }
    UINT selected_len = selected ? SysStringLen(selected) : 0u;
    if (selected) SysFreeString(selected);
    if (selected_len != 0u) {
        IUIAutomationTextRange_Release(range);
        return false;
    }

    IUIAutomationTextRange *pre = NULL;
    if (FAILED(IUIAutomationTextRange_Clone(range, &pre)) || !pre) {
        IUIAutomationTextRange_Release(range);
        return false;
    }
    IUIAutomationTextRange_Release(range);
    int requested = (int)(SNIP_SCAN_MAX_UTF16 + 1u);
    int moved = 0;
    if (FAILED(IUIAutomationTextRange_MoveEndpointByUnit(pre, TextPatternRangeEndpoint_Start, TextUnit_Character, -requested, &moved))) {
        IUIAutomationTextRange_Release(pre);
        return false;
    }
    BSTR text = NULL;
    if (FAILED(IUIAutomationTextRange_GetText(pre, -1, &text))) {
        IUIAutomationTextRange_Release(pre);
        return false;
    }
    if (!text) {
        *tail_len = 0u;
        *boundary_known = true;
        IUIAutomationTextRange_Release(pre);
        return true;
    }
    UINT len = SysStringLen(text);
    int moved_abs = moved < 0 ? -moved : moved;
    if (len > cap) {
        wmemcpy(tail, text + (len - cap), cap);
        *tail_len = cap;
        *boundary_known = false;
    } else {
        if (len > 0u) wmemcpy(tail, text, len);
        *tail_len = len;
        *boundary_known = moved_abs < requested;
    }
    SysFreeString(text);
    IUIAutomationTextRange_Release(pre);
    return true;
}

static const SnipRule *snip_find_rule(const wchar_t *tail, uint32_t tail_len, bool boundary_known) {
    if (!g_rules) return NULL;
    for (uint32_t i = 0u; i < g_rules->count; i++) {
        const SnipRule *r = &g_rules->items[i];
        if (snip_tail_matches(tail, tail_len, r->kw, r->kw_len, boundary_known)) return r;
    }
    return NULL;
}

static uint64_t snip_hash_wchars(const wchar_t *text, uint32_t len) {
    uint64_t h = 1469598103934665603uLL;
    for (uint32_t i = 0u; i < len; i++) {
        h ^= (uint64_t)(uint16_t)text[i];
        h *= 1099511628211uLL;
    }
    return h ? h : 1uLL;
}

static void snip_self_clear(void) {
    if (g_self.focus) IUIAutomationElement_Release(g_self.focus);
    memset(&g_self, 0, sizeof(g_self));
}

// True only while the focused field still holds exactly the bounded tail we typed. A differing tail
// is a real change (or the user moved on), so the guard clears and lets normal tracking continue.
static bool snip_self_matches(IUIAutomationElement *focus, DWORD pid, const wchar_t *tail, uint32_t len) {
    if (!g_self.active) return false;
    if (GetTickCount64() - g_self.at_ms > 10000uLL) {
        snip_self_clear();
        return false;
    }
    if (g_self.pid != pid || g_self.len != len || g_self.hash != snip_hash_wchars(tail, len)) {
        snip_self_clear();
        return false;
    }
    BOOL same = FALSE;
    if (FAILED(IUIAutomation_CompareElements(g_uia, g_self.focus, focus, &same)) || !same) {
        snip_self_clear();
        return false;
    }
    return true;
}

static void snip_self_arm(IUIAutomationElement *focus, DWORD pid, const wchar_t *tail, uint32_t len) {
    if (!focus || !tail) return;
    snip_self_clear();
    IUIAutomationElement_AddRef(focus);
    g_self.focus = focus;
    g_self.pid = pid;
    g_self.at_ms = GetTickCount64();
    g_self.hash = snip_hash_wchars(tail, len);
    g_self.len = len;
    g_self.active = true;
}

// Wait until the target has actually applied our input, then hash two identical bounded tails.
// Arming only after the tail differs from the pre-edit tail keeps queued UIA events from our own
// insertion from ever reaching the matcher, even when the target processes SendInput slowly.
static void snip_self_arm_from_current(DWORD pid, HWND target, uint64_t pre_hash, uint32_t pre_len) {
    bool have = false;
    uint32_t prev_len = 0u;
    uint64_t prev_hash = 0u;
    for (int attempt = 0; attempt < 5; attempt++) {
        Sleep(25);
        if (!snip_still_target(pid, target)) return;
        IUIAutomationElement *focus = NULL;
        if (FAILED(IUIAutomation_GetFocusedElement(g_uia, &focus)) || !focus) return;
        int fpid = 0;
        if (FAILED(IUIAutomationElement_get_CurrentProcessId(focus, &fpid)) || fpid != (int)pid) {
            IUIAutomationElement_Release(focus);
            return;
        }
        IUIAutomationTextPattern *tp = snip_text_pattern(focus);
        if (tp) {
            wchar_t tail[SNIP_SCAN_MAX_UTF16 + 1u];
            uint32_t tail_len = 0u;
            bool boundary_known = false;
            if (snip_selection_tail(tp, tail, (uint32_t)(sizeof(tail) / sizeof(tail[0])), &tail_len, &boundary_known)) {
                uint64_t hash = snip_hash_wchars(tail, tail_len);
                bool changed = hash != pre_hash || tail_len != pre_len;
                if (changed && have && tail_len == prev_len && hash == prev_hash) {
                    snip_self_arm(focus, pid, tail, tail_len);
                    IUIAutomationTextPattern_Release(tp);
                    IUIAutomationElement_Release(focus);
                    return;
                }
                prev_len = tail_len;
                prev_hash = hash;
                have = true;
            }
            IUIAutomationTextPattern_Release(tp);
        }
        IUIAutomationElement_Release(focus);
    }
}

static bool snip_send_input(INPUT *in, UINT count) {
    if (count == 0u) return true;
    return SendInput(count, in, (int)sizeof(INPUT)) == count;
}

static void snip_input_key(INPUT *in, WORD vk, bool up) {
    memset(in, 0, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    if (up) in->ki.dwFlags = KEYEVENTF_KEYUP;
}

static void snip_input_unicode(INPUT *in, wchar_t ch, bool up) {
    memset(in, 0, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wScan = ch;
    in->ki.dwFlags = KEYEVENTF_UNICODE | (up ? KEYEVENTF_KEYUP : 0u);
}

static bool snip_still_target(DWORD pid, HWND target) {
    if (!target || !IsWindow(target)) return false;
    if (GetForegroundWindow() != target) return false;
    DWORD current = 0u;
    GetWindowThreadProcessId(target, &current);
    return current == pid;
}

static bool snip_pending_stale(void) {
    if (!g_pending.active) return true;
    if (GetTickCount64() - g_pending.at_ms > SNIP_PENDING_MS) return true;
    if (!switchblade_mac_ax_is_trusted()) return true;
    return !snip_still_target(g_pending.pid, g_pending.target);
}

static bool snip_type_utf16(const wchar_t *text, uint32_t len, DWORD pid, HWND target) {
    if (!text || len == 0u) return true;
    INPUT in[SNIP_INPUT_CAP];
    UINT n = 0u;
    for (uint32_t i = 0u; i < len; i++) {
        wchar_t ch = text[i];
        if (ch == L'\r') {
            if (i + 1u < len && text[i + 1u] == L'\n') continue;
            ch = L'\n';
        }
        if (n + 4u > SNIP_INPUT_CAP) {
            if (!snip_still_target(pid, target) || !snip_send_input(in, n)) return false;
            n = 0u;
            Sleep(1);
        }
        if (ch == L'\n') {
            snip_input_unicode(&in[n++], L'\r', false);
            snip_input_unicode(&in[n++], L'\r', true);
        } else if (ch < 0x20u || ch == 0x7fu) {
            // Tabs and other controls are never synthesized (they act as focus/submit shortcuts).
            return false;
        } else {
            snip_input_unicode(&in[n++], ch, false);
            snip_input_unicode(&in[n++], ch, true);
        }
    }
    if (n > 0u && (!snip_still_target(pid, target) || !snip_send_input(in, n))) return false;
    return true;
}

static bool snip_type_utf8(const uint8_t *text, uint64_t len, DWORD pid, HWND target) {
    if (!text || len == 0u || len > SNIP_AUTOEXPAND_MAX) return false;
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, NULL, 0);
    if (wlen <= 0) return false;
    wchar_t *wide = (wchar_t *)malloc(((size_t)wlen + 1u) * sizeof(wchar_t));
    if (!wide) return false;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, wide, wlen) != wlen) {
        free(wide);
        return false;
    }
    bool ok = snip_type_utf16(wide, (uint32_t)wlen, pid, target);
    free(wide);
    return ok;
}

static bool snip_left_arrows(DWORD pid, HWND target, uint64_t count) {
    if (count == 0u) return true;
    if (count > SNIP_CURSOR_MAX) return false;
    INPUT in[SNIP_INPUT_CAP];
    while (count > 0u) {
        UINT chunk = count > 32u ? 32u : (UINT)count;
        UINT n = 0u;
        for (UINT i = 0u; i < chunk; i++) {
            snip_input_key(&in[n++], VK_LEFT, false);
            snip_input_key(&in[n++], VK_LEFT, true);
        }
        if (!snip_still_target(pid, target) || !snip_send_input(in, n)) return false;
        count -= chunk;
        if (count > 0u) Sleep(5);
    }
    return true;
}

static bool snip_delete_selection(DWORD pid, HWND target) {
    INPUT in[2];
    snip_input_key(&in[0], VK_DELETE, false);
    snip_input_key(&in[1], VK_DELETE, true);
    return snip_still_target(pid, target) && snip_send_input(in, 2u);
}

static bool snip_select_keyword(IUIAutomationTextPattern *tp, uint32_t kw_len) {
    if (!tp || kw_len == 0u) return false;
    IUIAutomationTextRangeArray *sel = NULL;
    if (FAILED(IUIAutomationTextPattern_GetSelection(tp, &sel)) || !sel) return false;
    int count = 0;
    if (FAILED(IUIAutomationTextRangeArray_get_Length(sel, &count)) || count != 1) {
        IUIAutomationTextRangeArray_Release(sel);
        return false;
    }
    IUIAutomationTextRange *range = NULL;
    if (FAILED(IUIAutomationTextRangeArray_GetElement(sel, 0, &range)) || !range) {
        IUIAutomationTextRangeArray_Release(sel);
        return false;
    }
    IUIAutomationTextRangeArray_Release(sel);
    int moved = 0;
    bool selected = false;
    if (SUCCEEDED(IUIAutomationTextRange_MoveEndpointByUnit(range, TextPatternRangeEndpoint_Start, TextUnit_Character, -(int)kw_len, &moved))) {
        int moved_abs = moved < 0 ? -moved : moved;
        if (moved_abs == (int)kw_len) selected = SUCCEEDED(IUIAutomationTextRange_Select(range));
    }
    IUIAutomationTextRange_Release(range);
    return selected;
}

static void snip_pending_clear(void) {
    if (g_pending.focus) IUIAutomationElement_Release(g_pending.focus);
    if (g_pending.tp) IUIAutomationTextPattern_Release(g_pending.tp);
    free(g_pending.tpl);
    memset(&g_pending, 0, sizeof(g_pending));
}

static bool snip_pending_store(const SnipRule *rule, IUIAutomationElement *focus,
                               IUIAutomationTextPattern *tp, DWORD pid, HWND target, bool multiline) {
    if (!rule || !focus || !tp || rule->kw_len > SNIP_MAX_KEYWORD_UTF16) return false;
    snip_pending_clear();
    g_pending.tpl = (char *)malloc((size_t)rule->tpl_len + 1u);
    if (!g_pending.tpl) return false;
    memcpy(g_pending.tpl, rule->tpl, rule->tpl_len);
    g_pending.tpl[rule->tpl_len] = '\0';
    g_pending.tpl_len = rule->tpl_len;
    g_pending.kw_len = rule->kw_len;
    memcpy(g_pending.kw, rule->kw, (size_t)rule->kw_len * sizeof(wchar_t));
    g_pending.kw[rule->kw_len] = 0;
    g_pending.pid = pid;
    g_pending.target = target;
    g_pending.multiline = multiline;
    g_pending.focus = focus;
    g_pending.tp = tp;
    g_pending.at_ms = GetTickCount64();
    g_pending.active = true;
    return true;
}

static void snip_on_change(IUIAutomationElement *sender) {
    uint64_t host = (uint64_t)InterlockedCompareExchange64(&g_host, 0, 0);
    if (!host || !sender) return;
    int pid = 0;
    BOOL focused = FALSE;
    if (FAILED(IUIAutomationElement_get_CurrentProcessId(sender, &pid)) || pid <= 0 ||
        (DWORD)pid == GetCurrentProcessId() ||
        FAILED(IUIAutomationElement_get_CurrentHasKeyboardFocus(sender, &focused)) || !focused) return;
    if (!InterlockedExchange(&g_changed_pid, pid) && !blood_ui_post_event(host, 9u, 0u, 0, 0))
        InterlockedCompareExchange(&g_changed_pid, 0, pid);
}

static void snip_match_change(int pid) {
    if (!g_uia || !g_rules || !g_rules->count || g_applying) return;
    if (!switchblade_mac_ax_is_trusted() || GetTickCount64() < g_suppress_until_ms) return;
    HWND fg = GetForegroundWindow();
    if (!fg) return;
    DWORD fg_pid = 0u;
    GetWindowThreadProcessId(fg, &fg_pid);
    if (fg_pid != (DWORD)pid) return;

    char exe[512];
    if (!snip_exe_for_pid((DWORD)pid, exe, sizeof(exe))) return;
    if (snip_exe_class(exe) != SNIP_EXE_SUPPORTED) return;

    IUIAutomationElement *focus = NULL;
    if (FAILED(IUIAutomation_GetFocusedElement(g_uia, &focus)) || !focus) return;
    int fpid = 0;
    if (FAILED(IUIAutomationElement_get_CurrentProcessId(focus, &fpid)) || fpid != pid) {
        IUIAutomationElement_Release(focus);
        return;
    }

    BOOL is_password = FALSE;
    if (FAILED(IUIAutomationElement_get_CurrentIsPassword(focus, &is_password)) || is_password) {
        IUIAutomationElement_Release(focus);
        return;
    }
    BOOL offscreen = FALSE;
    if (FAILED(IUIAutomationElement_get_CurrentIsOffscreen(focus, &offscreen)) || offscreen) {
        IUIAutomationElement_Release(focus);
        return;
    }
    BOOL enabled = FALSE;
    if (FAILED(IUIAutomationElement_get_CurrentIsEnabled(focus, &enabled)) || !enabled) {
        IUIAutomationElement_Release(focus);
        return;
    }
    CONTROLTYPEID control_type = 0;
    if (FAILED(IUIAutomationElement_get_CurrentControlType(focus, &control_type)) ||
        (control_type != SNIP_UIA_EDIT_CONTROL_TYPE_ID && control_type != SNIP_UIA_DOCUMENT_CONTROL_TYPE_ID)) {
        IUIAutomationElement_Release(focus);
        return;
    }
    // A browser or chat app can present a single-line composer as a Document.
    bool multiline = control_type == SNIP_UIA_DOCUMENT_CONTROL_TYPE_ID &&
                     snip_multiline_editor(exe);
    VARIANT readonly;
    VariantInit(&readonly);
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPropertyValue(focus, SNIP_UIA_VALUE_IS_READONLY_PROPERTY_ID, &readonly))) {
        if (readonly.vt == VT_BOOL && readonly.boolVal != VARIANT_FALSE) {
            VariantClear(&readonly);
            IUIAutomationElement_Release(focus);
            return;
        }
    }
    VariantClear(&readonly);

    IUIAutomationTextPattern *tp = snip_text_pattern(focus);
    if (!tp) {
        IUIAutomationElement_Release(focus);
        return;
    }
    wchar_t tail[SNIP_SCAN_MAX_UTF16 + 1u];
    uint32_t tail_len = 0u;
    bool boundary_known = false;
    bool read_ok = snip_selection_tail(tp, tail, (uint32_t)(sizeof(tail) / sizeof(tail[0])), &tail_len, &boundary_known);
    if (read_ok && snip_self_matches(focus, (DWORD)pid, tail, tail_len)) {
        IUIAutomationTextPattern_Release(tp);
        IUIAutomationElement_Release(focus);
        return;
    }
    if (read_ok) {
        const SnipRule *rule = snip_find_rule(tail, tail_len, boundary_known);
        if (rule && snip_pending_store(rule, focus, tp, (DWORD)pid, fg, multiline)) {
            focus = NULL;
            tp = NULL;
        }
    }
    if (tp) IUIAutomationTextPattern_Release(tp);
    if (focus) IUIAutomationElement_Release(focus);
}

static HRESULT STDMETHODCALLTYPE snip_text_QueryInterface(IUIAutomationEventHandler *This, REFIID riid, void **ppv) {
    (void)This;
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IUIAutomationEventHandler)) {
        InterlockedIncrement(&g_text_handler.refs);
        *ppv = &g_text_handler;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE snip_text_AddRef(IUIAutomationEventHandler *This) {
    (void)This;
    return (ULONG)InterlockedIncrement(&g_text_handler.refs);
}

static ULONG STDMETHODCALLTYPE snip_text_Release(IUIAutomationEventHandler *This) {
    (void)This;
    return (ULONG)InterlockedDecrement(&g_text_handler.refs);
}

static HRESULT STDMETHODCALLTYPE snip_text_HandleAutomationEvent(IUIAutomationEventHandler *This, IUIAutomationElement *sender, EVENTID eventId) {
    (void)This;
    (void)eventId;
    snip_on_change(sender);
    return S_OK;
}

static const IUIAutomationEventHandlerVtbl SNIP_TEXT_VTBL = {
    snip_text_QueryInterface,
    snip_text_AddRef,
    snip_text_Release,
    snip_text_HandleAutomationEvent,
};

static HRESULT STDMETHODCALLTYPE snip_prop_QueryInterface(IUIAutomationPropertyChangedEventHandler *This, REFIID riid, void **ppv) {
    (void)This;
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IUIAutomationPropertyChangedEventHandler)) {
        InterlockedIncrement(&g_prop_handler.refs);
        *ppv = &g_prop_handler;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE snip_prop_AddRef(IUIAutomationPropertyChangedEventHandler *This) {
    (void)This;
    return (ULONG)InterlockedIncrement(&g_prop_handler.refs);
}

static ULONG STDMETHODCALLTYPE snip_prop_Release(IUIAutomationPropertyChangedEventHandler *This) {
    (void)This;
    return (ULONG)InterlockedDecrement(&g_prop_handler.refs);
}

static HRESULT STDMETHODCALLTYPE snip_prop_HandlePropertyChangedEvent(IUIAutomationPropertyChangedEventHandler *This, IUIAutomationElement *sender, PROPERTYID propertyId, VARIANT newValue) {
    (void)This;
    (void)propertyId;
    (void)newValue;
    snip_on_change(sender);
    return S_OK;
}

static const IUIAutomationPropertyChangedEventHandlerVtbl SNIP_PROP_VTBL = {
    snip_prop_QueryInterface,
    snip_prop_AddRef,
    snip_prop_Release,
    snip_prop_HandlePropertyChangedEvent,
};

static bool snip_register(void) {
    if (g_uia) return true;
    if (snip_headless() || !switchblade_mac_ax_is_trusted()) return false;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (hr != S_OK && hr != S_FALSE) return false;
    g_com_init = true;

    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&g_uia);
    if (FAILED(hr) || !g_uia) {
        g_uia = NULL;
        return false;
    }
    if (FAILED(IUIAutomation_GetRootElement(g_uia, &g_root)) || !g_root) return false;

    g_text_handler.lpVtbl = (IUIAutomationEventHandlerVtbl *)&SNIP_TEXT_VTBL;
    g_text_handler.refs = 1;
    g_prop_handler.lpVtbl = (IUIAutomationPropertyChangedEventHandlerVtbl *)&SNIP_PROP_VTBL;
    g_prop_handler.refs = 1;

    hr = IUIAutomation_AddAutomationEventHandler(g_uia, SNIP_UIA_TEXT_CHANGED_EVENT_ID, g_root,
                                                 TreeScope_Subtree, NULL,
                                                 (IUIAutomationEventHandler *)&g_text_handler);
    if (FAILED(hr)) return false;
    PROPERTYID props[1] = { SNIP_UIA_VALUE_PROPERTY_ID };
    hr = IUIAutomation_AddPropertyChangedEventHandlerNativeArray(g_uia, g_root, TreeScope_Subtree, NULL,
                                                                   (IUIAutomationPropertyChangedEventHandler *)&g_prop_handler,
                                                                   props, 1);
    return SUCCEEDED(hr);
}

static void snip_stop(void) {
    InterlockedExchange64(&g_host, 0);
    InterlockedExchange(&g_changed_pid, 0);
    snip_pending_clear();
    snip_self_clear();
    if (g_uia) {
        (void)IUIAutomation_RemoveAllEventHandlers(g_uia);
        if (g_root) {
            IUIAutomationElement_Release(g_root);
            g_root = NULL;
        }
        IUIAutomation_Release(g_uia);
        g_uia = NULL;
    }
    if (g_com_init) {
        CoUninitialize();
        g_com_init = false;
    }
    snip_free_rules(g_rules);
    g_rules = NULL;
    g_suppress_until_ms = 0u;
}

// The Blood side asks for the matched template only after a wake event; the keyword length header
// tells it how many units the native apply step will replace.
uint64_t switchblade_mac_snippets_pending(uint64_t host) {
    if (!host || (LONG64)host != InterlockedCompareExchange64(&g_host, 0, 0) || !snip_owner_thread()) return 0u;
    int pid = InterlockedExchange(&g_changed_pid, 0);
    if (!pid) return 0u;
    snip_pending_clear();
    snip_match_change(pid);
    if (!g_pending.active) return 0u;
    if (snip_pending_stale()) {
        snip_pending_clear();
        return 0u;
    }
    return 1u;
}

uint64_t switchblade_mac_snippets_take(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host;
    if (!buf || cap == 0u || snip_pending_stale()) {
        snip_pending_clear();
        return 0u;
    }
    char hdr[4];
    int hlen = 0;
    if (g_pending.kw_len >= 10u) hdr[hlen++] = (char)('0' + (g_pending.kw_len / 10u) % 10u);
    hdr[hlen++] = (char)('0' + g_pending.kw_len % 10u);
    uint64_t need = (uint64_t)hlen + 1u + (uint64_t)g_pending.tpl_len;
    if (need > cap) {
        snip_pending_clear();
        return 0u;
    }
    memcpy(buf, hdr, (size_t)hlen);
    buf[hlen] = '\n';
    if (g_pending.tpl_len > 0u) memcpy(buf + hlen + 1, g_pending.tpl, g_pending.tpl_len);
    return need;
}

uint64_t switchblade_mac_snippets_apply(uint64_t host, const uint8_t *text, uint64_t text_len, uint64_t cursor_back) {
    (void)host;
    if (!g_pending.active || g_applying) return 0u;
    if (!switchblade_mac_ax_is_trusted() || snip_pending_stale()) {
        snip_pending_clear();
        return 0u;
    }
    // Refuse before touching the selection: Tabs/C0 controls would act as focus/submit shortcuts,
    // and a line break in a single-line field could submit a message or form.
    if (text_len > SNIP_AUTOEXPAND_MAX || cursor_back > SNIP_CURSOR_MAX ||
        !snip_text_supported((const char *)text, (size_t)text_len, g_pending.multiline)) {
        snip_pending_clear();
        return 0u;
    }
    DWORD pid = g_pending.pid;
    HWND target = g_pending.target;
    IUIAutomationElement *current = NULL;
    if (FAILED(IUIAutomation_GetFocusedElement(g_uia, &current)) || !current) {
        snip_pending_clear();
        return 0u;
    }
    BOOL same = FALSE;
    HRESULT hr = IUIAutomation_CompareElements(g_uia, g_pending.focus, current, &same);
    IUIAutomationElement_Release(current);
    if (FAILED(hr) || !same) {
        snip_pending_clear();
        return 0u;
    }
    wchar_t tail[SNIP_SCAN_MAX_UTF16 + 1u];
    uint32_t tail_len = 0u;
    bool boundary_known = false;
    if (!snip_selection_tail(g_pending.tp, tail, (uint32_t)(sizeof(tail) / sizeof(tail[0])), &tail_len, &boundary_known) ||
        !snip_tail_matches(tail, tail_len, g_pending.kw, g_pending.kw_len, boundary_known)) {
        snip_pending_clear();
        return 0u;
    }
    uint64_t pre_hash = snip_hash_wchars(tail, tail_len);
    uint32_t pre_len = tail_len;

    g_applying = true;
    g_suppress_until_ms = GetTickCount64() + SNIP_SUPPRESS_MS;
    bool edited = snip_select_keyword(g_pending.tp, g_pending.kw_len);
    if (edited) {
        edited = text_len > 0u ? snip_type_utf8(text, text_len, pid, target) : snip_delete_selection(pid, target);
    }
    if (edited && cursor_back > 0u) {
        Sleep(20);
        (void)snip_left_arrows(pid, target, cursor_back);
    }
    g_applying = false;
    if (edited) snip_self_arm_from_current(pid, target, pre_hash, pre_len);
    snip_pending_clear();
    return edited ? 1u : 0u;
}

uint64_t switchblade_mac_snippets_sync(uint64_t host, const uint8_t *tsv, uint64_t tsv_len) {
    if (host == 0u || !snip_owner_thread()) return 0u;
    snip_stop();
    InterlockedExchange64(&g_host, (LONG64)host);
    if (!tsv || tsv_len == 0u || snip_headless()) return 0u;
    SnipRuleSet *set = snip_parse_rules(tsv, tsv_len);
    if (!set || set->count == 0u) {
        snip_free_rules(set);
        return 0u;
    }
    g_rules = set;
    if (!snip_register()) {
        snip_stop();
        return 0u;
    }
    return (uint64_t)set->count;
}
