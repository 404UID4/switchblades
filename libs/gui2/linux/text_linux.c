#define _POSIX_C_SOURCE 200809L
#include "gui2_linux.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include <hb.h>
#include <hb-ft.h>

#define FONT_SLOTS 96u
#define GLYPH_CAP  8192u

// TextRun.face slots, matching libs/ui/mac/metal_mac.m: 0..3 regular..bold, 4 mono, 5 light,
// 6 regular with tabular figures, 7 italic, 8 medium italic, 9 serif, 10 serif semibold,
// 11 serif italic, 12 medium and 13 light with tabular figures (light draws regular here).
#define FACE_MONO           4u
#define FACE_TABULAR        6u
#define FACE_ITALIC         7u
#define FACE_ITALIC_MEDIUM  8u
#define FACE_SERIF          9u
#define FACE_SERIF_BOLD     10u
#define FACE_SERIF_ITALIC   11u
#define FACE_TABULAR_MEDIUM 12u
#define FACE_TABULAR_LIGHT  13u

typedef struct {
    uint64_t   key;
    FT_Face    ft_face;
    hb_font_t *hb_font;
    float      ascent_px;
    float      descent_px;
    float      line_h_px;
    float      cap_px;
    // Shape with the OpenType `tnum` feature so every figure takes one advance.
    bool       tnum;
    // An italic slot whose family has no italic file: glyphs are sheared 12° when rasterized.
    bool       oblique;
    uint32_t   used;
    uint64_t   lru;
} FontSlot;

typedef struct {
    uint64_t key;
    uint16_t u0, v0;
    uint16_t w, h;
    int16_t  bearing_x;
    int16_t  bearing_y;
    bool     used;
} GlyphEntry;

struct Gui2LinuxText {
    FT_Library   ft;
    char         sans_reg[512];
    char         sans_med[512];
    char         sans_semi[512];
    char         sans_bold[512];
    char         mono_reg[512];
    char         sans_ital[512];
    char         sans_med_ital[512];
    char         serif_reg[512];
    char         serif_bold[512];
    char         serif_ital[512];
    char         fallback_reg[512];
    FontSlot     fonts[FONT_SLOTS];
    uint64_t     lru_tick;
    GlyphEntry   glyphs[GLYPH_CAP];
    uint8_t     *atlas;
    uint32_t     pen_x, pen_y, shelf_h;
    bool         dirty;
    bool         reset_pending;
    hb_buffer_t *hb_buf;
};

