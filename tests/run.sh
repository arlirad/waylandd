#!/bin/sh
# Boot the Wayland compositor and its client in QEMU and check that both
# halves complete: the client commits an SHM rectangle, the compositor
# presents it through /dev/gfx, and both exit cleanly.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
build=${WAYLAND_TEST_BUILD:-$root/tests/build}
sysroot=${ASTIA_SYSROOT:-/tmp/astia-zsh-build/sysroot}
crt0=${ASTIA_CRT0:-/tmp/astia-zsh-build/astia/image/crt0.o}
kernel=${ASTIA_KERNEL:-$root/kernel/build-tests/src/astiakrn_test}
base=${ASTIA_INITRD:-$root/kernel/build-tests/tests/fixtures/boot_initrd.cpio}
clang=${CLANG:-clang}
cxx=${CXX:-clang++}
qemu=${QEMU:-qemu-system-x86_64}
cpio=${ASTIA_CPIO:-cpio}
python=${PYTHON:-python3}
grub_mkrescue=${GRUB_MKRESCUE:-grub-mkrescue}
target=x86_64-unknown-elf
resource=$($clang --target=$target -print-resource-dir)
builtins=$resource/lib/linux/libclang_rt.builtins-x86_64.a
vulkan=${WAYLAND_VULKAN:-0}
wsi=${WAYLAND_WSI:-0}
direct=${WAYLAND_DIRECT:-0}
vkcube=${WAYLAND_VKCUBE:-}
linuxdrm_km=${ASTIA_LINUXDRM_KM:-}
qemu_display=${WAYLAND_QEMU_DISPLAY:-none}
qemu_vga=${WAYLAND_QEMU_VGA:--vga virtio}

# With a PS/2 module available, drive real input through /dev/input0 instead
# of the compositor's injection hooks.  The combined ps2 module (keyboard and
# mouse) is preferred; the old keyboard-only module keeps the key path.
modules=$(dirname "$(dirname "$kernel")")/modules
ps2_module=${ASTIA_PS2_MODULE:-$modules/ps2/ps2.km}
real_input=0
mouse_input=0
if [ -f "$ps2_module" ]; then
    real_input=1
    mouse_input=1
else
    ps2_module=$modules/ps2-keyboard/ps2-keyboard.km
    if [ -f "$ps2_module" ]; then
        real_input=1
    fi
fi
if [ "$vulkan" -eq 1 ] || [ "$direct" -eq 1 ] || [ -n "$vkcube" ]; then
    real_input=0
    mouse_input=0
fi
if [ "$vulkan" -eq 1 ] || [ "$wsi" -eq 1 ] || [ "$direct" -eq 1 ] ||
    [ -n "$vkcube" ]; then
    qemu_display=${WAYLAND_QEMU_DISPLAY:-egl-headless}
    qemu_vga=${WAYLAND_QEMU_VGA:--device virtio-vga-gl,blob=on,venus=on,hostmem=64M}
fi

qmp=${WAYLAND_QMP:-/tmp/waylandd-qmp-$$.sock}
rm -f "$qmp"

for required in "$kernel" "$base" "$sysroot/lib/libastia_libc.a" "$crt0" "$builtins"; do
    test -f "$required" || {
        echo "wayland smoke input missing: $required" >&2
        exit 1
    }
done

if [ -n "$vkcube" ] && [ ! -x "$vkcube" ]; then
    echo "wayland vkcube binary missing: $vkcube" >&2
    exit 1
fi

if [ "$vulkan" -eq 1 ] || [ "$wsi" -eq 1 ] || [ "$direct" -eq 1 ] ||
    [ -n "$vkcube" ]; then
    for required in \
        "$sysroot/lib/libvulkan.so" \
        "$sysroot/lib/libvulkan.so.1" \
        "$sysroot/lib/libvulkan_virtio.so" \
        "$sysroot/lib/libdrm.so.2" \
        "$sysroot/lib/libwayland-client.so" \
        "$sysroot/lib/libwayland-client.so.0" \
        "$sysroot/lib/include/wayland-client.h" \
        "$sysroot/lib/include/wayland-client-protocol.h" \
        "$sysroot/etc/vulkan/icd.d/virtio_icd.x86_64.json" \
        "$sysroot/lib/include/vulkan/vulkan.h" \
        "$linuxdrm_km"; do
        test -f "$required" || {
            echo "wayland Vulkan smoke input missing: $required" >&2
            exit 1
        }
    done
