#!/bin/sh
# Build the Wayland compositor and its smoke-test client against the Astia
# userspace sysroot.  Both are freestanding C++: libc supplies the C runtime
# and the optional libc++ package is not required.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
sysroot=${ASTIA_SYSROOT:-/tmp/astia-zsh-build/sysroot}
crt0=${ASTIA_CRT0:-/tmp/astia-zsh-build/astia/image/crt0.o}
clang=${CLANG:-clang}
cxx=${CXX:-clang++}
arch=${ASTIA_ARCH:-x86_64}
out=${WAYLAND_BUILD:-$root/build}

case "$arch" in
x86_64)
    target=x86_64-unknown-elf
    arch_flags=-mno-red-zone
    builtins_name=libclang_rt.builtins-x86_64.a
    ;;
aarch64)
    target=aarch64-unknown-elf
    arch_flags="-mno-outline-atomics -mstrict-align"
    builtins_name=libclang_rt.builtins-aarch64.a
    ;;
*)
    echo "wayland-compositor: unknown ASTIA_ARCH '$arch'" >&2
    exit 1
    ;;
esac

resource=$($clang --target=$target -print-resource-dir)
builtins=$(find "$resource" -name "$builtins_name" -print -quit 2>/dev/null || true)

if [ ! -f "$sysroot/lib/libastia_libc.a" ]; then
    echo "Astia sysroot missing: $sysroot/lib/libastia_libc.a" >&2
    exit 1
fi
if [ ! -f "$crt0" ]; then
    echo "Astia crt0 missing: $crt0" >&2
    exit 1
fi
if [ -z "$builtins" ]; then
    echo "wayland-compositor: compiler builtins missing for $target" >&2
    exit 1
fi

mkdir -p "$out/obj" "$out/bin"

compile() {
    # shellcheck disable=SC2086
    "$cxx" --target="$target" -DWAYLAND_CROSS=1 -ffreestanding -fno-builtin \
        -fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
        $arch_flags -nostdinc -isystem "$resource/include" \
        -isystem "$sysroot/lib/include" -isystem "$sysroot/include" \
        -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
        -I"$root/src" "$@"
}

compositor_objects=

for source in \
    "$root/src/core/display.cpp" \
    "$root/src/core/keymap.cpp" \
    "$root/src/platform/unix.cpp" \
    "$root/src/backends/output/gfx_output.cpp" \
    "$root/src/backends/input/astia_input.cpp" \
    "$root/src/backends/input/fake_input.cpp" \
    "$root/src/app/main.cpp"; do
    object=$out/obj/$(basename "$source" .cpp).o

    compile -c "$source" -o "$object"
    compositor_objects="$compositor_objects $object"
done

# shellcheck disable=SC2086
"$cxx" --target="$target" -nostdlib -nostartfiles -nodefaultlibs -static \
    -Wl,-no-pie -Wl,-e,_start -Wl,-Ttext-segment=0x40000000 \
    -o "$out/bin/waylandd" "$crt0" $compositor_objects \
    "$sysroot/lib/libastia_libc.a" "$builtins"

compile -c "$root/tests/client.cpp" -o "$out/obj/client.o"
# shellcheck disable=SC2086
"$cxx" --target="$target" -nostdlib -nostartfiles -nodefaultlibs -static \
    -Wl,-no-pie -Wl,-e,_start -Wl,-Ttext-segment=0x40000000 \
    -o "$out/bin/wayland-client" "$crt0" "$out/obj/client.o" \
    "$sysroot/lib/libastia_libc.a" "$builtins"

printf 'built Wayland compositor:'
for binary in "$out"/bin/*; do printf ' %s' "$(basename "$binary")"; done
printf '\n'
