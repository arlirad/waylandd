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
    link_flags=
    base_flag=-Wl,-Ttext-segment=0x40000000
    ;;
aarch64)
    target=aarch64-unknown-elf
    arch_flags="-mno-outline-atomics -mstrict-align"
    builtins_name=libclang_rt.builtins-aarch64.a
    link_flags=-fuse-ld=lld
    base_flag=-Wl,--image-base=0x50000000
    ;;
*)
    echo "wayland-compositor: unknown ASTIA_ARCH '$arch'" >&2
    exit 1
    ;;
esac

resource=$($clang --target=$target -print-resource-dir)
builtins=$(find "$resource" -name "$builtins_name" -print -quit 2>/dev/null || true)

if [ -z "$builtins" ] && [ "$arch" = aarch64 ]; then
    gcc=${ASTIA_GCC:-aarch64-linux-gnu-gcc}
    builtins=$("$gcc" -print-libgcc-file-name 2>/dev/null || true)
fi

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

vulkan=0
if [ -f "$sysroot/lib/libvulkan.so" ] &&
    [ -f "$sysroot/lib/libvulkan.so.1" ] &&
    [ -f "$sysroot/lib/libvulkan_virtio.so" ] &&
    [ -f "$sysroot/lib/libdrm.so.2" ] &&
    [ -f "$sysroot/lib/include/vulkan/vulkan.h" ]; then
    vulkan=1
fi

wayland=0
if [ -f "$sysroot/lib/libwayland-client.so" ] &&
    [ -f "$sysroot/lib/libwayland-client.so.0" ] &&
    [ -f "$sysroot/lib/include/wayland-client.h" ] &&
    [ -f "$sysroot/lib/include/wayland-client-protocol.h" ]; then
    wayland=1
fi

protocols=0
if [ "$wayland" -eq 1 ] &&
    [ -f "$sysroot/lib/include/wayland-protocols/xdg-shell-client-protocol.h" ] &&
    [ -f "$sysroot/share/wayland-protocols/generated/xdg-shell-protocol.c" ]; then
    protocols=1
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
"$cxx" $link_flags --target="$target" -nostdlib -nostartfiles -nodefaultlibs \
    -static -Wl,-no-pie -Wl,-e,_start $base_flag \
    -o "$out/bin/waylandd" "$crt0" $compositor_objects \
    "$sysroot/lib/libastia_libc.a" "$builtins"

compile -c "$root/tests/client.cpp" -o "$out/obj/client.o"
# shellcheck disable=SC2086
"$cxx" $link_flags --target="$target" -nostdlib -nostartfiles -nodefaultlibs \
    -static -Wl,-no-pie -Wl,-e,_start $base_flag \
    -o "$out/bin/wayland-client" "$crt0" "$out/obj/client.o" \
    "$sysroot/lib/libastia_libc.a" "$builtins"

if [ "$vulkan" -eq 1 ] && [ "$wayland" -eq 1 ]; then
    compile_c_pie() {
        # shellcheck disable=SC2086
        "$clang" --target="$target" -DWAYLAND_CROSS=1 -ffreestanding -fno-builtin \
            -fPIE -fno-stack-protector -fno-asynchronous-unwind-tables $arch_flags \
            -nostdinc -isystem "$resource/include" \
            -isystem "$sysroot/lib/include" -isystem "$sysroot/include" \
            -I"$root/tests" "$@"
    }
    compile_vulkan() {
        # shellcheck disable=SC2086
        "$cxx" --target="$target" -DWAYLAND_CROSS=1 -DWAYLAND_VULKAN=1 \
            -ffreestanding -fno-builtin -fPIE -fno-stack-protector \
            -fno-asynchronous-unwind-tables $arch_flags -nostdinc \
            -isystem "$resource/include" -isystem "$sysroot/lib/include" \
            -isystem "$sysroot/include" -std=c++20 -fno-exceptions -fno-rtti \
            -fno-threadsafe-statics -fno-use-cxa-atexit -I"$root/src" \
            -I"$root/tests" "$@"
    }

    compile_c_pie -c "$root/tests/vulkan_frame.c" -o "$out/obj/vulkan_frame.o"
    compile_vulkan -c "$root/tests/client.cpp" -o "$out/obj/client-vulkan.o"
    "$cxx" $link_flags --target="$target" -nostdlib -Wl,-Bdynamic -Wl,-pie \
        -Wl,-e,_start -Wl,--dynamic-linker=/lib/ld.astia.so \
        -Wl,-rpath-link,"$sysroot/lib" -Wl,--allow-shlib-undefined \
        -o "$out/bin/wayland-vulkan-client" \
        "$crt0" "$builtins" "$out/obj/client-vulkan.o" "$out/obj/vulkan_frame.o" \
        "$sysroot/lib/libvulkan.so" "$sysroot/lib/libc.so"

    if [ "$protocols" -eq 1 ]; then
        compile_c_pie -c \
            "$sysroot/share/wayland-protocols/generated/xdg-shell-protocol.c" \
            -o "$out/obj/xdg-shell-protocol.o"
        compile_c_pie -c "$root/tests/wsi_client.c" -o "$out/obj/wsi_client.o"
        "$clang" $link_flags --target="$target" -nostdlib -Wl,-Bdynamic -Wl,-pie \
            -Wl,-e,_start -Wl,--dynamic-linker=/lib/ld.astia.so \
            -Wl,-rpath-link,"$sysroot/lib" -Wl,--allow-shlib-undefined \
            -o "$out/bin/wayland-wsi-client" \
            "$crt0" "$builtins" "$out/obj/wsi_client.o" "$out/obj/xdg-shell-protocol.o" \
            "$sysroot/lib/libvulkan.so" "$sysroot/lib/libwayland-client.so" \
            "$sysroot/lib/libc.so"
    fi
fi

printf 'built Wayland compositor:'
for binary in "$out"/bin/*; do printf ' %s' "$(basename "$binary")"; done
printf '\n'
