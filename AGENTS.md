# Switchblade

Native macOS Liquid Glass launcher (plus Linux x86_64 and Windows 11 x64 targets) written in **Blood** (`0.0.26`, pinned in `scripts/toolchain.sh`) over `libs/ui` and `libs/switchblade_host/`.

## Quick Start (for Humans & Agents)

```sh
gh repo clone anomalyco/switchblade && cd switchblade
./scripts/bootstrap.sh                # downloads pinned Blood + std-store + sets up dev signing cert
./scripts/build.sh                    # lints, compiles Blood + ObjC/Metal, signs Switchblade.app
./scripts/build.sh --dev              # isolated Switchblade Dev.app (com.anomaly.switchblade.dev)
./scripts/dev.sh                      # isolated dev loop (~/.switchblade-dev; restart on edits)
./scripts/test.sh                     # runs src, libs/ui*, and libs/plugin* Blood unit tests
./scripts/build-linux.sh              # Linux x86_64 build (uses the pinned Linux toolchain)
./scripts/build-plugin.sh plugins/uuid # builds a WebAssembly plugin in an isolated staged workspace (needs wasm-ld)
./scripts/run.sh                      # launches .build/Switchblade.app cleanly via LaunchServices
```

## Zero-CUA UI Debugging (Read First)

**NEVER** use desktop Computer-Use / screen automation (`screencapture`, `cliclick`, `osascript` keystrokes, `xdotool`) or summon real windows to inspect or debug Switchblade. Spawn a hermetic offscreen Metal/Vulkan `--headless-daemon` instead (0 OS windows, 0 focus theft, 0 display wakes):

```sh
SOCK="/tmp/sb-agent-$$.sock"
./.build/switchblade --demo --headless-daemon --socket "$SOCK" &
./.build/switchblade ctl --socket "$SOCK" inspect                  # semantic UI tree + exact rects + layout audit
./.build/switchblade ctl --socket "$SOCK" mode timers              # switch mode silently (no window/focus)
./.build/switchblade ctl --socket "$SOCK" screenshot /tmp/sb.png   # 1500x920 Display-P3 PNG + layout warnings
./.build/switchblade ctl --socket "$SOCK" search "safari"          # query ranked results as JSON
./.build/switchblade ctl --socket "$SOCK" run "Toggle Dock Icon"   # invoke a command
./.build/switchblade ctl --socket "$SOCK" reload-shaders           # off-thread Metal shader reload
./.build/switchblade ctl --socket "$SOCK" pin toggle               # toggle dev blur-pin state
./.build/switchblade ctl --socket "$SOCK" logs --limit 20          # in-memory diagnostic LogRing
./.build/switchblade ctl --socket "$SOCK" quit                     # clean daemon shutdown

# One-shot offscreen captures, diagnostics, and stdio MCP:
./.build/switchblade --demo --headless-mode timers --headless-render /tmp/timers.png
./.build/switchblade --demo --headless-mode settings --settings-tab clipboard --headless-render /tmp/settings.png   # --settings-page ignored-apps|ignored-patterns|opencode-password|hyperkey opens a sub-view; --settings-tab hotkeys --settings-page hotkeys-conflict shows clashing hotkeys
./.build/switchblade --demo --motion-trace                         # 120 Hz spring/scroll motion audit
./.build/switchblade --doctor                                      # Linux only: platform, icon, catalog diagnostics
./.build/switchblade mcp                                           # stdio JSON-RPC 2.0 MCP server
```

## Collaborating Here

- **GitHub PRs:** open PRs against `anomalyco/switchblade` `dev`. Keep commits clean and pass the gates below before opening a PR.
- **Never push to `dev` or `production` directly** or merge without the user asking.

## Dual Purpose: Build Switchblade & Dogfood Blood

This repo is a live proving ground for **Blood 0.0.26** (version and checksums in `scripts/toolchain.sh`). Prefer Blood-native idioms and semantic compiler tools over text hacks or C workarounds.

### Use Blood's Semantic Tools First
`./scripts/store.sh` selects the pinned compiler and shared `.blood/store`:
- `./scripts/store.sh callers <sym>` / `tests <sym>` / `show <sym>` / `status` — explore with the compiler before reaching for `grep`.
- `./scripts/store.sh dead` checks unused definitions in `src/` and `libs/switchblade_host/`; `./scripts/store.sh lint` checks `src`, `libs/switchblade_host`, `libs/plugin`, and `libs/plugin-host` by default.
- `check`, `build`, and `test` sync workspace sources from disk automatically. Keep the compiler and its sealed `std-store` together; move aside any stale top-level `std/` before building.