static bool fc_find(const char *pat_str, char *out, size_t out_sz) {
    FcPattern *pat = FcNameParse((const FcChar8 *)pat_str);
    if (!pat) return false;
    FcConfigSubstitute(NULL, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult res;
    FcPattern *m = FcFontMatch(NULL, pat, &res);
    bool ok = false;
    if (m) {
        FcChar8 *file = NULL;
        if (FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch && file) {
            snprintf(out, out_sz, "%s", (const char *)file);
            ok = true;
        }
        FcPatternDestroy(m);
    }
    FcPatternDestroy(pat);
    return ok;
}

static float srgb_to_linear(uint8_t c) {
    float x = (float)c / 255.0f;
    return (x <= 0.04045f) ? (x / 12.92f) : powf((x + 0.055f) / 1.055f, 2.4f);
}

static blood_f16x4 rgba8_to_p3_premul(const uint8_t rgba[4]) {
    float sr = srgb_to_linear(rgba[0]);
    float sg = srgb_to_linear(rgba[1]);
    float sb = srgb_to_linear(rgba[2]);
    float a  = (float)rgba[3] / 255.0f;
    // Same sRGB->P3 D65 matrix as gui2/slab.blood so text and quads share identical chromaticity!
    float pr = 0.8224620f * sr + 0.1775380f * sg;
    float pg = 0.0331942f * sr + 0.9668058f * sg;
    float pb = 0.0170826f * sr + 0.0723974f * sg + 0.9105199f * sb;
    return (blood_f16x4){ (_Float16)(pr * a), (_Float16)(pg * a), (_Float16)(pb * a), (_Float16)a };
}

Gui2LinuxText *gui2_linux_text_create(void) {
    Gui2LinuxText *t = (Gui2LinuxText *)calloc(1, sizeof(Gui2LinuxText));
    if (!t) return NULL;
    if (FT_Init_FreeType(&t->ft) != 0) { free(t); return NULL; }
    FcInit();
    // Check bundled fonts beside the executable (<exe_dir>/fonts/) first so bare Linux installs match macOS out of the box!
    char exe_dir[512] = { 0 };
    ssize_t el = readlink("/proc/self/exe", exe_dir, sizeof(exe_dir) - 1);
    if (el > 0) {
        exe_dir[el] = 0;
        char *sl = strrchr(exe_dir, '/');
        if (sl) *sl = 0;
    }
    #define TRY_BUNDLED(dst, fname) ({ \
        bool _ok = false; \
        if (exe_dir[0]) { \
            snprintf((dst), sizeof(dst), "%s/fonts/%s", exe_dir, (fname)); \
            if (access((dst), R_OK) == 0) _ok = true; else (dst)[0] = 0; \
        } _ok; })
    if (!TRY_BUNDLED(t->sans_reg, "Inter-Regular.otf") && !TRY_BUNDLED(t->sans_reg, "Inter-Regular.ttf") &&
        !fc_find("Inter:weight=regular", t->sans_reg, sizeof(t->sans_reg))) {
        fc_find("sans-serif:weight=regular", t->sans_reg, sizeof(t->sans_reg));
    }
    if (!TRY_BUNDLED(t->sans_med, "Inter-Medium.otf") && !TRY_BUNDLED(t->sans_med, "Inter-Medium.ttf") &&
        !fc_find("Inter:weight=medium", t->sans_med, sizeof(t->sans_med))) {
        snprintf(t->sans_med, sizeof(t->sans_med), "%s", t->sans_reg);
    }
    if (!TRY_BUNDLED(t->sans_semi, "Inter-SemiBold.otf") && !TRY_BUNDLED(t->sans_semi, "Inter-SemiBold.ttf") &&
        !fc_find("Inter:weight=semibold", t->sans_semi, sizeof(t->sans_semi))) {
        if (!fc_find("Inter:weight=bold", t->sans_semi, sizeof(t->sans_semi)))
            snprintf(t->sans_semi, sizeof(t->sans_semi), "%s", t->sans_reg);
    }
    if (!TRY_BUNDLED(t->sans_bold, "Inter-Bold.otf") && !TRY_BUNDLED(t->sans_bold, "Inter-Bold.ttf") &&
        !fc_find("Inter:weight=bold", t->sans_bold, sizeof(t->sans_bold))) {
        snprintf(t->sans_bold, sizeof(t->sans_bold), "%s", t->sans_semi);
    }
    if (!TRY_BUNDLED(t->mono_reg, "JetBrainsMono-Regular.ttf") &&
        !fc_find("JetBrains Mono:weight=regular", t->mono_reg, sizeof(t->mono_reg))) {
        if (!fc_find("monospace:weight=regular", t->mono_reg, sizeof(t->mono_reg)))
            snprintf(t->mono_reg, sizeof(t->mono_reg), "%s", t->sans_reg);
    }
    if (!TRY_BUNDLED(t->sans_ital, "Inter-Italic.otf") && !TRY_BUNDLED(t->sans_ital, "Inter-Italic.ttf") &&
        !fc_find("Inter:weight=regular:slant=italic", t->sans_ital, sizeof(t->sans_ital))) {
        if (!fc_find("sans-serif:weight=regular:slant=italic", t->sans_ital, sizeof(t->sans_ital)))
            snprintf(t->sans_ital, sizeof(t->sans_ital), "%s", t->sans_reg);
    }
    if (!TRY_BUNDLED(t->sans_med_ital, "Inter-MediumItalic.otf") && !TRY_BUNDLED(t->sans_med_ital, "Inter-MediumItalic.ttf") &&
        !fc_find("Inter:weight=medium:slant=italic", t->sans_med_ital, sizeof(t->sans_med_ital))) {
        snprintf(t->sans_med_ital, sizeof(t->sans_med_ital), "%s", t->sans_ital);
    }
    // Apple's New York is macOS-only; the system serif (Noto Serif, DejaVu Serif) stands in for it.
    if (!fc_find("serif:weight=regular", t->serif_reg, sizeof(t->serif_reg))) {
        snprintf(t->serif_reg, sizeof(t->serif_reg), "%s", t->sans_reg);
    }
    // Fontconfig answers the nearest weight, so a serif without a semibold resolves to its bold.
    if (!fc_find("serif:weight=semibold", t->serif_bold, sizeof(t->serif_bold))) {
        snprintf(t->serif_bold, sizeof(t->serif_bold), "%s", t->serif_reg);
    }
    if (!fc_find("serif:weight=regular:slant=italic", t->serif_ital, sizeof(t->serif_ital))) {
        snprintf(t->serif_ital, sizeof(t->serif_ital), "%s", t->serif_reg);
    }
    #undef TRY_BUNDLED
    if (!fc_find("DejaVu Sans:weight=regular", t->fallback_reg, sizeof(t->fallback_reg))) {
        snprintf(t->fallback_reg, sizeof(t->fallback_reg), "%s", t->sans_reg);
    }
    t->atlas = (uint8_t *)calloc((size_t)GUI2_LINUX_GLYPH_ATLAS_DIM * GUI2_LINUX_GLYPH_ATLAS_DIM, 1);
    t->hb_buf = hb_buffer_create();
    if (!t->atlas || !t->hb_buf) { gui2_linux_text_destroy(t); return NULL; }
    t->pen_x = 1; t->pen_y = 1; t->shelf_h = 0; t->dirty = true;
    return t;
}