fi

if [ "$wsi" -eq 1 ] || [ "$direct" -eq 1 ]; then
    for required in \
        "$sysroot/lib/include/wayland-protocols/xdg-shell-client-protocol.h" \
        "$sysroot/share/wayland-protocols/generated/xdg-shell-protocol.c"; do
        test -f "$required" || {
            echo "wayland WSI smoke input missing: $required" >&2
            exit 1
        }
    done
fi

command -v "$grub_mkrescue" >/dev/null || {
    echo "wayland smoke: $grub_mkrescue missing" >&2
    exit 1
}

rm -rf "$build"
mkdir -p "$build/root/bin" "$build/root/sbin" "$build/root/lib" "$build/root/mod" \
    "$build/root/tmp" "$build/output"

ASTIA_SYSROOT="$sysroot" ASTIA_CRT0="$crt0" WAYLAND_BUILD="$build/output" \
    "$root/build.sh"

common="--target=$target -ffreestanding -fno-builtin -fno-pic -fno-pie \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone"
runner_flags=
if [ -n "$vkcube" ]; then
    runner_flags="-DWAYLAND_VKCUBE_CLIENT=1"
elif [ "$wsi" -eq 1 ]; then
    runner_flags="-DWAYLAND_WSI_CLIENT=1"
    if [ "$mouse_input" -eq 1 ]; then
        runner_flags="$runner_flags -DWAYLAND_WSI_RESIZE=1"
    fi
elif [ "$direct" -eq 1 ]; then
    runner_flags="-DWAYLAND_WSI_CLIENT=1 -DWAYLAND_WSI_DIRECT=1"
elif [ "$vulkan" -eq 1 ]; then
    runner_flags="-DWAYLAND_VULKAN_CLIENT=1"
else
    if [ "$real_input" -eq 0 ]; then
        runner_flags=-DWAYLAND_INJECT_KEY=1
    fi
    if [ "$mouse_input" -eq 1 ]; then
        runner_flags="$runner_flags -DWAYLAND_EXPECT_POINTER=1"
    fi
fi
# shellcheck disable=SC2086
$clang $common $runner_flags -nostdinc -isystem "$resource/include" \
    -isystem "$sysroot/lib/include" -isystem "$sysroot/include" \
    -c "$root/tests/runner.c" -o "$build/runner.o"
# shellcheck disable=SC2086
$clang $common -nostdlib -nostartfiles -nodefaultlibs -static -Wl,-no-pie \
    -Wl,-e,_start -Wl,-Ttext-segment=0x40000000 -o "$build/runner" \
    "$crt0" "$build/runner.o" "$sysroot/lib/libastia_libc.a" "$builtins"

(cd "$build/root" && "$cpio" -idmu --quiet --no-absolute-filenames) <"$base"
if [ "$real_input" -eq 1 ]; then
    cp "$ps2_module" "$build/root/mod/"
fi
cp "$build/output/bin/"* "$build/root/bin/"
if [ -n "$vkcube" ]; then
    cp "$vkcube" "$build/root/bin/vkcube"
fi
cp "$build/runner" "$build/root/sbin/init"
if [ "$vulkan" -eq 1 ] || [ "$wsi" -eq 1 ] || [ "$direct" -eq 1 ] ||
    [ -n "$vkcube" ]; then
    cp "$linuxdrm_km" "$build/root/mod/linuxdrm.km"
    mkdir -p "$build/root/etc/vulkan/icd.d"
    cp "$sysroot/lib/libc.so" "$build/root/lib/libc.so"
    cp "$sysroot/lib/libpthread.so" "$build/root/lib/libpthread.so"
    cp "$sysroot/lib/libm.so" "$build/root/lib/libm.so"
    cp "$sysroot/lib/libdrm.so.2" "$build/root/lib/libdrm.so.2"
    cp "$sysroot/lib/libvulkan.so.1" "$build/root/lib/libvulkan.so.1"
    cp "$sysroot/lib/libvulkan_virtio.so" "$build/root/lib/libvulkan_virtio.so"
    cp "$sysroot/lib/libwayland-client.so.0" "$build/root/lib/libwayland-client.so.0"
    cp "$sysroot/etc/vulkan/icd.d/virtio_icd.x86_64.json" \
        "$build/root/etc/vulkan/icd.d/virtio_icd.x86_64.json"
