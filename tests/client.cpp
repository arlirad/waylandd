// Minimal Wayland client for the compositor smoke test: bind the
// compositor, shm and seat globals, map an xdg-toplevel window from a
// shared-memory rectangle, wait for a key event, and exit.

// clang-format off
// <sys/socket.h> pulls the Astia syscall ABI, whose PROT_*/MS_* enumerators
// collide with the macros in <sys/mman.h>; keep socket before mman.
#include "core/wire.hpp"
#ifdef WAYLAND_VULKAN
#include "vulkan_frame.h"
#endif
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
// clang-format on

namespace {
    using wl::i32;
    using wl::u32;
    using wl::u8;
    using wl::usz;

    constexpr u32 registry_id       = 2;
    constexpr u32 compositor_id     = 3;
    constexpr u32 shm_id            = 4;
    constexpr u32 seat_id           = 5;
    constexpr u32 xdg_base_id       = 6;
    constexpr u32 keyboard_id       = 7;
    constexpr u32 pool_id           = 8;
    constexpr u32 buffer_id         = 9;
    constexpr u32 surface_id        = 10;
    constexpr u32 xdg_surface_id    = 11;
    constexpr u32 toplevel_id       = 12;
    constexpr u32 callback_id       = 13;
    constexpr u32 pointer_id        = 14;
    constexpr u32 cursor_surface_id = 15;
    constexpr u32 cursor_buffer_id  = 16;
    constexpr u32 positioner_id     = 17;
    constexpr u32 popup_surface_id  = 18;
    constexpr u32 popup_xdg_id      = 19;
    constexpr u32 popup_id          = 20;
    constexpr u32 popup_buffer_id   = 21;
    constexpr u32 popup_callback_id = 22;
    constexpr u32 subcompositor_id  = 23;
    constexpr u32 subsurface_id     = 24;
    constexpr u32 sub_surface_id    = 25;
    constexpr u32 sub_buffer_id     = 26;
    constexpr u32 sub_callback_id   = 27;
    constexpr u32 viewporter_id     = 28;
    constexpr u32 viewport_id       = 29;

    constexpr u32 rectangle_width  = 64;
    constexpr u32 rectangle_height = 64;
    constexpr u32 rectangle_stride = rectangle_width * 4;
    constexpr u32 rectangle_bytes  = rectangle_stride * rectangle_height;

    constexpr u32 cursor_width  = 16;
    constexpr u32 cursor_height = 16;
    constexpr u32 cursor_stride = cursor_width * 4;
    constexpr u32 cursor_bytes  = cursor_stride * cursor_height;

    constexpr u32 popup_width  = 32;
    constexpr u32 popup_height = 32;
    constexpr u32 popup_stride = popup_width * 4;
    constexpr u32 popup_bytes  = popup_stride * popup_height;

    constexpr u32 popup_offset = rectangle_bytes + cursor_bytes;
    constexpr u32 sub_offset   = popup_offset + popup_bytes;
    constexpr u32 pool_bytes   = sub_offset + popup_bytes;

    constexpr u32 global_compositor    = 1;
    constexpr u32 global_shm           = 2;
    constexpr u32 global_seat          = 3;
    constexpr u32 global_xdg           = 4;
    constexpr u32 global_subcompositor = 5;
    constexpr u32 global_viewporter    = 11;

    constexpr u32 format_xrgb8888 = 1;

    struct client_state {
        int  fd;
        u8   input[4096];
        usz  input_length;
        bool have_compositor;
        bool have_shm;
        bool have_seat;
        bool have_xdg;
        bool have_subcompositor;
        bool have_viewporter;
        bool configured;
        bool released;
        bool done;
        bool key_seen;
        u32  motion_count;
        bool pointer_button;
        bool popup_configured;
        bool popup_frame;
        bool sub_frame;
        bool capabilities_seen;
        bool bounds_seen;
        bool maximize_capability;
        bool fullscreen_capability;
        bool popup_repositioned;
        u32  configure_serial;
        u32  popup_serial;
        u32  popup_configure_count;
        u32  popup_reposition_token;
        i32  popup_x;
        i32  popup_y;
        u32  popup_width;
        u32  popup_height;
        i32  bounds_width;
        i32  bounds_height;
    };

    bool write_all(int fd, const void* data, usz size) {
        const u8* bytes = static_cast<const u8*>(data);

        while (size != 0) {
            const long written = send(fd, bytes, size, 0);
            if (written <= 0) {
                if (written < 0 && errno == EINTR)
                    continue;

                return false;
            }

            bytes += written;
            size -= static_cast<usz>(written);
        }

        return true;
    }

