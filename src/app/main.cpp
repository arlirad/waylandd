#include "backends/input/fake_input.hpp"
#include "core/display.hpp"

#ifdef WAYLAND_HOST_TEST
#include "backends/output/headless_output.hpp"
#else
#include "backends/input/astia_input.hpp"
#include "backends/output/gfx_output.hpp"
#endif

#include <signal.h>
#include <string.h>

#ifdef WAYLAND_CROSS
// A freestanding C++ main is not special, so crt0 needs the C name.
extern "C" int main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    const char* path = "/tmp/wayland-0";

    bool inject         = false;
    bool inject_pointer = false;

    // A client may close its socket between two events we already queued.
    signal(SIGPIPE, SIG_IGN);

    for (int index = 1; index < argc; ++index) {
        if (strcmp(argv[index], "--inject-key") == 0)
            inject = true;
        else if (strcmp(argv[index], "--inject-pointer") == 0)
            inject_pointer = true;
        else
            path = argv[index];
    }

#ifdef WAYLAND_HOST_TEST
    backend::headless_output output;
#else
    backend::gfx_output output;
#endif
    backend::fake_input     fake(inject, inject_pointer);
    platform::input_source* input = &fake;

#ifndef WAYLAND_HOST_TEST
    backend::astia_input real;

    // The smoke hooks are explicit: with a real event device present, normal
    // operation reads it, while --inject-key/--inject-pointer keep the
    // deterministic test.
    if (!inject && !inject_pointer && real.open())
        input = &real;
#endif

    platform::display_mode mode{};

    if (!output.start(mode)) {
        output.stop();

        return 1;
    }

    const int result = core::run(path, output, *input);

    output.stop();

    return result;
}
