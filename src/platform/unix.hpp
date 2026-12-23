#pragma once

#include <stddef.h>
#include <stdint.h>

// Thin POSIX seam used by the core: the core speaks Wayland messages, never
// raw socket or mmap calls.

namespace platform {
    struct poll_item {
        int  fd;
        bool readable;
    };

    /// Create, bind and listen on an AF_UNIX stream socket.
    int open_listener(const char* path);

    /// Accept one pending connection, or -1.
    int accept_client(int listener);

    /// Receive bytes plus any SCM_RIGHTS descriptors into `fds`.
    /// Returns the byte count, 0 on close, or -1.
    long receive(int fd, void* data, size_t size, int* fds, uint32_t capacity,
                 uint32_t& fd_count);

    bool send_bytes(int fd, const void* data, size_t size);

    bool send_bytes_with_fd(int fd, const void* data, size_t size, int passed_fd);

    /// Wait for one of the items; returns the ready count or -1.
    int wait(poll_item* items, uint32_t count);

    void* map_shared(int fd, uint32_t size);
    void  unmap_shared(void* address, uint32_t size);

    void close_fd(int fd);

    /// Read-only descriptor for /dev/null (placeholder fd arguments).
    int open_null();

    /// Create a shared-memory file holding `data` and return its descriptor
    /// (or -1).  The caller owns and closes it.
    int create_shared_fd(const char* name, const void* data, uint32_t size);
} // namespace platform
