// The Wayland server core.
//
// It implements the server objects a first client needs: wl_display,
// wl_registry, wl_callback, wl_compositor, wl_surface, wl_shm, wl_shm_pool,
// wl_buffer, wl_seat/wl_keyboard and xdg_wm_base/xdg_surface/xdg_toplevel.
// The operating system stays behind platform's seams: presentation through
// platform::output and key events from platform::input_source.

#include "core/display.hpp"

#include "core/keymap.hpp"
#include "core/render.hpp"
#include "core/wire.hpp"
#include "platform/input.hpp"
#include "platform/output.hpp"
#include "platform/unix.hpp"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {
    using wl::i32;
    using wl::u32;
    using wl::u64;
    using i64 = int64_t;
    using wl::u8;
    using wl::usz;

    constexpr u32 max_clients         = 4;
    constexpr u32 max_objects         = 256;
    constexpr u32 max_pools           = 4;
    constexpr u32 max_buffers         = 16;
    constexpr u32 max_surfaces        = 8;
    constexpr u32 max_seats           = 2;
    constexpr u32 max_keyboards       = 4;
    constexpr u32 max_pointers        = 4;
    constexpr u32 max_xdg_bases       = 4;
    constexpr u32 max_xdg_surfaces    = 8;
    constexpr u32 max_xdg_toplevels   = 8;
    constexpr u32 max_subsurfaces     = 8;
    constexpr u32 max_positioners     = 4;
    constexpr u32 max_popups          = 8;
    constexpr u32 max_viewports       = 8;
    constexpr u32 max_fds             = 8;
    constexpr u32 max_dmabuf_params   = 8;
    constexpr u32 max_frame_callbacks = 8;

    constexpr u32 object_display               = 1;
    constexpr u32 object_registry              = 2;
    constexpr u32 object_callback              = 3;
    constexpr u32 object_compositor            = 4;
    constexpr u32 object_surface               = 5;
    constexpr u32 object_region                = 6;
    constexpr u32 object_shm                   = 7;
    constexpr u32 object_pool                  = 8;
    constexpr u32 object_buffer                = 9;
    constexpr u32 object_seat                  = 10;
    constexpr u32 object_keyboard              = 11;
    constexpr u32 object_xdg_base              = 12;
    constexpr u32 object_xdg_surface           = 13;
    constexpr u32 object_xdg_toplevel          = 14;
    constexpr u32 object_pointer               = 15;
    constexpr u32 object_subcompositor         = 16;
    constexpr u32 object_subsurface            = 17;
    constexpr u32 object_positioner            = 18;
    constexpr u32 object_popup                 = 19;
    constexpr u32 object_dmabuf                = 20;
    constexpr u32 object_dmabuf_params         = 21;
    constexpr u32 object_tearing_manager       = 22;
    constexpr u32 object_tearing               = 23;
    constexpr u32 object_output                = 24;
    constexpr u32 object_fifo_manager          = 25;
    constexpr u32 object_fifo                  = 26;
    constexpr u32 object_commit_timing_manager = 27;
    constexpr u32 object_commit_timer          = 28;
    constexpr u32 object_viewporter            = 29;
    constexpr u32 object_viewport              = 30;

    constexpr u32 global_compositor    = 1;
    constexpr u32 global_shm           = 2;
    constexpr u32 global_seat          = 3;
    constexpr u32 global_xdg           = 4;
    constexpr u32 global_subcompositor = 5;
    constexpr u32 global_dmabuf        = 6;
    constexpr u32 global_tearing       = 7;
    constexpr u32 global_output        = 8;
    constexpr u32 global_fifo          = 9;
    constexpr u32 global_commit_timing = 10;
    constexpr u32 global_viewporter    = 11;

    constexpr u32 seat_pointer_capability  = 1;
    constexpr u32 seat_keyboard_capability = 2;

    constexpr u32 format_xrgb8888 = 1;
    constexpr u32 format_argb8888 = 0;

    constexpr u32 drm_format_xrgb8888 = 0x34325258u;
    constexpr u32 drm_format_argb8888 = 0x34325241u;

    struct rect {
        u32 x;
        u32 y;
        u32 width;
        u32 height;
    };

    constexpr u32 max_damage = 8;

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

    struct dmabuf_params {
        u32 id;
        int fd;
        u32 offset;
        u32 stride;
        u64 modifier;
    };

    struct buffer {
        u32   id;
        pool* owner;
        u32   offset;
        u32   width;
        u32   height;
        u32   stride;
        u32   format;
        void* mapping;
        int   fd;
        u32   mapping_size;
    };

    struct xdg_surface;
    struct subsurface;
    struct viewport;

    struct xdg_base {
        u32 id;
        u32 version;
    };

    struct positioner {
        u32  id;
        u32  width;
        u32  height;
        i32  anchor_x;
        i32  anchor_y;
        u32  anchor_width;
        u32  anchor_height;
        u32  anchor;
        u32  gravity;
        u32  constraint_adjustment;
        i32  offset_x;
        i32  offset_y;
        bool reactive;
    };

    struct surface {
        u32                      id;
        bool                     used;
        bool                     configured;
        bool                     mapped;
        i32                      x;
        i32                      y;
        u32                      z;
        buffer*                  attached;
        buffer*                  current;
        u32                      frame_callbacks[max_frame_callbacks];
        u32                      buffer_transform         = 0;
        u32                      pending_buffer_transform = 0;
        u32                      buffer_scale             = 1;
        u32                      pending_buffer_scale     = 1;
        u32                      visible_width;
        u32                      visible_height;
        bool                     attached_clear;
        bool                     commit_deferred;
        xdg_surface*             role;
        subsurface*              sub;
        viewport*                view;
        ::core::render::viewport viewport_state;
        ::core::render::viewport pending_viewport;
    };

    struct viewport {
        u32      id;
        surface* owner;
    };

    struct xdg_surface {
        u32        id;
        u32        version;
        surface*   window;
        u32        toplevel_id;
        u32        popup_id;
        bool       popup;
        surface*   popup_parent;
        positioner popup_rules;
        bool       popup_reactive;
        i32        popup_x;
        i32        popup_y;
        u32        popup_width;
        u32        popup_height;
        i32        pending_popup_x;
        i32        pending_popup_y;
        u32        pending_popup_width;
        u32        pending_popup_height;
        bool       pending_popup_geometry;
        bool       configured;
        bool       maximized;
        bool       fullscreen;
        u32        restore_width;
        u32        restore_height;
        i32        window_x;
        i32        window_y;
        u32        window_width;
        u32        window_height;
        bool       has_window_geometry;
        i32        pending_window_x;
        i32        pending_window_y;
        u32        pending_window_width;
        u32        pending_window_height;
        bool       pending_window_geometry;
        u32        max_width;
        u32        max_height;
        u32        min_width;
        u32        min_height;
        u32        pending_max_width;
        u32        pending_max_height;
        u32        pending_min_width;
        u32        pending_min_height;
        bool       pending_size_hints;
    };

    struct xdg_toplevel {
        u32 id;
        u32 xdg_surface_id;
    };

    struct popup {
        u32  id;
        u32  xdg_surface_id;
        u32  parent_surface_id;
        i32  x;
        i32  y;
        u32  width;
        u32  height;
        bool grabbed;
    };

    struct subsurface {
        u32      id;
        surface* child;
        surface* parent;
        i32      x;
        i32      y;
        i32      pending_x;
        i32      pending_y;
        bool     pending_position;
        surface* pending_sibling;
        i32      pending_place;
        bool     pending_stack;
        surface* stack_reference;
        i32      stack_direction;
        bool     synchronized;
    };

    struct keyboard {
        u32 id;
        u32 focus;
        u32 version;
        int keymap_fd;
    };

    struct pointer {
        u32 id;
        u32 focus;
    };

    struct seat {
        u32 id;
        u32 version;
        u32 keyboard_id;
        u32 pointer_id;
    };

    struct client {
        int           fd;
        bool          used;
        bool          broken;
        u8            input[16384];
        u32           input_length;
        int           pending_fds[max_fds];
        u32           pending_fd_count;
        object        objects[max_objects];
        pool          pools[max_pools];
        buffer        buffers[max_buffers];
        dmabuf_params dmabufs[max_dmabuf_params];
        surface       surfaces[max_surfaces];
        seat          seats[max_seats];
        keyboard      keyboards[max_keyboards];
        pointer       pointers[max_pointers];
        xdg_base      xdg_bases[max_xdg_bases];
        xdg_surface   xdg_surfaces[max_xdg_surfaces];
        xdg_toplevel  xdg_toplevels[max_xdg_toplevels];
        positioner    positioners[max_positioners];
        popup         popups[max_popups];
        subsurface    subsurfaces[max_subsurfaces];
        viewport      viewports[max_viewports];
    };

    struct server_state {
        int                     listen_fd;
        client                  clients[max_clients];
        u32                     serial;
        u32                     active_clients;
        bool                    had_client;
        platform::output*       display;
        platform::input_source* input;
        client*                 focused;
        u32                     focused_surface;
        surface*                cursor;
        xdg_surface*            popup_grab;
        client*                 popup_grab_owner;
        u32                     pointer_x;
        u32                     pointer_y;
        u32                     pointer_buttons;
        u32                     key_modifiers;

        // Interactive move/resize grab.
        surface* grabbed;
        bool     resizing;
        u32      resize_edges;
        i32      grab_dx;
        i32      grab_dy;
        u32      resize_start_width;
        u32      resize_start_height;
        u32      resize_start_x;
        u32      resize_start_y;
        u32*     canvas;
        u32      canvas_width;
        u32      canvas_height;
        u32      canvas_pitch;
        u32      next_z;
        bool     dirty;
        bool     direct_active;
        bool     present_pending;
        rect     damage[max_damage];
        u32      damage_count;
    };

    server_state state;

    void report(const char* format, ...) {
        va_list arguments;

        va_start(arguments, format);
        vprintf(format, arguments);
        va_end(arguments);
        fflush(stdout);
    }

    void send_event(client& peer, wl::writer& message) {
        usz size = 0;

        const u8* data = message.finish(size);

        if (!platform::send_bytes(peer.fd, data, size))
            peer.broken = true;
    }

    void send_event_with_fd(client& peer, wl::writer& message, int passed_fd) {
        usz size = 0;

        const u8* data = message.finish(size);

        if (!platform::send_bytes_with_fd(peer.fd, data, size, passed_fd))
            peer.broken = true;
    }

    u32 xkb_depressed(u32 mask) {
        u32 result = 0;

        if ((mask & platform::modifier::shift) != 0)
            result |= 1;

        if ((mask & platform::modifier::ctrl) != 0)
            result |= 4;

        if ((mask & platform::modifier::alt) != 0)
            result |= 8;

        if ((mask & platform::modifier::gui) != 0)
            result |= 64;

        return result;
    }

    u32 xkb_locked(u32 mask) {
        u32 result = 0;

        if ((mask & platform::modifier::caps) != 0)
            result |= 2;

        if ((mask & platform::modifier::num) != 0)
            result |= 16;

        if ((mask & platform::modifier::scroll) != 0)
            result |= 32;

        return result;
    }

    void send_keyboard_modifiers(client& peer, keyboard& target, u32 mask) {
        if (target.id == 0)
            return;

        wl::writer message;

        message.begin(target.id, 4);
        message.put_u32(++state.serial);
        message.put_u32(xkb_depressed(mask));
        message.put_u32(0);
        message.put_u32(xkb_locked(mask));
        message.put_u32(0);
        send_event(peer, message);
    }

    void send_keyboard_key(client& peer, keyboard& target, u32 key, u32 pressed,
                           u32 modifiers) {
        if (target.id == 0 || target.focus == 0)
            return;

        wl::writer message;

        message.begin(target.id, 3);
        message.put_u32(++state.serial);
        message.put_u32(0);
        message.put_u32(key);
        message.put_u32(pressed);
        send_event(peer, message);

        send_keyboard_modifiers(peer, target, modifiers);
    }

    void send_keyboard_enter(client& peer, keyboard& target, u32 surface_id,
                             u32 modifiers) {
        if (target.id == 0)
            return;

        target.focus = surface_id;

        wl::writer message;

        message.begin(target.id, 1);
        message.put_u32(++state.serial);
        message.put_u32(surface_id);
        message.put_u32(0);
        send_event(peer, message);

        send_keyboard_modifiers(peer, target, modifiers);
    }

    void send_keyboard_leave(client& peer, keyboard& target) {
        if (target.id == 0 || target.focus == 0)
            return;

        wl::writer message;

        message.begin(target.id, 2);
        message.put_u32(++state.serial);
        message.put_u32(target.focus);
        send_event(peer, message);

        target.focus = 0;
    }

    void send_seat_name(client& peer, u32 seat_id) {
        wl::writer message;

        message.begin(seat_id, 1);
        message.put_string("seat0");
        send_event(peer, message);
    }

    void send_repeat_info(client& peer, u32 keyboard_id) {
        wl::writer message;

        message.begin(keyboard_id, 5);
        message.put_u32(25);
        message.put_u32(600);
        send_event(peer, message);
    }

    void send_pointer_enter(client& peer, pointer& target, u32 surface_id) {
        if (target.id == 0)
            return;

        target.focus = surface_id;

        wl::writer message;

        message.begin(target.id, 0);
        message.put_u32(++state.serial);
        message.put_u32(surface_id);
        message.put_i32(static_cast<i32>(state.pointer_x << 8));
        message.put_i32(static_cast<i32>(state.pointer_y << 8));
        send_event(peer, message);
    }

    void send_pointer_leave(client& peer, pointer& target) {
        if (target.id == 0 || target.focus == 0)
            return;

        wl::writer message;

        message.begin(target.id, 1);
        message.put_u32(++state.serial);
        message.put_u32(target.focus);
        send_event(peer, message);

        target.focus = 0;
    }

    void send_pointer_motion(client& peer, pointer& target) {
        if (target.id == 0 || target.focus == 0)
            return;

        wl::writer message;

        message.begin(target.id, 2);
        message.put_u32(0);
        message.put_i32(static_cast<i32>(state.pointer_x << 8));
        message.put_i32(static_cast<i32>(state.pointer_y << 8));
        send_event(peer, message);
    }

    void send_pointer_button(client& peer, pointer& target, u32 button, u32 pressed) {
        if (target.id == 0 || target.focus == 0)
            return;

        wl::writer message;

        message.begin(target.id, 3);
        message.put_u32(++state.serial);
        message.put_u32(0);
        message.put_u32(button);
        message.put_u32(pressed);
        send_event(peer, message);
    }

    void send_pointer_axis(client& peer, pointer& target, i32 value) {
        if (target.id == 0 || target.focus == 0)
            return;

        wl::writer message;

        message.begin(target.id, 4);
        message.put_u32(0);
        message.put_u32(0);
        message.put_i32(value);
        send_event(peer, message);
    }

    void send_toplevel_capabilities(client& peer, u32 toplevel_id) {
        constexpr u32 capabilities[] = {2, 3}; // maximize, fullscreen

        wl::writer message;

        message.begin(toplevel_id, 3);
        message.put_u32(sizeof(capabilities));
        message.put_u32(capabilities[0]);
        message.put_u32(capabilities[1]);
        send_event(peer, message);
    }

    void send_xdg_configure(client& peer, xdg_surface& target, i32 width, i32 height) {
        if (target.toplevel_id != 0) {
            if (target.version >= 4) {
                const platform::display_mode mode = state.display->mode();
                wl::writer                   bounds;

                bounds.begin(target.toplevel_id, 2);
                bounds.put_i32(static_cast<i32>(mode.width));
                bounds.put_i32(static_cast<i32>(mode.height));
                send_event(peer, bounds);
            }

            u32 states[4]   = {};
            u32 state_count = 0;

            if (target.maximized)
                states[state_count++] = 1;

            if (target.fullscreen)
                states[state_count++] = 2;

            if (target.window != nullptr && state.focused == &peer &&
                state.focused_surface == target.window->id)
                states[state_count++] = 4;

            wl::writer toplevel;

            toplevel.begin(target.toplevel_id, 0);
            toplevel.put_i32(width);
            toplevel.put_i32(height);
            toplevel.put_u32(state_count * static_cast<u32>(sizeof(u32)));

            for (u32 index = 0; index < state_count; ++index) {
                toplevel.put_u32(states[index]);
            }

            send_event(peer, toplevel);
        }

        wl::writer configure;

        configure.begin(target.id, 0);
        configure.put_u32(++state.serial);
        send_event(peer, configure);

        target.configured = false;
    }

    void send_popup_done(client& peer, u32 popup_id) {
        if (popup_id == 0)
            return;

        wl::writer message;

        message.begin(popup_id, 1);
        send_event(peer, message);
    }

    void send_popup_configure(client& peer, xdg_surface& target) {
        if (target.popup_id == 0)
            return;

        const i32 x =
            target.pending_popup_geometry ? target.pending_popup_x : target.popup_x;
        const i32 y =
            target.pending_popup_geometry ? target.pending_popup_y : target.popup_y;
        const u32 width  = target.pending_popup_geometry ? target.pending_popup_width
                                                         : target.popup_width;
        const u32 height = target.pending_popup_geometry ? target.pending_popup_height
                                                         : target.popup_height;

        wl::writer configure;

        configure.begin(target.popup_id, 0);
        configure.put_i32(x);
        configure.put_i32(y);
        configure.put_i32(static_cast<i32>(width));
        configure.put_i32(static_cast<i32>(height));
        send_event(peer, configure);

        send_xdg_configure(peer, target, 0, 0);
    }

    void send_seat_capabilities(client& peer, u32 seat_id) {
        wl::writer message;

        message.begin(seat_id, 0);
        message.put_u32(seat_pointer_capability | seat_keyboard_capability);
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

    void send_global(client& peer, u32 registry, u32 name, const char* interface,
                     u32 version) {
        wl::writer message;

        message.begin(registry, 0);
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

    void finish_callback(client& peer, u32 id, u32 serial) {
        send_callback_done(peer, id, serial);
        destroy_object(peer, id);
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

    void send_dmabuf_formats(client& peer, u32 id) {
        constexpr u32 formats[] = {drm_format_xrgb8888, drm_format_argb8888};

        for (u32 format : formats) {
            wl::writer message;

            message.begin(id, 0);
            message.put_u32(format);
            send_event(peer, message);
        }

        for (u32 format : formats) {
            wl::writer message;

            message.begin(id, 1);
            message.put_u32(format);
            message.put_u32(0);
            message.put_u32(0);
            send_event(peer, message);
        }
    }

    void send_output_info(client& peer, u32 id) {
        const platform::display_mode mode = state.display->mode();

        wl::writer geometry;

        geometry.begin(id, 0);
        geometry.put_i32(0);
        geometry.put_i32(0);
        geometry.put_i32(0);
        geometry.put_i32(0);
        geometry.put_i32(0); // unknown subpixel
        geometry.put_string("Astia");
        geometry.put_string("waylandd");
        geometry.put_i32(0); // normal transform
        send_event(peer, geometry);

        wl::writer output_mode;

        output_mode.begin(id, 1);
        output_mode.put_u32(3); // current | preferred
        output_mode.put_i32(static_cast<i32>(mode.width));
        output_mode.put_i32(static_cast<i32>(mode.height));
        output_mode.put_i32(60000);
        send_event(peer, output_mode);
    }

    const u8* buffer_pixels(const buffer& source) {
        const u8* mapping = static_cast<const u8*>(
            source.owner != nullptr ? source.owner->mapping : source.mapping);

        return mapping == nullptr ? nullptr : mapping + source.offset;
    }

    void surface_extent(const surface& item, u32& width, u32& height) {
        if (item.current == nullptr) {
            width  = 0;
            height = 0;

            return;
        }

        const buffer& source = *item.current;

        if (item.viewport_state.source_set || item.viewport_state.destination_set) {
            const ::core::render::extent extent = ::core::render::viewport_extent(
                source.width, source.height, item.buffer_transform, item.buffer_scale,
                item.viewport_state);

            width  = extent.width;
            height = extent.height;

            return;
        }

        const ::core::render::extent extent = ::core::render::surface_extent(
            source.width, source.height, item.buffer_transform, item.buffer_scale,
            item.visible_width, item.visible_height);

        width  = extent.width;
        height = extent.height;
    }

    platform::frame_view view_of(const buffer& source) {
        const u8* pixels = buffer_pixels(source);

        return platform::frame_view{pixels, source.width, source.height, source.stride,
                                    source.format};
    }

    struct popup_placement {
        i32 x;
        i32 y;
        u32 width;
        u32 height;
    };

    bool edge_has_left(u32 value) {
        return value == 3 || value == 5 || value == 6;
    }

    bool edge_has_right(u32 value) {
        return value == 4 || value == 7 || value == 8;
    }

    bool edge_has_top(u32 value) {
        return value == 1 || value == 5 || value == 7;
    }

    bool edge_has_bottom(u32 value) {
        return value == 2 || value == 6 || value == 8;
    }

    u32 flip_horizontal(u32 value) {
        switch (value) {
        case 3:
            return 4;
        case 4:
            return 3;
        case 5:
            return 7;
        case 6:
            return 8;
        case 7:
            return 5;
        case 8:
            return 6;
        default:
            return value;
        }
    }

    u32 flip_vertical(u32 value) {
        switch (value) {
        case 1:
            return 2;
        case 2:
            return 1;
        case 5:
            return 6;
        case 6:
            return 5;
        case 7:
            return 8;
        case 8:
            return 7;
        default:
            return value;
        }
    }

    i32 anchor_point_x(const positioner& place, u32 anchor) {
        if (edge_has_left(anchor))
            return place.anchor_x;

        if (edge_has_right(anchor))
            return place.anchor_x + static_cast<i32>(place.anchor_width);

        return place.anchor_x + static_cast<i32>(place.anchor_width / 2);
    }

    i32 anchor_point_y(const positioner& place, u32 anchor) {
        if (edge_has_top(anchor))
            return place.anchor_y;

        if (edge_has_bottom(anchor))
            return place.anchor_y + static_cast<i32>(place.anchor_height);

        return place.anchor_y + static_cast<i32>(place.anchor_height / 2);
    }

    i32 gravity_offset_x(u32 gravity, u32 width) {
        if (edge_has_left(gravity))
            return -static_cast<i32>(width);

        if (edge_has_right(gravity))
            return 0;

        return -static_cast<i32>(width / 2);
    }

    i32 gravity_offset_y(u32 gravity, u32 height) {
        if (edge_has_top(gravity))
            return -static_cast<i32>(height);

        if (edge_has_bottom(gravity))
            return 0;

        return -static_cast<i32>(height / 2);
    }

    popup_placement raw_popup_placement(const positioner& place, bool flip_x,
                                        bool flip_y) {
        u32 anchor  = place.anchor;
        u32 gravity = place.gravity;

        if (flip_x) {
            anchor  = flip_horizontal(anchor);
            gravity = flip_horizontal(gravity);
        }

        if (flip_y) {
            anchor  = flip_vertical(anchor);
            gravity = flip_vertical(gravity);
        }

        popup_placement result{};

        result.width  = place.width;
        result.height = place.height;
        result.x      = anchor_point_x(place, anchor) + place.offset_x +
                   gravity_offset_x(gravity, place.width);
        result.y = anchor_point_y(place, anchor) + place.offset_y +
                   gravity_offset_y(gravity, place.height);

        return result;
    }

    popup_placement place_popup(const positioner& place, i32 origin_x, i32 origin_y,
                                const platform::display_mode& mode) {
        popup_placement result = raw_popup_placement(place, false, false);

        const auto constrained_x = [&](const popup_placement& candidate) {
            const i32 left  = origin_x + candidate.x;
            const i32 right = left + static_cast<i32>(candidate.width);

            return left < 0 || right > static_cast<i32>(mode.width);
        };

        const auto constrained_y = [&](const popup_placement& candidate) {
            const i32 top    = origin_y + candidate.y;
            const i32 bottom = top + static_cast<i32>(candidate.height);

            return top < 0 || bottom > static_cast<i32>(mode.height);
        };

        bool flip_x = false;

        if ((place.constraint_adjustment & 4u) != 0 && constrained_x(result)) {
            const popup_placement flipped = raw_popup_placement(place, true, false);

            if (!constrained_x(flipped)) {
                result = flipped;
                flip_x = true;
            }
        }

        if ((place.constraint_adjustment & 8u) != 0 && constrained_y(result)) {
            const popup_placement flipped = raw_popup_placement(place, flip_x, true);

            if (!constrained_y(flipped))
                result = flipped;
        }

        if ((place.constraint_adjustment & 1u) != 0 && constrained_x(result)) {
            i32       x = origin_x + result.x;
            const i32 maximum =
                static_cast<i32>(mode.width) - static_cast<i32>(result.width);

            if (x < 0)
                x = 0;

            if (maximum >= 0 && x > maximum)
                x = maximum;

            result.x = x - origin_x;
        }

        if ((place.constraint_adjustment & 2u) != 0 && constrained_y(result)) {
            i32       y = origin_y + result.y;
            const i32 maximum =
                static_cast<i32>(mode.height) - static_cast<i32>(result.height);

            if (y < 0)
                y = 0;

            if (maximum >= 0 && y > maximum)
                y = maximum;

            result.y = y - origin_y;
        }

        if ((place.constraint_adjustment & 16u) != 0 && result.width > mode.width)
            result.width = mode.width;

        if ((place.constraint_adjustment & 32u) != 0 && result.height > mode.height)
            result.height = mode.height;

        return result;
    }

    void deliver_input();
    void damage_add(u32 x, u32 y, u32 width, u32 height);
    void damage_surface(const surface& item);
    void damage_cursor();

    surface* top_surface_at(u32 x, u32 y, client** owner) {
        for (u32 z = state.next_z; z > 0; --z) {
            for (client& peer : state.clients) {
                for (surface& item : peer.surfaces) {
                    if (!item.mapped || item.z != z - 1 || item.current == nullptr)
                        continue;

                    u32 width  = 0;
                    u32 height = 0;

                    surface_extent(item, width, height);

                    const i64 left   = item.x;
                    const i64 top    = item.y;
                    const i64 right  = left + static_cast<i64>(width);
                    const i64 bottom = top + static_cast<i64>(height);

                    if (static_cast<i64>(x) >= left && static_cast<i64>(x) < right &&
                        static_cast<i64>(y) >= top && static_cast<i64>(y) < bottom) {
                        *owner = &peer;

                        return &item;
                    }
                }
            }
        }

        *owner = nullptr;

        return nullptr;
    }

    void focus_surface(client& peer, surface& item) {
        const bool raised = item.z + 1 != state.next_z;
        if (raised) {
            item.z = state.next_z++;

            // A stacking change can affect anything it overlaps.
            damage_add(0, 0, state.canvas_width, state.canvas_height);
        }

        if (state.focused == &peer && state.focused_surface == item.id)
            return;

        if (state.focused != nullptr) {
            for (keyboard& entry : state.focused->keyboards) {
                send_keyboard_leave(*state.focused, entry);
            }
        }

        state.focused         = &peer;
        state.focused_surface = item.id;

        for (keyboard& entry : peer.keyboards) {
            send_keyboard_enter(peer, entry, item.id, state.key_modifiers);
        }

        if (state.input != nullptr)
            state.input->set_focused(true);
    }

    void update_pointer_focus() {
        client*  owner = nullptr;
        surface* hit   = top_surface_at(state.pointer_x, state.pointer_y, &owner);

        for (client& peer : state.clients) {
            for (pointer& entry : peer.pointers) {
                if (entry.id == 0)
                    continue;

                const u32 wanted = owner == &peer && hit != nullptr ? hit->id : 0;

                if (entry.focus == wanted)
                    continue;

                if (entry.focus != 0)
                    send_pointer_leave(peer, entry);

                if (wanted != 0)
                    send_pointer_enter(peer, entry, wanted);
            }
        }
    }

    bool surface_effectively_synchronized(const surface& item) {
        if (item.sub == nullptr)
            return false;

        if (item.sub->synchronized)
            return true;

        return item.sub->parent != nullptr &&
               surface_effectively_synchronized(*item.sub->parent);
    }

    bool surface_can_map(const surface& target) {
        if (target.role != nullptr && target.role->popup)
            return target.role->popup_parent != nullptr &&
                   target.role->popup_parent->mapped;

        if (target.sub != nullptr)
            return target.sub->parent != nullptr && target.sub->parent->mapped;

        return true;
    }

    void restack_surface(client& peer, surface& child, surface& reference, bool above) {
        (void) peer;

        surface* order[max_clients * max_surfaces];

        u32 count = 0;

        for (client& owner : state.clients) {
            for (surface& item : owner.surfaces) {
                if (item.used && item.mapped)
                    order[count++] = &item;
            }
        }

        for (u32 index = 1; index < count; ++index) {
            surface* value = order[index];

            u32 position = index;

            while (position > 0 && order[position - 1]->z > value->z) {
                order[position] = order[position - 1];

                --position;
            }

            order[position] = value;
        }

        u32 child_index     = count;
        u32 reference_index = count;

        for (u32 index = 0; index < count; ++index) {
            if (order[index] == &child)
                child_index = index;

            if (order[index] == &reference)
                reference_index = index;
        }

        if (child_index == count || reference_index == count)
            return;

        for (u32 index = child_index; index + 1 < count; ++index) {
            order[index] = order[index + 1];
        }

        --count;

        reference_index = count;

        for (u32 index = 0; index < count; ++index) {
            if (order[index] == &reference)
                reference_index = index;
        }

        const u32 insertion = above ? reference_index + 1 : reference_index;

        for (u32 index = count; index > insertion; --index) {
            order[index] = order[index - 1];
        }

        order[insertion] = &child;

        ++count;

        for (u32 index = 0; index < count; ++index) {
            order[index]->z = index;
        }

        state.next_z = count;

        damage_add(0, 0, state.canvas_width, state.canvas_height);
    }

    void map_surface(client& peer, surface& target) {
        if (target.mapped)
            return;

        target.mapped = true;
        target.z      = state.next_z++;

        u32 width  = 0;
        u32 height = 0;

        surface_extent(target, width, height);

        if (target.role != nullptr && target.role->popup) {
            surface* parent = target.role->popup_parent;
            if (parent != nullptr) {
                i32 geometry_x = 0;
                i32 geometry_y = 0;

                if (parent->role != nullptr) {
                    geometry_x = parent->role->window_x;
                    geometry_y = parent->role->window_y;
                }

                target.x = parent->x + geometry_x + target.role->popup_x;
                target.y = parent->y + geometry_y + target.role->popup_y;
            }
            else {
                target.x = target.role->popup_x;
                target.y = target.role->popup_y;
            }

            report("compositor: popup %ux%u at %d,%d\n", target.role->popup_width,
                   target.role->popup_height, target.x, target.y);
        }
        else if (target.sub != nullptr && target.sub->parent != nullptr) {
            target.x = target.sub->parent->x + target.sub->x;
            target.y = target.sub->parent->y + target.sub->y;

            if (target.sub->stack_reference != nullptr &&
                target.sub->stack_reference->mapped)
                restack_surface(peer, target, *target.sub->stack_reference,
                                target.sub->stack_direction > 0);

            report("compositor: subsurface %ux%u at %d,%d\n", width, height, target.x,
                   target.y);
        }
        else {
            const platform::display_mode mode = state.display->mode();

            const u32 span_x = mode.width > width ? mode.width - width : 1;
            const u32 span_y = mode.height > height ? mode.height - height : 1;

            target.x = static_cast<i32>((target.z * 32) % span_x);
            target.y = static_cast<i32>((target.z * 32) % span_y);
        }

        const bool window = target.sub == nullptr &&
                            (target.role == nullptr ||
                             (target.role->toplevel_id != 0 && !target.role->popup));
        if (window)
            focus_surface(peer, target);

        update_pointer_focus();

        if (state.input != nullptr) {
            state.input->set_focused(true);
            deliver_input();
        }
    }

    void apply_subsurface_state(client& peer, surface& parent) {
        for (subsurface& entry : peer.subsurfaces) {
            if (entry.id == 0 || entry.parent != &parent || entry.child == nullptr)
                continue;

            if (entry.pending_position) {
                entry.x                = entry.pending_x;
                entry.y                = entry.pending_y;
                entry.pending_position = false;

                if (entry.child->mapped) {
                    damage_surface(*entry.child);

                    entry.child->x = parent.x + entry.x;
                    entry.child->y = parent.y + entry.y;

                    damage_surface(*entry.child);
                }
            }

            if (entry.pending_stack) {
                entry.stack_reference = entry.pending_sibling;
                entry.stack_direction = entry.pending_place;
                entry.pending_stack   = false;

                if (entry.child->mapped && entry.stack_reference != nullptr &&
                    entry.stack_reference->mapped)
                    restack_surface(peer, *entry.child, *entry.stack_reference,
                                    entry.stack_direction > 0);
            }
        }
    }

    void apply_surface_commit(client& peer, surface& target);

    void apply_deferred_commits(client& peer, surface& parent) {
        for (subsurface& entry : peer.subsurfaces) {
            if (entry.id == 0 || entry.parent != &parent || entry.child == nullptr)
                continue;

            if (entry.child->commit_deferred) {
                entry.child->commit_deferred = false;

                apply_surface_commit(peer, *entry.child);
            }
            else {
                apply_deferred_commits(peer, *entry.child);
            }
        }
    }

    void update_subsurface_children(client& peer, surface& parent) {
        for (subsurface& entry : peer.subsurfaces) {
            if (entry.id == 0 || entry.parent != &parent || entry.child == nullptr)
                continue;

            surface& child = *entry.child;

            const bool can_map = parent.mapped && child.current != nullptr;

            if (can_map && !child.mapped) {
                map_surface(peer, child);
            }
            else if (!can_map && child.mapped) {
                damage_surface(child);

                child.mapped = false;
            }

            if (child.mapped) {
                const i32 new_x = parent.x + entry.x;
                const i32 new_y = parent.y + entry.y;

                if (new_x != child.x || new_y != child.y) {
                    damage_surface(child);

                    child.x = new_x;
                    child.y = new_y;

                    damage_surface(child);
                }
            }

            update_subsurface_children(peer, child);
        }

        for (xdg_surface& role : peer.xdg_surfaces) {
            if (role.id == 0 || !role.popup || role.popup_parent != &parent ||
                role.window == nullptr || role.window->sub != nullptr)
                continue;

            surface& child = *role.window;

            const bool can_map = parent.mapped && child.current != nullptr;

            if (can_map && !child.mapped) {
                map_surface(peer, child);
            }
            else if (!can_map && child.mapped) {
                damage_surface(child);

                child.mapped = false;
            }

            if (child.mapped) {
                i32 geometry_x = 0;
                i32 geometry_y = 0;

                if (parent.role != nullptr) {
                    geometry_x = parent.role->window_x;
                    geometry_y = parent.role->window_y;
                }

                const i32 new_x = parent.x + geometry_x + role.popup_x;
                const i32 new_y = parent.y + geometry_y + role.popup_y;

                if (new_x != child.x || new_y != child.y) {
                    damage_surface(child);

                    child.x = new_x;
                    child.y = new_y;

                    damage_surface(child);
                }
            }

            update_subsurface_children(peer, child);
        }
    }

    void update_popup_constraints(client& peer, surface& parent) {
        const platform::display_mode mode = state.display->mode();

        for (xdg_surface& role : peer.xdg_surfaces) {
            if (role.id == 0 || !role.popup || !role.popup_reactive ||
                role.popup_parent != &parent || role.window == nullptr)
                continue;

            i32 geometry_x = 0;
            i32 geometry_y = 0;

            if (parent.role != nullptr) {
                geometry_x = parent.role->window_x;
                geometry_y = parent.role->window_y;
            }

            const popup_placement placed = place_popup(
                role.popup_rules, parent.x + geometry_x, parent.y + geometry_y, mode);

            const i32 current_x =
                role.pending_popup_geometry ? role.pending_popup_x : role.popup_x;
            const i32 current_y =
                role.pending_popup_geometry ? role.pending_popup_y : role.popup_y;
            const u32 current_width =
                role.pending_popup_geometry ? role.pending_popup_width : role.popup_width;
            const u32 current_height = role.pending_popup_geometry
                                           ? role.pending_popup_height
                                           : role.popup_height;

            if (placed.x == current_x && placed.y == current_y &&
                placed.width == current_width && placed.height == current_height)
                continue;

            role.pending_popup_x        = placed.x;
            role.pending_popup_y        = placed.y;
            role.pending_popup_width    = placed.width;
            role.pending_popup_height   = placed.height;
            role.pending_popup_geometry = true;

            send_popup_configure(peer, role);
        }
    }

    void commit_surface(client& peer, surface& target) {
        // An xdg surface is not allowed to show anything before the client
        // acknowledged its configure.
        if (target.role != nullptr && !target.role->configured)
            return;

        if (target.role != nullptr && target.role->pending_window_geometry) {
            target.role->window_x                = target.role->pending_window_x;
            target.role->window_y                = target.role->pending_window_y;
            target.role->window_width            = target.role->pending_window_width;
            target.role->window_height           = target.role->pending_window_height;
            target.role->has_window_geometry     = true;
            target.role->pending_window_geometry = false;

            damage_surface(target);
        }

        if (target.role != nullptr && target.role->pending_size_hints) {
            target.role->max_width          = target.role->pending_max_width;
            target.role->max_height         = target.role->pending_max_height;
            target.role->min_width          = target.role->pending_min_width;
            target.role->min_height         = target.role->pending_min_height;
            target.role->pending_size_hints = false;
        }

        if (target.buffer_transform != target.pending_buffer_transform ||
            target.buffer_scale != target.pending_buffer_scale) {
            damage_surface(target);

            target.buffer_transform = target.pending_buffer_transform;
            target.buffer_scale     = target.pending_buffer_scale;

            if (target.attached == nullptr && !target.attached_clear)
                damage_surface(target);
        }

        if (target.attached != nullptr) {
            damage_surface(target);

            if (target.current != nullptr && target.current != target.attached)
                send_buffer_release(peer, target.current->id);

            target.current        = target.attached;
            target.attached       = nullptr;
            target.attached_clear = false;
        }
        else if (target.attached_clear) {
            target.attached_clear = false;

            if (target.current != nullptr) {
                damage_surface(target);

                if (target.mapped) {
                    target.mapped = false;

                    update_pointer_focus();
                }

                send_buffer_release(peer, target.current->id);

                target.current = nullptr;
            }
        }

        ::core::render::viewport next_viewport = target.pending_viewport;

        if (next_viewport.source_set) {
            bool valid = true;

            if (target.current != nullptr) {
                u32 pre_width  = 0;
                u32 pre_height = 0;

                ::core::render::viewport_pre_extent(
                    target.current->width, target.current->height,
                    target.buffer_transform, target.buffer_scale, pre_width, pre_height);

                const i64 source_x = next_viewport.source_x;
                const i64 source_y = next_viewport.source_y;
                const i64 source_w = next_viewport.source_width;
                const i64 source_h = next_viewport.source_height;

                if (source_x < 0 || source_y < 0 || source_w <= 0 || source_h <= 0 ||
                    source_x + source_w > (static_cast<i64>(pre_width) << 8) ||
                    source_y + source_h > (static_cast<i64>(pre_height) << 8))
                    valid = false;

                if (!next_viewport.destination_set &&
                    (((source_w & 0xff) != 0) || ((source_h & 0xff) != 0)))
                    valid = false;
            }

            if (!valid) {
                next_viewport.source_set    = target.viewport_state.source_set;
                next_viewport.source_x      = target.viewport_state.source_x;
                next_viewport.source_y      = target.viewport_state.source_y;
                next_viewport.source_width  = target.viewport_state.source_width;
                next_viewport.source_height = target.viewport_state.source_height;
            }
        }

        const bool viewport_changed =
            target.viewport_state.source_set != next_viewport.source_set ||
            target.viewport_state.destination_set != next_viewport.destination_set ||
            (next_viewport.source_set &&
             (target.viewport_state.source_x != next_viewport.source_x ||
              target.viewport_state.source_y != next_viewport.source_y ||
              target.viewport_state.source_width != next_viewport.source_width ||
              target.viewport_state.source_height != next_viewport.source_height)) ||
            (next_viewport.destination_set && (target.viewport_state.destination_width !=
                                                   next_viewport.destination_width ||
                                               target.viewport_state.destination_height !=
                                                   next_viewport.destination_height));
        if (viewport_changed) {
            damage_surface(target);

            target.viewport_state = next_viewport;

            damage_surface(target);

            if (next_viewport.destination_set)
                report("compositor: viewport %ux%u surface %u\n",
                       next_viewport.destination_width, next_viewport.destination_height,
                       target.id);
            else if (next_viewport.source_set)
                report("compositor: viewport %ux%u surface %u\n",
                       static_cast<u32>(next_viewport.source_width >> 8),
                       static_cast<u32>(next_viewport.source_height >> 8), target.id);
        }

        // Cursor surfaces are drawn by compose(), not mapped as windows.
        if (state.cursor == &target) {
            damage_cursor();

            return;
        }

        if (target.current == nullptr)
            return;

        if (target.mapped && !surface_can_map(target)) {
            damage_surface(target);

            target.mapped = false;

            update_pointer_focus();
        }

        if (!target.mapped && surface_can_map(target))
            map_surface(peer, target);

        damage_surface(target);
    }

    void apply_surface_commit(client& peer, surface& target) {
        commit_surface(peer, target);
        apply_subsurface_state(peer, target);
        apply_deferred_commits(peer, target);
        update_subsurface_children(peer, target);
        update_popup_constraints(peer, target);
    }

    rect intersect(const rect& left, const rect& right) {
        const u32 x           = left.x > right.x ? left.x : right.x;
        const u32 y           = left.y > right.y ? left.y : right.y;
        const u32 right_edge  = (left.x + left.width) < (right.x + right.width)
                                    ? left.x + left.width
                                    : right.x + right.width;
        const u32 bottom_edge = (left.y + left.height) < (right.y + right.height)
                                    ? left.y + left.height
                                    : right.y + right.height;

        if (right_edge <= x || bottom_edge <= y)
            return rect{};

        return rect{x, y, right_edge - x, bottom_edge - y};
    }

    rect unite(const rect& left, const rect& right) {
        if (left.width == 0 || left.height == 0)
            return right;

        if (right.width == 0 || right.height == 0)
            return left;

        const u32 x           = left.x < right.x ? left.x : right.x;
        const u32 y           = left.y < right.y ? left.y : right.y;
        const u32 right_edge  = (left.x + left.width) > (right.x + right.width)
                                    ? left.x + left.width
                                    : right.x + right.width;
        const u32 bottom_edge = (left.y + left.height) > (right.y + right.height)
                                    ? left.y + left.height
                                    : right.y + right.height;

        return rect{x, y, right_edge - x, bottom_edge - y};
    }

    void damage_add(u32 x, u32 y, u32 width, u32 height) {
        if (width == 0 || height == 0 || x >= state.canvas_width ||
            y >= state.canvas_height)
            return;

        if (x + width > state.canvas_width)
            width = state.canvas_width - x;

        if (y + height > state.canvas_height)
            height = state.canvas_height - y;

        const rect added{x, y, width, height};

        state.dirty = true;

        if (state.damage_count < max_damage) {
            state.damage[state.damage_count++] = added;

            return;
        }

        // Coalesce everything into one bounding box rather than losing a
        // region: correctness first, overdraw later.
        rect merged = state.damage[0];

        for (u32 index = 1; index < state.damage_count; ++index) {
            merged = unite(merged, state.damage[index]);
        }

        state.damage[0]    = unite(merged, added);
        state.damage_count = 1;
    }

    void damage_surface(const surface& item) {
        if (item.current == nullptr)
            return;

        u32 width  = 0;
        u32 height = 0;

        surface_extent(item, width, height);

        if (width == 0 || height == 0)
            return;

        const i64 left   = item.x;
        const i64 top    = item.y;
        i64       right  = left + static_cast<i64>(width);
        i64       bottom = top + static_cast<i64>(height);

        if (right <= 0 || bottom <= 0 || left >= state.canvas_width ||
            top >= state.canvas_height)
            return;

        i64 clipped_left = left < 0 ? 0 : left;
        i64 clipped_top  = top < 0 ? 0 : top;

        if (right > state.canvas_width)
            right = state.canvas_width;

        if (bottom > state.canvas_height)
            bottom = state.canvas_height;

        if (right <= clipped_left || bottom <= clipped_top)
            return;

        damage_add(static_cast<u32>(clipped_left), static_cast<u32>(clipped_top),
                   static_cast<u32>(right - clipped_left),
                   static_cast<u32>(bottom - clipped_top));
    }

    void damage_cursor() {
        if (state.cursor == nullptr || state.cursor->current == nullptr)
            return;

        u32 width  = 0;
        u32 height = 0;

        surface_extent(*state.cursor, width, height);

        if (width != 0 && height != 0)
            damage_add(state.pointer_x, state.pointer_y, width, height);
    }

    void draw_surface(surface& item, i32 x, i32 y, const rect& clip) {
        if (item.current == nullptr)
            return;

        const buffer& source = *item.current;

        u32 width  = 0;
        u32 height = 0;

        surface_extent(item, width, height);

        const i64 left   = x;
        const i64 top    = y;
        const i64 right  = left + static_cast<i64>(width);
        const i64 bottom = top + static_cast<i64>(height);

        const i64 clip_left   = clip.x;
        const i64 clip_top    = clip.y;
        const i64 clip_right  = clip_left + static_cast<i64>(clip.width);
        const i64 clip_bottom = clip_top + static_cast<i64>(clip.height);

        const i64 area_left   = left > clip_left ? left : clip_left;
        const i64 area_top    = top > clip_top ? top : clip_top;
        const i64 area_right  = right < clip_right ? right : clip_right;
        const i64 area_bottom = bottom < clip_bottom ? bottom : clip_bottom;

        if (area_right <= area_left || area_bottom <= area_top)
            return;

        const rect area{static_cast<u32>(area_left), static_cast<u32>(area_top),
                        static_cast<u32>(area_right - area_left),
                        static_cast<u32>(area_bottom - area_top)};

        const u8* source_pixels = buffer_pixels(source);
        if (source_pixels == nullptr)
            return;

        const u32  scale         = item.buffer_scale != 0 ? item.buffer_scale : 1;
        const bool argb          = ::core::render::is_argb(source.format);
        const bool swap          = (item.buffer_transform & 1) != 0;
        const u32  scaled_width  = swap ? source.height : source.width;
        const u32  scaled_height = swap ? source.width : source.height;
        const bool view_active =
            item.viewport_state.source_set || item.viewport_state.destination_set;

        u32* const pixels = state.canvas;

        const u32 words = state.canvas_pitch / 4;

        for (u32 row = 0; row < area.height; ++row) {
            const u32 destination_y = area.y + row;
            const i64 local_y = static_cast<i64>(destination_y) - static_cast<i64>(y);
            u32       ty      = static_cast<u32>(local_y) * scale;

            if (ty >= scaled_height)
                ty = scaled_height - 1;

            for (u32 column = 0; column < area.width; ++column) {
                const u32 destination_x = area.x + column;
                const i64 local_x = static_cast<i64>(destination_x) - static_cast<i64>(x);
                u32       tx      = static_cast<u32>(local_x) * scale;

                if (tx >= scaled_width)
                    tx = scaled_width - 1;

                u32 sx = 0;
                u32 sy = 0;

                if (view_active) {
                    if (!::core::render::viewport_destination_to_source(
                            static_cast<u32>(local_x), static_cast<u32>(local_y),
                            source.width, source.height, item.buffer_transform, scale,
                            item.viewport_state, sx, sy))
                        continue;
                }
                else {
                    ::core::render::destination_to_source(tx, ty, source.width,
                                                          source.height,
                                                          item.buffer_transform, sx, sy);
                }

                u32 sample = 0;

                memcpy(&sample,
                       source_pixels + static_cast<usz>(sy) * source.stride + sx * 4,
                       sizeof sample);

                u32* destination =
                    pixels + static_cast<usz>(destination_y) * words + destination_x;

                *destination = ::core::render::blend_pixel(*destination, sample, argb);
            }
        }
    }

    void deliver_callbacks() {
        for (client& peer : state.clients) {
            for (surface& item : peer.surfaces) {
                if (!item.mapped)
                    continue;

                for (u32& callback : item.frame_callbacks) {
                    if (callback == 0)
                        continue;

                    finish_callback(peer, callback, ++state.serial);

                    callback = 0;
                }
            }
        }
    }

    bool direct_scanout_candidate(surface*& out_surface, buffer*& out_buffer) {
        if (!state.display->supports_dmabuf())
            return false;

        if (state.cursor != nullptr && state.cursor->current != nullptr)
            return false;

        surface* found = nullptr;

        for (client& peer : state.clients) {
            for (surface& item : peer.surfaces) {
                if (!item.mapped || item.current == nullptr)
                    continue;

                if (found != nullptr)
                    return false;

                found = &item;
            }
        }

        if (found == nullptr || found->x != 0 || found->y != 0)
            return false;

        if (found->sub != nullptr ||
            (found->role != nullptr &&
             (found->role->popup || found->role->toplevel_id == 0)))
            return false;

        if (found->buffer_transform != 0 || found->buffer_scale != 1)
            return false;

        if (found->viewport_state.source_set || found->viewport_state.destination_set)
            return false;

        if ((found->visible_width != 0 && found->visible_width != state.canvas_width) ||
            (found->visible_height != 0 && found->visible_height != state.canvas_height))
            return false;

        buffer* source = found->current;

        if (source->owner != nullptr || source->fd < 0)
            return false;

        if (source->width != state.canvas_width ||
            source->height != state.canvas_height ||
            source->format != drm_format_xrgb8888)
            return false;

        out_surface = found;
        out_buffer  = source;

        return true;
    }

    void compose() {
        if (!state.dirty || state.canvas == nullptr || state.display->busy())
            return;

        surface* direct_surface = nullptr;
        buffer*  direct_buffer  = nullptr;

        if (direct_scanout_candidate(direct_surface, direct_buffer)) {
            platform::dmabuf_view view{
                direct_buffer->fd,     direct_buffer->offset, direct_buffer->width,
                direct_buffer->height, direct_buffer->stride, direct_buffer->format,
            };

            if (state.display->present_dmabuf(view)) {
                report("compositor: direct scanout %ux%u\n", direct_buffer->width,
                       direct_buffer->height);

                state.direct_active = true;
                state.dirty         = false;
                state.damage_count  = 0;

                if (state.display->busy())
                    state.present_pending = true;
                else
                    deliver_callbacks();

                return;
            }
        }

        if (state.direct_active) {
            state.direct_active = false;
            state.damage_count  = 0;

            damage_add(0, 0, state.canvas_width, state.canvas_height);
        }

        if (state.damage_count == 0)
            damage_add(0, 0, state.canvas_width, state.canvas_height);

        u32* const pixels = state.canvas;

        const u32 words = state.canvas_pitch / 4;

        for (u32 index = 0; index < state.damage_count; ++index) {
            const rect area = state.damage[index];

            for (u32 row = 0; row < area.height; ++row) {
                for (u32 column = 0; column < area.width; ++column) {
                    pixels[static_cast<usz>(area.y + row) * words + area.x + column] =
                        0x00202020;
                }
            }

            for (u32 z = 0; z < state.next_z; ++z) {
                for (client& peer : state.clients) {
                    for (surface& item : peer.surfaces) {
                        if (!item.mapped || item.z != z)
                            continue;

                        draw_surface(item, item.x, item.y, area);
                    }
                }
            }

            if (state.cursor != nullptr)
                draw_surface(*state.cursor, static_cast<i32>(state.pointer_x),
                             static_cast<i32>(state.pointer_y), area);
        }

        platform::frame_view frame{reinterpret_cast<const u8*>(state.canvas),
                                   state.canvas_width, state.canvas_height,
                                   state.canvas_pitch, state.display->mode().format};

        if (!state.display->present(frame))
            return;

        report("compositor: presented %ux%u\n", state.canvas_width, state.canvas_height);

        state.dirty        = false;
        state.damage_count = 0;

        if (state.display->busy())
            state.present_pending = true;
        else
            deliver_callbacks();
    }

    client* owner_of_surface(surface* target) {
        for (client& peer : state.clients) {
            for (surface& item : peer.surfaces) {
                if (&item == target)
                    return &peer;
            }
        }

        return nullptr;
    }

    client* pointer_owner_client() {
        for (client& peer : state.clients) {
            for (pointer& entry : peer.pointers) {
                if (entry.focus != 0)
                    return &peer;
            }
        }

        return nullptr;
    }

    void refresh_attached_positions(client& peer, surface& parent) {
        for (subsurface& entry : peer.subsurfaces) {
            if (entry.id == 0 || entry.parent != &parent || entry.child == nullptr)
                continue;

            entry.child->x = parent.x + entry.x;
            entry.child->y = parent.y + entry.y;

            refresh_attached_positions(peer, *entry.child);
        }

        for (xdg_surface& role : peer.xdg_surfaces) {
            if (role.id == 0 || !role.popup || role.popup_parent != &parent ||
                role.window == nullptr)
                continue;

            i32 geometry_x = 0;
            i32 geometry_y = 0;

            if (parent.role != nullptr) {
                geometry_x = parent.role->window_x;
                geometry_y = parent.role->window_y;
            }

            role.window->x = parent.x + geometry_x + role.popup_x;
            role.window->y = parent.y + geometry_y + role.popup_y;

            refresh_attached_positions(peer, *role.window);
        }
    }

    void dismiss_popup(client& peer, xdg_surface& role) {
        if (role.popup_id != 0)
            send_popup_done(peer, role.popup_id);

        if (role.window != nullptr && role.window->mapped) {
            damage_surface(*role.window);

            role.window->mapped = false;
        }

        if (state.popup_grab == &role) {
            state.popup_grab       = nullptr;
            state.popup_grab_owner = nullptr;
        }

        update_pointer_focus();
    }

    void deliver_input() {
        if (state.input == nullptr)
            return;

        platform::input_event event{};

        while (state.input->next(event)) {
            if (event.kind == platform::input_kind::key) {
                state.key_modifiers = event.key.modifiers;

                if (state.popup_grab != nullptr && state.popup_grab_owner != nullptr &&
                    event.key.pressed && event.key.key == 48)
                    dismiss_popup(*state.popup_grab_owner, *state.popup_grab);

                if (state.focused != nullptr) {
                    for (keyboard& entry : state.focused->keyboards) {
                        send_keyboard_key(*state.focused, entry, event.key.key,
                                          event.key.pressed, event.key.modifiers);
                    }
                }

                continue;
            }

            damage_cursor();

            const long x = static_cast<long>(state.pointer_x) + event.pointer.dx;
            const long y = static_cast<long>(state.pointer_y) + event.pointer.dy;

            state.pointer_x = static_cast<u32>(
                x < 0                                        ? 0
                : x >= static_cast<long>(state.canvas_width) ? state.canvas_width - 1
                                                             : x);
            state.pointer_y = static_cast<u32>(
                y < 0                                         ? 0
                : y >= static_cast<long>(state.canvas_height) ? state.canvas_height - 1
                                                              : y);

            damage_cursor();

            if (state.grabbed != nullptr) {
                damage_surface(*state.grabbed);

                if (!state.resizing) {
                    const long new_x = static_cast<long>(state.pointer_x) - state.grab_dx;
                    const long new_y = static_cast<long>(state.pointer_y) - state.grab_dy;

                    state.grabbed->x = static_cast<i32>(new_x < 0 ? 0 : new_x);
                    state.grabbed->y = static_cast<i32>(new_y < 0 ? 0 : new_y);

                    client* move_owner = owner_of_surface(state.grabbed);
                    if (move_owner != nullptr) {
                        refresh_attached_positions(*move_owner, *state.grabbed);
                        update_popup_constraints(*move_owner, *state.grabbed);
                    }

                    damage_add(0, 0, state.canvas_width, state.canvas_height);

                    report("compositor: moved to %d,%d\n", state.grabbed->x,
                           state.grabbed->y);
                }
                else {
                    const long delta_x =
                        static_cast<long>(state.pointer_x) - state.resize_start_x;
                    const long delta_y =
                        static_cast<long>(state.pointer_y) - state.resize_start_y;

                    long width  = state.resize_start_width;
                    long height = state.resize_start_height;
                    long x      = state.resize_start_x;
                    long y      = state.resize_start_y;

                    if ((state.resize_edges & 8) != 0)
                        width += delta_x;

                    if ((state.resize_edges & 4) != 0) {
                        width -= delta_x;
                        x += delta_x;
                    }

                    if ((state.resize_edges & 2) != 0)
                        height += delta_y;

                    if ((state.resize_edges & 1) != 0) {
                        height -= delta_y;
                        y += delta_y;
                    }

                    if (width < 16)
                        width = 16;

                    if (height < 16)
                        height = 16;

                    xdg_surface* resize_role =
                        state.grabbed->role != nullptr &&
                                state.grabbed->role->toplevel_id != 0
                            ? state.grabbed->role
                            : nullptr;
                    if (resize_role != nullptr) {
                        if (resize_role->min_width > 0 &&
                            width < static_cast<long>(resize_role->min_width))
                            width = resize_role->min_width;

                        if (resize_role->min_height > 0 &&
                            height < static_cast<long>(resize_role->min_height))
                            height = resize_role->min_height;

                        if (resize_role->max_width > 0 &&
                            (resize_role->min_width == 0 ||
                             resize_role->min_width <= resize_role->max_width) &&
                            width > static_cast<long>(resize_role->max_width))
                            width = resize_role->max_width;

                        if (resize_role->max_height > 0 &&
                            (resize_role->min_height == 0 ||
                             resize_role->min_height <= resize_role->max_height) &&
                            height > static_cast<long>(resize_role->max_height))
                            height = resize_role->max_height;
                    }

                    state.grabbed->x              = static_cast<i32>(x < 0 ? 0 : x);
                    state.grabbed->y              = static_cast<i32>(y < 0 ? 0 : y);
                    state.grabbed->visible_width  = static_cast<u32>(width);
                    state.grabbed->visible_height = static_cast<u32>(height);

                    if (resize_role != nullptr) {
                        client* owner = owner_of_surface(state.grabbed);
                        if (owner != nullptr) {
                            send_xdg_configure(*owner, *resize_role,
                                               static_cast<i32>(width),
                                               static_cast<i32>(height));
                            refresh_attached_positions(*owner, *state.grabbed);
                            update_popup_constraints(*owner, *state.grabbed);
                        }
                    }

                    damage_add(0, 0, state.canvas_width, state.canvas_height);

                    report("compositor: resized to %ldx%ld\n", width, height);
                }

                damage_surface(*state.grabbed);
            }

            update_pointer_focus();

            client* owner = pointer_owner_client();
            if (owner != nullptr) {
                for (pointer& entry : owner->pointers) {
                    if (entry.focus != 0)
                        send_pointer_motion(*owner, entry);
                }
            }

            constexpr u32 button_codes[5] = {0x110, 0x111, 0x112, 0x113, 0x114};
            const u32     changed         = state.pointer_buttons ^ event.pointer.buttons;

            if (changed != 0 && event.pointer.buttons != 0) {
                client*  hit_owner = nullptr;
                surface* hit =
                    top_surface_at(state.pointer_x, state.pointer_y, &hit_owner);

                bool outside_popup = hit == nullptr;

                if (state.popup_grab != nullptr && state.popup_grab_owner != nullptr) {
                    xdg_surface* grabbed = state.popup_grab;

                    for (surface* item = hit; item != nullptr;) {
                        if (item == grabbed->window) {
                            outside_popup = false;

                            break;
                        }

                        outside_popup = true;
                        item = item->sub != nullptr ? item->sub->parent : nullptr;
                    }

                    if (outside_popup)
                        dismiss_popup(*state.popup_grab_owner, *grabbed);
                }

                if (hit != nullptr && !outside_popup)
                    focus_surface(*hit_owner, *hit);
            }

            owner = pointer_owner_client();

            for (u32 index = 0; index < 5; ++index) {
                if ((changed & (1u << index)) == 0)
                    continue;

                if (owner != nullptr) {
                    for (pointer& entry : owner->pointers) {
                        if (entry.focus == 0)
                            continue;

                        send_pointer_button(*owner, entry, button_codes[index],
                                            (event.pointer.buttons >> index) & 1);
                    }
                }

                state.pointer_buttons ^= 1u << index;
            }

            if (state.grabbed != nullptr && event.pointer.buttons == 0) {
                state.grabbed  = nullptr;
                state.resizing = false;
            }

            if (event.pointer.wheel != 0 && owner != nullptr) {
                for (pointer& entry : owner->pointers) {
                    if (entry.focus == 0)
                        continue;

                    send_pointer_axis(*owner, entry, event.pointer.wheel * 10 * 256);
                }
            }
        }
    }

    void handle_display(client& peer, u32 opcode, wl::reader& arguments) {
        if (opcode == 0) {
            const u32 id = arguments.get_u32();

            if (create_object(peer, id, object_callback, nullptr) != nullptr)
                finish_callback(peer, id, ++state.serial);

            return;
        }

        if (opcode == 1) {
            const u32 id = arguments.get_u32();

            if (create_object(peer, id, object_registry, nullptr) != nullptr) {
                send_global(peer, id, global_compositor, "wl_compositor", 4);
                send_global(peer, id, global_shm, "wl_shm", 1);
                send_global(peer, id, global_seat, "wl_seat", 4);
                send_global(peer, id, global_xdg, "xdg_wm_base", 5);
                send_global(peer, id, global_subcompositor, "wl_subcompositor", 1);
                send_global(peer, id, global_dmabuf, "zwp_linux_dmabuf_v1", 3);
                send_global(peer, id, global_tearing, "wp_tearing_control_manager_v1", 1);
                send_global(peer, id, global_output, "wl_output", 1);
                send_global(peer, id, global_fifo, "wp_fifo_manager_v1", 1);
                send_global(peer, id, global_commit_timing, "wp_commit_timing_manager_v1",
                            1);
                send_global(peer, id, global_viewporter, "wp_viewporter", 1);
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

                entry.id      = id;
                entry.version = version > 4 ? 4 : version;

                if (create_object(peer, id, object_seat, &entry) != nullptr) {
                    send_seat_capabilities(peer, id);

                    if (entry.version >= 2)
                        send_seat_name(peer, id);
                }

                break;
            }
        }
        else if (name == global_xdg && strcmp(interface, "xdg_wm_base") == 0) {
            for (xdg_base& entry : peer.xdg_bases) {
                if (entry.id != 0)
                    continue;

                entry.id      = id;
                entry.version = version > 5 ? 5 : version;

                if (create_object(peer, id, object_xdg_base, &entry) == nullptr) {
                    entry = xdg_base{};

                    return;
                }

                break;
            }
        }
        else if (name == global_subcompositor &&
                 strcmp(interface, "wl_subcompositor") == 0) {
            create_object(peer, id, object_subcompositor, nullptr);
        }
        else if (name == global_dmabuf && strcmp(interface, "zwp_linux_dmabuf_v1") == 0) {
            if (create_object(peer, id, object_dmabuf, nullptr) != nullptr)
                send_dmabuf_formats(peer, id);
        }
        else if (name == global_tearing &&
                 strcmp(interface, "wp_tearing_control_manager_v1") == 0) {
            create_object(peer, id, object_tearing_manager, nullptr);
        }
        else if (name == global_output && strcmp(interface, "wl_output") == 0) {
            if (create_object(peer, id, object_output, nullptr) != nullptr)
                send_output_info(peer, id);
        }
        else if (name == global_fifo && strcmp(interface, "wp_fifo_manager_v1") == 0) {
            create_object(peer, id, object_fifo_manager, nullptr);
        }
        else if (name == global_commit_timing &&
                 strcmp(interface, "wp_commit_timing_manager_v1") == 0) {
            create_object(peer, id, object_commit_timing_manager, nullptr);
        }
        else if (name == global_viewporter && strcmp(interface, "wp_viewporter") == 0) {
            create_object(peer, id, object_viewporter, nullptr);
        }
    }

    void handle_compositor(client& peer, u32 opcode, wl::reader& arguments,
                           object& entry) {
        if (opcode == 2) {
            destroy_object(peer, entry.id);

            return;
        }

        const u32 id = arguments.get_u32();

        if (opcode == 0) {
            for (surface& entry : peer.surfaces) {
                if (entry.used)
                    continue;

                if (create_object(peer, id, object_surface, &entry)) {
                    entry      = surface{};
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

        const u32 id   = arguments.get_u32();
        const u32 size = arguments.get_u32();

        if (peer.pending_fd_count == 0 || size == 0) {
            report("compositor: shm pool without a descriptor\n");

            return;
        }

        const int fd = peer.pending_fds[0];

        for (u32 index = 1; index < peer.pending_fd_count; ++index) {
            peer.pending_fds[index - 1] = peer.pending_fds[index];
        }

        --peer.pending_fd_count;

        void* mapping = platform::map_shared(fd, size);
        if (mapping == nullptr) {
            report("compositor: shm mmap failed\n");
            platform::close_fd(fd);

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

        platform::unmap_shared(mapping, size);
        platform::close_fd(fd);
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

    void release_buffer(buffer& target) {
        if (target.owner == nullptr && target.mapping != nullptr) {
            platform::unmap_shared(target.mapping, target.mapping_size);

            if (target.fd >= 0)
                platform::close_fd(target.fd);
        }

        target = buffer{};
    }

    void reset_dmabuf_params(dmabuf_params& target) {
        if (target.fd >= 0)
            platform::close_fd(target.fd);

        target    = dmabuf_params{};
        target.fd = -1;
    }

    u32 take_pending_fd(client& peer) {
        if (peer.pending_fd_count == 0)
            return static_cast<u32>(-1);

        const int fd = peer.pending_fds[0];

        for (u32 index = 1; index < peer.pending_fd_count; ++index) {
            peer.pending_fds[index - 1] = peer.pending_fds[index];
        }

        --peer.pending_fd_count;

        return static_cast<u32>(fd);
    }

    void handle_dmabuf(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        if (opcode == 0) {
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode != 1)
            return;

        const u32 id = arguments.get_u32();

        for (dmabuf_params& slot : peer.dmabufs) {
            if (slot.id != 0)
                continue;

            slot    = dmabuf_params{};
            slot.id = id;
            slot.fd = -1;

            if (create_object(peer, id, object_dmabuf_params, &slot) != nullptr)
                return;

            slot.id = 0;
            slot.fd = -1;

            return;
        }
    }

    void handle_dmabuf_params(client& peer, u32 opcode, wl::reader& arguments,
                              object& entry) {
        dmabuf_params& target = *static_cast<dmabuf_params*>(entry.data);

        if (opcode == 0) {
            destroy_object(peer, entry.id);
            reset_dmabuf_params(target);

            return;
        }

        if (opcode == 1) {
            const u32 plane_index = arguments.get_u32();
            const u32 offset      = arguments.get_u32();
            const u32 stride      = arguments.get_u32();
            const u32 modifier_hi = arguments.get_u32();
            const u32 modifier_lo = arguments.get_u32();

            if (peer.pending_fd_count == 0)
                return;

            const u32 fd = take_pending_fd(peer);

            if (target.fd >= 0)
                platform::close_fd(target.fd);

            target.fd = -1;

            if (plane_index != 0) {
                platform::close_fd(static_cast<int>(fd));

                return;
            }

            target.fd       = static_cast<int>(fd);
            target.offset   = offset;
            target.stride   = stride;
            target.modifier = (static_cast<u64>(modifier_hi) << 32) | modifier_lo;

            return;
        }

        if (opcode != 3)
            return;

        const u32 buffer_id = arguments.get_u32();
        const i32 width     = arguments.get_i32();
        const i32 height    = arguments.get_i32();
        const u32 format    = arguments.get_u32();

        arguments.get_u32(); // flags

        const u32 minimum_stride = static_cast<u32>(width) * 4;
        u32       stride         = target.stride;

        if (stride == 0)
            stride = minimum_stride;

        if (target.fd < 0 || width <= 0 || height <= 0 || target.modifier != 0 ||
            stride < minimum_stride ||
            (format != drm_format_xrgb8888 && format != drm_format_argb8888)) {
            report("compositor: dmabuf import rejected\n");
            reset_dmabuf_params(target);

            return;
        }

        const u64 mapping_size =
            static_cast<u64>(target.offset) + static_cast<u64>(stride) * height;

        if (mapping_size == 0 || mapping_size > 0xffffffffull) {
            reset_dmabuf_params(target);

            return;
        }

        void* mapping = platform::map_shared(target.fd, static_cast<u32>(mapping_size));
        if (mapping == nullptr) {
            report("compositor: dmabuf mmap failed\n");
            reset_dmabuf_params(target);

            return;
        }

        for (buffer& slot : peer.buffers) {
            if (slot.owner != nullptr || slot.mapping != nullptr)
                continue;

            slot.id           = buffer_id;
            slot.owner        = nullptr;
            slot.offset       = target.offset;
            slot.width        = static_cast<u32>(width);
            slot.height       = static_cast<u32>(height);
            slot.stride       = stride;
            slot.format       = format;
            slot.mapping      = mapping;
            slot.fd           = target.fd;
            slot.mapping_size = static_cast<u32>(mapping_size);

            if (create_object(peer, buffer_id, object_buffer, &slot) != nullptr) {
                target.fd = -1;

                report("compositor: dmabuf imported %dx%d\n", width, height);

                return;
            }

            slot = buffer{};

            platform::unmap_shared(mapping, static_cast<u32>(mapping_size));
            reset_dmabuf_params(target);

            return;
        }

        platform::unmap_shared(mapping, static_cast<u32>(mapping_size));
        reset_dmabuf_params(target);
    }

    void handle_surface(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        surface& target = *static_cast<surface*>(entry.data);

        if (opcode == 0) {
            if (state.focused == &peer && state.focused_surface == entry.id) {
                state.focused         = nullptr;
                state.focused_surface = 0;

                if (state.input != nullptr)
                    state.input->set_focused(false);
            }

            if (target.current != nullptr)
                send_buffer_release(peer, target.current->id);

            for (u32& callback : target.frame_callbacks) {
                if (callback != 0)
                    destroy_object(peer, callback);

                callback = 0;
            }

            for (subsurface& sub : peer.subsurfaces) {
                if (sub.id != 0 && sub.child == &target)
                    sub.child = nullptr;

                if (sub.id != 0 && sub.parent == &target) {
                    if (sub.child != nullptr) {
                        damage_surface(*sub.child);

                        sub.child->mapped = false;
                        sub.child->sub    = nullptr;
                    }

                    sub.parent = nullptr;
                }
            }

            for (xdg_surface& role : peer.xdg_surfaces) {
                if (role.id == 0 || !role.popup || role.popup_parent != &target)
                    continue;

                if (role.window != nullptr && role.window->mapped) {
                    damage_surface(*role.window);

                    role.window->mapped = false;
                }

                role.popup_parent = nullptr;
            }

            if (state.cursor == &target)
                state.cursor = nullptr;

            if (target.view != nullptr)
                target.view->owner = nullptr;

            damage_surface(target);

            target.mapped = false;

            update_pointer_focus();

            destroy_object(peer, entry.id);

            target = surface{};

            return;
        }

        if (opcode == 1) {
            const u32 buffer_id = arguments.get_u32();

            arguments.get_i32();
            arguments.get_i32();

            if (buffer_id == 0) {
                target.attached       = nullptr;
                target.attached_clear = true;

                return;
            }

            object* entry = find_object(peer, buffer_id);

            if (entry != nullptr && entry->type == object_buffer) {
                target.attached       = static_cast<buffer*>(entry->data);
                target.attached_clear = false;
            }

            return;
        }

        if (opcode == 3) {
            const u32 id = arguments.get_u32();

            for (u32& callback : target.frame_callbacks) {
                if (callback != 0)
                    continue;

                if (create_object(peer, id, object_callback, nullptr) != nullptr)
                    callback = id;

                return;
            }

            return;
        }

        if (opcode == 7) {
            const i32 transform = arguments.get_i32();

            if (transform >= 0 && transform <= 7)
                target.pending_buffer_transform = static_cast<u32>(transform);

            return;
        }

        if (opcode == 8) {
            const i32 scale = arguments.get_i32();
            if (scale > 0)
                target.pending_buffer_scale = static_cast<u32>(scale);

            return;
        }

        if (opcode == 9) {
            arguments.get_i32();
            arguments.get_i32();
            arguments.get_i32();
            arguments.get_i32();

            return;
        }

        if (opcode != 6)
            return;

        if (target.sub != nullptr && surface_effectively_synchronized(target)) {
            target.commit_deferred = true;

            return;
        }

        target.commit_deferred = false;

        apply_surface_commit(peer, target);
    }

    void handle_seat(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        seat& target = *static_cast<seat*>(entry.data);

        if (opcode == 0) {
            const u32 id = arguments.get_u32();

            for (pointer& entry_pointer : peer.pointers) {
                if (entry_pointer.id != 0)
                    continue;

                entry_pointer.id = id;

                if (create_object(peer, id, object_pointer, &entry_pointer) != nullptr)
                    target.pointer_id = id;

                return;
            }

            return;
        }

        if (opcode == 1) {
            const u32 id = arguments.get_u32();

            for (keyboard& entry_keyboard : peer.keyboards) {
                if (entry_keyboard.id != 0)
                    continue;

                entry_keyboard.id      = id;
                entry_keyboard.version = target.version;

                if (create_object(peer, id, object_keyboard, &entry_keyboard) == nullptr)
                    return;

                target.keyboard_id = id;

                // A self-contained XKB keymap; keycodes are the logical key
                // value plus 8, matching wl_keyboard.key.
                const core::keymap map = core::build_keymap();

                const int keymap_fd =
                    platform::create_shared_fd("/waylandd-keymap", map.data, map.length);

                if (keymap_fd >= 0) {
                    wl::writer message;

                    message.begin(id, 0);
                    message.put_u32(1); // XKB_V1
                    message.put_u32(map.length);
                    send_event_with_fd(peer, message, keymap_fd);

                    entry_keyboard.keymap_fd = keymap_fd;
                }

                if (entry_keyboard.version >= 4)
                    send_repeat_info(peer, id);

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

        if (target.keymap_fd > 2)
            platform::close_fd(target.keymap_fd);

        target = keyboard{};
    }

    void handle_pointer(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        pointer& target = *static_cast<pointer*>(entry.data);

        if (opcode == 1) {
            destroy_object(peer, entry.id);

            target = pointer{};

            return;
        }

        if (opcode != 0)
            return;

        arguments.get_u32(); // serial

        const u32 surface_id = arguments.get_u32();

        arguments.get_i32();
        arguments.get_i32();

        surface* cursor = nullptr;

        if (surface_id != 0) {
            object* cursor_entry = find_object(peer, surface_id);

            if (cursor_entry != nullptr && cursor_entry->type == object_surface)
                cursor = static_cast<surface*>(cursor_entry->data);
        }

        damage_cursor();

        if (cursor != nullptr && cursor->mapped) {
            cursor->mapped = false;

            if (state.focused_surface == cursor->id) {
                state.focused         = nullptr;
                state.focused_surface = 0;
            }
        }

        state.cursor = cursor;

        damage_cursor();
    }

    void handle_xdg_base(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        xdg_base* base = static_cast<xdg_base*>(entry.data);

        const u32 base_version = base != nullptr ? base->version : 1;

        if (opcode == 0) {
            if (base != nullptr)
                *base = xdg_base{};

            destroy_object(peer, entry.id);

            return;
        }

        if (opcode == 1) {
            const u32 id = arguments.get_u32();

            for (positioner& target : peer.positioners) {
                if (target.id != 0)
                    continue;

                target    = positioner{};
                target.id = id;

                (void) create_object(peer, id, object_positioner, &target);

                return;
            }

            return;
        }

        if (opcode == 2) {
            const u32 id         = arguments.get_u32();
            const u32 surface_id = arguments.get_u32();

            object* surface_entry = find_object(peer, surface_id);

            if (surface_entry == nullptr || surface_entry->type != object_surface)
                return;

            for (xdg_surface& surface_role : peer.xdg_surfaces) {
                if (surface_role.id != 0)
                    continue;

                surface_role              = xdg_surface{};
                surface_role.id           = id;
                surface_role.version      = base_version;
                surface_role.window       = static_cast<surface*>(surface_entry->data);
                surface_role.window->role = &surface_role;

                (void) create_object(peer, id, object_xdg_surface, &surface_role);

                return;
            }
        }

        if (opcode == 3)
            arguments.get_u32(); // pong serial
    }

    void handle_xdg_surface(client& peer, u32 opcode, wl::reader& arguments,
                            object& entry) {
        xdg_surface& target = *static_cast<xdg_surface*>(entry.data);

        if (opcode == 0) {
            if (state.popup_grab == &target) {
                state.popup_grab       = nullptr;
                state.popup_grab_owner = nullptr;
            }

            destroy_object(peer, entry.id);

            if (target.window != nullptr)
                target.window->role = nullptr;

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

                if (create_object(peer, id, object_xdg_toplevel, &toplevel) == nullptr)
                    return;

                if (target.version >= 5)
                    send_toplevel_capabilities(peer, id);

                send_xdg_configure(peer, target, 0, 0);

                return;
            }

            return;
        }

        if (opcode == 2) {
            const u32 id            = arguments.get_u32();
            const u32 parent_id     = arguments.get_u32();
            const u32 positioner_id = arguments.get_u32();

            object* parent_entry = find_object(peer, parent_id);

            if (parent_entry == nullptr || parent_entry->type != object_xdg_surface)
                return;

            xdg_surface& parent = *static_cast<xdg_surface*>(parent_entry->data);

            if (parent.window == nullptr || target.window == nullptr ||
                target.toplevel_id != 0 || target.popup || target.popup_id != 0)
                return;

            object* positioner_entry = find_object(peer, positioner_id);

            if (positioner_entry == nullptr ||
                positioner_entry->type != object_positioner)
                return;

            const positioner& place = *static_cast<positioner*>(positioner_entry->data);

            if (place.width == 0 || place.height == 0)
                return;

            const i32 geometry_x = parent.window_x;
            const i32 geometry_y = parent.window_y;

            const platform::display_mode mode = state.display->mode();
            const popup_placement        placed =
                place_popup(place, parent.window->x + geometry_x,
                            parent.window->y + geometry_y, mode);

            for (popup& item : peer.popups) {
                if (item.id != 0)
                    continue;

                item.id                = id;
                item.xdg_surface_id    = target.id;
                item.parent_surface_id = parent.window->id;
                item.x                 = placed.x;
                item.y                 = placed.y;
                item.width             = placed.width;
                item.height            = placed.height;
                item.grabbed           = false;

                target.popup_id               = id;
                target.popup                  = true;
                target.popup_parent           = parent.window;
                target.popup_rules            = place;
                target.popup_reactive         = place.reactive;
                target.popup_x                = placed.x;
                target.popup_y                = placed.y;
                target.popup_width            = placed.width;
                target.popup_height           = placed.height;
                target.pending_popup_x        = placed.x;
                target.pending_popup_y        = placed.y;
                target.pending_popup_width    = placed.width;
                target.pending_popup_height   = placed.height;
                target.pending_popup_geometry = true;

                if (create_object(peer, id, object_popup, &item) == nullptr)
                    return;

                send_popup_configure(peer, target);

                return;
            }

            return;
        }

        if (opcode == 3) {
            const i32 x      = arguments.get_i32();
            const i32 y      = arguments.get_i32();
            const i32 width  = arguments.get_i32();
            const i32 height = arguments.get_i32();

            if (width > 0 && height > 0) {
                target.pending_window_x        = x;
                target.pending_window_y        = y;
                target.pending_window_width    = static_cast<u32>(width);
                target.pending_window_height   = static_cast<u32>(height);
                target.pending_window_geometry = true;
            }

            return;
        }

        if (opcode == 4) {
            target.configured = true;

            if (target.popup && target.pending_popup_geometry) {
                target.popup_x                = target.pending_popup_x;
                target.popup_y                = target.pending_popup_y;
                target.popup_width            = target.pending_popup_width;
                target.popup_height           = target.pending_popup_height;
                target.pending_popup_geometry = false;

                if (target.window != nullptr && target.window->mapped &&
                    target.popup_parent != nullptr) {
                    i32 geometry_x = 0;
                    i32 geometry_y = 0;

                    if (target.popup_parent->role != nullptr) {
                        geometry_x = target.popup_parent->role->window_x;
                        geometry_y = target.popup_parent->role->window_y;
                    }

                    damage_surface(*target.window);

                    target.window->x =
                        target.popup_parent->x + geometry_x + target.popup_x;
                    target.window->y =
                        target.popup_parent->y + geometry_y + target.popup_y;

                    refresh_attached_positions(peer, *target.window);
                    damage_surface(*target.window);
                    update_pointer_focus();
                }
            }
        }
    }

    void apply_xdg_toplevel_state(client& peer, xdg_surface& target, bool maximized,
                                  bool fullscreen) {
        if (target.window == nullptr)
            return;

        surface& window = *target.window;

        const bool was_active = target.maximized || target.fullscreen;
        const bool active     = maximized || fullscreen;

        if (!was_active && active) {
            u32 width  = 0;
            u32 height = 0;

            surface_extent(window, width, height);

            // The client may be recreating its swapchain when it requests a
            // state change, so the surface can briefly have no committed
            // buffer.  Fall back to the configured visible extent in that case.
            if (width == 0 || height == 0) {
                width  = window.visible_width;
                height = window.visible_height;
            }

            if (width == 0 || height == 0) {
                width  = target.restore_width;
                height = target.restore_height;
            }

            target.restore_width  = width;
            target.restore_height = height;
        }

        target.maximized  = maximized;
        target.fullscreen = fullscreen;

        damage_surface(window);

        if (active) {
            const platform::display_mode mode = state.display->mode();

            window.visible_width  = mode.width;
            window.visible_height = mode.height;

            send_xdg_configure(peer, target, static_cast<i32>(mode.width),
                               static_cast<i32>(mode.height));
        }
        else {
            window.visible_width  = target.restore_width;
            window.visible_height = target.restore_height;

            send_xdg_configure(peer, target, static_cast<i32>(target.restore_width),
                               static_cast<i32>(target.restore_height));
        }

        damage_surface(window);
    }

    void handle_xdg_toplevel(client& peer, u32 opcode, wl::reader& arguments,
                             object& entry) {
        xdg_toplevel& target = *static_cast<xdg_toplevel*>(entry.data);

        if (opcode == 0) {
            destroy_object(peer, entry.id);

            target = xdg_toplevel{};

            return;
        }

        object* xdg_entry = find_object(peer, target.xdg_surface_id);

        if (xdg_entry == nullptr || xdg_entry->type != object_xdg_surface)
            return;

        xdg_surface& role = *static_cast<xdg_surface*>(xdg_entry->data);

        switch (opcode) {
        case 1:
            arguments.get_u32();

            return;
        case 2:
        case 3:
            (void) arguments.get_string();

            return;
        case 4:
            arguments.get_u32();
            arguments.get_u32();
            arguments.get_i32();
            arguments.get_i32();

            return;
        case 5:
        case 6: {
            arguments.get_u32(); // seat
            arguments.get_u32(); // serial

            surface* window = role.window;

            if (window == nullptr || window->current == nullptr)
                return;

            state.grabbed      = window;
            state.resizing     = opcode == 6;
            state.resize_edges = opcode == 6 ? arguments.get_u32() : 0;
            state.grab_dx      = static_cast<i32>(state.pointer_x - window->x);
            state.grab_dy      = static_cast<i32>(state.pointer_y - window->y);
            state.grab_dx      = static_cast<i32>(state.pointer_x - window->x);
            state.grab_dy      = static_cast<i32>(state.pointer_y - window->y);

            surface_extent(*window, state.resize_start_width, state.resize_start_height);

            state.resize_start_x = state.pointer_x;
            state.resize_start_y = state.pointer_y;

            return;
        }
        case 7: {
            const i32 width  = arguments.get_i32();
            const i32 height = arguments.get_i32();

            if (width >= 0 && height >= 0) {
                role.pending_max_width  = static_cast<u32>(width);
                role.pending_max_height = static_cast<u32>(height);
                role.pending_size_hints = true;
            }

            return;
        }
        case 8: {
            const i32 width  = arguments.get_i32();
            const i32 height = arguments.get_i32();

            if (width >= 0 && height >= 0) {
                role.pending_min_width  = static_cast<u32>(width);
                role.pending_min_height = static_cast<u32>(height);
                role.pending_size_hints = true;
            }

            return;
        }
        case 9:
            apply_xdg_toplevel_state(peer, role, true, role.fullscreen);

            return;
        case 10:
            apply_xdg_toplevel_state(peer, role, false, role.fullscreen);

            return;
        case 11:
            arguments.get_u32(); // output
            apply_xdg_toplevel_state(peer, role, role.maximized, true);

            return;
        case 12:
            apply_xdg_toplevel_state(peer, role, role.maximized, false);

            return;
        case 13:
            return;
        default:
            return;
        }
    }

    void handle_fifo_manager(client& peer, u32 opcode, wl::reader& arguments,
                             object& entry) {
        if (opcode == 0) {
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode != 1)
            return;

        const u32 id         = arguments.get_u32();
        const u32 surface_id = arguments.get_u32();

        if (create_object(peer, id, object_fifo, nullptr) != nullptr)
            report("compositor: fifo surface %u\n", surface_id);
    }

    void handle_fifo(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        (void) arguments;

        if (opcode == 2)
            destroy_object(peer, entry.id);
    }

    void handle_commit_timing_manager(client& peer, u32 opcode, wl::reader& arguments,
                                      object& entry) {
        if (opcode == 0) {
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode != 1)
            return;

        const u32 id = arguments.get_u32();

        arguments.get_u32(); // surface

        (void) create_object(peer, id, object_commit_timer, nullptr);
    }

    void handle_commit_timer(client& peer, u32 opcode, wl::reader& arguments,
                             object& entry) {
        if (opcode == 1) {
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode == 0) {
            arguments.get_u32();
            arguments.get_u32();
            arguments.get_u32();
        }
    }

    void handle_viewporter(client& peer, u32 opcode, wl::reader& arguments,
                           object& entry) {
        if (opcode == 0) {
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode != 1)
            return;

        const u32 id         = arguments.get_u32();
        const u32 surface_id = arguments.get_u32();

        object* surface_entry = find_object(peer, surface_id);

        if (surface_entry == nullptr || surface_entry->type != object_surface)
            return;

        surface& target = *static_cast<surface*>(surface_entry->data);

        if (target.view != nullptr)
            return;

        for (viewport& item : peer.viewports) {
            if (item.id != 0)
                continue;

            item.id                 = id;
            item.owner              = &target;
            target.view             = &item;
            target.pending_viewport = ::core::render::viewport{};

            if (create_object(peer, id, object_viewport, &item) == nullptr) {
                item        = viewport{};
                target.view = nullptr;

                return;
            }

            report("compositor: viewport surface %u\n", surface_id);

            return;
        }
    }

    void handle_viewport(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        viewport& target = *static_cast<viewport*>(entry.data);

        if (opcode == 0) {
            if (target.owner != nullptr && target.owner->view == &target) {
                target.owner->view             = nullptr;
                target.owner->pending_viewport = ::core::render::viewport{};
            }

            destroy_object(peer, entry.id);

            target = viewport{};

            return;
        }

        if (target.owner == nullptr)
            return;

        surface& item = *target.owner;

        if (opcode == 1) {
            const i32 x      = arguments.get_i32();
            const i32 y      = arguments.get_i32();
            const i32 width  = arguments.get_i32();
            const i32 height = arguments.get_i32();

            if (x == -256 && y == -256 && width == -256 && height == -256) {
                item.pending_viewport.source_set = false;

                return;
            }

            if (x >= 0 && y >= 0 && width > 0 && height > 0) {
                item.pending_viewport.source_set    = true;
                item.pending_viewport.source_x      = x;
                item.pending_viewport.source_y      = y;
                item.pending_viewport.source_width  = width;
                item.pending_viewport.source_height = height;
            }

            return;
        }

        if (opcode == 2) {
            const i32 width  = arguments.get_i32();
            const i32 height = arguments.get_i32();

            if (width == -1 && height == -1) {
                item.pending_viewport.destination_set = false;

                return;
            }

            if (width > 0 && height > 0) {
                item.pending_viewport.destination_set    = true;
                item.pending_viewport.destination_width  = static_cast<u32>(width);
                item.pending_viewport.destination_height = static_cast<u32>(height);
            }
        }
    }

    void handle_tearing_manager(client& peer, u32 opcode, wl::reader& arguments,
                                object& entry) {
        if (opcode == 0) {
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode != 1)
            return;

        const u32 id = arguments.get_u32();

        arguments.get_u32(); // surface

        (void) create_object(peer, id, object_tearing, nullptr);
    }

    void handle_tearing(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        if (opcode == 1) {
            destroy_object(peer, entry.id);

            return;
        }

        if (opcode == 0)
            arguments.get_u32(); // presentation hint
    }

    void handle_positioner(client& peer, u32 opcode, wl::reader& arguments,
                           object& entry) {
        positioner& target = *static_cast<positioner*>(entry.data);

        switch (opcode) {
        case 0:
            destroy_object(peer, entry.id);

            target = positioner{};

            return;
        case 1: {
            const i32 width  = arguments.get_i32();
            const i32 height = arguments.get_i32();

            if (width > 0 && height > 0) {
                target.width  = static_cast<u32>(width);
                target.height = static_cast<u32>(height);
            }

            return;
        }
        case 2: {
            const i32 x      = arguments.get_i32();
            const i32 y      = arguments.get_i32();
            const i32 width  = arguments.get_i32();
            const i32 height = arguments.get_i32();

            if (width >= 0 && height >= 0) {
                target.anchor_x      = x;
                target.anchor_y      = y;
                target.anchor_width  = static_cast<u32>(width);
                target.anchor_height = static_cast<u32>(height);
            }

            return;
        }
        case 3: {
            const u32 anchor = arguments.get_u32();
            if (anchor <= 8)
                target.anchor = anchor;

            return;
        }
        case 4: {
            const u32 gravity = arguments.get_u32();
            if (gravity <= 8)
                target.gravity = gravity;

            return;
        }
        case 5:
            target.constraint_adjustment = arguments.get_u32();

            return;
        case 6:
            target.offset_x = arguments.get_i32();
            target.offset_y = arguments.get_i32();

            return;
        case 7:
            target.reactive = true;

            return;
        case 8:
            arguments.get_i32();
            arguments.get_i32();

            return;
        case 9:
            arguments.get_u32();

            return;
        default:
            return;
        }
    }

    void handle_popup(client& peer, u32 opcode, wl::reader& arguments, object& entry) {
        popup& target = *static_cast<popup*>(entry.data);

        if (opcode == 0) {
            object* xdg_entry = find_object(peer, target.xdg_surface_id);

            if (xdg_entry != nullptr && xdg_entry->type == object_xdg_surface) {
                xdg_surface& xdg = *static_cast<xdg_surface*>(xdg_entry->data);

                if (state.popup_grab == &xdg) {
                    state.popup_grab       = nullptr;
                    state.popup_grab_owner = nullptr;
                }

                xdg.popup_id     = 0;
                xdg.popup        = false;
                xdg.popup_parent = nullptr;

                if (xdg.window != nullptr) {
                    if (xdg.window->mapped) {
                        damage_surface(*xdg.window);

                        xdg.window->mapped = false;

                        update_pointer_focus();
                    }
                }
            }

            destroy_object(peer, entry.id);

            target = popup{};

            return;
        }

        if (opcode == 1) {
            arguments.get_u32();
            arguments.get_u32();

            object* xdg_entry = find_object(peer, target.xdg_surface_id);

            if (xdg_entry != nullptr && xdg_entry->type == object_xdg_surface &&
                !target.grabbed) {
                target.grabbed         = true;
                state.popup_grab       = static_cast<xdg_surface*>(xdg_entry->data);
                state.popup_grab_owner = &peer;
            }

            return;
        }

        if (opcode == 2) {
            const u32 positioner_id = arguments.get_u32();
            const u32 token         = arguments.get_u32();

            object* xdg_entry = find_object(peer, target.xdg_surface_id);
            object* pos_entry = find_object(peer, positioner_id);

            if (xdg_entry == nullptr || xdg_entry->type != object_xdg_surface ||
                pos_entry == nullptr || pos_entry->type != object_positioner)
                return;

            xdg_surface& xdg = *static_cast<xdg_surface*>(xdg_entry->data);

            if (!xdg.popup || xdg.popup_id != target.id || xdg.popup_parent == nullptr)
                return;

            const positioner& rules = *static_cast<positioner*>(pos_entry->data);

            if (rules.width == 0 || rules.height == 0)
                return;

            i32 geometry_x = 0;
            i32 geometry_y = 0;

            if (xdg.popup_parent->role != nullptr) {
                geometry_x = xdg.popup_parent->role->window_x;
                geometry_y = xdg.popup_parent->role->window_y;
            }

            const popup_placement placed =
                place_popup(rules, xdg.popup_parent->x + geometry_x,
                            xdg.popup_parent->y + geometry_y, state.display->mode());

            xdg.popup_rules            = rules;
            xdg.popup_reactive         = rules.reactive;
            xdg.pending_popup_x        = placed.x;
            xdg.pending_popup_y        = placed.y;
            xdg.pending_popup_width    = placed.width;
            xdg.pending_popup_height   = placed.height;
            xdg.pending_popup_geometry = true;

            target.x      = placed.x;
            target.y      = placed.y;
            target.width  = placed.width;
            target.height = placed.height;

            wl::writer repositioned;

            repositioned.begin(target.id, 2);
            repositioned.put_u32(token);
            send_event(peer, repositioned);

            send_popup_configure(peer, xdg);
        }
    }

    void handle_subcompositor(client& peer, u32 opcode, wl::reader& arguments) {
        if (opcode != 0)
            return;

        const u32 id         = arguments.get_u32();
        const u32 surface_id = arguments.get_u32();
        const u32 parent_id  = arguments.get_u32();

        object* child_entry  = find_object(peer, surface_id);
        object* parent_entry = find_object(peer, parent_id);

        if (child_entry == nullptr || parent_entry == nullptr ||
            child_entry->type != object_surface || parent_entry->type != object_surface)
            return;

        surface* child  = static_cast<surface*>(child_entry->data);
        surface* parent = static_cast<surface*>(parent_entry->data);

        if (child == parent || child->sub != nullptr || child->role != nullptr)
            return;

        for (surface* ancestor = parent; ancestor != nullptr;
             ancestor = ancestor->sub != nullptr ? ancestor->sub->parent : nullptr) {
            if (ancestor == child)
                return;
        }

        for (subsurface& item : peer.subsurfaces) {
            if (item.id != 0)
                continue;

            item              = subsurface{};
            item.id           = id;
            item.child        = child;
            item.parent       = parent;
            item.synchronized = true;
            child->sub        = &item;

            (void) create_object(peer, id, object_subsurface, &item);

            return;
        }
    }

    void handle_subsurface(client& peer, u32 opcode, wl::reader& arguments,
                           object& entry) {
        subsurface& target = *static_cast<subsurface*>(entry.data);

        if (opcode == 0) {
            if (target.child != nullptr) {
                damage_surface(*target.child);

                target.child->sub             = nullptr;
                target.child->mapped          = false;
                target.child->commit_deferred = false;

                update_pointer_focus();
            }

            destroy_object(peer, entry.id);

            target = subsurface{};

            return;
        }

        if (opcode == 1) {
            target.pending_x        = arguments.get_i32();
            target.pending_y        = arguments.get_i32();
            target.pending_position = true;

            return;
        }

        if (opcode == 2 || opcode == 3) {
            const u32 sibling_id = arguments.get_u32();

            object* sibling_entry = find_object(peer, sibling_id);

            if (sibling_entry == nullptr || sibling_entry->type != object_surface)
                return;

            surface* sibling = static_cast<surface*>(sibling_entry->data);
            surface* parent  = target.parent;

            if (parent == nullptr || sibling == target.child)
                return;

            if (sibling != parent &&
                (sibling->sub == nullptr || sibling->sub->parent != parent))
                return;

            target.pending_sibling = sibling;
            target.pending_place   = opcode == 2 ? 1 : -1;
            target.pending_stack   = true;

            return;
        }

        if (opcode == 4) {
            target.synchronized = true;

            return;
        }

        if (opcode == 5)
            target.synchronized = false;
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
            handle_compositor(peer, header.opcode, arguments, *entry);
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

                for (surface& item : peer.surfaces) {
                    if (item.current == target)
                        item.current = nullptr;

                    if (item.attached == target)
                        item.attached = nullptr;
                }

                destroy_object(peer, header.object);
                release_buffer(*target);
            }

            break;
        case object_dmabuf:
            handle_dmabuf(peer, header.opcode, arguments, *entry);
            break;
        case object_dmabuf_params:
            handle_dmabuf_params(peer, header.opcode, arguments, *entry);
            break;
        case object_tearing_manager:
            handle_tearing_manager(peer, header.opcode, arguments, *entry);
            break;
        case object_tearing:
            handle_tearing(peer, header.opcode, arguments, *entry);
            break;
        case object_output:
            if (header.opcode == 0)
                destroy_object(peer, header.object);

            break;
        case object_fifo_manager:
            handle_fifo_manager(peer, header.opcode, arguments, *entry);
            break;
        case object_fifo:
            handle_fifo(peer, header.opcode, arguments, *entry);
            break;
        case object_commit_timing_manager:
            handle_commit_timing_manager(peer, header.opcode, arguments, *entry);
            break;
        case object_commit_timer:
            handle_commit_timer(peer, header.opcode, arguments, *entry);
            break;
        case object_viewporter:
            handle_viewporter(peer, header.opcode, arguments, *entry);
            break;
        case object_viewport:
            handle_viewport(peer, header.opcode, arguments, *entry);
            break;
        case object_seat:
            handle_seat(peer, header.opcode, arguments, *entry);
            break;
        case object_keyboard:
            handle_keyboard(peer, header.opcode, *entry);
            break;
        case object_pointer:
            handle_pointer(peer, header.opcode, arguments, *entry);
            break;
        case object_subcompositor:
            handle_subcompositor(peer, header.opcode, arguments);
            break;
        case object_subsurface:
            handle_subsurface(peer, header.opcode, arguments, *entry);
            break;
        case object_positioner:
            handle_positioner(peer, header.opcode, arguments, *entry);
            break;
        case object_popup:
            handle_popup(peer, header.opcode, arguments, *entry);
            break;
        case object_xdg_base:
            handle_xdg_base(peer, header.opcode, arguments, *entry);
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

        if (state.focused == &peer) {
            state.focused         = nullptr;
            state.focused_surface = 0;

            if (state.input != nullptr)
                state.input->set_focused(false);
        }

        if (state.popup_grab_owner == &peer) {
            state.popup_grab       = nullptr;
            state.popup_grab_owner = nullptr;
        }

        for (surface& item : peer.surfaces) {
            if (state.cursor == &item)
                state.cursor = nullptr;

            damage_surface(item);
        }

        for (buffer& entry : peer.buffers) {
            release_buffer(entry);
        }

        for (dmabuf_params& entry : peer.dmabufs) {
            if (entry.id != 0)
                reset_dmabuf_params(entry);
        }

        for (pool& entry : peer.pools) {
            if (entry.mapping != nullptr)
                platform::unmap_shared(entry.mapping, entry.size);

            if (entry.fd >= 0)
                platform::close_fd(entry.fd);

            entry = pool{};
        }

        for (u32 index = 0; index < peer.pending_fd_count; ++index) {
            platform::close_fd(peer.pending_fds[index]);
        }

        for (keyboard& entry : peer.keyboards) {
            if (entry.keymap_fd > 2)
                platform::close_fd(entry.keymap_fd);
        }

        platform::close_fd(peer.fd);

        peer    = client{};
        peer.fd = -1;

        if (state.active_clients != 0)
            --state.active_clients;

        if (state.active_clients == 0)
            state.next_z = 0;

        update_pointer_focus();
    }

    bool receive_client(client& peer) {
        const long received =
            platform::receive(peer.fd, peer.input + peer.input_length,
                              sizeof peer.input - peer.input_length, peer.pending_fds,
                              max_fds, peer.pending_fd_count);
        if (received <= 0)
            return false;

        peer.input_length += static_cast<u32>(received);

        u32 consumed = 0;

        while (peer.input_length - consumed >= wl::header_size) {
            const wl::message_header header = wl::header_of(peer.input + consumed);

            if (header.size < wl::header_size ||
                header.size > peer.input_length - consumed)
                break;

            handle_message(peer, header, peer.input + consumed + wl::header_size,
                           header.size - wl::header_size);

            consumed += header.size;

            if (peer.broken)
                return false;
        }

        if (consumed != 0) {
            memmove(peer.input, peer.input + consumed, peer.input_length - consumed);

            peer.input_length -= consumed;
        }

        return true;
    }

    bool accept_client() {
        const int fd = platform::accept_client(state.listen_fd);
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

        platform::close_fd(fd);

        return false;
    }

    int serve(const char* socket_path, platform::output& display,
              platform::input_source& input) {
        state = server_state{};

        state.display = &display;
        state.input   = &input;

        for (client& peer : state.clients) {
            peer.fd = -1;
        }

        state.listen_fd = platform::open_listener(socket_path);

        if (state.listen_fd < 0) {
            report("compositor: socket %s failed\n", socket_path);

            return 1;
        }

        report("compositor: listening on %s\n", socket_path);

        const platform::display_mode mode = display.mode();

        state.canvas_width  = mode.width;
        state.canvas_height = mode.height;
        state.canvas_pitch  = mode.pitch;
        state.canvas =
            static_cast<u32*>(malloc(static_cast<usz>(mode.pitch) * mode.height));

        if (state.canvas == nullptr) {
            platform::close_fd(state.listen_fd);

            return 1;
        }

        for (u32 offset = 0; offset < mode.pitch / 4 * mode.height; ++offset) {
            state.canvas[offset] = 0x00202020;
        }

        bool running = true;

        while (running) {
            platform::poll_item items[3 + max_clients]{};
            client*             owners[max_clients]{};

            u32 count        = 1;
            u32 input_index  = 0;
            u32 output_index = 0;

            items[0].fd = state.listen_fd;

            for (client& peer : state.clients) {
                if (!peer.used)
                    continue;

                owners[count - 1] = &peer;
                items[count].fd   = peer.fd;

                ++count;
            }

            const int input_fd = state.input != nullptr ? state.input->fd() : -1;
            if (input_fd >= 0) {
                input_index     = count;
                items[count].fd = input_fd;

                ++count;
            }

            const int output_fd = state.display != nullptr ? state.display->fd() : -1;
            if (output_fd >= 0) {
                output_index    = count;
                items[count].fd = output_fd;

                ++count;
            }

            const int ready = platform::wait(items, count);
            if (ready < 0)
                break;

            if (items[0].readable)
                (void) accept_client();

            for (u32 index = 1; index < count; ++index) {
                if (index == input_index || index == output_index)
                    continue;

                if (!items[index].readable)
                    continue;

                if (!receive_client(*owners[index - 1]))
                    release_client(*owners[index - 1]);
            }

            if (input_index != 0 && items[input_index].readable)
                deliver_input();

            if (output_index != 0 && items[output_index].readable) {
                state.display->complete();

                if (state.present_pending) {
                    state.present_pending = false;

                    deliver_callbacks();
                }
            }

            // A failed send marks the peer broken instead of tearing it down
            // inside a protocol handler.
            for (client& peer : state.clients) {
                if (peer.used && peer.broken)
                    release_client(peer);
            }

            compose();

            if (state.had_client && state.active_clients == 0)
                running = false;
        }

        for (client& peer : state.clients) {
            release_client(peer);
        }

        platform::close_fd(state.listen_fd);
        free(state.canvas);

        report("compositor: done\n");

        return 0;
    }
} // namespace

namespace core {
    int run(const char* socket_path, platform::output& display,
            platform::input_source& input) {
        return serve(socket_path, display, input);
    }
} // namespace core
