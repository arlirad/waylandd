#include "core/keymap.hpp"

#include <stdio.h>
#include <string.h>

int main() {
    const core::keymap map = core::build_keymap();

    if (map.length == 0 || map.length >= sizeof map.data)
        return 1;

    if (strstr(map.data, "<K1> = 9;") == nullptr)
        return 2;

    if (strstr(map.data, "key <K1>") == nullptr)
        return 3;

    if (strstr(map.data, "type[Group1]=\"ALPHABETIC\"") == nullptr)
        return 4;

    fwrite(map.data, 1, map.length, stdout);

    return 0;
}
