#!/bin/sh
# Boot the Wayland compositor and its client in QEMU and check that both
# halves complete: the client commits an SHM rectangle, the compositor
# presents it through /dev/gfx, and both exit cleanly.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/../../.." && pwd)
build=${WAYLAND_TEST_BUILD:-$root/userspace/wayland-compositor/tests/build}
sysroot=${ASTIA_SYSROOT:-/tmp/astia-zsh-build/sysroot}
crt0=${ASTIA_CRT0:-/tmp/astia-zsh-build/astia/image/crt0.o}
kernel=${ASTIA_KERNEL:-$root/kernel/build-tests/src/astiakrn_test}
base=${ASTIA_INITRD:-$root/kernel/build-tests/tests/fixtures/boot_initrd.cpio}
clang=${CLANG:-clang}
cxx=${CXX:-clang++}
qemu=${QEMU:-qemu-system-x86_64}
cpio=${ASTIA_CPIO:-cpio}
grub_mkrescue=${GRUB_MKRESCUE:-grub-mkrescue}
target=x86_64-unknown-elf
resource=$($clang --target=$target -print-resource-dir)
builtins=$resource/lib/linux/libclang_rt.builtins-x86_64.a

for required in "$kernel" "$base" "$sysroot/lib/libastia_libc.a" "$crt0" "$builtins"; do
    test -f "$required" || {
        echo "wayland smoke input missing: $required" >&2
        exit 1
    }
done

command -v "$grub_mkrescue" >/dev/null || {
    echo "wayland smoke: $grub_mkrescue missing" >&2
    exit 1
}

rm -rf "$build"
mkdir -p "$build/root/bin" "$build/root/sbin" "$build/root/lib" "$build/root/tmp" \
    "$build/output"

ASTIA_SYSROOT="$sysroot" ASTIA_CRT0="$crt0" WAYLAND_BUILD="$build/output" \
    "$root/userspace/wayland-compositor/build.sh"

common="--target=$target -ffreestanding -fno-builtin -fno-pic -fno-pie \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone"
# shellcheck disable=SC2086
$clang $common -nostdinc -isystem "$resource/include" \
    -isystem "$sysroot/lib/include" -isystem "$sysroot/include" \
    -c "$root/userspace/wayland-compositor/tests/runner.c" -o "$build/runner.o"
# shellcheck disable=SC2086
$clang $common -nostdlib -nostartfiles -nodefaultlibs -static -Wl,-no-pie \
    -Wl,-e,_start -Wl,-Ttext-segment=0x40000000 -o "$build/runner" \
    "$crt0" "$build/runner.o" "$sysroot/lib/libastia_libc.a" "$builtins"

(cd "$build/root" && "$cpio" -idmu --quiet --no-absolute-filenames) <"$base"
cp "$build/output/bin/"* "$build/root/bin/"
cp "$build/runner" "$build/root/sbin/init"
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
set +e
# CTest gives this test TIMEOUT 300; keep the script's own ceiling below it so
# a real hang is reported by the script (status 124) instead of CTest killing it.
# virtio-vga gives GRUB a 32-bit linear framebuffer; the bochs/std VGA mode
# GRUB picks is 24-bit, which the gfx ABI cannot scan out.
timeout "${WAYLAND_QEMU_TIMEOUT:-285}" "$qemu" -cdrom "$build/wayland.iso" \
    -serial "file:$log" \
    -display none \
    -vga virtio \
    -monitor none \
    -device isa-debug-exit \
    -no-reboot
status=$?
set -e

cat "$log"

if [ "$status" -ne 1 ]; then
    echo "wayland smoke: qemu status $status" >&2
    exit 1
fi

for pattern in "WAYLAND_OK"; do
    if ! grep -qF "$pattern" "$log"; then
        echo "wayland smoke: missing output: $pattern" >&2
        exit 1
    fi
done

echo "wayland smoke: PASS"
