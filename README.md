# waylandd

A minimal Wayland compositor for Astia's `/dev/gfx` display.

## Supported protocol

The server core implements:

- `wl_display` (`sync`, `get_registry`)
- `wl_registry` (`bind`)
- `wl_callback`
- `wl_compositor` (`create_surface`, `create_region`)
- `wl_surface` (`attach`, `damage`, `frame`, `commit`, `destroy`)
- `wl_shm` (`create_pool`), `wl_shm_pool` (`create_buffer`, `destroy`)
- `zwp_linux_dmabuf_v1` (v3, linear XRGB8888/ARGB8888 dmabuf import)
- `wl_buffer` (`destroy`, `release`)
- `wl_seat` (keyboard capability), `wl_keyboard` (keymap, enter, key)
- `xdg_wm_base`, `xdg_surface` (configure/ack), `xdg_toplevel` (configure, map)

Surfaces are presented by copying shared-memory pixels into a `/dev/gfx`
scanout buffer and flipping it at vertical blank. The compositor takes display
master ownership for its lifetime, so the kernel console is suspended while it
runs.

Keyboard input comes from Astia's `/dev/input0` when it exists; the
`--inject-key` smoke hook keeps the QEMU test deterministic.

Not implemented yet: pointer/touch input, popups, subsurfaces, buffer
transforms and scaling, dmabuf export, alpha blending, and multiple outputs.

## Layout

```
src/
  core/       Wayland protocol and compositor state; no OS headers
  platform/   OS seams: unix socket, shared memory, poll, and the
              abstract output/input interfaces
  backends/   output implementations (gfx for Astia, headless for tests)
              and the fake input used by the smoke hook
  app/        wiring and command line
tests/        the test client and the host/QEMU smokes
```

The dependency rule is one-way: `core` includes only `platform` interfaces,
`backends` implement them, and `app` chooses which backend to construct.

## Building

`build.sh` compiles the compositor and the smoke-test client against an Astia
userspace sysroot:

```sh
ASTIA_SYSROOT=/path/to/sysroot ASTIA_CRT0=/path/to/crt0.o ./build.sh
```

It is freestanding C++ (no C++ standard library); libc supplies the C runtime.

## Testing

`tests/run.sh` cross-builds both programs, packs them into a boot initrd with a
small init, boots the result through GRUB in QEMU (so the kernel gets a linear
framebuffer), and checks that the client committed an SHM rectangle and both
processes exited cleanly.

When the kernel carries the combined `ps2` module, the harness also injects
mouse motion and a button through QMP and the client requires the pointer
events.  With the older keyboard-only module it stays on the key path, and
without either it falls back to the compositor's injection hooks.

With the Vulkan userspace packages in the sysroot (`libdrm`, `vulkan-headers`,
`vulkan-loader`, `mesa`, `wayland`, `wayland-protocols`) and a built linuxdrm
module, the optional SHM presentation smoke renders a triangle through Mesa's
Venus ICD into a host-visible buffer, copies it into the client's `wl_shm` pool
and presents it through the compositor:

```sh
WAYLAND_VULKAN=1 ASTIA_LINUXDRM_KM=/path/to/linuxdrm.km \
ASTIA_SYSROOT=... ASTIA_CRT0=... \
ASTIA_KERNEL=... ASTIA_INITRD=... \
tests/run.sh
```

Set `WAYLAND_WSI=1` instead to exercise a real `VK_KHR_wayland_surface`
swapchain: the client creates a `wl_surface` through `libwayland-client`, lets
Mesa create a dmabuf-backed swapchain, and presents a cleared frame that the
compositor imports through `zwp_linux_dmabuf_v1`.
