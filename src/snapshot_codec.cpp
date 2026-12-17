#include "runtime.hpp"

#include <cstring>
#include <unordered_set>

namespace lucid
{
    namespace rt
    {
        namespace
        {
            struct Encoder
            {
                std::string bytes;

                void u8(std::uint8_t value)
                {
                    bytes.push_back(static_cast<char>(value));
                }
                void u16(std::uint16_t value)
                {
                    u8(static_cast<std::uint8_t>(value & 0xFF));
                    u8(static_cast<std::uint8_t>((value >> 8) & 0xFF));
                }
                void u32(std::uint32_t value)
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        u8(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
                    }
                }
                void u64(std::uint64_t value)
                {
                    for (int i = 0; i < 8; ++i)
                    {
                        u8(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
                    }
                }
                void str(const std::string &text)
                {
                    u32(static_cast<std::uint32_t>(text.size()));
                    bytes.append(text);
                }
            };

            struct Decoder
            {
                const std::uint8_t *data = nullptr;
                std::size_t size = 0;
                std::size_t pos = 0;
                std::string error;

                Decoder(const std::uint8_t *bytes, std::size_t length) : data(bytes), size(length) {}

                bool fail(const std::string &message)
                {
                    if (error.empty())
                    {
                        error = message;
                    }
                    return false;
                }
                bool need(std::size_t count)
                {
                    if (count > size - pos)
                    {
                        return fail("snapshot data is truncated");
                    }
                    return true;
                }
                bool u8(std::uint8_t &value)
                {
                    if (!need(1))
                    {
                        return false;
                    }
                    value = data[pos++];
                    return true;
                }
                bool u16(std::uint16_t &value)
                {
                    if (!need(2))
                    {
                        return false;
                    }
                    value = static_cast<std::uint16_t>(data[pos]) |
                            static_cast<std::uint16_t>(
                                static_cast<std::uint16_t>(data[pos + 1]) << 8);
                    pos += 2;
                    return true;
                }
                bool u32(std::uint32_t &value)
                {
                    if (!need(4))
                    {
                        return false;
                    }
                    value = 0;
                    for (int i = 0; i < 4; ++i)
                    {
                        value |= static_cast<std::uint32_t>(
                                     data[pos + static_cast<std::size_t>(i)])
                                 << (i * 8);
                    }
                    pos += 4;
                    return true;
                }
                bool u64(std::uint64_t &value)
                {
                    if (!need(8))
                    {
                        return false;
                    }
                    value = 0;
                    for (int i = 0; i < 8; ++i)
                    {
                        value |= static_cast<std::uint64_t>(
                                     data[pos + static_cast<std::size_t>(i)])
                                 << (i * 8);
                    }
                    pos += 8;
                    return true;
                }
                bool str(std::string &value, std::size_t max_length, bool allow_empty)
                {
                    std::uint32_t length = 0;
                    if (!u32(length))
                    {
                        return false;
                    }
                    if (length > max_length)
                    {
                        return fail("snapshot string exceeds size limit");
                    }
                    if (!need(length))
                    {
                        return false;
                    }
                    value.assign(reinterpret_cast<const char *>(data + pos), length);
                    pos += length;
                    if (!allow_empty && value.empty())
                    {
                        return fail("snapshot name must not be empty");
                    }
                    if (!is_valid_utf8(value))
                    {
                        return fail("snapshot string is not valid UTF-8");
                    }
                    return true;
                }
            };

            constexpr std::size_t kMaxSnapshotString = 64u * 1024u * 1024u;
            constexpr std::uint32_t kMaxSnapshotFields = 65536;
        } // namespace

        std::string encode_snapshot(const SnapshotData &snapshot)
        {
            Encoder enc;
            enc.bytes.push_back('L');
            enc.bytes.push_back('U');
            enc.bytes.push_back('X');
            enc.bytes.push_back('S');
            enc.u16(1);
            enc.u16(0);
            enc.u32(snapshot.flags);
            enc.str(snapshot.module_name);
            enc.u32(static_cast<std::uint32_t>(snapshot.fields.size()));
            for (const SnapshotField &field : snapshot.fields)
            {
                enc.str(field.name);
                enc.u8(static_cast<std::uint8_t>(field.type));
                enc.u8(field.serialized ? 1u : 2u);
                if (!field.serialized)
                {
                    continue;
                }
                switch (field.type)
                {
                case TypeKind::Int:
                    enc.u64(static_cast<std::uint64_t>(field.value.integer));
                    break;
                case TypeKind::Float:
                {
                    std::uint64_t bits = 0;
                    std::memcpy(&bits, &field.value.floating, 8);
                    enc.u64(bits);
                    break;
                }
                case TypeKind::Bool:
                    enc.u8(field.value.boolean ? 1u : 0u);
                    break;
                case TypeKind::String:
                    enc.str(field.value.string);
                    break;
                case TypeKind::None:
                    break;
                }
            }
            return enc.bytes;
        }

