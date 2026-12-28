// clang -std=c23 -Wall -Wextra -Werror tests/schedule_win_test.c -lole32 -loleaut32 -luuid -o .build/schedule_win_test.exe
// Exercise the COM activation boundary without opening Outlook or reading a calendar.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <assert.h>

static int lookups;
static int launches;
#define CLSIDFromProgID(name, out) (*(out) = CLSID_NULL, S_OK)
#define GetActiveObject(id, reserved, out) (++lookups, MK_E_UNAVAILABLE)
#define CoCreateInstance(id, outer, context, iid, out) (++launches, REGDB_E_CLASSNOTREG)
#include "../libs/switchblade_host/win/schedule_win.c"

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    assert(0);
    return 0;
}

int main(void) {
    size_t len;
    // A closed calendar should leave the last good snapshot alone in the background.
    assert(sched_fetch_outlook(30, false, &len) == NULL);
    assert(len == 0 && lookups == 1 && launches == 0);

    // Explicit requests may try activation, and must tell the user when that fails.
    char *result = sched_fetch_outlook(30, true, &len);
    assert(result && strcmp(result, "STATUS\tunavailable\n") == 0);
    assert(len == strlen(result) && launches == 1);
    free(result);
    return 0;
}
