// A minimal Wayland compositor for Astia's /dev/gfx display.
//
// It implements the core server objects a first client needs: wl_display,
// wl_registry, wl_callback, wl_compositor, wl_surface, wl_shm, wl_shm_pool and
// wl_buffer.  Surfaces are presented by copying their shared-memory pixels
// into a /dev/gfx scanout buffer and flipping it at vertical blank.

// clang-format off
// <sys/socket.h> pulls the Astia syscall ABI, whose PROT_*/MS_* enumerators
// collide with the macros in <sys/mman.h>; keep socket before mman.
#include "wire.hpp"
#ifndef WAYLAND_HOST_TEST
#include <astia/api/gfx.h>
#endif
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
// clang-format on

namespace {
    using wl::i32;
    using wl::u32;
    using wl::u64;
    using wl::u8;
    using wl::usz;

    constexpr u32 max_clients       = 4;
    constexpr u32 max_objects       = 128;
    constexpr u32 max_pools         = 4;
    constexpr u32 max_buffers       = 16;
    constexpr u32 max_surfaces      = 8;
    constexpr u32 max_seats         = 2;
    constexpr u32 max_keyboards     = 4;
    constexpr u32 max_xdg_surfaces  = 8;
    constexpr u32 max_xdg_toplevels = 8;
    constexpr u32 max_fds           = 8;

    constexpr u32 object_display      = 1;
    constexpr u32 object_registry     = 2;
    constexpr u32 object_callback     = 3;
    constexpr u32 object_compositor   = 4;
    constexpr u32 object_surface      = 5;
    constexpr u32 object_region       = 6;
    constexpr u32 object_shm          = 7;
    constexpr u32 object_pool         = 8;
    constexpr u32 object_buffer       = 9;
    constexpr u32 object_seat         = 10;
    constexpr u32 object_keyboard     = 11;
    constexpr u32 object_xdg_base     = 12;
    constexpr u32 object_xdg_surface  = 13;
    constexpr u32 object_xdg_toplevel = 14;

    constexpr u32 global_compositor = 1;
    constexpr u32 global_shm        = 2;
    constexpr u32 global_seat       = 3;
    constexpr u32 global_xdg        = 4;

    constexpr u32 seat_keyboard_capability = 2;

    constexpr u32 format_xrgb8888 = 1;
    constexpr u32 format_argb8888 = 2;

    struct object {
        u32   id;
        u32   type;
        void* data;
    };

    struct pool {
        int   fd;
        u32   size;
        void* mapping;
    };

    struct buffer {
        u32   id;
        pool* owner;
        u32   offset;
        u32   width;
        u32   height;
        u32   stride;
        u32   format;
    };

    struct xdg_surface;

    struct surface {
        u32          id;
        bool         used;
        bool         configured;
        bool         mapped;
        buffer*      attached;
        u32          frame_callback;
        xdg_surface* role;
    };

    struct xdg_surface {
        u32      id;
        surface* surface;
        u32      toplevel_id;
        bool     configured;
    };

    struct xdg_toplevel {
        u32 id;
        u32 xdg_surface_id;
    };

    struct keyboard {
        u32 id;
        u32 focus;
    };

    struct seat {
        u32 id;
        u32 keyboard_id;
    };

    struct client {
        int          fd;
        bool         used;
        u8           input[16384];
        u32          input_length;
        int          pending_fds[max_fds];
        u32          pending_fd_count;
        object       objects[max_objects];
        pool         pools[max_pools];
        buffer       buffers[max_buffers];
        surface      surfaces[max_surfaces];
        seat         seats[max_seats];
        keyboard     keyboards[max_keyboards];
        xdg_surface  xdg_surfaces[max_xdg_surfaces];
        xdg_toplevel xdg_toplevels[max_xdg_toplevels];
    };

    struct display_mode {
        u32 width;
        u32 height;
        u32 pitch;
        u32 format;
    };

    struct gfx_state {
        int          fd;
        display_mode info;
        u32          buffer_handle;
        void*        mapping;
        usz          mapping_size;
    };