### Track Blood Friction & File `blood-feedback` Issues
- **Automatic local tracking:** `./scripts/test.sh` records Blood test timings and refusals/failures in `.blood/feedback.jsonl` (gitignored).
- **Log manual snags:** record confusing refusals, compiler bugs, slow runs (>5s), or missing ergonomics before working around them:
  ```sh
  ./scripts/blood-feedback.sh log refusal 0 "short description of what Blood refused"
  ./scripts/blood-feedback.sh log slow 14200 "build.sh took 14.2s after touching one view function"
  ./scripts/blood-feedback.sh log ergonomics 0 "missing helper or awkward pattern"
  ```
- **Audit and report:** run `./scripts/blood-feedback.sh audit` at the end of a session or PR, and file real bugs, performance cliffs, or strong ergonomic requests as `blood-feedback` issues:
  ```sh
  gh issue create -R anomalyco/switchblade --label blood-feedback \
    --title "Blood <version>: <concise summary>" \
    --body "<exact command, refusal count or timing, minimal repro, expected behavior>"
  ```

### Idiomatic Blood Style
- **Let integers infer:** drop `u64`/`i64`/`u8`/`u32` suffixes wherever context names the type (`pos > 0`, `i + 1`, `0..n`, `items[0]`, struct defaults `: u64 = 0`, `?? 1`).
- **Named hex SWAR constants:** group underscores by word (`0x7f7f_7f7f_7f7f_7f7f`, `0x8080_8080_8080_8080`, `0x0101_0101_0101_0101`); never use bare decimal masks.
- **ASCII literals, not magic codes:** compare against `'a'`, `'z'`, `'0'`, `'9'`, `'q'`; use `std.text.is_ascii_*` for ranges and named `KEY_*` constants for `u32` keycodes.
- **Official Blood style guide:** follow `anomalyco/blood`'s `docs/style.md` (`.Some(x)` / `.None` / `.Ok(v)` / `.Err(e)`, `.len()`, `key: value` attributes, full words such as `Context` / `Error` / `Options` / `Config`, explicit `pub`/`priv` on new items). Review diffs before accepting `blood lint --fix`; do not run `blood rewrite --pass flip-visibility`.
- **`?? return` & leading-dot variants:** `let x = opt ?? return .None`, `.Some(x)` when the expected type is known (keep explicit error type names in `catch` arms).
- **Options structs with defaults + call labels:** `fn f(a: A, options: MyOptions)` called as `f(a, field1: v1)`.
- **Stdlib over hand-rolled loops:** `std.num.min/max/clamp`, `std.Vec.insert_top_k`, `std.Vec.sort_by`, `std.enc.*`, `std.text.is_ascii_*`, `std.text.find_sub_in`.
- **Root-wired services (`layer`, no inline `.Live`):** compose services with `pub layer Name = { ... }`. Declare narrow `needs { Http }` on leaves or `needs { AppServices }` on orchestrators; `AppLive` / `AppDemo` are provided once in `src/main.blood` (and `dev/`), and `AppTest` in tests. Never write inline `provide { *.Live }` in production `src/`.
- **Typed state & Rect combinators:** `st.redacts_private()` for control-socket/snapshot privacy gates, `st.is_live()` for live-vs-demo UX branches (never inline `!st.demo && !st.headless`), `std.sys.Clock.now()` for monotonic timestamps (never `std.perf.now_ns()` outside tests and `src/bench*.blood`), and `Rect.inset / inset_xy / offset / right / bottom / with_w / with_h / split_left / split_top`.
- **Blood-only tooling:** write repo tools as standalone zero-FFI Blood scripts in `tools/*.blood` (`blood run tools/<name>.blood -- ...`), never Python (no `*.py` in `scripts/`, `tests/`, `tools/` and no `python3` in `scripts/*.sh`).
- **Zero-copy ABI:** `@repr(C, nopad)` + `@derive(abi.C, abi.Metal)` (never manual byte packing).
- **Hot-path budgets:** `@budget(max_heap_allocs: 0)` on per-frame color, quad, and layout paths.
- **Strict ownership:** parameters borrow by default; use `move` to pass ownership, `@derive(Copy)` for small scalar types, and `.clone()` when you need a second owner.

## Architecture & Quality Gates

