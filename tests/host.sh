#!/bin/sh
# Host-side protocol smoke: run the compositor with the in-memory display
# backend and drive it with the test client.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
build=${WAYLAND_HOST_BUILD:-$root/build-host}
cxx=${CXX:-clang++}

mkdir -p "$build"

"$cxx" -std=c++20 -DWAYLAND_HOST_TEST -I"$root/src" -O1 -g \
    "$root/src/core/display.cpp" \
    "$root/src/core/keymap.cpp" \
    "$root/src/platform/unix.cpp" \
    "$root/src/backends/output/headless_output.cpp" \
    "$root/src/backends/input/fake_input.cpp" \
    "$root/src/app/main.cpp" \
    -o "$build/compositor"
"$cxx" -std=c++20 -I"$root/src" -O1 -g \
    "$root/tests/client.cpp" -o "$build/client"
"$cxx" -std=c++20 -I"$root/src" -O1 -g \
    "$root/tests/keymap_test.cpp" "$root/src/core/keymap.cpp" -o "$build/keymap-test"
"$cxx" -std=c++20 -I"$root/src" -O1 -g \
    "$root/tests/render_test.cpp" -o "$build/render-test"
"$build/render-test" >"$build/render.log"
"$build/keymap-test" >"$build/keymap.xkb"
if command -v xkbcli >/dev/null 2>&1; then
    xkbcli compile-keymap --keymap "$build/keymap.xkb" >/dev/null
fi

socket=$build/wayland-0

rm -f "$socket"

"$build/compositor" --inject-key --inject-pointer "$socket" >"$build/compositor.log" 2>&1 &
pid=$!

trap 'kill "$pid" 2>/dev/null || true' EXIT

for _ in $(seq 1 100); do
    [ -S "$socket" ] && break
    sleep 0.05
done

"$build/client" "$socket" --expect-key --expect-pointer >"$build/client.log" 2>&1

wait "$pid"

grep -q "XDG_V5_OK" "$build/client.log"
grep -q "POPUP_REPOSITION_OK" "$build/client.log"
grep -q "POPUP_OK" "$build/client.log"
grep -q "SUBSURFACE_OK" "$build/client.log"
grep -q "VIEWPORTER_OK" "$build/client.log"
grep -q "CLIENT_OK" "$build/client.log"
grep -q "compositor: popup 32x32 at 30,29" "$build/compositor.log"
grep -q "compositor: viewport 24x24 surface 18" "$build/compositor.log"
grep -q "compositor: subsurface 32x32 at 4,4" "$build/compositor.log"
grep -q "compositor: presented" "$build/compositor.log"
grep -q "render_test: PASS" "$build/render.log"

echo "waylandd host smoke: PASS"