    struct server_state {
        int       listen_fd;
        client    clients[max_clients];
        u32       serial;
        u32       active_clients;
        bool      had_client;
        bool      inject_key;
        bool      injected;
        gfx_state gfx;
    };

    server_state state;

#ifdef WAYLAND_HOST_TEST
    u8 host_frame[640 * 480 * 4];
#endif

    void report(const char* format, ...) {
        va_list arguments;

        va_start(arguments, format);
        vprintf(format, arguments);
        va_end(arguments);
        fflush(stdout);
    }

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

    void send_event(client& peer, wl::writer& message) {
        usz size = 0;

        const u8* data = message.finish(size);

        if (!write_all(peer.fd, data, size))
            peer.used = false;
    }

    void send_event_with_fd(client& peer, wl::writer& message, int passed_fd) {
        usz size = 0;

        const u8* data = message.finish(size);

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

        if (sendmsg(peer.fd, &header, 0) != static_cast<long>(size))
            peer.used = false;
    }

    void send_keyboard_key(client& peer, keyboard& target, u32 key, u32 pressed) {
        if (target.id == 0 || target.focus == 0)
            return;

        wl::writer message;

        message.begin(target.id, 3);
        message.put_u32(++state.serial);
        message.put_u32(0);
        message.put_u32(key);
        message.put_u32(pressed);
        send_event(peer, message);
    }

    void send_keyboard_enter(client& peer, keyboard& target, u32 surface_id) {
        if (target.id == 0)
            return;

        target.focus = surface_id;

        wl::writer message;

        message.begin(target.id, 1);
        message.put_u32(++state.serial);
        message.put_u32(surface_id);
        message.put_u32(0);
        send_event(peer, message);
    }

    void send_xdg_configure(client& peer, xdg_surface& target) {
        wl::writer toplevel;

        toplevel.begin(target.toplevel_id, 0);
        toplevel.put_i32(0);
        toplevel.put_i32(0);
        toplevel.put_u32(0);
        send_event(peer, toplevel);

        wl::writer configure;

        configure.begin(target.id, 0);
        configure.put_u32(++state.serial);
        send_event(peer, configure);

        target.configured = false;
    }

    void send_seat_capabilities(client& peer, u32 seat_id) {
        wl::writer message;

        message.begin(seat_id, 0);
        message.put_u32(seat_keyboard_capability);
        send_event(peer, message);
    }

    object* find_object(client& peer, u32 id) {
        for (object& entry : peer.objects) {
            if (entry.id == id && entry.type != 0)
                return &entry;
        }

        return nullptr;
    }

    object* create_object(client& peer, u32 id, u32 type, void* data) {
        object* existing = find_object(peer, id);
        if (existing != nullptr)
            return nullptr;

        for (object& entry : peer.objects) {
            if (entry.type != 0)
                continue;

            entry.id   = id;
            entry.type = type;
            entry.data = data;

            return &entry;
        }

        return nullptr;
    }

    void destroy_object(client& peer, u32 id) {
        object* entry = find_object(peer, id);
        if (entry != nullptr)
            *entry = object{};
    }

    void send_global(client& peer, u32 name, const char* interface, u32 version) {
        wl::writer message;

        message.begin(2, 0);
        message.put_u32(name);
        message.put_string(interface);
        message.put_u32(version);
        send_event(peer, message);
    }

    void send_callback_done(client& peer, u32 id, u32 serial) {
        wl::writer message;

        message.begin(id, 0);
        message.put_u32(serial);
        send_event(peer, message);
    }

    void send_buffer_release(client& peer, u32 id) {
        wl::writer message;

        message.begin(id, 0);
        send_event(peer, message);
    }

    void send_shm_formats(client& peer, u32 id) {
        constexpr u32 formats[] = {format_xrgb8888, format_argb8888};

        for (u32 format : formats) {
            wl::writer message;

            message.begin(id, 0);
            message.put_u32(format);
            send_event(peer, message);
        }
    }

