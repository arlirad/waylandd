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
- `wl_buffer` (`destroy`, `release`)

Surfaces are presented by copying shared-memory pixels into a `/dev/gfx`
scanout buffer and flipping it at vertical blank. The compositor takes display
master ownership for its lifetime, so the kernel console is suspended while it
runs.

Not implemented yet: input/seats, subsurfaces, xdg-shell, buffer transforms and
scaling, dmabuf import/export, alpha blending, and multiple outputs.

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
