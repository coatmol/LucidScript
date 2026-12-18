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
            constexpr int kMaxSnapshotDepth = 64;

            void encode_tagged(Encoder &enc, const SnapNode &node);

            void encode_payload(Encoder &enc, const SnapNode &node)
            {
                if (node.tag <= static_cast<std::uint8_t>(TypeKind::String))
                {
                    switch (static_cast<TypeKind>(node.tag))
                    {
                    case TypeKind::Int:
                        enc.u64(static_cast<std::uint64_t>(node.value.integer));
                        break;
                    case TypeKind::Float:
                    {
                        std::uint64_t bits = 0;
                        std::memcpy(&bits, &node.value.floating, 8);
                        enc.u64(bits);
                        break;
                    }
                    case TypeKind::Bool:
                        enc.u8(node.value.boolean ? 1u : 0u);
                        break;
                    case TypeKind::String:
                        enc.str(node.value.string);
                        break;
                    case TypeKind::None:
                        break;
                    }
                    return;
                }
                if (node.tag == 5)
                {
                    enc.u8(node.children.empty() ? 0u : 1u);
                    if (!node.children.empty())
                    {
                        encode_tagged(enc, node.children[0]);
                    }
                    return;
                }
                if (node.tag == 6)
                {
                    enc.u16(static_cast<std::uint16_t>(node.children.size()));
                    for (const SnapNode &child : node.children)
                    {
                        encode_tagged(enc, child);
                    }
                    return;
                }
                if (node.tag == 7)
                {
                    enc.str(node.type_name);
                    enc.u16(static_cast<std::uint16_t>(node.field_names.size()));
                    for (std::size_t i = 0; i < node.field_names.size() && i < node.children.size(); ++i)
                    {
                        enc.str(node.field_names[i]);
                        encode_tagged(enc, node.children[i]);
                    }
                    return;
                }
                if (node.tag == 8)
                {
                    enc.str(node.type_name);
                    enc.str(node.member_name);
                    return;
                }
                if (node.tag == 9 || node.tag == 10)
                {
                    enc.u32(static_cast<std::uint32_t>(node.children.size()));
                    for (const SnapNode &child : node.children)
                    {
                        encode_tagged(enc, child);
                    }
                }
            }

            void encode_tagged(Encoder &enc, const SnapNode &node)
            {
                enc.u8(node.tag);
                encode_payload(enc, node);
            }

            bool decode_payload(Decoder &dec, std::uint8_t tag, SnapNode &node, int depth);

            bool decode_tagged(Decoder &dec, SnapNode &node, int depth)
            {
                std::uint8_t tag = 0;
                if (!dec.u8(tag))
                {
                    return false;
                }
                return decode_payload(dec, tag, node, depth);
            }

            bool decode_payload(Decoder &dec, std::uint8_t tag, SnapNode &node, int depth)
            {
                if (depth > kMaxSnapshotDepth)
                {
                    return dec.fail("snapshot value is too deep");
                }
                node = SnapNode{};
                node.tag = tag;
                if (tag > 10)
                {
                    return dec.fail("snapshot field has an unknown type");
                }
                if (tag <= static_cast<std::uint8_t>(TypeKind::String))
                {
                    switch (static_cast<TypeKind>(tag))
                    {
                    case TypeKind::None:
                        node.value = Value::none();
                        break;
                    case TypeKind::Bool:
                    {
                        std::uint8_t bit = 0;
                        if (!dec.u8(bit))
                        {
                            return false;
                        }
                        if (bit > 1)
                        {
                            return dec.fail("snapshot Bool value is invalid");
                        }
                        node.value = Value::boolean_value(bit != 0);
                        node.value.word_count = 1;
                        node.value.words[0] = bit;
                        break;
                    }
                    case TypeKind::Int:
                    {
                        std::uint64_t bits = 0;
                        if (!dec.u64(bits))
                        {
                            return false;
                        }
                        std::int64_t integer = 0;
                        std::memcpy(&integer, &bits, 8);
                        node.value = Value::int_value(integer);
                        node.value.word_count = 1;
                        node.value.words[0] = bits;
                        break;
                    }
                    case TypeKind::Float:
                    {
                        std::uint64_t bits = 0;
                        if (!dec.u64(bits))
                        {
                            return false;
                        }
                        double number = 0.0;
                        std::memcpy(&number, &bits, 8);
                        node.value = Value::float_value(number);
                        node.value.word_count = 1;
                        node.value.words[0] = bits;
                        break;
                    }
                    case TypeKind::String:
                    {
                        std::string text;
                        if (!dec.str(text, kMaxSnapshotString, true))
                        {
                            return false;
                        }
                        node.value = Value::string_value(std::move(text));
                        break;
                    }
                    }
                    return true;
                }
                if (tag == 5)
                {
                    std::uint8_t present = 0;
                    if (!dec.u8(present))
                    {
                        return false;
                    }
                    if (present > 1)
                    {
                        return dec.fail("snapshot optional tag is invalid");
                    }
                    if (present == 1)
                    {
                        SnapNode child;
                        if (!decode_tagged(dec, child, depth + 1))
                        {
                            return false;
                        }
                        node.children.push_back(std::move(child));
                    }
                    return true;
                }
                if (tag == 6)
                {
                    std::uint16_t count = 0;
                    if (!dec.u16(count))
                    {
                        return false;
                    }
                    if (count > 256)
                    {
                        return dec.fail("snapshot tuple is too large");
                    }
                    for (std::uint16_t i = 0; i < count; ++i)
                    {
                        SnapNode child;
                        if (!decode_tagged(dec, child, depth + 1))
                        {
                            return false;
                        }
                        node.children.push_back(std::move(child));
                    }
                    return true;
                }
                if (tag == 7)
                {
                    if (!dec.str(node.type_name, kMaxSnapshotString, false))
                    {
                        return false;
                    }
                    std::uint16_t count = 0;
                    if (!dec.u16(count))
                    {
                        return false;
                    }
                    if (count > 256)
                    {
                        return dec.fail("snapshot struct has too many fields");
                    }
                    for (std::uint16_t i = 0; i < count; ++i)
                    {
                        std::string name;
                        if (!dec.str(name, kMaxSnapshotString, false))
                        {
                            return false;
                        }
                        SnapNode child;
                        if (!decode_tagged(dec, child, depth + 1))
                        {
                            return false;
                        }
                        node.field_names.push_back(std::move(name));
                        node.children.push_back(std::move(child));
                    }
                    return true;
                }
                if (tag == 8)
                {
                    if (!dec.str(node.type_name, kMaxSnapshotString, false) ||
                        !dec.str(node.member_name, kMaxSnapshotString, false))
                    {
                        return false;
                    }
                    return true;
                }
                std::uint32_t count = 0;
                if (!dec.u32(count))
                {
                    return false;
                }
                if (count > 1u << 20)
                {
                    return dec.fail("snapshot collection is too large");
                }
                if (tag == 10 && (count % 2) != 0)
                {
                    return dec.fail("snapshot map entry count is invalid");
                }
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    SnapNode child;
                    if (!decode_tagged(dec, child, depth + 1))
                    {
                        return false;
                    }
                    node.children.push_back(std::move(child));
                }
                return true;
            }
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
                std::uint8_t type_byte = 0;
                if (field.serialized && field.node.tag >= 5 && field.node.tag <= 10)
                {
                    type_byte = field.node.tag;
                }
                else if (is_primitive(field.type))
                {
                    type_byte = static_cast<std::uint8_t>(field.type.value);
                }
                enc.u8(type_byte);
                enc.u8(field.serialized ? 1u : 2u);
                if (!field.serialized)
                {
                    continue;
                }
                if (type_byte >= 5)
                {
                    encode_payload(enc, field.node);
                    continue;
                }
                switch (primitive_kind(field.type))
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
                if (type_raw > 10)
                {
                    message = "snapshot field has an unknown type";
                    return false;
                }
                field.type = TypeId{type_raw};
                if (field_flags != 1 && field_flags != 2)
                {
                    message = "snapshot field has invalid flags";
                    return false;
                }
                field.serialized = field_flags == 1;
                if (field.serialized && type_raw >= 5)
                {
                    if (!decode_payload(dec, type_raw, field.node, 0))
                    {
                        message = dec.error.empty() ? "snapshot field has an unknown type" : dec.error;
                        return false;
                    }
                    snapshot.fields.push_back(std::move(field));
                    continue;
                }
                if (field.serialized)
                {
                    if (!is_primitive(field.type))
                    {
                        message = "snapshot field has an unknown type";
                        return false;
                    }
                    switch (primitive_kind(field.type))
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