    bool gfx_present(buffer& source) {
        const gfx_state& display = state.gfx;

        if (display.mapping == nullptr)
            return false;

        const u32 rows =
            source.height < display.info.height ? source.height : display.info.height;
        const u32 columns =
            source.width < display.info.width ? source.width * 4 : display.info.pitch;

        for (u32 row = 0; row < rows; ++row) {
            const u8* from = reinterpret_cast<const u8*>(source.owner->mapping) +
                             source.offset + static_cast<usz>(row) * source.stride;
            u8* to = static_cast<u8*>(display.mapping) +
                     static_cast<usz>(row) * display.info.pitch;

            memcpy(to, from, columns < source.stride ? columns : source.stride);
        }

#ifndef WAYLAND_HOST_TEST
        gfx_flip flip{};

        flip.buffer.handle = display.buffer_handle;
        flip.flags         = GFX_FLIP_BLOCK;

        if (ioctl(display.fd, GFX_IOCTL_PAGE_FLIP, &flip) < 0) {
            report("compositor: page flip failed: %d\n", errno);

            return false;
        }
#endif

        return true;
    }

    void commit_surface(client& peer, surface& target) {
        if (target.attached == nullptr)
            return;

        // An xdg surface is not allowed to show anything before the client
        // acknowledged its configure.
        if (target.role != nullptr && !target.role->configured)
            return;

        buffer& source = *target.attached;

        if (gfx_present(source)) {
            report("compositor: presented %ux%u\n", source.width, source.height);

            if (!target.mapped) {
                target.mapped = true;

                for (keyboard& entry : peer.keyboards) {
                    if (entry.id != 0)
                        send_keyboard_enter(peer, entry, target.id);
                }
            }
        }

        send_buffer_release(peer, source.id);

        if (target.frame_callback != 0) {
            send_callback_done(peer, target.frame_callback, ++state.serial);

            target.frame_callback = 0;
        }

        target.attached = nullptr;

        // Test hook: there is no real input device in the bring-up image, so
        // the smoke test asks the compositor to deliver one key press/release
        // once a surface has been mapped.
        if (state.inject_key && !state.injected && target.mapped) {
            for (keyboard& entry : peer.keyboards) {
                send_keyboard_key(peer, entry, 16, 1);
                send_keyboard_key(peer, entry, 16, 0);
            }

            state.injected = true;
        }
    }

    void handle_display(client& peer, u32 opcode, wl::reader& arguments) {
        if (opcode == 0) {
            const u32 id = arguments.get_u32();

            if (create_object(peer, id, object_callback, nullptr) != nullptr)
                send_callback_done(peer, id, ++state.serial);

            return;
        }

        if (opcode == 1) {
            const u32 id = arguments.get_u32();

            if (create_object(peer, id, object_registry, nullptr) != nullptr) {
                send_global(peer, global_compositor, "wl_compositor", 1);
                send_global(peer, global_shm, "wl_shm", 1);
                send_global(peer, global_seat, "wl_seat", 1);
                send_global(peer, global_xdg, "xdg_wm_base", 1);
            }
        }
    }

    void handle_registry(client& peer, u32 opcode, wl::reader& arguments) {
        if (opcode != 0)
            return;

        const u32 name = arguments.get_u32();

        const char* interface = arguments.get_string();

        const u32 version = arguments.get_u32();
        const u32 id      = arguments.get_u32();

        (void) version;

        if (!arguments.ok())
            return;

        if (name == global_compositor && strcmp(interface, "wl_compositor") == 0) {
            create_object(peer, id, object_compositor, nullptr);
        }
        else if (name == global_shm && strcmp(interface, "wl_shm") == 0) {
            if (create_object(peer, id, object_shm, nullptr) != nullptr)
                send_shm_formats(peer, id);
        }
        else if (name == global_seat && strcmp(interface, "wl_seat") == 0) {
            for (seat& entry : peer.seats) {
                if (entry.id != 0)
                    continue;

                entry.id = id;

                if (create_object(peer, id, object_seat, &entry) != nullptr)
                    send_seat_capabilities(peer, id);

                break;
            }
        }
        else if (name == global_xdg && strcmp(interface, "xdg_wm_base") == 0) {
            create_object(peer, id, object_xdg_base, nullptr);
        }
    }