fi
(cd "$build/root" && find . -print |
    "$cpio" -o --format=newc --quiet) >"$build/initrd.cpio"

# QEMU's multiboot loader carries no framebuffer information, so /dev/gfx
# would not exist.  Boot through GRUB, which asks for a linear framebuffer.
stage=$build/iso
mkdir -p "$stage/boot/grub"
cp "$kernel" "$stage/boot/astiakrn"
cp "$build/initrd.cpio" "$stage/boot/initrd.cpio"
cat >"$stage/boot/grub/grub.cfg" <<'EOF'
set timeout=0
set default=0
set gfxmode=1024x768x32
set gfxpayload=keep
insmod all_video
insmod gfxterm
terminal_output gfxterm
menuentry 'Astia' {
    multiboot2 /boot/astiakrn
    module2 /boot/initrd.cpio
    boot
}
EOF
"$grub_mkrescue" -o "$build/wayland.iso" "$stage" >/dev/null

log=$build/qemu.log
screenshot=$build/screenshot.ppm
rm -f "$log" "$qmp" "$screenshot"
set +e
# CTest gives this test TIMEOUT 300; keep the script's own ceiling below it so
# a real hang is reported by the script (status 124) instead of CTest killing it.
# virtio-vga gives GRUB a 32-bit linear framebuffer; the bochs/std VGA mode
# GRUB picks is 24-bit, which the gfx ABI cannot scan out.
timeout "${WAYLAND_QEMU_TIMEOUT:-285}" "$qemu" -cdrom "$build/wayland.iso" \
    -serial "file:$log" \
    -display "$qemu_display" \
    $qemu_vga \
    -monitor none \
    -qmp "unix:$qmp,server=on,wait=off" \
    -device isa-debug-exit \
    -no-reboot &
qemu_pid=$!
if [ "$real_input" -eq 1 ]; then
    # Inject only after the client's surface mapped: before that the
    # compositor has no focused client and drops the events.  The WSI client
    # runs its configure-state transitions before waiting for the pointer
    # resize, so wait for that marker first.
    ready_marker="compositor: presented"
    if [ "$wsi" -eq 1 ]; then
        ready_marker="wsi: unfullscreen"
    fi
    for _ in $(seq 1 600); do
        if grep -qF "$ready_marker" "$log" 2>/dev/null; then
            break
        fi
        kill -0 "$qemu_pid" 2>/dev/null || break
        sleep 0.1
    done
    if [ "$mouse_input" -eq 1 ]; then
        "$python" "$root/tests/qmp-input.py" "$qmp" \
            key:a key:a key:a move:20:10 button:1 sleep:1 move:10:10 sleep:0.5 move:10:10 sleep:0.5 move:10:10 sleep:0.5 button:0
    else
        "$python" "$root/tests/qmp-input.py" "$qmp" key:a key:a key:a
    fi
fi
screenshot_check=
screenshot_marker=
screenshot_count=0
if [ -n "$vkcube" ]; then
    screenshot_check=vkcube
    screenshot_marker="compositor: presented"
    screenshot_count=3
elif [ "$direct" -eq 1 ]; then
    screenshot_check=triangle
    screenshot_marker="compositor: direct scanout 640x480"
    screenshot_count=3
