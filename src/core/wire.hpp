#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Minimal Wayland wire format: a message is an object id and a size/opcode
// word, followed by word-aligned arguments.  Strings and arrays carry their
// length (including the string terminator) and pad to a 32-bit boundary.

namespace wl {
    using u8  = uint8_t;
    using u16 = uint16_t;
    using u32 = uint32_t;
    using i32 = int32_t;
    using u64 = uint64_t;
    using usz = size_t;

    inline constexpr usz header_size = 8;

    inline constexpr u32 align(usz value) {
        return static_cast<u32>((value + 3) & ~static_cast<usz>(3));
    }

    /// Bounds-checked reader over one received message.
    class reader {
        public:
        reader(const u8* data, usz size) : _data(data), _size(size) {}

        u32 get_u32() {
            if (_offset + 4 > _size) {
                _ok = false;

                return 0;
            }

            u32 value = 0;

            memcpy(&value, _data + _offset, 4);

            _offset += 4;

            return value;
        }

        i32 get_i32() {
            return static_cast<i32>(get_u32());
        }

        /// Protocol strings are NUL-terminated; the returned pointer stays
        /// valid for the lifetime of the received message.
        const char* get_string() {
            const u32 length = get_u32();

            if (!_ok || length == 0 || _offset + length > _size) {
                _ok = false;

                return "";
            }

            const char* text = reinterpret_cast<const char*>(_data + _offset);

            if (text[length - 1] != '\0') {
                _ok = false;

                return "";
            }

            _offset += align(length);

            return text;
        }

        bool ok() const {
            return _ok && _offset <= _size;
        }

        private:
        const u8* _data;
        usz       _size;
        usz       _offset = 0;
        bool      _ok     = true;
    };

    /// Fixed-capacity writer for one outgoing event.  Wayland messages are
    /// small; 1024 bytes covers a registry global and the shm format list.
    class writer {
        public:
        void begin(u32 object, u32 opcode) {
            _object = object;
            _opcode = opcode;
            _size   = header_size;
        }

        void put_u32(u32 value) {
            if (_size + 4 > sizeof _data)
                return;

            memcpy(_data + _size, &value, 4);

            _size += 4;
        }

        void put_i32(i32 value) {
            put_u32(static_cast<u32>(value));
        }

        void put_string(const char* text) {
            const u32 length = static_cast<u32>(strlen(text)) + 1;
            const u32 padded = align(length);

            if (_size + 4 + padded > sizeof _data)
                return;

            put_u32(length);
            memcpy(_data + _size, text, length);
            memset(_data + _size + length, 0, padded - length);

            _size += padded;
        }

        /// Fill in the header after the arguments have been written.
        const u8* finish(usz& size) {
            const u32 header[2] = {_object,
                                   (static_cast<u32>(_size) << 16) | (_opcode & 0xffff)};

            memcpy(_data, header, sizeof header);

            size = _size;

            return _data;
        }

        private:
        u8  _data[1024]{};
        usz _size   = 0;
        u32 _object = 0;
        u32 _opcode = 0;
    };

    struct message_header {
        u32 object;
        u16 opcode;
        u16 size;
    };

    inline message_header header_of(const u8* data) {
        u32 words[2] = {0, 0};

        memcpy(words, data, sizeof words);

        return message_header{words[0], static_cast<u16>(words[1] & 0xffff),
                              static_cast<u16>(words[1] >> 16)};
    }
} // namespace wl