    void handle_compositor(client& peer, u32 opcode, wl::reader& arguments) {
        const u32 id = arguments.get_u32();

        if (opcode == 0) {
            for (surface& entry : peer.surfaces) {
                if (entry.used)
                    continue;

                if (create_object(peer, id, object_surface, &entry)) {
                    entry.id   = id;
                    entry.used = true;

                    return;
                }
            }

            return;
        }

        if (opcode == 1)
            (void) create_object(peer, id, object_region, nullptr);
    }

    void handle_shm(client& peer, u32 opcode, wl::reader& arguments) {
        if (opcode != 0)
            return;

        const u32 id       = arguments.get_u32();
        const u32 fd_index = arguments.get_u32();
        const u32 size     = arguments.get_u32();

        (void) fd_index;

        if (peer.pending_fd_count == 0 || size == 0) {
            report("compositor: shm pool without a descriptor\n");

            return;
        }

        const int fd = peer.pending_fds[0];

        for (u32 index = 1; index < peer.pending_fd_count; ++index) {
            peer.pending_fds[index - 1] = peer.pending_fds[index];
        }

        --peer.pending_fd_count;

        void* mapping = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
        if (mapping == MAP_FAILED) {
            report("compositor: shm mmap failed: %d\n", errno);
            close(fd);

            return;
        }

        for (pool& entry : peer.pools) {
            if (entry.mapping != nullptr)
                continue;

            entry.fd      = fd;
            entry.size    = size;
            entry.mapping = mapping;

            (void) create_object(peer, id, object_pool, &entry);

            return;
        }

        munmap(mapping, size);
        close(fd);
    }

    void handle_pool(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        pool& target = *static_cast<pool*>(entry.data);

        if (opcode == 1) {
            // The mapping stays until the client goes away: buffers may
            // outlive their pool object.
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode != 0)
            return;

        const u32 id     = arguments.get_u32();
        const u32 offset = arguments.get_u32();
        const u32 width  = arguments.get_u32();
        const u32 height = arguments.get_u32();
        const u32 stride = arguments.get_u32();
        const u32 format = arguments.get_u32();

        if (width == 0 || height == 0 || stride < width * 4 ||
            static_cast<u64>(offset) + static_cast<u64>(stride) * height > target.size)
            return;

        for (buffer& entry : peer.buffers) {
            if (entry.owner != nullptr)
                continue;

            entry.id     = id;
            entry.owner  = &target;
            entry.offset = offset;
            entry.width  = width;
            entry.height = height;
            entry.stride = stride;
            entry.format = format;

            (void) create_object(peer, id, object_buffer, &entry);

            return;
        }
    }

    void handle_surface(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        surface& target = *static_cast<surface*>(entry.data);

        if (opcode == 0) {
            destroy_object(peer, entry.id);

            target = surface{};

            return;
        }

        if (opcode == 1) {
            const u32 buffer_id = arguments.get_u32();

            arguments.get_i32();
            arguments.get_i32();

            if (buffer_id == 0) {
                target.attached = nullptr;

                return;
            }

            object* entry = find_object(peer, buffer_id);

            if (entry != nullptr && entry->type == object_buffer)
                target.attached = static_cast<buffer*>(entry->data);

            return;
        }

        if (opcode == 3) {
            const u32 id = arguments.get_u32();

            if (create_object(peer, id, object_callback, nullptr) != nullptr)
                target.frame_callback = id;

            return;
        }

        if (opcode != 6)
            return;

        commit_surface(peer, target);
    }

    void handle_seat(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        seat& target = *static_cast<seat*>(entry.data);

        if (opcode == 1) {
            const u32 id = arguments.get_u32();

            for (keyboard& entry_keyboard : peer.keyboards) {
                if (entry_keyboard.id != 0)
                    continue;

                entry_keyboard.id = id;

                if (create_object(peer, id, object_keyboard, &entry_keyboard) == nullptr)
                    return;

                target.keyboard_id = id;

                // Format 0 is "no keymap"; the fd argument is ignored but the
                // wire still carries a descriptor, so pass /dev/null.
                const int null_fd = open("/dev/null", O_RDONLY);

                wl::writer message;

                message.begin(id, 0);
                message.put_u32(0);
                message.put_u32(0);
                message.put_u32(0);
                send_event_with_fd(peer, message, null_fd);
                close(null_fd);

                return;
            }
        }

        if (opcode == 3)
            destroy_object(peer, entry.id);
    }

