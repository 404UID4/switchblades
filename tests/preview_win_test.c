// Focused Windows test for the native file Quick Look preview:
//   clang -std=c23 -Wall -Wextra -Werror -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE
//     -Ilibs/switchblade_host/mac -Ilibs/switchblade_host/win tests/preview_win_test.c
//     libs/switchblade_host/win/preview_win.c -o .build/preview_win_test.exe
//     -lole32 -lwindowscodecs -luuid -lgdi32 -luser32 -ldwmapi -lshell32 -ladvapi32
// It uses only synthetic files under .build\preview-test, renders offscreen PNGs (no window),
// and proves unsafe paths and headless Quick Look never create a preview.
#include <windows.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "../libs/switchblade_host/win/preview_core.h"

uint64_t switchblade_win_preview_render_offscreen(const uint8_t *path, uint64_t path_len,
                                                  const uint8_t *out_png, uint64_t out_len,
                                                  uint64_t width, uint64_t height);
uint64_t switchblade_mac_quicklook(uint64_t host, const uint8_t *path, uint64_t path_len);
uint64_t switchblade_win_preview_visible(void);
void switchblade_win_preview_close(void);

static void join_path(wchar_t *out, size_t cap, const wchar_t *a, const wchar_t *b) {
    swprintf(out, cap, L"%ls\\%ls", a, b);
}

static bool write_all(const wchar_t *path, const void *data, DWORD len) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, data, len, &wrote, NULL);
    CloseHandle(h);
    return ok && wrote == len;
}

static bool file_has_png_prefix(const wchar_t *path, DWORD *size_out) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    bool size_ok = GetFileSizeEx(h, &size) != 0;
    uint8_t sig[8];
    DWORD got = 0;
    bool read_ok = ReadFile(h, sig, sizeof(sig), &got, NULL) != 0;
    CloseHandle(h);
    if (size_out) *size_out = size_ok ? (DWORD)size.QuadPart : 0;
    return size_ok && read_ok && got == sizeof(sig) && size.QuadPart > 1000
        && sig[0] == 0x89u && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G';
}

static void utf8_of(const wchar_t *w, uint8_t *out, size_t cap, uint64_t *len_out) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, (char *)out, (int)cap, NULL, NULL);
    assert(n > 1);
    *len_out = (uint64_t)(n - 1);
}

