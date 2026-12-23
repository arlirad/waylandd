#include "platform/unix.hpp"

// clang-format off
// <sys/socket.h> pulls the Astia syscall ABI, whose PROT_*/MS_* enumerators
// collide with the macros in <sys/mman.h>; keep socket before mman.
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
// clang-format on

namespace platform {
    int open_listener(const char* path) {
        struct sockaddr_un address {};

        address.sun_family = AF_UNIX;

        strncpy(address.sun_path, path, sizeof address.sun_path - 1);

        unlink(path);

        const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0)
            return -1;

        if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) < 0 ||
            listen(fd, 4) < 0) {
            close(fd);

            return -1;
        }

        return fd;
    }

    int accept_client(int listener) {
        return accept(listener, nullptr, nullptr);
    }

    long receive(int fd, void* data, size_t size, int* fds, uint32_t capacity,
                 uint32_t& fd_count) {
        uint8_t control[CMSG_SPACE(sizeof(int) * 8)] = {};

        struct iovec vector {
            data, size
        };

        struct msghdr message {};

        message.msg_iov        = &vector;
        message.msg_iovlen     = 1;
        message.msg_control    = control;
        message.msg_controllen = sizeof control;

        const long received = recvmsg(fd, &message, 0);

        if (received <= 0)
            return received;

        for (struct cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr;
             header                 = CMSG_NXTHDR(&message, header)) {
            if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS)
                continue;

            const uint32_t count =
                static_cast<uint32_t>((header->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            int* descriptors = reinterpret_cast<int*>(CMSG_DATA(header));

            for (uint32_t index = 0; index < count && fd_count < capacity; ++index) {
                fds[fd_count++] = descriptors[index];
            }
        }

        return received;
    }

    bool send_bytes(int fd, const void* data, size_t size) {
        const uint8_t* bytes = static_cast<const uint8_t*>(data);

        while (size != 0) {
            const long written = send(fd, bytes, size, 0);
            if (written <= 0) {
                if (written < 0 && errno == EINTR)
                    continue;

                return false;
            }

            bytes += written;
            size -= static_cast<size_t>(written);
        }

        return true;
    }

    bool send_bytes_with_fd(int fd, const void* data, size_t size, int passed_fd) {
        struct iovec vector {
            const_cast<void*>(data), size
        };

        struct msghdr message {};

        char control[CMSG_SPACE(sizeof(int))] = {};

        message.msg_iov        = &vector;
        message.msg_iovlen     = 1;
        message.msg_control    = control;
        message.msg_controllen = sizeof control;

        struct cmsghdr* cmsg = CMSG_FIRSTHDR(&message);

        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type  = SCM_RIGHTS;
        cmsg->cmsg_len   = CMSG_LEN(sizeof(int));

        memcpy(CMSG_DATA(cmsg), &passed_fd, sizeof passed_fd);

        return sendmsg(fd, &message, 0) == static_cast<long>(size);
    }

    int wait(poll_item* items, uint32_t count) {
        struct pollfd descriptors[16] = {};

        if (count > 16)
            count = 16;

        for (uint32_t index = 0; index < count; ++index) {
            descriptors[index] = pollfd{items[index].fd, POLLIN, 0};
        }

        const int ready = poll(descriptors, count, -1);
        if (ready <= 0)
            return ready;

        for (uint32_t index = 0; index < count; ++index) {
            items[index].readable =
                (descriptors[index].revents & (POLLIN | POLLHUP | POLLERR)) != 0;
        }

        return ready;
    }

    void* map_shared(int fd, uint32_t size) {
        void* address = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);

        return address == MAP_FAILED ? nullptr : address;
    }

    void unmap_shared(void* address, uint32_t size) {
        munmap(address, size);
    }

    void close_fd(int fd) {
        close(fd);
    }

    int open_null() {
        return open("/dev/null", O_RDONLY);
    }

    int create_shared_fd(const char* name, const void* data, uint32_t size) {
        const int fd = shm_open(name, O_CREAT | O_RDWR, 0600);
        if (fd < 0)
            return -1;

        if (ftruncate(fd, size) != 0) {
            close(fd);

            return -1;
        }

        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        uint32_t       left  = size;

        while (left != 0) {
            const long written = write(fd, bytes, left);
            if (written <= 0) {
                close(fd);

                return -1;
            }

            bytes += written;
            left -= static_cast<uint32_t>(written);
        }

        return fd;
    }
} // namespace platform