static void text_atlas_reset(Gui2LinuxText *t) {
    memset(t->atlas, 0, (size_t)GUI2_LINUX_GLYPH_ATLAS_DIM * GUI2_LINUX_GLYPH_ATLAS_DIM);
    memset(t->glyphs, 0, sizeof(t->glyphs));
    t->pen_x = 1u;
    t->pen_y = 1u;
    t->shelf_h = 0u;
    t->dirty = true;
    t->reset_pending = false;
}

void gui2_linux_text_destroy(Gui2LinuxText *t) {
    if (!t) return;
    for (uint32_t i = 0; i < FONT_SLOTS; i++) {
        if (t->fonts[i].used) {
            if (t->fonts[i].hb_font) hb_font_destroy(t->fonts[i].hb_font);
            if (t->fonts[i].ft_face) FT_Done_Face(t->fonts[i].ft_face);
        }
    }
    if (t->hb_buf) hb_buffer_destroy(t->hb_buf);
    if (t->ft) FT_Done_FreeType(t->ft);
    free(t->atlas);
    free(t);
}

// True when slot `face` draws slanted glyphs, whose ink overhangs their advance on both sides.
static inline bool face_is_italic(uint8_t face) {
    return face == FACE_ITALIC || face == FACE_ITALIC_MEDIUM || face == FACE_SERIF_ITALIC;
}

