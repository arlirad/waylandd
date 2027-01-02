// Init for the Wayland QEMU smoke test: start the compositor, wait for its
// socket, run the client, and report whether both exited cleanly.

#include <sys/wait.h>

#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void list_dev() {
    DIR* directory = opendir("/dev");
    if (directory == NULL) {
        printf("runner: /dev unavailable\n");

        return;
    }

    printf("runner: /dev:");

    struct dirent* entry;

    while ((entry = readdir(directory)) != NULL) {
        printf(" %s", entry->d_name);
    }

    printf("\n");
    closedir(directory);
}

static char* const environment[] = {
    (char*) "PATH=/bin",
    (char*) "XDG_RUNTIME_DIR=/tmp",
    (char*) "VK_DRIVER_FILES=/etc/vulkan/icd.d/virtio_icd.x86_64.json",
    NULL,
};

static int wait_child(int pid) {
    int status = 0;

    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
        return -1;

    return WEXITSTATUS(status);
}

int main() {
    const char* socket_path = "/tmp/wayland-0";

    if (access("/dev/gfx", F_OK) != 0)
        list_dev();

    unlink(socket_path);

    const int compositor = fork();
    if (compositor == 0) {
#ifdef WAYLAND_INJECT_KEY
        char* arguments[] = {(char*) "waylandd", (char*) "--inject-key",
                             (char*) socket_path, NULL};
#else
        char* arguments[] = {(char*) "waylandd", (char*) socket_path, NULL};
#endif

        execve("/bin/waylandd", arguments, environment);
        _exit(127);
    }

    if (compositor < 0) {
        printf("runner: fork compositor failed\n");

        return 1;
    }

    int ready = 0;

    for (int attempt = 0; attempt < 500; ++attempt) {
        if (access(socket_path, F_OK) == 0) {
            ready = 1;

            break;
        }

        usleep(10000);
    }

    if (!ready) {
        printf("runner: compositor socket timeout\n");
        kill(compositor, SIGTERM);
        (void) wait_child(compositor);

        return 1;
    }

    const int client = fork();
    if (client == 0) {
#if defined(WAYLAND_VKCUBE_CLIENT)
        const char* executable  = "/bin/vkcube";
        char*       arguments[] = {(char*) "vkcube",
                                   (char*) "--wsi",
                                   (char*) "wayland",
                                   (char*) "--c",
                                   (char*) "10",
                                   (char*) "--suppress_popups",
                                   NULL};
#elif defined(WAYLAND_WSI_CLIENT)
        const char* executable = "/bin/wayland-wsi-client";
#if defined(WAYLAND_WSI_DIRECT)
        char* arguments[] = {(char*) "wayland-wsi-client", (char*) socket_path,
                             (char*) "--fullscreen", (char*) "--states-test", NULL};
#elif defined(WAYLAND_WSI_RESIZE)
        char* arguments[] = {(char*) "wayland-wsi-client", (char*) socket_path,
                             (char*) "--resize-test", (char*) "--states-test", NULL};
#else
        char* arguments[] = {(char*) "wayland-wsi-client", (char*) socket_path,
                             (char*) "--states-test", NULL};
#endif
#elif defined(WAYLAND_VULKAN_CLIENT)
        const char* executable = "/bin/wayland-vulkan-client";
        char* arguments[] = {(char*) "wayland-vulkan-client", (char*) socket_path, NULL};
#elif defined(WAYLAND_EXPECT_POINTER)
        const char* executable  = "/bin/wayland-client";
        char*       arguments[] = {(char*) "wayland-client", (char*) socket_path,
                                   (char*) "--expect-key", (char*) "--expect-pointer", NULL};
#else
        const char* executable  = "/bin/wayland-client";
        char*       arguments[] = {(char*) "wayland-client", (char*) socket_path,
                                   (char*) "--expect-key", NULL};
#endif

        execve(executable, arguments, environment);
        _exit(127);
    }

    if (client < 0) {
        printf("runner: fork client failed\n");
        kill(compositor, SIGTERM);
        (void) wait_child(compositor);

        return 1;
    }

    const int client_status     = wait_child(client);
    const int compositor_status = wait_child(compositor);

    if (client_status != 0 || compositor_status != 0) {
        printf("runner: FAIL client=%d compositor=%d\n", client_status,
               compositor_status);

        return 1;
    }

#ifdef WAYLAND_VKCUBE_CLIENT
    printf("VKCUBE_OK\n");
#endif
    printf("WAYLAND_OK\n");

    return 0;
}