- **Workspace layout** (root `package.blood` sets `switchblade-workspace` with `entry: "switchblade.main"`; `workspace.blood` lists `members: ["libs/*", "src", "dev"]`; see `docs/ARCHITECTURE.md`):
  - `libs/ui/` (plus `libs/abi/` and `libs/ui_{authority,doc,handoff,render_plan,kit}/`): windowing, Metal/Vulkan/Windows rendering, Liquid Glass backdrop, hotkeys, text/icon atlases, and 4-phase layout/motion.
  - `libs/switchblade_host/` (and `libs/gui2/linux/` on Linux): desktop OS services (Clipboard, Accessibility, Camera, Watchers, Media, Tabs, Dictionary, Link Previews, OCR, Scripts, Updates, CoreAudio, OpenCode, Knobs).
  - `libs/plugin/` (`plugin`): neutral, zero-dependency plugin contract, services, CBOR codec, and view builders (ABI v1, `caps: []`).
  - `libs/plugin-host/` (`plugin.host`): pure-Blood, zero-FFI, sandboxed WebAssembly plugin host over `bwasm` and `plugin` (`caps: []`).
  - `libs/bwasm/` (`bwasm`): vendored pure-Blood WebAssembly 2.0 runtime (`core/` only, `caps: []`). Do not edit directly; see `libs/bwasm/VENDORED.md`.
  - `plugins/` (outside `workspace.blood`, see `docs/PLUGINS.md`): `plugins/wasm/` (`plugin.wasm`, guest-side runtime and host-backed service layers) and example plugins `plugins/{coin-flip,uuid,hackernews,github}`. Build with `./scripts/build-plugin.sh <plugin-dir> [-o <output.wasm>] [--dev]`.
  - `src/` (`switchblade` in `src/package.blood`): domain logic, views, and 20 swappable Blood services composed in `src/host/app_services.blood` (19 desktop services plus `plugin.host.Entropy`: `AppServices`, `AppLive`, `AppDemo`; test-only `AppTest` in `src/simulation/`). Only `src/host/*_service.blood`, `src/host/host_surface.blood`, `src/ui/ui_helpers.blood`, and the `src/main.blood` / `src/bench.blood` / `src/bench_screens.blood` roots may name `ui.WindowHost` or `switchblade_host.DesktopHost` in `needs` (enforced by `scripts/style-lint.sh` and `src/host/abi_tests.blood`).
  - `dev/` (`switchblade_hot` in `dev/package.blood`): hot-reload host built by `scripts/hot-build.sh` in its own `.blood/hot-store`.
  - `tools/`: standalone zero-FFI Blood scripts (`bench_check`, `dev_watch`, `feedback`, `gen_icons`, `hot_dev`, `hot_proof`, `hot_runner`, `snap_sheet`) outside `workspace.blood`, invoked via `blood run`.
- **Design system:** all colors come from semantic tokens in `src/ui/theme.blood` (`color-lint` enforces 0 raw colors when installed). Spatial tokens, concentric radii, spines, and type scale live in `src/ui/design.blood`. Shared components live in `src/views/view_primitives.blood`; hit-testing reads the same rect that draws.
- **Style lint (`./scripts/style-lint.sh`):** enforces `<= 800` lines per `.blood` file in `src/`, `libs/switchblade_host/`, `dev/`, `tools/`, and `workspace.blood`, plus `libs/switchblade_host/mac/*.{m,h}` and `libs/gui2/linux/*.{c,h}` (excluding generated `shaders_wgsl.h`). Also enforces the keycode/ASCII, `st.is_live()`, `Clock.now()`, root-wired `layer`, `DesktopHost`/`WindowHost` boundary, named SWAR mask, no stale `blood-s*` snapshot refs in docs, and zero-Python rules above.
- **Required gates before PR:**
  1. `./scripts/test.sh` — all unit tests pass.
  2. `./scripts/build.sh` — `style-lint` 0 (`color-lint` 0 when installed), `build-metallib.sh --check`, Clang/ObjC/Metal `-Werror` 0, signed `Switchblade.app`.
  3. `./scripts/store.sh dead` — 0 dead definitions; `./scripts/store.sh lint` — 0 warnings.
  4. `./.build/switchblade --demo --motion-trace` — all synthetic 120 Hz motion scenarios PASS.
  5. When editing `libs/plugin/`, `plugins/wasm/`, or an example plugin, rebuild affected plugins with `./scripts/build-plugin.sh plugins/<name>`.
- **Privacy & visual proofs:** always use `--demo` (and `--headless-render`) for screenshots and proofs. Never put real clipboard data, personal paths, or private data in screenshots, fixtures, or commits. Preserve password-manager skips, retention limits, and `0600` private file permissions.
- **Stock OpenCode compatibility:** do not mutate `~/.config/opencode/opencode.json`; Chat connects to stock `:4096` defaults.