    void handle_keyboard(client& peer, u32 opcode, object& entry) {
        keyboard& target = *static_cast<keyboard*>(entry.data);

        if (opcode != 0)
            return;

        destroy_object(peer, entry.id);

        target = keyboard{};
    }

    void handle_xdg_base(client& peer, u32 opcode, wl::reader& arguments) {
        if (opcode == 0) {
            destroy_object(peer, arguments.get_u32());

            return;
        }

        if (opcode != 2)
            return;

        const u32 id         = arguments.get_u32();
        const u32 surface_id = arguments.get_u32();

        object* surface_entry = find_object(peer, surface_id);

        if (surface_entry == nullptr || surface_entry->type != object_surface)
            return;

        for (xdg_surface& entry : peer.xdg_surfaces) {
            if (entry.id != 0)
                continue;

            entry.id            = id;
            entry.surface       = static_cast<surface*>(surface_entry->data);
            entry.surface->role = &entry;

            (void) create_object(peer, id, object_xdg_surface, &entry);

            return;
        }
    }

    void handle_xdg_surface(client& peer, u32 opcode, wl::reader& arguments,
                            object& entry) {
        xdg_surface& target = *static_cast<xdg_surface*>(entry.data);

        if (opcode == 0) {
            destroy_object(peer, entry.id);

            if (target.surface != nullptr)
                target.surface->role = nullptr;

            target = xdg_surface{};

            return;
        }

        if (opcode == 1) {
            const u32 id = arguments.get_u32();

            for (xdg_toplevel& toplevel : peer.xdg_toplevels) {
                if (toplevel.id != 0)
                    continue;

                toplevel.id             = id;
                toplevel.xdg_surface_id = target.id;
                target.toplevel_id      = id;

                (void) create_object(peer, id, object_xdg_toplevel, &toplevel);
                send_xdg_configure(peer, target);

                return;
            }

            return;
        }

        if (opcode == 4)
            target.configured = true;
    }

    void handle_xdg_toplevel(client& peer, u32 opcode, wl::reader& arguments,
                             object& entry) {
        xdg_toplevel& target = *static_cast<xdg_toplevel*>(entry.data);

        if (opcode == 0) {
            destroy_object(peer, entry.id);

            target = xdg_toplevel{};

            return;
        }

        (void) arguments;
    }

    void handle_message(client& peer, const wl::message_header& header, const u8* payload,
                        usz payload_size) {
        wl::reader arguments(payload, payload_size);
        object*    entry = find_object(peer, header.object);

        if (entry == nullptr)
            return;

        switch (entry->type) {
        case object_display:
            handle_display(peer, header.opcode, arguments);
            break;
        case object_registry:
            handle_registry(peer, header.opcode, arguments);
            break;
        case object_compositor:
            handle_compositor(peer, header.opcode, arguments);
            break;
        case object_shm:
            handle_shm(peer, header.opcode, arguments);
            break;
        case object_pool:
            handle_pool(peer, header.opcode, arguments, *entry);
            break;
        case object_surface:
            handle_surface(peer, header.opcode, arguments, *entry);
            break;
        case object_buffer:
            if (header.opcode == 0) {
                auto* target = static_cast<buffer*>(entry->data);

                destroy_object(peer, header.object);

                *target = buffer{};
            }

            break;
        case object_seat:
            handle_seat(peer, header.opcode, arguments, *entry);
            break;
        case object_keyboard:
            handle_keyboard(peer, header.opcode, *entry);
            break;
        case object_xdg_base:
            handle_xdg_base(peer, header.opcode, arguments);
            break;
        case object_xdg_surface:
            handle_xdg_surface(peer, header.opcode, arguments, *entry);
            break;
        case object_xdg_toplevel:
            handle_xdg_toplevel(peer, header.opcode, arguments, *entry);
            break;
        default:
            break;
        }
    }