int main(void) {
    // ---- Pure policy: formats, local path safety and friendly labels ----
    assert(sbp_kind_for(L"C:\\demo\\Holiday.PNG") == SBP_KIND_IMAGE);
    assert(sbp_kind_for(L"C:\\demo\\notes.md") == SBP_KIND_TEXT);
    assert(sbp_kind_for(L"C:\\demo\\main.blood") == SBP_KIND_TEXT);
    assert(sbp_kind_for(L"C:\\demo\\README") == SBP_KIND_TEXT);
    assert(sbp_kind_for(L"C:\\demo\\bundle.zip") == SBP_KIND_ARCHIVE);
    assert(sbp_kind_for(L"C:\\demo\\track.FLAC") == SBP_KIND_MEDIA);
    assert(sbp_kind_for(L"C:\\demo\\manual.pdf") == SBP_KIND_PDF);
    assert(sbp_kind_for(L"C:\\demo\\memo.docx") == SBP_KIND_DOCUMENT);
    assert(sbp_kind_for(L"C:\\demo\\tool.exe") == SBP_KIND_EXECUTABLE);
    assert(sbp_kind_for(L"C:\\demo\\strange.zzz") == SBP_KIND_OTHER);
    assert(sbp_path_safe(L"C:\\demo\\notes.txt"));
    assert(sbp_path_safe(L"D:/demo/image.png"));
    assert(!sbp_path_safe(L"notes.txt"));
    assert(!sbp_path_safe(L"C:notes.txt"));
    assert(!sbp_path_safe(L"\\\\.\\C:\\secret.txt"));
    assert(!sbp_path_safe(L"\\\\server\\share\\secret.txt"));
    assert(!sbp_path_safe(L"C:\\demo\\file.txt:stream"));
    assert(!sbp_path_safe(L"C:\\demo\\..\\secret.txt"));
    assert(!sbp_path_safe(L"C:\\demo\\bad\tname.txt"));
    assert(wcscmp(sbp_kind_label(SBP_KIND_EXECUTABLE), L"Executable") == 0);

    // ---- Synthetic workspace: only .build\preview-test ----
    wchar_t cwd[MAX_PATH];
    assert(GetCurrentDirectoryW(MAX_PATH, cwd) != 0);
    wchar_t root[MAX_PATH];
    join_path(root, MAX_PATH, cwd, L".build");
    wchar_t dir[MAX_PATH];
    join_path(dir, MAX_PATH, root, L"preview-test");
    (void)CreateDirectoryW(root, NULL);
    (void)CreateDirectoryW(dir, NULL);
    assert(GetFileAttributesW(dir) != INVALID_FILE_ATTRIBUTES);

    wchar_t text_path[MAX_PATH];
    join_path(text_path, MAX_PATH, dir, L"preview-note.txt");
    static const char note[] = "Switchblade preview self-test\r\nLine two: synthetic only.\r\n";
    assert(write_all(text_path, note, (DWORD)(sizeof(note) - 1u)));

    // 2x2 24bpp BMP, bottom-up rows padded to 4 bytes.
    wchar_t bmp_path[MAX_PATH];
    join_path(bmp_path, MAX_PATH, dir, L"preview-check.bmp");
    uint8_t bmp[70];
    memset(bmp, 0, sizeof(bmp));
    bmp[0] = 'B'; bmp[1] = 'M';
    *(uint32_t *)(bmp + 2) = 70u;
    *(uint32_t *)(bmp + 10) = 54u;
    *(uint32_t *)(bmp + 14) = 40u;
    *(int32_t *)(bmp + 18) = 2;
    *(int32_t *)(bmp + 22) = 2;
    *(uint16_t *)(bmp + 26) = 1u;
    *(uint16_t *)(bmp + 28) = 24u;
    *(uint32_t *)(bmp + 34) = 16u;
    bmp[54] = 0x00; bmp[55] = 0x00; bmp[56] = 0xFF; // bottom-left red
    bmp[57] = 0x00; bmp[58] = 0xFF; bmp[59] = 0x00; // bottom-right green
    bmp[62] = 0xFF; bmp[63] = 0x00; bmp[64] = 0x00; // top-left blue
    bmp[65] = 0xFF; bmp[66] = 0xFF; bmp[67] = 0xFF; // top-right white
    assert(write_all(bmp_path, bmp, (DWORD)sizeof(bmp)));

    wchar_t exe_path[MAX_PATH];
    join_path(exe_path, MAX_PATH, dir, L"preview-not-executed.exe");
    static const char fake_exe[] = "MZ synthetic metadata only\0";
    assert(write_all(exe_path, fake_exe, (DWORD)(sizeof(fake_exe) - 1u)));

    // ---- Offscreen renders: text, image, folder and executable metadata ----
    uint8_t text_u8[1024]; uint64_t text_len = 0; utf8_of(text_path, text_u8, sizeof(text_u8), &text_len);
    uint8_t bmp_u8[1024]; uint64_t bmp_len = 0; utf8_of(bmp_path, bmp_u8, sizeof(bmp_u8), &bmp_len);
    uint8_t exe_u8[1024]; uint64_t exe_len = 0; utf8_of(exe_path, exe_u8, sizeof(exe_u8), &exe_len);
    uint8_t dir_u8[1024]; uint64_t dir_len = 0; utf8_of(dir, dir_u8, sizeof(dir_u8), &dir_len);

    wchar_t text_png[MAX_PATH]; join_path(text_png, MAX_PATH, dir, L"render-text.png");
    wchar_t image_png[MAX_PATH]; join_path(image_png, MAX_PATH, dir, L"render-image.png");
    wchar_t folder_png[MAX_PATH]; join_path(folder_png, MAX_PATH, dir, L"render-folder.png");
    wchar_t exe_png[MAX_PATH]; join_path(exe_png, MAX_PATH, dir, L"render-exe.png");
    uint8_t text_out[1024]; uint64_t text_out_len = 0; utf8_of(text_png, text_out, sizeof(text_out), &text_out_len);
    uint8_t image_out[1024]; uint64_t image_out_len = 0; utf8_of(image_png, image_out, sizeof(image_out), &image_out_len);
    uint8_t folder_out[1024]; uint64_t folder_out_len = 0; utf8_of(folder_png, folder_out, sizeof(folder_out), &folder_out_len);
    uint8_t exe_out[1024]; uint64_t exe_out_len = 0; utf8_of(exe_png, exe_out, sizeof(exe_out), &exe_out_len);

    assert(switchblade_win_preview_render_offscreen(text_u8, text_len, text_out, text_out_len, 900, 680) == 1);
    assert(switchblade_win_preview_render_offscreen(bmp_u8, bmp_len, image_out, image_out_len, 900, 680) == 1);
    assert(switchblade_win_preview_render_offscreen(dir_u8, dir_len, folder_out, folder_out_len, 900, 680) == 1);
    assert(switchblade_win_preview_render_offscreen(exe_u8, exe_len, exe_out, exe_out_len, 900, 680) == 1);
    DWORD text_size = 0, image_size = 0, folder_size = 0, exe_size = 0;
    assert(file_has_png_prefix(text_png, &text_size));
    assert(file_has_png_prefix(image_png, &image_size));
    assert(file_has_png_prefix(folder_png, &folder_size));
    assert(file_has_png_prefix(exe_png, &exe_size));
    printf("preview png bytes: text=%lu image=%lu folder=%lu exe=%lu\n",
           (unsigned long)text_size, (unsigned long)image_size,
           (unsigned long)folder_size, (unsigned long)exe_size);

    // Unsafe paths are rejected before any file is opened.
    wchar_t unsafe[MAX_PATH];
    join_path(unsafe, MAX_PATH, dir, L"..\\preview-note.txt");
    uint8_t unsafe_u8[1024]; uint64_t unsafe_len = 0; utf8_of(unsafe, unsafe_u8, sizeof(unsafe_u8), &unsafe_len);
    assert(switchblade_win_preview_render_offscreen(unsafe_u8, unsafe_len, text_out, text_out_len, 900, 680) == 0);

    // Headless Quick Look must not create or show a window, and the synthetic file is never run.
    SetEnvironmentVariableW(L"SWITCHBLADE_HEADLESS", L"1");
    assert(switchblade_mac_quicklook(0, text_u8, text_len) == 0);
    assert(switchblade_win_preview_visible() == 0);
    switchblade_win_preview_close();
    SetEnvironmentVariableW(L"SWITCHBLADE_HEADLESS", NULL);

    printf("preview_win_test: ok\n");
    return 0;
}
