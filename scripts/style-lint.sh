#!/usr/bin/env bash
# Style lint: the house rules every switchblade source file owes the next reader.
#
#   scripts/style-lint.sh            audit src/, libs/switchblade_host/, AGENTS.md and README.md
#
# fast (a few grep passes), bash 3.2 / macOS compatible, and every failure prints
# the exact file:line so the fix is one jump away.
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

STATUS=0
VIOLATIONS=0

fail() { # <file> <line> <message>
  printf 'style-lint: %s:%s: %s\n' "$1" "$2" "$3" >&2
  STATUS=1
  VIOLATIONS=$((VIOLATIONS + 1))
}

# Every .blood file the build compiles, counted in one pass.
SRC_BLOOD=()
while IFS= read -r f; do
  SRC_BLOOD+=("$f")
done < <(find src -name '*.blood' -type f | sort)
SOURCES=("${SRC_BLOOD[@]}" libs/switchblade_host/*.blood)
[ -d dev ] && SOURCES+=(dev/*.blood)
if [ -d tools ]; then
  while IFS= read -r f; do
    SOURCES+=("$f")
  done < <(find tools -name '*.blood' -type f | sort)
fi
[ -f workspace.blood ] && SOURCES+=(workspace.blood)
CHECKED=${#SOURCES[@]}

# 1. Every source file fits in a screen-sized scroll: at most 800 lines.
while read -r lines f; do
  [ "$f" = "total" ] && continue
  if [ "$lines" -gt 800 ]; then
    fail "$f" 801 "$lines lines; split the file (max 800)"
  fi
done <<< "$(wc -l "${SOURCES[@]}")"

# 1b. Every macOS Objective-C and Linux C host module fits in <= 800 lines.
MAC_SOURCES=(libs/switchblade_host/mac/*.m libs/switchblade_host/mac/*.h)
CHECKED=$((CHECKED + ${#MAC_SOURCES[@]}))
while read -r lines f; do
  [ "$f" = "total" ] && continue
  if [ "$lines" -gt 800 ]; then
    fail "$f" 801 "$lines lines; split the file (max 800)"
  fi
done <<< "$(wc -l "${MAC_SOURCES[@]}")"

LINUX_SOURCES=(libs/gui2/linux/*.c libs/gui2/linux/*.h)
CHECKED=$((CHECKED + ${#LINUX_SOURCES[@]}))
while read -r lines f; do
  [ "$f" = "total" ] && continue
  # Generated C string-literal mirror of shaders.wgsl (libs/ui/build-shaders.sh --write-wgsl).
  [ "$f" = "libs/gui2/linux/shaders_wgsl.h" ] && continue
  if [ "$lines" -gt 800 ]; then
    fail "$f" 801 "$lines lines; split the file (max 800)"
  fi
done <<< "$(wc -l "${LINUX_SOURCES[@]}")"

# Production code is every src file but the tests, which may name raw ABI values.
scan() { # <extended-regex> <message> [allowed file]
  local hits file line rest
  hits=$(grep -nE "$1" "${SRC_BLOOD[@]}" 2>/dev/null) || return 0
  while IFS= read -r hit; do
    [ -n "$hit" ] || continue
    file=${hit%%:*}
    rest=${hit#*:}
    line=${rest%%:*}
    case "$file" in
      *_tests.blood) continue ;;
    esac
    if [ "${3:-}" != "" ] && [ "$file" = "$3" ]; then continue; fi
    fail "$file" "$line" "$2"
  done <<< "$hits"
}

# 2. Key chords compare to character literals, never decimal keycodes.
scan 'key == [0-9]+u32' "magic decimal keycode; compare to a char literal (key == 'x')"

# 3. ASCII classes and bytes come from std.text or char literals, never hand-rolled decimal ranges.
scan '>= (48|65|97)(u8)? &&' "raw ASCII range; use std.text.is_ascii_* or a char literal"
scan '\.byte\([^)]*\) == (9|10|13|3[2-9]|[4-9][0-9]|1[01][0-9]|12[0-6])(u8)?([^0-9]|$)' "magic decimal ASCII byte; compare to a char literal ('\\t', '\\n', ' ', '#')"

# 4. Demo/headless gating goes through LauncherState.is_live(), defined once.
scan '!st\.demo && !st\.headless' "inline demo guard; use st.is_live()" src/app/app_types.blood

# 4b. Production monotonic timestamps go through std.sys.Clock.now() (benchmarks excluded).
while IFS= read -r hit; do
  [ -n "$hit" ] || continue
  file=${hit%%:*}
  rest=${hit#*:}
  line=${rest%%:*}
  case "$file" in
    *_tests.blood|src/bench*.blood) continue ;;
  esac
  fail "$file" "$line" "use std.sys.Clock.now() instead of std.perf.now_ns()"
done <<< "$(grep -nE 'std\.perf\.now_ns' "${SRC_BLOOD[@]}" 2>/dev/null)"

# 4c. Live/demo app service layers are wired once at the root (src/main.blood), never inline in handlers.
scan 'provide \{[^}]*(Http|Clipboard|Windows|Apps|Store|Notify|TextMeasure|Shell|Input|Calendar|Contacts|Tabs|Devices|System|Lookup|Extensions|Updater|Panel|ControlSocket)\.Live' "inline .Live provide; declare the service (or AppServices) in needs and wire at src/main.blood"
scan 'provide \{[^}]*(AppLive|AppDemo)\b' "provide AppLive/AppDemo only at the root in src/main.blood" src/main.blood
scan '^(pub |priv )?bundle ' "use 'layer Name = { ... }' instead of 'bundle'"

# 4d. Raw DesktopHost/WindowHost extern services stay inside *_service.blood, host_surface, ui_helpers, and process roots.
while IFS= read -r hit; do
  [ -n "$hit" ] || continue
  file=${hit%%:*}
  rest=${hit#*:}
  line=${rest%%:*}
  case "$file" in
    *_tests.blood|src/host/*_service.blood|src/host/host_surface.blood|src/ui/ui_helpers.blood|src/main.blood|src/bench.blood|src/bench_screens.blood) continue ;;
  esac
  fail "$file" "$line" "raw DesktopHost/WindowHost in needs; depend on a service in src/host/*_service.blood (or AppServices)"
done <<< "$(grep -nE 'needs \{[^}]*(DesktopHost|WindowHost)' "${SRC_BLOOD[@]}" 2>/dev/null)"

# 5. SWAR constants stay named; a bare 9187201950435737471 is unreadable.
while IFS= read -r hit; do
  [ -n "$hit" ] || continue
  file=${hit%%:*}
  rest=${hit#*:}
  line=${rest%%:*}
  fail "$file" "$line" "raw SWAR mask 9187201950435737471; name the constant"
done <<< "$(grep -nE '9187201950435737471' "${SRC_BLOOD[@]}" 2>/dev/null)"

# 6. Docs name the toolchain the repo actually builds with.
for doc in AGENTS.md README.md docs/ARCHITECTURE.md docs/hot-reload.md; do
  [ -f "$doc" ] || continue
  while IFS= read -r hit; do
    [ -n "$hit" ] || continue
    line=${hit%%:*}
    fail "$doc" "$line" "stale Blood snapshot reference; see scripts/toolchain.sh"
  done <<< "$(grep -nE 'blood-s[0-9]+(-dev)?\b' "$doc" 2>/dev/null)"
done

# 7. Zero Python in repo tooling: no *.py files in scripts/, tests/, tools/ and no python3 calls in scripts/*.sh.
for dir in scripts tests tools; do
  [ -d "$dir" ] || continue
  while IFS= read -r pyf; do
    [ -n "$pyf" ] || continue
    fail "$pyf" 1 "Python file forbidden; write repo tooling in Blood under tools/"
  done < <(find "$dir" -name '*.py' -type f | sort)
done
for shf in scripts/*.sh; do
  [ -f "$shf" ] || continue
  [ "$shf" = "scripts/style-lint.sh" ] && continue
  while IFS= read -r hit; do
    [ -n "$hit" ] || continue
    line=${hit%%:*}
    fail "$shf" "$line" "python3 call forbidden in scripts/*.sh; use a Blood tool under tools/"
  done <<< "$(grep -nE '(^|[^[:alnum:]_])python3([^[:alnum:]_]|$)' "$shf" 2>/dev/null)"
done

if [ "$STATUS" -ne 0 ]; then
  echo "style-lint: ${VIOLATIONS} violations in ${CHECKED} files; fix the lines above" >&2
else
  echo "style-lint: ${CHECKED} files checked, 0 violations"
fi
exit "$STATUS"
