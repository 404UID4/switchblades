#!/bin/sh
# Validate the actual shader bindings used by each Switchblade host.
set -eu
cd "$(dirname "$0")"

case "${1:---check}" in
    --check|--write-wgsl) ;;
    *) echo "usage: $0 [--check|--write-wgsl]" >&2; exit 2 ;;
esac

wgsl="../gui2/linux/shaders.wgsl"
msl="mac/shaders.metal.inc"
msl_types="mac/ui_types.metal.inc"
clips_h="ui_clips.h"

fail=0
need() {
    file="$1"
    needle="$2"
    if ! grep -Fq -- "$needle" "$file"; then
        printf 'shader-parity: missing %s in %s\n' "$needle" "$file" >&2
        fail=1
    fi
}

# 1. ClipRect ABI (32 B: rect + radii) on Metal and wgpu.
need "$msl_types" "struct ClipRect {"
need "$msl_types" "static_assert(sizeof(ClipRect) == 32,"
need "$msl" "device const ClipRect *clips"
need "$wgsl" "struct ClipRect {"
need "$wgsl" "var<storage, read> clips: array<ClipRect>;"
need "$wgsl" "let cut = (along - 0.5 * abs(sweep)) * length(v) + arc.w;"

# 2. Shared rounded-rect SDF clip_coverage helper + sharp AABB fast path (max_r <= 0.01).
for f in "$msl" "$wgsl"; do
    need "$f" "clip_coverage("
    need "$f" "max_r <= 0.01"
    need "$f" "qbox"
    need "$f" "1e9"
    need "$f" "quad_corner_radius("
    need "$f" "txb_srgb_cov("
    need "$f" "0x3FFFu"
    need "$f" "& 32u) != 0u"
    need "$f" ">> 16u"
    need "$f" "q.kind == 8u"
    need "$f" "wx_scene("
done
need "$wgsl" "clip_ix & 0xFFFFu"
need "$msl" "clip_ix & (drum ? 0x3FFFu : 0xFFFFu)"

# 3. Every primitive fragment shader invokes clip_coverage.
need_calls() {
    file="$1"
    min_calls="$2"
    count=$(grep -Fc "clip_coverage(" "$file" || true)
    if [ "$count" -lt "$min_calls" ]; then
        printf 'shader-parity: expected at least %s clip_coverage() occurrences in %s, found %s\n' \
            "$min_calls" "$file" "$count" >&2
        fail=1
    fi
}
# def + quad_fs + tri_fs + glyph_fs + icon_fs + stroke_fs + image_fs = 7
need_calls "$msl" 7
# Definition + quad + shared glyph/icon helper + stroke
need_calls "$wgsl" 4
need "$wgsl" "strokes: array<StrokeInst>"
need "$wgsl" "clip_coverage(clips[cix], in.pt, aa)"
need "$wgsl" "clip_coverage(clips[cslot], in.pt, aa)"
need "$wgsl" "clip_coverage(clips[slot], pt,"
need "../gui2/linux/wgpu_linux.c" '"stroke_vs", "stroke_fs"'

# 4. Clip-table capacity constant parity.
need "$clips_h" "#define UI_CLIP_CAP 16384u"
need "$clips_h" "#define UI_FLAG_CLIP_INDEX 32u"
need "$clips_h" "#define UI_RUN_CLIP_INDEX 0x40u"
need "$clips_h" "#define UI_ICON_CLIP_INDEX 0x40u"
need "$msl" "16384u"
need "$wgsl" "arrayLength(&clips)"

# 4b. Verify checked-in macOS metallib matches ui_types.metal.inc + shaders.metal.inc.
if command -v shasum >/dev/null 2>&1; then
    if ! sh mac/build-metallib.sh --check; then
        fail=1
    fi
fi

# The Linux host loads the escaped C header, not the .wgsl file.
python3 - "$wgsl" "${1:---check}" <<'PY'
import json, pathlib, sys
src = pathlib.Path(sys.argv[1])
header = src.with_name("shaders_wgsl.h")
expected = '#pragma once\nstatic const char gui2_shaders_wgsl[] =\n'
expected += ''.join('    ' + json.dumps(line + '\n', ensure_ascii=False) + '\n' for line in src.read_text().splitlines())
expected += '    "";\n'
if sys.argv[2] == "--write-wgsl":
    header.write_text(expected)
elif not header.is_file() or header.read_text() != expected:
    sys.exit("shader-parity: run sh libs/ui/build-shaders.sh --write-wgsl")
PY
[ "$fail" -eq 0 ] || exit 1

# 5. Validate WGSL via naga when available.
naga_bin="${NAGA:-}"
if [ -z "$naga_bin" ]; then
    if command -v naga >/dev/null 2>&1; then
        naga_bin="$(command -v naga)"
    elif [ -n "${HOME:-}" ] && [ -x "$HOME/.cargo/bin/naga" ]; then
        naga_bin="$HOME/.cargo/bin/naga"
    fi
fi

if [ -n "$naga_bin" ]; then
    tmp=$(mktemp -d "${TMPDIR:-/tmp}/ui-shaders.XXXXXXXX")
    trap 'rm -rf "$tmp"' EXIT
    cp "$wgsl" "$tmp/ui.wgsl"
    if ! "$naga_bin" "$tmp/ui.wgsl" >/dev/null; then
        printf 'shader-parity: naga validation failed for %s\n' "$wgsl" >&2
        fail=1
    else
        ver=$("$naga_bin" --version 2>/dev/null || echo "unknown")
        printf 'shader-parity: ok (naga %s validated %s)\n' "$ver" "$wgsl"
    fi
else
    printf 'shader-parity: ok (naga not installed; skipped WGSL parse check)\n'
fi

exit "$fail"