        bool decode_snapshot(Runtime &runtime, const std::uint8_t *data, std::size_t length,
                             SnapshotData &out, std::string &message)
        {
            (void)runtime;
            Decoder dec(data, length);
            if (length < 4 || data[0] != 'L' || data[1] != 'U' || data[2] != 'X' || data[3] != 'S')
            {
                message = "snapshot data has bad magic";
                return false;
            }
            dec.pos = 4;
            std::uint16_t major = 0;
            std::uint16_t minor = 0;
            std::uint32_t flags = 0;
            if (!dec.u16(major) || !dec.u16(minor) || !dec.u32(flags))
            {
                message = dec.error;
                return false;
            }
            if (major != 1 || minor > 0)
            {
                message = "unsupported snapshot format version";
                return false;
            }
            if ((flags & ~static_cast<std::uint32_t>(LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT)) != 0)
            {
                message = "snapshot uses unknown flags";
                return false;
            }
            SnapshotData snapshot;
            snapshot.flags = flags;
            if (!dec.str(snapshot.module_name, kMaxSnapshotString, false))
            {
                message = dec.error;
                return false;
            }
            std::uint32_t count = 0;
            if (!dec.u32(count))
            {
                message = dec.error;
                return false;
            }
            if (count > kMaxSnapshotFields)
            {
                message = "snapshot field count exceeds limit";
                return false;
            }
            std::unordered_set<std::string> names;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                SnapshotField field;
                std::uint8_t type_raw = 0;
                std::uint8_t field_flags = 0;
                if (!dec.str(field.name, kMaxSnapshotString, false) || !dec.u8(type_raw) ||
                    !dec.u8(field_flags))
                {
                    message = dec.error;
                    return false;
                }
                if (!names.insert(field.name).second)
                {
                    message = "snapshot contains duplicate field names";
                    return false;
                }
                if (type_raw > static_cast<std::uint8_t>(TypeKind::String))
                {
                    message = "snapshot field has an unknown type";
                    return false;
                }
                field.type = static_cast<TypeKind>(type_raw);
                if (field_flags != 1 && field_flags != 2)
                {
                    message = "snapshot field has invalid flags";
                    return false;
                }
                field.serialized = field_flags == 1;
                if (field.serialized)
                {
                    switch (field.type)
                    {
                    case TypeKind::None:
                        field.value = Value::none();
                        break;
                    case TypeKind::Bool:
                    {
                        std::uint8_t b = 0;
                        if (!dec.u8(b))
                        {
                            message = dec.error;
                            return false;
                        }
                        if (b > 1)
                        {
                            message = "snapshot Bool value is invalid";
                            return false;
                        }
                        field.value = Value::boolean_value(b != 0);
                        break;
                    }
                    case TypeKind::Int:
                    {
                        std::uint64_t bits = 0;
                        if (!dec.u64(bits))
                        {
                            message = dec.error;
                            return false;
                        }
                        std::int64_t value = 0;
                        std::memcpy(&value, &bits, 8);
                        field.value = Value::int_value(value);
                        break;
                    }
                    case TypeKind::Float:
                    {
                        std::uint64_t bits = 0;
                        if (!dec.u64(bits))
                        {
                            message = dec.error;
                            return false;
                        }
                        double value = 0.0;
                        std::memcpy(&value, &bits, 8);
                        field.value = Value::float_value(value);
                        break;
                    }
                    case TypeKind::String:
                    {
                        std::string text;
                        if (!dec.str(text, kMaxSnapshotString, true))
                        {
                            message = dec.error;
                            return false;
                        }
                        field.value = Value::string_value(std::move(text));
                        break;
                    }
                    }
                }
                else
                {
                    field.value = Value::none();
                }
                snapshot.fields.push_back(std::move(field));
            }
            if (dec.pos != dec.size)
            {
                message = "snapshot contains trailing bytes";
                return false;
            }
            snapshot.bytes = snapshot_size_estimate(snapshot);
            out = std::move(snapshot);
            return true;
        }

    } // namespace rt
} // namespace lucid