    bool send_message(int fd, wl::writer& message, int passed_fd = -1) {
        usz size = 0;

        const u8* data = message.finish(size);

        if (passed_fd < 0)
            return write_all(fd, data, size);

        struct iovec vector {
            const_cast<u8*>(data), size
        };

        struct msghdr header {};

        char control[CMSG_SPACE(sizeof(int))] = {};

        header.msg_iov        = &vector;
        header.msg_iovlen     = 1;
        header.msg_control    = control;
        header.msg_controllen = sizeof control;

        struct cmsghdr* cmsg = CMSG_FIRSTHDR(&header);

        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type  = SCM_RIGHTS;
        cmsg->cmsg_len   = CMSG_LEN(sizeof(int));

        memcpy(CMSG_DATA(cmsg), &passed_fd, sizeof passed_fd);

        return sendmsg(fd, &header, 0) == static_cast<long>(size);
    }

    int connect_socket(const char* path) {
        struct sockaddr_un address {};

        address.sun_family = AF_UNIX;

        strncpy(address.sun_path, path, sizeof address.sun_path - 1);

        for (u32 attempt = 0; attempt < 500; ++attempt) {
            const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd < 0)
                return -1;

            if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0)
                return fd;

            close(fd);
            usleep(10000);
        }

        return -1;
    }

    void bind_global(int fd, u32 name, const char* interface, u32 version, u32 id) {
        wl::writer message;

        message.begin(registry_id, 0);
        message.put_u32(name);
        message.put_string(interface);
        message.put_u32(version);
        message.put_u32(id);
        (void) send_message(fd, message);
    }

    void process(client_state& client) {
        usz consumed = 0;

        while (client.input_length - consumed >= wl::header_size) {
            const wl::message_header header = wl::header_of(client.input + consumed);

            if (header.size < wl::header_size ||
                header.size > client.input_length - consumed)
                break;

            wl::reader arguments(client.input + consumed + wl::header_size,
                                 header.size - wl::header_size);

            if (header.object == registry_id && header.opcode == 0) {
                const u32 name = arguments.get_u32();

                const char* interface = arguments.get_string();

                const u32 version = arguments.get_u32();

                if (name == global_compositor &&
                    strcmp(interface, "wl_compositor") == 0) {
                    bind_global(client.fd, name, interface, 1, compositor_id);

                    client.have_compositor = true;
                }
                else if (name == global_shm && strcmp(interface, "wl_shm") == 0) {
                    bind_global(client.fd, name, interface, 1, shm_id);

                    client.have_shm = true;
                }
                else if (name == global_seat && strcmp(interface, "wl_seat") == 0) {
                    bind_global(client.fd, name, interface, 4, seat_id);

                    client.have_seat = true;
                }
                else if (name == global_xdg && strcmp(interface, "xdg_wm_base") == 0) {
                    bind_global(client.fd, name, interface, 5, xdg_base_id);

                    client.have_xdg = true;
                }
                else if (name == global_subcompositor &&
                         strcmp(interface, "wl_subcompositor") == 0) {
                    bind_global(client.fd, name, interface, 1, subcompositor_id);

                    client.have_subcompositor = true;
                }
                else if (name == global_viewporter &&
                         strcmp(interface, "wp_viewporter") == 0) {
                    bind_global(client.fd, name, interface, 1, viewporter_id);

                    client.have_viewporter = true;
                }
            }
            else if (header.object == xdg_surface_id && header.opcode == 0) {
                client.configure_serial = arguments.get_u32();
                client.configured       = true;
            }
            else if (header.object == toplevel_id && header.opcode == 2) {
                client.bounds_width  = arguments.get_i32();
                client.bounds_height = arguments.get_i32();
                client.bounds_seen   = true;
            }
            else if (header.object == toplevel_id && header.opcode == 3) {
                const u32 bytes = arguments.get_u32();

                for (u32 index = 0; index < bytes / 4; ++index) {
                    const u32 capability = arguments.get_u32();
                    if (capability == 2)
                        client.maximize_capability = true;
                    else if (capability == 3)
                        client.fullscreen_capability = true;
                }

                client.capabilities_seen = true;
            }
            else if (header.object == popup_xdg_id && header.opcode == 0) {
                client.popup_serial     = arguments.get_u32();
                client.popup_configured = true;
            }
            else if (header.object == popup_id && header.opcode == 0) {
                client.popup_x      = arguments.get_i32();
                client.popup_y      = arguments.get_i32();
                client.popup_width  = arguments.get_u32();
                client.popup_height = arguments.get_u32();

                ++client.popup_configure_count;
            }
            else if (header.object == popup_id && header.opcode == 2) {
                client.popup_reposition_token = arguments.get_u32();
                client.popup_repositioned     = true;
            }
            else if (header.object == buffer_id && header.opcode == 0) {
                client.released = true;
            }
            else if (header.object == callback_id && header.opcode == 0) {
                client.done = true;
            }
            else if (header.object == popup_callback_id && header.opcode == 0) {
                client.popup_frame = true;
            }
            else if (header.object == sub_callback_id && header.opcode == 0) {
                client.sub_frame = true;
            }
            else if (header.object == keyboard_id && header.opcode == 3) {
                client.key_seen = true;
            }
            else if (header.object == pointer_id && header.opcode == 2) {
                ++client.motion_count;
            }
            else if (header.object == pointer_id && header.opcode == 3) {
                const u32 serial = arguments.get_u32();

                arguments.get_u32();
                arguments.get_u32();

                if (arguments.get_u32() != 0) {
                    wl::writer message;

                    message.begin(toplevel_id, 5);
                    message.put_u32(seat_id);
                    message.put_u32(serial);
                    (void) send_message(client.fd, message);
                }

                client.pointer_button = true;
            }

            consumed += header.size;
        }

        if (consumed != 0) {
            memmove(client.input, client.input + consumed,
                    client.input_length - consumed);

            client.input_length -= consumed;
        }
    }

    bool receive(client_state& client) {
        struct pollfd descriptor {
            client.fd, POLLIN, 0
        };

        if (poll(&descriptor, 1, 5000) <= 0)
            return false;

        const long received = recv(client.fd, client.input + client.input_length,
                                   sizeof client.input - client.input_length, 0);
        if (received <= 0)
            return false;

        client.input_length += static_cast<usz>(received);

        process(client);

        return true;
    }

    bool registry_ready(const client_state& client) {
        return client.have_compositor && client.have_shm && client.have_seat &&
               client.have_xdg && client.have_subcompositor && client.have_viewporter;
    }
} // namespace

