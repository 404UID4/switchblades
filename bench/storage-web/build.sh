#!/usr/bin/env bash
# Stage unmodified desktop sources beside this host; the sealed store belongs
# to the selected compiler. Only browser text measurement is imported.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$here/../.." && pwd)"
. "$ROOT/scripts/toolchain.sh"
ensure_std_store
dest="${1:?Pass an output directory}"
mkdir -p "$dest"
dest="$(cd "$dest" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/storage-web.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work"/{src,web,libs}
cp "$here"/*.blood "$work/web/"
cp -R "$ROOT/src/." "$work/src/"
for dir in "$ROOT"/libs/*; do
    [[ -f "$dir/package.blood" ]] || continue
    mkdir "$work/libs/$(basename "$dir")"
    cp "$dir"/*.blood "$work/libs/$(basename "$dir")/"
done
mkdir "$work/libs/ui/examples"
cp "$ROOT"/libs/ui/examples/*.blood "$work/libs/ui/examples/"
printf '%s\n' 'Workspace { members: ["libs/*", "src", "web"] }' > "$work/workspace.blood"
cd "$work"
export B2_WASM_LD="$work/wasm-link"
printf '%s\n' '#!/bin/bash' 'exec wasm-ld --allow-undefined-file="$(dirname "$0")/imports" "$@"' > "$B2_WASM_LD"
chmod +x "$B2_WASM_LD"
printf '%s\n' measure_text > imports
"$BLOOD" --db .blood/store build storage_web --cdylib --target wasm32-unknown-unknown -o "$dest/storage.wasm"
cp "$ROOT/libs/gui2/linux/shaders.wgsl" "$dest/storage.wgsl"
cp "$here"/{index.html,session.js,paint.js,main.js,desk.png,panel.wgsl} "$dest/"