    void release_client(client& peer) {
        if (!peer.used)
            return;

        for (pool& entry : peer.pools) {
            if (entry.mapping != nullptr)
                munmap(entry.mapping, entry.size);

            if (entry.fd >= 0)
                close(entry.fd);

            entry = pool{};
        }

        for (u32 index = 0; index < peer.pending_fd_count; ++index) {
            close(peer.pending_fds[index]);
        }

        close(peer.fd);

        peer    = client{};
        peer.fd = -1;

        if (state.active_clients != 0)
            --state.active_clients;
    }

    bool receive_client(client& peer) {
        u8 control[CMSG_SPACE(sizeof(int) * max_fds)] = {};

        struct iovec vector {
            peer.input + peer.input_length, sizeof peer.input - peer.input_length
        };

        struct msghdr message {};

        message.msg_iov        = &vector;
        message.msg_iovlen     = 1;
        message.msg_control    = control;
        message.msg_controllen = sizeof control;

        const long received = recvmsg(peer.fd, &message, 0);

        if (received <= 0)
            return false;

        peer.input_length += static_cast<u32>(received);

        for (struct cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr;
             header                 = CMSG_NXTHDR(&message, header)) {
            if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS)
                continue;

            const u32 count =
                static_cast<u32>((header->cmsg_len - CMSG_LEN(0)) / sizeof(int));

            int* descriptors = reinterpret_cast<int*>(CMSG_DATA(header));

            for (u32 index = 0; index < count && peer.pending_fd_count < max_fds;
                 ++index) {
                peer.pending_fds[peer.pending_fd_count++] = descriptors[index];
            }
        }

        u32 consumed = 0;

        while (peer.input_length - consumed >= wl::header_size) {
            const wl::message_header header = wl::header_of(peer.input + consumed);

            if (header.size < wl::header_size ||
                header.size > peer.input_length - consumed)
                break;

            handle_message(peer, header, peer.input + consumed + wl::header_size,
                           header.size - wl::header_size);

            consumed += header.size;

            if (!peer.used)
                return false;
        }

        if (consumed != 0) {
            memmove(peer.input, peer.input + consumed, peer.input_length - consumed);

            peer.input_length -= consumed;
        }