#ifdef WAYLAND_CROSS
// A freestanding C++ main is not special, so crt0 needs the C name.
extern "C" int main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    const char* path = argc > 1 ? argv[1] : "/tmp/wayland-0";

    bool expect_key     = false;
    bool expect_pointer = false;

    for (int index = 2; index < argc; ++index) {
        if (strcmp(argv[index], "--expect-key") == 0)
            expect_key = true;
        else if (strcmp(argv[index], "--expect-pointer") == 0)
            expect_pointer = true;
    }

    client_state client{};

    client.fd = connect_socket(path);

    if (client.fd < 0) {
        printf("client: connect failed\n");

        return 1;
    }

    {
        wl::writer message;

        message.begin(1, 1);
        message.put_u32(registry_id);
        (void) send_message(client.fd, message);
    }

    while (!registry_ready(client)) {
        if (!receive(client)) {
            printf("client: registry timeout\n");

            return 1;
        }
    }

    {
        wl::writer message;

        message.begin(seat_id, 1);
        message.put_u32(keyboard_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(seat_id, 0);
        message.put_u32(pointer_id);
        (void) send_message(client.fd, message);
    }

    const int shm_fd = shm_open("/waylandd-client", O_CREAT | O_RDWR, 0600);

    if (shm_fd < 0 || ftruncate(shm_fd, pool_bytes) != 0) {
        printf("client: shm failed\n");

        return 1;
    }

    auto* pixels = static_cast<u8*>(
        mmap(nullptr, pool_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0));
    if (pixels == MAP_FAILED) {
        printf("client: shm mmap failed\n");

        return 1;
    }

#ifdef WAYLAND_VULKAN
    if (wayland_vulkan_render(pixels, rectangle_width, rectangle_height,
                              rectangle_stride) != 0) {
        printf("client: vulkan render failed\n");

        return 1;
    }

    printf("VULKAN_FRAME_OK\n");
#else
    for (u32 row = 0; row < rectangle_height; ++row) {
        u32* line = reinterpret_cast<u32*>(pixels + row * rectangle_stride);

        for (u32 column = 0; column < rectangle_width; ++column) {
            line[column] = 0x00ff0000;
        }
    }
#endif

    for (u32 row = 0; row < cursor_height; ++row) {
        u32* line =
            reinterpret_cast<u32*>(pixels + rectangle_bytes + row * cursor_stride);

        for (u32 column = 0; column < cursor_width; ++column) {
            line[column] = 0x00ffffff;
        }
    }

    for (u32 row = 0; row < popup_height; ++row) {
        u32* line = reinterpret_cast<u32*>(pixels + popup_offset + row * popup_stride);

        for (u32 column = 0; column < popup_width; ++column) {
            line[column] = 0x0000ff00;
        }
    }

    for (u32 row = 0; row < popup_height; ++row) {
        u32* line = reinterpret_cast<u32*>(pixels + sub_offset + row * popup_stride);

        for (u32 column = 0; column < popup_width; ++column) {
            line[column] = 0x000000ff;
        }
    }

    {
        wl::writer message;

        message.begin(shm_id, 0);
        message.put_u32(pool_id);
        message.put_u32(pool_bytes);
        (void) send_message(client.fd, message, shm_fd);
    }

    {
        wl::writer message;

        message.begin(pool_id, 0);
        message.put_u32(buffer_id);
        message.put_u32(0);
        message.put_u32(rectangle_width);
        message.put_u32(rectangle_height);
        message.put_u32(rectangle_stride);
        message.put_u32(format_xrgb8888);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(pool_id, 0);
        message.put_u32(cursor_buffer_id);
        message.put_u32(rectangle_bytes);
        message.put_u32(cursor_width);
        message.put_u32(cursor_height);
        message.put_u32(cursor_stride);
        message.put_u32(format_xrgb8888);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(pool_id, 0);
        message.put_u32(popup_buffer_id);
        message.put_u32(popup_offset);
        message.put_u32(popup_width);
        message.put_u32(popup_height);
        message.put_u32(popup_stride);
        message.put_u32(format_xrgb8888);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(pool_id, 0);
        message.put_u32(sub_buffer_id);
        message.put_u32(sub_offset);
        message.put_u32(popup_width);
        message.put_u32(popup_height);
        message.put_u32(popup_stride);
        message.put_u32(format_xrgb8888);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(compositor_id, 0);
        message.put_u32(surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(compositor_id, 0);
        message.put_u32(cursor_surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(pointer_id, 0);
        message.put_u32(1);
        message.put_u32(cursor_surface_id);
        message.put_u32(0);
        message.put_u32(0);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(cursor_surface_id, 1);
        message.put_u32(cursor_buffer_id);
        message.put_u32(0);
        message.put_u32(0);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(cursor_surface_id, 6);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(xdg_base_id, 2);
        message.put_u32(xdg_surface_id);
        message.put_u32(surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(xdg_surface_id, 1);
        message.put_u32(toplevel_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(toplevel_id, 7);
        message.put_i32(300);
        message.put_i32(240);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(toplevel_id, 8);
        message.put_i32(100);
        message.put_i32(80);
        (void) send_message(client.fd, message);
    }

    // The initial empty commit asks for the first configure.
    {
        wl::writer message;

        message.begin(surface_id, 6);
        (void) send_message(client.fd, message);
    }

    while (!client.configured || !client.capabilities_seen || !client.bounds_seen) {
        if (!receive(client)) {
            printf("client: configure timeout\n");

            return 1;
        }
    }

    if (!client.maximize_capability || !client.fullscreen_capability ||
        client.bounds_width != 640 || client.bounds_height != 480) {
        printf("client: xdg capabilities/bounds missing\n");

        return 1;
    }

    printf("XDG_V5_OK\n");

    {
        wl::writer message;

        message.begin(xdg_surface_id, 4);
        message.put_u32(client.configure_serial);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 3);
        message.put_u32(callback_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 1);
        message.put_u32(buffer_id);
        message.put_u32(0);
        message.put_u32(0);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 2);
        message.put_u32(0);
        message.put_u32(0);
        message.put_u32(rectangle_width);
        message.put_u32(rectangle_height);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 6);
        (void) send_message(client.fd, message);
    }

    // Popup: positioner -> xdg popup -> configured surface.
    {
        wl::writer message;

        message.begin(xdg_base_id, 1);
        message.put_u32(positioner_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(positioner_id, 1);
        message.put_i32(popup_width);
        message.put_i32(popup_height);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(positioner_id, 2);
        message.put_i32(8);
        message.put_i32(10);
        message.put_i32(20);
        message.put_i32(16);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(positioner_id, 3);
        message.put_u32(8);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(positioner_id, 4);
        message.put_u32(8);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(positioner_id, 6);
        message.put_i32(2);
        message.put_i32(3);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(positioner_id, 7);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(compositor_id, 0);
        message.put_u32(popup_surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(xdg_base_id, 2);
        message.put_u32(popup_xdg_id);
        message.put_u32(popup_surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(popup_xdg_id, 2);
        message.put_u32(popup_id);
        message.put_u32(xdg_surface_id);
        message.put_u32(positioner_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(viewporter_id, 1);
        message.put_u32(viewport_id);
        message.put_u32(popup_surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(viewport_id, 1);
        message.put_i32(8 << 8);
        message.put_i32(8 << 8);
        message.put_i32(16 << 8);
        message.put_i32(16 << 8);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(viewport_id, 2);
        message.put_i32(24);
        message.put_i32(24);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(popup_surface_id, 6);
        (void) send_message(client.fd, message);
    }

    while (!client.popup_configured) {
        if (!receive(client)) {
            printf("client: popup configure timeout\n");

            return 1;
        }
    }

    if (client.popup_x != 30 || client.popup_y != 29 ||
        client.popup_width != popup_width || client.popup_height != popup_height) {
        printf("client: popup geometry %d,%d %ux%u\n", client.popup_x, client.popup_y,
               client.popup_width, client.popup_height);

        return 1;
    }

    {
        wl::writer message;

        message.begin(popup_xdg_id, 4);
        message.put_u32(client.popup_serial);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(popup_surface_id, 3);
        message.put_u32(popup_callback_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(popup_surface_id, 1);
        message.put_u32(popup_buffer_id);
        message.put_u32(0);
        message.put_u32(0);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(popup_surface_id, 6);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(positioner_id, 6);
        message.put_i32(12);
        message.put_i32(13);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(popup_id, 2);
        message.put_u32(positioner_id);
        message.put_u32(9);
        (void) send_message(client.fd, message);
    }

    client.popup_configured = false;

    while (!client.popup_repositioned || !client.popup_configured ||
           client.popup_reposition_token != 9 || client.popup_configure_count < 2) {
        if (!receive(client)) {
            printf("client: popup reposition timeout\n");

            return 1;
        }
    }

    if (client.popup_x != 40 || client.popup_y != 39 ||
        client.popup_width != popup_width || client.popup_height != popup_height) {
        printf("client: popup reposition geometry %d,%d %ux%u\n", client.popup_x,
               client.popup_y, client.popup_width, client.popup_height);

        return 1;
    }

    {
        wl::writer message;

        message.begin(popup_xdg_id, 4);
        message.put_u32(client.popup_serial);
        (void) send_message(client.fd, message);
    }

    printf("POPUP_REPOSITION_OK\n");

    // Subsurface attached to the main window.
    {
        wl::writer message;

        message.begin(compositor_id, 0);
        message.put_u32(sub_surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(subcompositor_id, 0);
        message.put_u32(subsurface_id);
        message.put_u32(sub_surface_id);
        message.put_u32(surface_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(subsurface_id, 1);
        message.put_i32(4);
        message.put_i32(4);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(sub_surface_id, 3);
        message.put_u32(sub_callback_id);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(sub_surface_id, 1);
        message.put_u32(sub_buffer_id);
        message.put_u32(0);
        message.put_u32(0);
        (void) send_message(client.fd, message);
    }

    {
        wl::writer message;

        message.begin(sub_surface_id, 6);
        (void) send_message(client.fd, message);
    }

    // The sub-surface starts synchronized, so its commit is applied when the
    // parent surface commits.
    {
        wl::writer message;

        message.begin(surface_id, 6);
        (void) send_message(client.fd, message);
    }

    while (!client.done || !client.popup_frame || !client.sub_frame ||
           (expect_key && !client.key_seen) ||
           (expect_pointer && !(client.pointer_button && client.motion_count >= 4))) {
        if (!receive(client)) {
            printf("client: present timeout\n");

            return 1;
        }
    }

    printf("VIEWPORTER_OK\n");
    printf("POPUP_OK\n");
    printf("SUBSURFACE_OK\n");
    printf("CLIENT_OK\n");

    munmap(pixels, pool_bytes);
    close(shm_fd);
    close(client.fd);
    shm_unlink("/waylandd-client");

#ifdef WAYLAND_VULKAN
    _exit(0);
#else
    return 0;
#endif
}