static FontSlot *get_font(Gui2LinuxText *t, uint16_t size_milli, uint8_t weight, float scale, bool fallback) {
    float pt = (float)size_milli / 16.0f;
    if (pt < 6.0f) pt = 6.0f;
    uint32_t px_q4 = (uint32_t)fmaxf(64.0f, roundf(pt * scale * 4.0f));
    uint8_t wkey = fallback ? 255u : weight;
    uint64_t key = ((uint64_t)px_q4 << 8) | (uint64_t)wkey;

    uint32_t empty_ix = FONT_SLOTS, lru_ix = 0;
    uint64_t best_lru = UINT64_MAX;
    for (uint32_t i = 0; i < FONT_SLOTS; i++) {
        if (t->fonts[i].used && t->fonts[i].key == key) {
            t->fonts[i].lru = ++t->lru_tick;
            return &t->fonts[i];
        }
        if (!t->fonts[i].used && empty_ix == FONT_SLOTS) empty_ix = i;
        if (t->fonts[i].used && t->fonts[i].lru < best_lru) { best_lru = t->fonts[i].lru; lru_ix = i; }
    }

    uint32_t slot = (empty_ix < FONT_SLOTS) ? empty_ix : lru_ix;
    if (t->fonts[slot].used) {
        if (t->fonts[slot].hb_font) hb_font_destroy(t->fonts[slot].hb_font);
        if (t->fonts[slot].ft_face) FT_Done_Face(t->fonts[slot].ft_face);
        memset(&t->fonts[slot], 0, sizeof(FontSlot));
    }

    const char *path = t->sans_reg;
    if (fallback) path = t->fallback_reg;
    else if (weight == FACE_MONO) path = t->mono_reg;
    else if (weight == 3u) path = t->sans_bold;
    else if (weight == 2u) path = t->sans_semi;
    else if (weight == 1u || weight == FACE_TABULAR_MEDIUM) path = t->sans_med;
    else if (weight == FACE_ITALIC) path = t->sans_ital;
    else if (weight == FACE_ITALIC_MEDIUM) path = t->sans_med_ital;
    else if (weight == FACE_SERIF) path = t->serif_reg;
    else if (weight == FACE_SERIF_BOLD) path = t->serif_bold;
    else if (weight == FACE_SERIF_ITALIC) path = t->serif_ital;

    FT_Face face = NULL;
    if (FT_New_Face(t->ft, path, 0, &face) != 0) return NULL;
    FT_Set_Char_Size(face, 0, (FT_F26Dot6)roundf(((float)px_q4 / 4.0f) * 64.0f), 72, 72);

    t->fonts[slot].key = key;
    t->fonts[slot].ft_face = face;
    t->fonts[slot].hb_font = hb_ft_font_create_referenced(face);
    t->fonts[slot].ascent_px = (float)face->size->metrics.ascender / 64.0f;
    t->fonts[slot].descent_px = -(float)face->size->metrics.descender / 64.0f;
    t->fonts[slot].line_h_px = fmaxf((float)face->size->metrics.height / 64.0f,
                                     (t->fonts[slot].ascent_px + t->fonts[slot].descent_px) * 1.15f);
    float cap_px = 0.0f;
    const TT_OS2 *os2 = (const TT_OS2 *)FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    if (os2 && os2->version >= 2u && os2->version != 0xFFFFu && os2->sCapHeight > 0 && face->units_per_EM > 0u) {
        cap_px = (float)FT_MulFix(os2->sCapHeight, face->size->metrics.y_scale) / 64.0f;
    }
    if (!(cap_px > 0.0f)) {
        FT_UInt h_gid = FT_Get_Char_Index(face, 'H');
        if (h_gid != 0u && FT_Load_Glyph(face, h_gid, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0) {
            if (face->glyph->metrics.horiBearingY > 0) {
                cap_px = (float)face->glyph->metrics.horiBearingY / 64.0f;
            } else if (face->glyph->metrics.height > 0) {
                cap_px = (float)face->glyph->metrics.height / 64.0f;
            }
        }
    }
    t->fonts[slot].cap_px = cap_px;
    t->fonts[slot].tnum = !fallback && (weight == FACE_TABULAR || weight == FACE_TABULAR_MEDIUM || weight == FACE_TABULAR_LIGHT);
    t->fonts[slot].oblique = !fallback && face_is_italic(weight) && (face->style_flags & FT_STYLE_FLAG_ITALIC) == 0;
    t->fonts[slot].used = 1;
    t->fonts[slot].lru = ++t->lru_tick;
    return &t->fonts[slot];
}

static GlyphEntry *raster_glyph(Gui2LinuxText *t, FontSlot *fs, uint32_t gid, uint32_t subbin) {
    uint64_t key = (fs->key << 24) | ((uint64_t)(gid & 0xFFFFFu) << 2) | (subbin & 3u);
    uint32_t h = (uint32_t)((key * 11400714819323198485uLL) >> 51) & (GLYPH_CAP - 1u);
    for (uint32_t probe = 0; probe < 48u; probe++) {
        uint32_t ix = (h + probe) & (GLYPH_CAP - 1u);
        if (t->glyphs[ix].used && t->glyphs[ix].key == key) return &t->glyphs[ix];
        if (!t->glyphs[ix].used) {
            FT_Vector delta = { (FT_Pos)(subbin * 16), 0 };
            // 16.16 shear of tan(12°) for an oblique stand-in; a true italic face draws as it is.
            FT_Matrix shear = { 0x10000, 0x3666, 0, 0x10000 };
            FT_Set_Transform(fs->ft_face, fs->oblique ? &shear : NULL, &delta);
            // Light hinting preserves exact Inter/JetBrains Mono glyph proportions without blurry stems!
            if (FT_Load_Glyph(fs->ft_face, gid, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) != 0) return NULL;
            if (FT_Render_Glyph(fs->ft_face->glyph, FT_RENDER_MODE_NORMAL) != 0) return NULL;
            FT_Bitmap *bm = &fs->ft_face->glyph->bitmap;
            uint32_t gw = bm->width, gh = bm->rows;
            GlyphEntry *e = &t->glyphs[ix];
            if (gw == 0 || gh == 0) {
                e->key = key; e->used = true;
                e->u0 = 0; e->v0 = 0; e->w = 0; e->h = 0;
                e->bearing_x = (int16_t)fs->ft_face->glyph->bitmap_left;
                e->bearing_y = (int16_t)fs->ft_face->glyph->bitmap_top;
                return e;
            }
            if (gw + 3u > GUI2_LINUX_GLYPH_ATLAS_DIM || gh + 3u > GUI2_LINUX_GLYPH_ATLAS_DIM) return NULL;

            uint32_t px = t->pen_x, py = t->pen_y, sh = t->shelf_h;
            if (px + gw + 2u >= GUI2_LINUX_GLYPH_ATLAS_DIM) {
                px = 1u; py += sh + 2u; sh = 0u;
            }
            if (py + gh + 2u >= GUI2_LINUX_GLYPH_ATLAS_DIM) {
                // Defer full-atlas clear to the next frame start so glyphs already emitted in this frame keep valid UVs.
                t->reset_pending = true;
                return NULL;
            }
            e->key = key; e->used = true;
            e->w = (uint16_t)gw; e->h = (uint16_t)gh;
            e->bearing_x = (int16_t)fs->ft_face->glyph->bitmap_left;
            e->bearing_y = (int16_t)fs->ft_face->glyph->bitmap_top;
            e->u0 = (uint16_t)px;
            e->v0 = (uint16_t)py;
            for (uint32_t r = 0; r < gh; r++) {
                memcpy(t->atlas + (size_t)(py + r) * GUI2_LINUX_GLYPH_ATLAS_DIM + px,
                       bm->buffer + (size_t)r * (size_t)bm->pitch, gw);
            }
            t->pen_x = px + gw + 2u;
            t->pen_y = py;
            t->shelf_h = gh > sh ? gh : sh;
            t->dirty = true;
            return e;
        }
    }
    t->reset_pending = true;
    return NULL;
}

static uint32_t utf8_decode_at(const uint8_t *s, uint32_t len, uint32_t i) {
    if (i >= len) return 0;
    uint8_t c = s[i];
    if (c < 0x80u) return c;
    if ((c & 0xE0u) == 0xC0u && i + 1 < len) return ((uint32_t)(c & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu);
    if ((c & 0xF0u) == 0xE0u && i + 2 < len) return ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu);
    if ((c & 0xF8u) == 0xF0u && i + 3 < len) return ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(s[i + 1] & 0x3Fu) << 12) | ((uint32_t)(s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu);
    return c;
}

static float glyph_advance_px(FontSlot *fb, const uint8_t *utf8, uint32_t len, const hb_glyph_info_t *gi, const hb_glyph_position_t *gp) {
    if (gi->codepoint == 0 && fb) {
        uint32_t cp = utf8_decode_at(utf8, len, gi->cluster);
        FT_UInt fgid = FT_Get_Char_Index(fb->ft_face, cp);
        if (fgid && FT_Load_Glyph(fb->ft_face, fgid, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0) {
            return (float)fb->ft_face->glyph->advance.x / 64.0f;
        }
    }
    return (float)gp->x_advance / 64.0f;
}

static float shape_and_measure_px(
    Gui2LinuxText *t, FontSlot *fs, FontSlot *fb, const uint8_t *utf8, uint32_t len,
    hb_glyph_info_t **out_info, hb_glyph_position_t **out_pos, unsigned int *out_count
) {
    hb_buffer_clear_contents(t->hb_buf);
    hb_buffer_add_utf8(t->hb_buf, (const char *)utf8, (int)len, 0, (int)len);
    hb_buffer_guess_segment_properties(t->hb_buf);
    hb_feature_t tnum = { HB_TAG('t', 'n', 'u', 'm'), 1u, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END };
    hb_shape(fs->hb_font, t->hb_buf, fs->tnum ? &tnum : NULL, fs->tnum ? 1u : 0u);
    unsigned int count = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(t->hb_buf, &count);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(t->hb_buf, &count);
    float adv = 0.0f;
    for (unsigned int i = 0; i < count; i++) {
        adv += glyph_advance_px(fb, utf8, len, &info[i], &pos[i]);
    }
    if (out_info) *out_info = info;
    if (out_pos) *out_pos = pos;
    if (out_count) *out_count = count;
    return adv;
}

bool gui2_linux_text_metrics(Gui2LinuxText *t, uint16_t size_milli, uint8_t face, float scale, float out[4]) {
    if (!t || !size_milli || !out || !(scale > 0.0f) || !isfinite(scale)) return false;
    FontSlot *f = get_font(t, size_milli, face, scale, false);
    if (!f) return false;
    float ascent = f->ascent_px / scale;
    float descent = fmaxf(f->descent_px / scale, 0.0f);
    float leading = fmaxf(f->line_h_px / scale - ascent - descent, 0.0f);
    float cap = f->cap_px / scale;
    if (!isfinite(ascent) || !(ascent > 0.0f) || !isfinite(descent) || !isfinite(leading) || !isfinite(cap)) return false;
    out[0] = ascent;
    out[1] = descent;
    out[2] = leading;
    out[3] = cap;
    return true;
}

uint64_t gui2_linux_text_measure_milli(Gui2LinuxText *t, const uint8_t *utf8, uint32_t len, uint16_t size_milli, uint8_t weight, float scale) {
    if (!t || !utf8 || len == 0) return 0;
    FontSlot *fs = get_font(t, size_milli, weight, scale, false);
    if (!fs) return 0;
    FontSlot *fb = get_font(t, size_milli, weight, scale, true);
    float px = shape_and_measure_px(t, fs, fb, utf8, len, NULL, NULL, NULL);
    float pt = px / fmaxf(scale, 1.0f);
    return (uint64_t)fmaxf(0.0f, roundf(pt * 16.0f));
}

static bool text_is_uniform_rtl(const uint8_t *utf8, uint32_t len) {
    if (len == 0) return false;
    for (uint32_t i = 0; i < len; ) {
        uint8_t b0 = utf8[i];
        if (b0 < 0xC2u || b0 > 0xF4u) return false;
        uint32_t step = (b0 < 0xE0u) ? 2u : ((b0 < 0xF0u) ? 3u : 4u);
        if (step > len - i) return false;
        if (b0 == 0xE0u && utf8[i + 1] < 0xA0u) return false;
        for (uint32_t j = 1; j < step; j++) {
            if ((utf8[i + j] & 0xC0u) != 0x80u) return false;
        }
        uint32_t cp = utf8_decode_at(utf8, len, i);
        i += step;
        if ((cp >= 0x0660u && cp <= 0x0669u) || (cp >= 0x06F0u && cp <= 0x06F9u)) return false;
        bool rtl = (cp >= 0x0590u && cp <= 0x08FFu) ||
                   (cp >= 0xFB1Du && cp <= 0xFDFFu) ||
                   (cp >= 0xFE70u && cp <= 0xFEFFu);
        if (!rtl) return false;
    }
    return true;
}

// HarfBuzz cluster-level caret offsets for uniform RTL runs. Shaping the full run once
// avoids contextual Arabic width inversions (e.g. final vs medial beh in DejaVu Sans)
// that occur when measuring isolated prefixes. Mixed/LTR text returns 0 for UAX #9.
uint64_t gui2_linux_text_field_offsets(
    Gui2LinuxText *t, const uint8_t *utf8, uint32_t len, uint16_t size_milli,
    uint8_t weight, float scale, const uint64_t *bytes, uint64_t count, float *out, uint64_t cap
) {
    if (!t || !utf8 || len == 0 || len > 1048576u || !size_milli || !bytes || !out || count == 0 || count > cap) {
        return 0;
    }
    for (uint64_t k = 0; k < count; k++) {
        if (bytes[k] > (uint64_t)len || (k > 0 && bytes[k] <= bytes[k - 1])) return 0;
    }
    if (!text_is_uniform_rtl(utf8, len)) return 0;
    FontSlot *fs = get_font(t, size_milli, weight, scale, false);
    if (!fs) return 0;
    FontSlot *fb = get_font(t, size_milli, weight, scale, true);
    hb_glyph_info_t *info = NULL;
    hb_glyph_position_t *pos = NULL;
    unsigned int n = 0;
    (void)shape_and_measure_px(t, fs, fb, utf8, len, &info, &pos, &n);
    if (n == 0 || !info || !pos || hb_buffer_get_direction(t->hb_buf) != HB_DIRECTION_RTL) return 0;
    float inv_scale = 1.0f / fmaxf(scale, 1.0f);
    uint64_t k = count;
    while (k > 0 && bytes[k - 1] == (uint64_t)len) out[--k] = 0.0f;
    uint32_t c_hi = len;
    float x = 0.0f;
    for (unsigned int i = 0; i < n; ) {
        uint32_t c_lo = info[i].cluster;
        if (c_lo >= c_hi) return 0;
        float x0 = x;
        while (i < n && info[i].cluster == c_lo) {
            x += glyph_advance_px(fb, utf8, len, &info[i], &pos[i]);
            i++;
        }
        float x1 = x;
        float span = (float)(c_hi - c_lo);
        while (k > 0 && bytes[k - 1] >= (uint64_t)c_lo) {
            float frac = (float)(bytes[k - 1] - (uint64_t)c_lo) / span;
            out[--k] = (x1 - (x1 - x0) * frac) * inv_scale;
        }
        c_hi = c_lo;
    }
    if (c_hi != 0 || k != 0) return 0;
    return count;
}

static uint32_t push_glyph_inst(
    Gui2LinuxText *t, FontSlot *fs, uint32_t gid, float gx, float gy,
    blood_f16x4 col, uint32_t clip_ix, GlyphInst *out_glyphs, uint32_t gn
) {
    float fl_x = floorf(gx);
    uint32_t subbin = (uint32_t)floorf((gx - fl_x) * 4.0f) & 3u;
    GlyphEntry *ge = raster_glyph(t, fs, gid, subbin);
    if (!ge || ge->w == 0 || ge->h == 0) return gn;
    float inv_dim = 1.0f / (float)GUI2_LINUX_GLYPH_ATLAS_DIM;
    out_glyphs[gn++] = (GlyphInst){
        .pos = (blood_f32x2){ fl_x + (float)ge->bearing_x, gy - (float)ge->bearing_y },
        .color = col,
        .size = (blood_f16x2){ (_Float16)ge->w, (_Float16)ge->h },
        .uv_pos = (blood_f16x2){ (_Float16)((float)ge->u0 * inv_dim), (_Float16)((float)ge->v0 * inv_dim) },
        .uv_size = (blood_f16x2){ (_Float16)((float)ge->w * inv_dim), (_Float16)((float)ge->h * inv_dim) },
        .clip_ix = clip_ix,
    };
    return gn;
}

static uint32_t emit_shaped(
    Gui2LinuxText *t, FontSlot *fs, FontSlot *fb,
    const uint8_t *utf8, uint32_t len,
    float box_x_px, float box_w_px, float baseline_px,
    uint8_t align, blood_f16x4 col,
    uint32_t clip_ix, bool truncate,
    GlyphInst *out_glyphs, uint32_t gn, uint32_t glyph_cap
) {
    if (len == 0) return gn;
    unsigned int count = 0;
    hb_glyph_info_t *info = NULL;
    hb_glyph_position_t *pos = NULL;
    float total_w_px = shape_and_measure_px(t, fs, fb, utf8, len, &info, &pos, &count);

    // Ellipsis truncation when single-line text overflows rect.w (matches CoreText CTLineCreateTruncatedLine!)
    bool need_trunc = truncate && box_w_px > 20.0f && total_w_px > box_w_px + 2.0f;
    float ell_w = 0.0f;
    FT_UInt ell_gid = 0;
    if (need_trunc) {
        ell_gid = FT_Get_Char_Index(fs->ft_face, 0x2026u); // '…'
        if (ell_gid && FT_Load_Glyph(fs->ft_face, ell_gid, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0) {
            ell_w = (float)fs->ft_face->glyph->advance.x / 64.0f;
        }
    }

    float pen_x = box_x_px;
    if (!need_trunc) {
        if (align == 1u) pen_x = box_x_px + (box_w_px - total_w_px) * 0.5f;
        else if (align == 2u) pen_x = box_x_px + (box_w_px - total_w_px);
    }

    float limit_x = box_x_px + box_w_px - ell_w;

    for (unsigned int i = 0; i < count && gn < glyph_cap; i++) {
        FontSlot *use_fs = fs;
        uint32_t gid = info[i].codepoint;
        float adv = (float)pos[i].x_advance / 64.0f;
        if (gid == 0 && fb) {
            uint32_t cp = utf8_decode_at(utf8, len, info[i].cluster);
            FT_UInt fgid = FT_Get_Char_Index(fb->ft_face, cp);
            if (fgid) {
                use_fs = fb;
                gid = fgid;
                if (FT_Load_Glyph(fb->ft_face, fgid, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0) {
                    adv = (float)fb->ft_face->glyph->advance.x / 64.0f;
                }
            }
        }
        if (need_trunc && pen_x + adv > limit_x) {
            if (ell_gid && gn < glyph_cap) {
                gn = push_glyph_inst(t, fs, ell_gid, pen_x, baseline_px, col, clip_ix, out_glyphs, gn);
            }
            break;
        }
        float gx = pen_x + (float)pos[i].x_offset / 64.0f;
        float gy = baseline_px - (float)pos[i].y_offset / 64.0f;
        gn = push_glyph_inst(t, use_fs, gid, gx, gy, col, clip_ix, out_glyphs, gn);
        pen_x += adv;
    }
    return gn;
}

uint32_t gui2_linux_text_shape_runs(
    Gui2LinuxText *t,
    const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint64_t text_len,
    bool overlay_layer,
    float scale,
    GlyphInst *out_glyphs, uint32_t glyph_start, uint32_t glyph_cap,
    ClipRect *out_clips, uint32_t *io_clip_count, uint32_t clip_cap, uint32_t frame_clips,
    bool *out_atlas_dirty
) {
    if (!t) return 0;
    if (!overlay_layer && glyph_start == 0 &&
        (t->reset_pending || t->pen_y + t->shelf_h + 96u >= GUI2_LINUX_GLYPH_ATLAS_DIM)) {
        text_atlas_reset(t);
    }
    uint32_t gn = glyph_start;
    uint32_t cn = io_clip_count ? *io_clip_count : 0;

    for (uint32_t ri = 0; ri < run_count; ri++) {
        const TextRun *tr = &runs[ri];
        if (tr->size_milli == 0u) continue;
        bool is_ov = (tr->align & GUI2_RUN_OV) != 0u;
        if (is_ov != overlay_layer) continue;
        if (tr->byte_len == 0 || (uint64_t)tr->byte_off + tr->byte_len > text_len) continue;
        FontSlot *fs = get_font(t, tr->size_milli, tr->face, scale, false);
        if (!fs) continue;
        FontSlot *fb = get_font(t, tr->size_milli, tr->face, scale, true);

        float dx = isfinite(tr->shift[0]) ? tr->shift[0] : 0.0f;
        float dy = isfinite(tr->shift[1]) ? tr->shift[1] : 0.0f;
        float pad_x = face_is_italic(tr->face) ? fmaxf(2.0f, (float)tr->size_milli / 16.0f * 0.25f) : 2.0f;
        blood_f32x4 ink = { tr->rect[0] + dx - pad_x, tr->rect[1] + dy - 4.0f, tr->rect[2] + pad_x * 2.0f, tr->rect[3] + 8.0f };
        uint32_t clip_ix;
        if (!gui2_run_clip(out_clips, &cn, clip_cap, frame_clips, ink, tr->clip,
                           (tr->align & UI_RUN_CLIP_INDEX) != 0u, &clip_ix)) continue;
        if (tr->fade_y > 0.0f && isfinite(tr->fade_y) && out_clips[clip_ix + 1u].rect[3] > 0) {
            clip_ix |= ((uint32_t)lrintf(fminf(255.0f, tr->fade_y) * 64.0f) & 0x3FFFu) << 16;
        }
        clip_ix |= (uint32_t)((tr->align >> 4) & 3u) << 30;

        uint8_t al = tr->align & 3u;
        float box_x_px = (tr->rect[0] + dx) * scale;
        float box_y_px = (tr->rect[1] + dy) * scale;
        float box_w_px = tr->rect[2] * scale;
        float box_h_px = tr->rect[3] * scale;
        float baseline_px = roundf(box_y_px + (box_h_px + fs->ascent_px - fs->descent_px) * 0.5f);

        blood_f16x4 col = rgba8_to_p3_premul(tr->rgba);
        // Keycaps & single-char glyphs never truncate; wider labels truncate cleanly with '…'.
        bool can_trunc = (tr->byte_len > 3u && tr->rect[2] >= 48.0f);

        gn = emit_shaped(
            t, fs, fb, text_bytes + tr->byte_off, tr->byte_len,
            box_x_px, box_w_px, baseline_px, al, col,
            clip_ix, can_trunc, out_glyphs, gn, glyph_cap
        );
    }

    if (io_clip_count) *io_clip_count = cn;
    if (out_atlas_dirty) *out_atlas_dirty = t->dirty;
    t->dirty = false;
    return gn - glyph_start;
}

const uint8_t *gui2_linux_text_atlas_pixels(const Gui2LinuxText *t) {
    return t ? t->atlas : NULL;
}
