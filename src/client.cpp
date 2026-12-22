// Minimal Wayland client for the compositor smoke test: bind the
// compositor and shm globals, hand a shared-memory rectangle to the server,
// commit it and wait for the buffer release and frame callback.

// clang-format off
// <sys/socket.h> pulls the Astia syscall ABI, whose PROT_*/MS_* enumerators
// collide with the macros in <sys/mman.h>; keep socket before mman.
#include "wire.hpp"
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
    using wl::u32;
    using wl::u8;
    using wl::usz;

    constexpr u32 registry_id   = 2;
    constexpr u32 compositor_id = 3;
    constexpr u32 shm_id        = 4;
    constexpr u32 pool_id       = 5;
    constexpr u32 buffer_id     = 6;
    constexpr u32 surface_id    = 7;
    constexpr u32 callback_id   = 8;

    constexpr u32 rectangle_width  = 64;
    constexpr u32 rectangle_height = 64;
    constexpr u32 rectangle_stride = rectangle_width * 4;
    constexpr u32 rectangle_bytes  = rectangle_stride * rectangle_height;

    constexpr u32 global_compositor = 1;
    constexpr u32 global_shm        = 2;

    constexpr u32 format_xrgb8888 = 1;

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
} // namespace

#ifdef WAYLAND_CROSS
// A freestanding C++ main is not special, so crt0 needs the C name.
extern "C" int main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    const char* path = argc > 1 ? argv[1] : "/tmp/wayland-0";

    const int fd = connect_socket(path);

    if (fd < 0) {
        printf("client: connect failed\n");

        return 1;
    }

    {
        wl::writer message;

        message.begin(1, 1);
        message.put_u32(registry_id);
        (void) send_message(fd, message);
    }

    bool have_compositor = false;
    bool have_shm        = false;
    u8   input[4096];
    usz  input_length = 0;

    while (!have_compositor || !have_shm) {
        struct pollfd descriptor {
            fd, POLLIN, 0
        };

        if (poll(&descriptor, 1, 5000) <= 0) {
            printf("client: registry timeout\n");

            return 1;
        }

        const long received =
            recv(fd, input + input_length, sizeof input - input_length, 0);
        if (received <= 0) {
            printf("client: registry closed\n");

            return 1;
        }

        input_length += static_cast<usz>(received);

        usz consumed = 0;

        while (input_length - consumed >= wl::header_size) {
            const wl::message_header header = wl::header_of(input + consumed);

            if (header.size < wl::header_size || header.size > input_length - consumed)
                break;

            wl::reader arguments(input + consumed + wl::header_size,
                                 header.size - wl::header_size);

            if (header.object == registry_id && header.opcode == 0) {
                const u32 name = arguments.get_u32();

                const char* interface = arguments.get_string();

                const u32 version = arguments.get_u32();

                if (name == global_compositor &&
                    strcmp(interface, "wl_compositor") == 0) {
                    bind_global(fd, name, interface, version < 1 ? version : 1,
                                compositor_id);

                    have_compositor = true;
                }
                else if (name == global_shm && strcmp(interface, "wl_shm") == 0) {
                    bind_global(fd, name, interface, 1, shm_id);

                    have_shm = true;
                }
            }

            consumed += header.size;
        }

        if (consumed != 0) {
            memmove(input, input + consumed, input_length - consumed);

            input_length -= consumed;
        }
    }

    const int shm_fd = shm_open("/wayland-compositor-test", O_CREAT | O_RDWR, 0600);

    if (shm_fd < 0 || ftruncate(shm_fd, rectangle_bytes) != 0) {
        printf("client: shm failed\n");

        return 1;
    }

    auto* pixels = static_cast<u8*>(
        mmap(nullptr, rectangle_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0));
    if (pixels == MAP_FAILED) {
        printf("client: shm mmap failed\n");

        return 1;
    }

    for (u32 row = 0; row < rectangle_height; ++row) {
        u32* line = reinterpret_cast<u32*>(pixels + row * rectangle_stride);

        for (u32 column = 0; column < rectangle_width; ++column) {
            line[column] = 0x00ff0000;
        }
    }

    {
        wl::writer message;

        message.begin(shm_id, 0);
        message.put_u32(pool_id);
        message.put_u32(0);
        message.put_u32(rectangle_bytes);
        (void) send_message(fd, message, shm_fd);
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
        (void) send_message(fd, message);
    }

    {
        wl::writer message;

        message.begin(compositor_id, 0);
        message.put_u32(surface_id);
        (void) send_message(fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 3);
        message.put_u32(callback_id);
        (void) send_message(fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 1);
        message.put_u32(buffer_id);
        message.put_u32(0);
        message.put_u32(0);
        (void) send_message(fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 2);
        message.put_u32(0);
        message.put_u32(0);
        message.put_u32(rectangle_width);
        message.put_u32(rectangle_height);
        (void) send_message(fd, message);
    }

    {
        wl::writer message;

        message.begin(surface_id, 6);
        (void) send_message(fd, message);
    }

    bool released = false;
    bool done     = false;

    while (!released || !done) {
        struct pollfd descriptor {
            fd, POLLIN, 0
        };

        if (poll(&descriptor, 1, 5000) <= 0) {
            printf("client: present timeout\n");

            return 1;
        }

        const long received =
            recv(fd, input + input_length, sizeof input - input_length, 0);
        if (received <= 0)
            break;

        input_length += static_cast<usz>(received);

        usz consumed = 0;

        while (input_length - consumed >= wl::header_size) {
            const wl::message_header header = wl::header_of(input + consumed);

            if (header.size < wl::header_size || header.size > input_length - consumed)
                break;

            if (header.object == buffer_id && header.opcode == 0)
                released = true;
            else if (header.object == callback_id && header.opcode == 0)
                done = true;

            consumed += header.size;
        }

        if (consumed != 0) {
            memmove(input, input + consumed, input_length - consumed);

            input_length -= consumed;
        }
    }

    if (!released || !done) {
        printf("client: missing release or frame callback\n");

        return 1;
    }

    printf("CLIENT_OK\n");

    munmap(pixels, rectangle_bytes);
    close(shm_fd);
    close(fd);
    shm_unlink("/wayland-compositor-test");

    return 0;
}