fi
if [ -n "$screenshot_check" ]; then
    for _ in $(seq 1 600); do
        count=$(grep -acF "$screenshot_marker" "$log" 2>/dev/null || true)
        if [ "${count:-0}" -ge "$screenshot_count" ]; then
            break
        fi
        kill -0 "$qemu_pid" 2>/dev/null || break
        sleep 0.05
    done
    sleep 0.2
    if ! "$python" "$root/tests/qmp-screendump.py" "$qmp" "$screenshot" \
        "$screenshot_check"; then
        kill "$qemu_pid" 2>/dev/null || true
        wait "$qemu_pid" 2>/dev/null || true
        rm -f "$qmp"
        echo "wayland smoke: screenshot verification failed" >&2
        exit 1
    fi
fi
wait "$qemu_pid"
status=$?
set -e
rm -f "$qmp"

cat "$log"

if [ "$status" -ne 1 ]; then
    echo "wayland smoke: qemu status $status" >&2
    exit 1
fi

if [ "$mouse_input" -eq 1 ] && [ "$wsi" -eq 0 ] &&
    ! grep -qF "compositor: moved to" "$log"; then
    echo "wayland smoke: window did not move" >&2
    exit 1
fi

for pattern in "WAYLAND_OK"; do
    if ! grep -qF "$pattern" "$log"; then
        echo "wayland smoke: missing output: $pattern" >&2
        exit 1
    fi
done

if [ "$vulkan" -eq 1 ] && ! grep -qF "VULKAN_FRAME_OK" "$log"; then
    echo "wayland smoke: missing Vulkan frame presentation" >&2
    exit 1
fi

if [ -n "$vkcube" ]; then
    for pattern in "VKCUBE_OK" "compositor: fifo surface" \
        "compositor: dmabuf imported 500x500" "compositor: presented 640x480"; do
        if ! grep -qF "$pattern" "$log"; then
            echo "wayland smoke: missing vkcube output: $pattern" >&2
            exit 1
        fi
    done
fi

if [ "$wsi" -eq 0 ] && [ "$direct" -eq 0 ] && [ -z "$vkcube" ]; then
    for pattern in "XDG_V5_OK" "POPUP_REPOSITION_OK" "POPUP_OK" "SUBSURFACE_OK" \
        "VIEWPORTER_OK" "compositor: popup 32x32 at 30,29" \
        "compositor: viewport 24x24 surface 18" \
        "compositor: subsurface 32x32 at 4,4"; do
        if ! grep -qF "$pattern" "$log"; then
            echo "wayland smoke: missing popup/subsurface output: $pattern" >&2
            exit 1
        fi
    done
fi

if [ "$wsi" -eq 1 ]; then
    for pattern in "VK_WSI_OK" "compositor: dmabuf imported" \
        "compositor: fifo surface" "wsi: triangle verified" \
        "wsi: present mode FIFO" "wsi: present mode MAILBOX" \
        "wsi: present mode IMMEDIATE" "wsi: frame callback ok" \
        "wsi: maximized" "wsi: unmaximized" "wsi: fullscreen" \
        "wsi: unfullscreen"; do
        if ! grep -qF "$pattern" "$log"; then
            echo "wayland smoke: missing output: $pattern" >&2
            exit 1
        fi
    done

    if [ "$mouse_input" -eq 1 ]; then
        for pattern in "compositor: resized to" "wsi: resized"; do
            if ! grep -qF "$pattern" "$log"; then
                echo "wayland smoke: missing resize output: $pattern" >&2
                exit 1
            fi
        done
    fi
fi

if [ "$direct" -eq 1 ]; then
    for pattern in "VK_WSI_OK" "compositor: dmabuf imported" \
        "compositor: fifo surface" "compositor: direct scanout 640x480" \
        "wsi: triangle verified 640x480" "wsi: present mode FIFO" \
        "wsi: present mode MAILBOX" "wsi: present mode IMMEDIATE" \
        "wsi: frame callback ok" "wsi: maximized" "wsi: unmaximized" \
        "wsi: fullscreen" "wsi: unfullscreen"; do
        if ! grep -qF "$pattern" "$log"; then
            echo "wayland smoke: missing direct output: $pattern" >&2
            exit 1
        fi
    done
fi

echo "wayland smoke: PASS"
