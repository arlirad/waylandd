#include "core/keymap.hpp"

#include <string.h>

namespace core {
    namespace {
        // Indexed by astia::input::key's value.  Keep this table in the same
        // order as kernel/include/astia/input/key.hpp; entry 0 is `none`.
        struct entry {
            const char* base;
            const char* shifted;
            bool        alphabetic;
        };

        constexpr entry keys[] = {
            {nullptr, nullptr, false},      // none
            {"a", "A", true},               // a
            {"b", "B", true},               //
            {"c", "C", true},               //
            {"d", "D", true},               //
            {"e", "E", true},               //
            {"f", "F", true},               //
            {"g", "G", true},               //
            {"h", "H", true},               //
            {"i", "I", true},               //
            {"j", "J", true},               //
            {"k", "K", true},               //
            {"l", "L", true},               //
            {"m", "M", true},               //
            {"n", "N", true},               //
            {"o", "O", true},               //
            {"p", "P", true},               //
            {"q", "Q", true},               //
            {"r", "R", true},               //
            {"s", "S", true},               //
            {"t", "T", true},               //
            {"u", "U", true},               //
            {"v", "V", true},               //
            {"w", "W", true},               //
            {"x", "X", true},               //
            {"y", "Y", true},               //
            {"z", "Z", true},               //
            {"0", "parenright", false},     // digit_0
            {"1", "exclam", false},         //
            {"2", "at", false},             //
            {"3", "numbersign", false},     //
            {"4", "dollar", false},         //
            {"5", "percent", false},        //
            {"6", "asciicircum", false},    //
            {"7", "ampersand", false},      //
            {"8", "asterisk", false},       //
            {"9", "parenleft", false},      //
            {"grave", "asciitilde", false}, // backtick
            {"minus", "underscore", false}, //
            {"equal", "plus", false},       //
            {"bracketleft", "braceleft", false},
            {"bracketright", "braceright", false},
            {"backslash", "bar", false},
            {"semicolon", "colon", false},
            {"apostrophe", "quotedbl", false},
            {"comma", "less", false},
            {"period", "greater", false},
            {"slash", "question", false},
            {"Escape", nullptr, false},
            {"BackSpace", nullptr, false},
            {"Tab", nullptr, false},
            {"Return", nullptr, false},
            {"space", nullptr, false},
            {"Shift_L", nullptr, false},
            {"Shift_R", nullptr, false},
            {"Control_L", nullptr, false},
            {"Control_R", nullptr, false},
            {"Alt_L", nullptr, false},
            {"Alt_R", nullptr, false},
            {"Super_L", nullptr, false},
            {"Super_R", nullptr, false},
            {"Caps_Lock", nullptr, false},
            {"Num_Lock", nullptr, false},
            {"Scroll_Lock", nullptr, false},
            {"Insert", nullptr, false},
            {"Delete", nullptr, false},
            {"Home", nullptr, false},
            {"End", nullptr, false},
            {"Prior", nullptr, false},
            {"Next", nullptr, false},
            {"Up", nullptr, false},
            {"Down", nullptr, false},
            {"Left", nullptr, false},
            {"Right", nullptr, false},
            {"F1", nullptr, false},
            {"F2", nullptr, false},
            {"F3", nullptr, false},
            {"F4", nullptr, false},
            {"F5", nullptr, false},
            {"F6", nullptr, false},
            {"F7", nullptr, false},
            {"F8", nullptr, false},
            {"F9", nullptr, false},
            {"F10", nullptr, false},
            {"F11", nullptr, false},
            {"F12", nullptr, false},
            {"KP_0", nullptr, false},
            {"KP_1", nullptr, false},
            {"KP_2", nullptr, false},
            {"KP_3", nullptr, false},
            {"KP_4", nullptr, false},
            {"KP_5", nullptr, false},
            {"KP_6", nullptr, false},
            {"KP_7", nullptr, false},
            {"KP_8", nullptr, false},
            {"KP_9", nullptr, false},
            {"KP_Decimal", nullptr, false},
            {"KP_Divide", nullptr, false},
            {"KP_Multiply", nullptr, false},
            {"KP_Subtract", nullptr, false},
            {"KP_Add", nullptr, false},
            {"KP_Enter", nullptr, false},
            {"Menu", nullptr, false},
            {"Print", nullptr, false},
            {"Pause", nullptr, false},
        };

        constexpr uint32_t key_count = sizeof keys / sizeof keys[0];

        void append_text(keymap& map, const char* text) {
            const uint32_t length = static_cast<uint32_t>(strlen(text));

            if (map.length + length >= sizeof map.data)
                return;

            memcpy(map.data + map.length, text, length);

            map.length += length;
        }

        void append_number(keymap& map, uint32_t value) {
            char digits[10];

            uint32_t count = 0;

            do {
                digits[count++] = static_cast<char>('0' + value % 10);
                value /= 10;
            } while (value != 0);

            while (count != 0) {
                const char digit   = digits[--count];
                const char text[2] = {digit, '\0'};

                append_text(map, text);
            }
        }
    } // namespace

    keymap build_keymap() {
        keymap map{};

        append_text(map, "xkb_keymap {\n");

        append_text(map, " xkb_keycodes \"astia\" {\n");
        append_text(map, "  minimum = 8;\n  maximum = 255;\n");

        for (uint32_t index = 1; index < key_count; ++index) {
            if (keys[index].base == nullptr)
                continue;

            append_text(map, "  <K");
            append_number(map, index);
            append_text(map, "> = ");
            append_number(map, index + 8);
            append_text(map, ";\n");
        }

        append_text(map, " };\n");

        append_text(map, " xkb_types \"astia\" {\n");
        append_text(map, "  type \"TWO_LEVEL\" {\n"
                         "   modifiers = Shift;\n"
                         "   map[Shift] = Level2;\n"
                         "  };\n"
                         "  type \"ALPHABETIC\" {\n"
                         "   modifiers = Shift+Lock;\n"
                         "   map[Shift] = Level2;\n"
                         "   map[Lock] = Level2;\n"
                         "  };\n");
        append_text(map, " };\n");

        append_text(map, " xkb_compatibility \"astia\" { };\n");

        append_text(map, " xkb_symbols \"astia\" {\n");

        for (uint32_t index = 1; index < key_count; ++index) {
            const entry& key = keys[index];

            if (key.base == nullptr)
                continue;

            append_text(map, "  key <K");
            append_number(map, index);
            append_text(map, "> { ");

            if (key.shifted != nullptr)
                append_text(map, key.alphabetic ? "type[Group1]=\"ALPHABETIC\", "
                                                : "type[Group1]=\"TWO_LEVEL\", ");

            append_text(map, "[ ");
            append_text(map, key.base);

            if (key.shifted != nullptr) {
                append_text(map, ", ");
                append_text(map, key.shifted);
            }

            append_text(map, " ] };\n");
        }

        append_text(map, " };\n};\n");

        return map;
    }
} // namespace core
