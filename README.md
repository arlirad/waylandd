# waylandd

A minimal Wayland compositor for Astia's `/dev/gfx` display.

## Supported protocol

The server core implements:

- `wl_display` (`sync`, `get_registry`)
- `wl_registry` (`bind`)
- `wl_callback`
- `wl_compositor` (v4: `create_surface`, `create_region`)
- `wl_surface` (`attach`, `damage`, `damage_buffer`, `frame`, `commit`,
  `set_buffer_transform`, `set_buffer_scale`, `destroy`)
- `wl_output` (geometry, current mode)
- `wl_shm` (`create_pool`), `wl_shm_pool` (`create_buffer`, `destroy`)
- `zwp_linux_dmabuf_v1` (v3, linear XRGB8888/ARGB8888 dmabuf import)
- `wp_tearing_control_manager_v1` (immediate/async presentation hints)
- `wl_buffer` (`destroy`, `release`)
- `wl_seat` (keyboard and pointer capabilities), `wl_keyboard` (keymap, enter,
  key), `wl_pointer` (enter, leave, motion, button, axis)
- `xdg_wm_base` (v5), `xdg_surface` (configure/ack, window geometry),
  `xdg_toplevel` (configure with resize dimensions, maximized/fullscreen
  states, move, resize, map, minimize/maximize size hints, configure bounds and
  capability advertisement), `xdg_positioner` (v5, including reactive popups)
  and `xdg_popup` (anchored placement, constraint adjustment, grabs, dismiss,
  reposition)
- `wl_subcompositor`, `wl_subsurface` (synchronized/desynchronized commits,
  double-buffered position and sibling stacking)
- `wp_fifo_manager_v1` (`wp_fifo_v1`) and `wp_commit_timing_manager_v1`
  (`wp_commit_timer_v1`) for explicit FIFO pacing without frame callbacks
- `wp_viewporter` (`wp_viewport` double-buffered source crop and destination
  scaling)

Surfaces are presented through `/dev/gfx`.  A single fullscreen opaque XRGB
dmabuf is imported by the kernel and flipped directly (`compositor: direct
scanout`), skipping the compositor canvas; the kernel copies it into the
scanout when the hardware cannot scan it directly.  Other frames are composed
on the CPU with premultiplied ARGB blending plus buffer scale and transform
support, then copied into the `/dev/gfx` scanout buffer and flipped at
vertical blank.  The compositor takes display master ownership for its
lifetime, so the kernel console is suspended while it runs.

Keyboard input comes from Astia's `/dev/input0` when it exists; the
`--inject-key` smoke hook keeps the QEMU test deterministic.

Not implemented yet: touch input, dmabuf export, and multiple outputs.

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
framebuffer), and checks that the client committed an SHM rectangle, mapped an
anchored xdg popup, cropped/scaled it through `wp_viewporter` and synchronized
subsurface, and both processes exited cleanly.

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

Set `WAYLAND_WSI=1` instead to exercise the xdg-shell Vulkan WSI demo.  It
creates a `wl_surface`, `xdg_surface` and `xdg_toplevel` through
`libwayland-client` and the pre-generated `xdg-shell` protocol bindings, lets
Mesa create dmabuf-backed swapchains, and renders a triangle through the Venus
ICD on the swapchain images.  The client cycles FIFO, MAILBOX and IMMEDIATE
present modes (recreating the swapchain for each), verifies the rendered
triangle with a swapchain readback, waits for a frame callback, cycles
`xdg_toplevel` maximize, unmaximize, fullscreen and unfullscreen states
(verifying the configure extents and restored size), and with the PS/2 mouse
test input drives an interactive resize that arrives as an
`xdg_toplevel.configure`, recreates the swapchain and renders the resized
frame.  The compositor imports the dmabufs through `zwp_linux_dmabuf_v1`.

Set `WAYLAND_DIRECT=1` to exercise the fullscreen direct-scanout path: the
WSI client reads the `wl_output` mode and creates a 640x480 dmabuf swapchain,
the compositor imports each frame through `/dev/gfx` and logs
`compositor: direct scanout 640x480`, and the client still verifies its own
rendered pixels and frame callbacks across all present modes.  The smoke also
captures the QEMU screendump and verifies the green triangle center and black
corner on the displayed scanout.

Set `WAYLAND_VKCUBE=/path/to/vkcube` (for example the binary installed by the
`vkcube` package) to run the upstream Vulkan Cube Wayland demo against the
compositor.  It connects through `XDG_RUNTIME_DIR`, creates an
`xdg_toplevel`, renders thirty frames into a Mesa Venus dmabuf swapchain
through the Vulkan Wayland WSI and exits with `VKCUBE_OK`.  The smoke captures
the QEMU screendump while frames are displaying and verifies the desktop
background, window background and rendered cube pixels.

The `wayland` package includes the Astia `wayland-scanner`, and
`wayland-protocols` ships pre-generated stable protocol headers and private
code alongside the XML definitions, so clients can build without running the
scanner during the build.