        return true;
    }

    bool accept_client() {
        const int fd = accept(state.listen_fd, nullptr, nullptr);
        if (fd < 0)
            return false;

        for (client& peer : state.clients) {
            if (peer.used)
                continue;

            peer.fd   = fd;
            peer.used = true;

            ++state.active_clients;

            state.had_client = true;

            (void) create_object(peer, 1, object_display, nullptr);

            return true;
        }

        close(fd);

        return false;
    }

    bool gfx_start() {
        gfx_state& display = state.gfx;

#ifdef WAYLAND_HOST_TEST
        display.fd            = -1;
        display.info          = display_mode{640, 480, 640 * 4, format_xrgb8888};
        display.buffer_handle = 1;
        display.mapping       = host_frame;
        display.mapping_size  = sizeof host_frame;

        return true;
#else
        display.fd = open("/dev/gfx", O_RDWR);

        if (display.fd < 0) {
            report("compositor: /dev/gfx unavailable: %d\n", errno);

            return false;
        }

        gfx_info hardware{};

        if (ioctl(display.fd, GFX_IOCTL_GET_INFO, &hardware) < 0 ||
            ioctl(display.fd, GFX_IOCTL_TAKE_MASTER) < 0) {
            report("compositor: gfx master failed: %d\n", errno);

            return false;
        }

        display.info = display_mode{hardware.width, hardware.height, hardware.pitch,
                                    hardware.format};

        gfx_alloc allocation{};

        allocation.desc.width  = display.info.width;
        allocation.desc.height = display.info.height;
        allocation.desc.pitch  = display.info.pitch;
        allocation.desc.format = display.info.format;
        allocation.desc.usage  = GFX_USAGE_CPU_WRITE | GFX_USAGE_SCANOUT;

        if (ioctl(display.fd, GFX_IOCTL_ALLOC_BUFFER, &allocation) < 0) {
            report("compositor: buffer allocation failed: %d\n", errno);

            return false;
        }

        display.buffer_handle = allocation.info.handle;

        gfx_scanout_desc scanout{};

        scanout.buffer.handle  = allocation.info.handle;
        scanout.width          = display.info.width;
        scanout.visible_height = display.info.height;
        scanout.pitch          = display.info.pitch;
        scanout.format         = display.info.format;

        if (ioctl(display.fd, GFX_IOCTL_CREATE_SCANOUT, &scanout) < 0) {
            report("compositor: scanout failed: %d\n", errno);

            return false;
        }

        void* mapping = mmap(nullptr, allocation.info.size, PROT_READ | PROT_WRITE,
                             MAP_SHARED, display.fd, 0);
        if (mapping == MAP_FAILED) {
            report("compositor: gfx mmap failed: %d\n", errno);

            return false;
        }

        display.mapping      = mapping;
        display.mapping_size = allocation.info.size;

        report("compositor: display %ux%u\n", display.info.width, display.info.height);

        return true;
#endif
    }

    void gfx_stop() {
#ifdef WAYLAND_HOST_TEST
        return;
#else
        gfx_state& display = state.gfx;

        if (display.mapping != nullptr)
            munmap(display.mapping, display.mapping_size);

        if (display.fd >= 0) {
            (void) ioctl(display.fd, GFX_IOCTL_DESTROY_SCANOUT);

            if (display.buffer_handle != 0) {
                gfx_handle handle{};

                handle.handle = display.buffer_handle;

                (void) ioctl(display.fd, GFX_IOCTL_FREE_BUFFER, &handle);
            }

            (void) ioctl(display.fd, GFX_IOCTL_DROP_MASTER);
            close(display.fd);
        }

        display    = gfx_state{};
        display.fd = -1;
#endif
    }

    int run(const char* socket_path, bool inject_key) {
        memset(&state, 0, sizeof state);

        state.gfx.fd     = -1;
        state.inject_key = inject_key;

        for (client& peer : state.clients) {
            peer.fd = -1;
        }

        struct sockaddr_un address {};

        address.sun_family = AF_UNIX;

        strncpy(address.sun_path, socket_path, sizeof address.sun_path - 1);

        unlink(socket_path);

        state.listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);

        if (state.listen_fd < 0 ||
            bind(state.listen_fd, reinterpret_cast<sockaddr*>(&address), sizeof address) <
                0 ||
            listen(state.listen_fd, 4) < 0) {
            report("compositor: socket %s failed: %d\n", socket_path, errno);

            return 1;
        }

        if (!gfx_start()) {
            close(state.listen_fd);

            return 1;
        }

        report("compositor: listening on %s\n", socket_path);

        bool running = true;

        while (running) {
            struct pollfd descriptors[1 + max_clients]{};

            client* owners[max_clients]{};

            u32 count = 1;

            descriptors[0].fd     = state.listen_fd;
            descriptors[0].events = POLLIN;

            for (client& peer : state.clients) {
                if (!peer.used)
                    continue;

                owners[count - 1]         = &peer;
                descriptors[count].fd     = peer.fd;
                descriptors[count].events = POLLIN;

                ++count;
            }

            const int ready = poll(descriptors, count, -1);
            if (ready < 0) {
                if (errno == EINTR)
                    continue;

                break;
            }

            if ((descriptors[0].revents & POLLIN) != 0)
                (void) accept_client();

            for (u32 index = 1; index < count; ++index) {
                if ((descriptors[index].revents & (POLLIN | POLLHUP | POLLERR)) == 0)
                    continue;

                if (!receive_client(*owners[index - 1]))
                    release_client(*owners[index - 1]);
            }

            if (state.had_client && state.active_clients == 0)
                running = false;
        }

        for (client& peer : state.clients) {
            release_client(peer);
        }

        gfx_stop();
        close(state.listen_fd);
        unlink(socket_path);

        report("compositor: done\n");

        return 0;
    }
} // namespace

#ifdef WAYLAND_CROSS
// A freestanding C++ main is not special, so crt0 needs the C name.
extern "C" int main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    const char* path = "/tmp/wayland-0";

    bool inject = false;

    for (int index = 1; index < argc; ++index) {
        if (strcmp(argv[index], "--inject-key") == 0)
            inject = true;
        else
            path = argv[index];
    }

    return run(path, inject);
}
