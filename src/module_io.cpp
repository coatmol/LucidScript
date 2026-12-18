#include "module_io.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace lucid
{
    namespace
    {
        constexpr std::uint32_t kSectionInfo = 1;
        constexpr std::uint32_t kSectionSources = 2;
        constexpr std::uint32_t kSectionStates = 3;
        constexpr std::uint32_t kSectionImports = 4;
        constexpr std::uint32_t kSectionExports = 5;
        constexpr std::uint32_t kSectionFunctions = 6;
        constexpr std::uint32_t kSectionCode = 7;
        constexpr std::uint32_t kSectionConstants = 8;
        constexpr std::uint32_t kSectionLines = 9;
        constexpr std::uint32_t kSectionTypes = 10;
        constexpr std::uint32_t kSectionAttributes = 11;
        constexpr std::uint32_t kSectionCount = 9;
        constexpr std::uint32_t kMaxSectionId = 11;
        constexpr int kMaxConstantDepth = 64;

        struct Writer
        {
            std::vector<std::uint8_t> bytes;

            void u8(std::uint8_t value)
            {
                bytes.push_back(value);
            }
            void u16(std::uint16_t value)
            {
                bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
                bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
            }
            void u32(std::uint32_t value)
            {
                for (int i = 0; i < 4; ++i)
                {
                    bytes.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
                }
            }
            void u64(std::uint64_t value)
            {
                for (int i = 0; i < 8; ++i)
                {
                    bytes.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
                }
            }
            void i64(std::int64_t value)
            {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &value, 8);
                u64(bits);
            }
            void f64(double value)
            {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &value, 8);
                u64(bits);
            }
            void str(const std::string &value)
            {
                u32(static_cast<std::uint32_t>(value.size()));
                bytes.insert(bytes.end(), value.begin(), value.end());
            }
            void sig(const FunctionSig &signature)
            {
                u32(static_cast<std::uint32_t>(signature.params.size()));
                for (TypeId type : signature.params)
                {
                    u8(static_cast<std::uint8_t>(type.value));
                }
                u8(static_cast<std::uint8_t>(signature.ret.value));
            }
            void constant(const Module &module, const ConstantValue &value)
            {
                u8(static_cast<std::uint8_t>(value.type.value));
                if (is_primitive(value.type) || !type_index_valid(module, value.type))
                {
                    switch (is_primitive(value.type) ? primitive_kind(value.type) : TypeKind::None)
                    {
                    case TypeKind::Int:
                        i64(value.integer);
                        break;
                    case TypeKind::Float:
                        f64(value.floating);
                        break;
                    case TypeKind::Bool:
                        u8(value.boolean ? 1 : 0);
                        break;
                    case TypeKind::String:
                        str(value.string);
                        break;
                    case TypeKind::None:
                        break;
                    }
                    return;
                }
                const ModuleType &desc = module.types[value.type.value];
                switch (desc.form)
                {
                case TypeForm::Enum:
                    u16(value.tag);
                    break;
                case TypeForm::Struct:
                    u8(static_cast<std::uint8_t>(value.words.size()));
                    for (std::uint64_t word : value.words)
                    {
                        u64(word);
                    }
                    break;
                case TypeForm::Optional:
                    u8(value.tag == 0 ? 0 : 1);
                    if (value.tag != 0 && !value.items.empty())
                    {
                        constant(module, value.items[0]);
                    }
                    break;
                case TypeForm::Result:
                    u8(value.tag == 0 ? 0 : 1);
                    if (!value.items.empty())
                    {
                        constant(module, value.items[0]);
                    }
                    break;
                case TypeForm::Tuple:
                case TypeForm::Array:
                    u16(static_cast<std::uint16_t>(value.items.size()));
                    for (const ConstantValue &item : value.items)
                    {
                        constant(module, item);
                    }
                    break;
                case TypeForm::Map:
                    u16(static_cast<std::uint16_t>(value.items.size() / 2));
                    for (const ConstantValue &item : value.items)
                    {
                        constant(module, item);
                    }
                    break;
                case TypeForm::Class:
                case TypeForm::Variant:
                case TypeForm::Function:
                    break;
                case TypeForm::Handle:
                {
                    std::uint64_t bits = 0;
                    std::memcpy(&bits, &value.integer, sizeof(bits));
                    u64(bits);
                    break;
                }
                case TypeForm::Primitive:
                    break;
                }
            }
        };

        void write_section(std::vector<std::uint8_t> &out, std::uint32_t id,
                           const std::vector<std::uint8_t> &payload)
        {
            Writer header;
            header.u32(id);
            header.u32(0);
            header.u64(static_cast<std::uint64_t>(payload.size()));
            out.insert(out.end(), header.bytes.begin(), header.bytes.end());
            out.insert(out.end(), payload.begin(), payload.end());
            std::size_t pad = (8 - (payload.size() % 8)) % 8;
            for (std::size_t i = 0; i < pad; ++i)
            {
                out.push_back(0);
            }
        }

        struct Reader
        {
            const std::uint8_t *data = nullptr;
            std::size_t size = 0;
            std::size_t pos = 0;
            std::string error;

            Reader() = default;
            Reader(const std::uint8_t *bytes, std::size_t length) : data(bytes), size(length) {}

            bool fail(const std::string &message)
            {
                if (error.empty())
                {
                    error = message;
                }
                return false;
            }

            std::size_t remaining() const
            {
                return size - pos;
            }

            bool need(std::size_t count)
            {
                if (count > size - pos)
                {
                    return fail("module section is truncated");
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
                        static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[pos + 1]) << 8);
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
                    value |= static_cast<std::uint32_t>(data[pos + static_cast<std::size_t>(i)]) << (i * 8);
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
                    value |= static_cast<std::uint64_t>(data[pos + static_cast<std::size_t>(i)]) << (i * 8);
                }
                pos += 8;
                return true;
            }
            bool i64(std::int64_t &value)
            {
                std::uint64_t bits = 0;
                if (!u64(bits))
                {
                    return false;
                }
                std::memcpy(&value, &bits, 8);
                return true;
            }
            bool f64(double &value)
            {
                std::uint64_t bits = 0;
                if (!u64(bits))
                {
                    return false;
                }
                std::memcpy(&value, &bits, 8);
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
                    return fail("string exceeds configured limit");
                }
                if (!need(length))
                {
                    return false;
                }
                value.assign(reinterpret_cast<const char *>(data + pos), length);
                pos += length;
                if (!allow_empty && value.empty())
                {
                    return fail("name string must not be empty");
                }
                if (!is_valid_utf8(value))
                {
                    return fail("string is not valid UTF-8");
                }
                return true;
            }
            bool type_id(const Module &module, bool has_type_section, TypeId &value)
            {
                std::uint8_t raw = 0;
                if (!u8(raw))
                {
                    return false;
                }
                if (raw >= module.types.size())
                {
                    if (raw > static_cast<std::uint8_t>(TypeKind::String) && !has_type_section)
                    {
                        return fail("module is missing type section");
                    }
                    return fail("unknown type index");
                }
                value = TypeId{raw};
                return true;
            }
            bool sig(FunctionSig &signature, const Module &module, bool has_type_section,
                     const ModuleLimits &limits)
            {
                std::uint32_t count = 0;
                if (!u32(count))
                {
                    return false;
                }
                if (count > limits.max_locals)
                {
                    return fail("function signature has too many parameters");
                }
                if (count > remaining())
                {
                    return fail("function signature is truncated");
                }
                signature.params.clear();
                signature.params.reserve(count);
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    TypeId type = kTypeNone;
                    if (!type_id(module, has_type_section, type))
                    {
                        return false;
                    }
                    signature.params.push_back(type);
                }
                if (!type_id(module, has_type_section, signature.ret))
                {
                    return false;
                }
                return true;
            }
            bool constant(ConstantValue &value, const Module &module, bool has_type_section,
                          const ModuleLimits &limits, int depth)
            {
                value = ConstantValue();
                if (depth > kMaxConstantDepth)
                {
                    return fail("constant nesting is too deep");
                }
                if (!type_id(module, has_type_section, value.type))
                {
                    return false;
                }
                if (is_primitive(value.type))
                {
                    switch (primitive_kind(value.type))
                    {
                    case TypeKind::Int:
                        return i64(value.integer);
                    case TypeKind::Float:
                        return f64(value.floating);
                    case TypeKind::Bool:
                    {
                        std::uint8_t b = 0;
                        if (!u8(b))
                        {
                            return false;
                        }
                        if (b > 1)
                        {
                            return fail("invalid Bool constant encoding");
                        }
                        value.boolean = b != 0;
                        return true;
                    }
                    case TypeKind::String:
                        return str(value.string, limits.max_string_bytes, true);
                    case TypeKind::None:
                        return true;
                    }
                    return fail("unknown type tag in module");
                }
                const ModuleType &desc = module.types[value.type.value];
                switch (desc.form)
                {
                case TypeForm::Enum:
                    return u16(value.tag);
                case TypeForm::Struct:
                {
                    std::uint8_t count = 0;
                    if (!u8(count))
                    {
                        return false;
                    }
                    if (count > kStructMaxWords)
                    {
                        return fail("struct constant has too many words");
                    }
                    value.words.resize(count);
                    for (std::uint8_t i = 0; i < count; ++i)
                    {
                        if (!u64(value.words[i]))
                        {
                            return false;
                        }
                    }
                    return true;
                }
                case TypeForm::Optional:
                case TypeForm::Result:
                {
                    std::uint8_t tag = 0;
                    if (!u8(tag))
                    {
                        return false;
                    }
                    if (tag > 1)
                    {
                        return fail("invalid sum-type constant tag");
                    }
                    value.tag = tag;
                    if (desc.form == TypeForm::Optional && tag == 0)
                    {
                        return true;
                    }
                    ConstantValue nested;
                    if (!constant(nested, module, has_type_section, limits, depth + 1))
                    {
                        return false;
                    }
                    value.items.push_back(std::move(nested));
                    return true;
                }
                case TypeForm::Tuple:
                case TypeForm::Array:
                case TypeForm::Map:
                {
                    std::uint16_t count = 0;
                    if (!u16(count))
                    {
                        return false;
                    }
                    if (desc.form == TypeForm::Map)
                    {
                        if (count > 256)
                        {
                            return fail("map constant is too large");
                        }
                        count = static_cast<std::uint16_t>(count * 2);
                    }
                    else if (count > 256)
                    {
                        return fail(desc.form == TypeForm::Tuple ? "tuple constant is too large"
                                                                 : "array constant is too large");
                    }
                    for (std::uint16_t i = 0; i < count; ++i)
                    {
                        ConstantValue nested;
                        if (!constant(nested, module, has_type_section, limits, depth + 1))
                        {
                            return false;
                        }
                        value.items.push_back(std::move(nested));
                    }
                    return true;
                }
                case TypeForm::Variant:
                    return fail("payload enums cannot be serialized as constants");
                case TypeForm::Class:
                    return fail("class values are not constants");
                case TypeForm::Function:
                    return true;
                case TypeForm::Handle:
                {
                    std::uint64_t bits = 0;
                    if (!u64(bits))
                    {
                        return fail(error.empty() ? "handle constant is truncated" : error);
                    }
                    std::memcpy(&value.integer, &bits, sizeof(value.integer));
                    return true;
                }
                case TypeForm::Primitive:
                    return fail("unknown type tag in module");
                }
                return fail("unknown type form in constant");
            }
            bool finish()
            {
                if (pos != size)
                {
                    return fail("module section has trailing bytes");
                }
                return true;
            }
        };

        bool valid_source_hash(const std::string &hash)
        {
            if (hash.size() != 7 + 64)
            {
                return false;
            }
            if (hash.compare(0, 7, "sha256:") != 0)
            {
                return false;
            }
            for (std::size_t i = 7; i < hash.size(); ++i)
            {
                char c = hash[i];
                bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                if (!hex)
                {
                    return false;
                }
            }
            return true;
        }

    } // namespace

    std::vector<std::uint8_t> write_module(const Module &module)
    {
        std::vector<std::uint8_t> sections;

        {
            Writer info;
            info.str(module.name);
            info.str(module.source_hash);
            write_section(sections, kSectionInfo, info.bytes);
        }
        {
            Writer sources;
            sources.u32(static_cast<std::uint32_t>(module.sources.size()));
            for (const std::string &source : module.sources)
            {
                sources.str(source);
            }
            write_section(sections, kSectionSources, sources.bytes);
        }
        {
            Writer states;
            states.u32(static_cast<std::uint32_t>(module.states.size()));
            for (const StateField &field : module.states)
            {
                states.str(field.name);
                states.u8(static_cast<std::uint8_t>(field.type.value));
                std::uint8_t flags = 0;
                if (field.has_default)
                {
                    flags |= 1;
                }
                if (field.serializable)
                {
                    flags |= 2;
                }
                if (field.abi_compatible)
                {
                    flags |= 4;
                }
                states.u8(flags);
                states.u32(static_cast<std::uint32_t>(field.formerly.size()));
                for (const std::string &old_name : field.formerly)
                {
                    states.str(old_name);
                }
                states.constant(module, field.default_value);
            }
            write_section(sections, kSectionStates, states.bytes);
        }
        {
            Writer imports;
            imports.u32(static_cast<std::uint32_t>(module.imports.size()));
            for (const HostImport &imp : module.imports)
            {
                imports.str(imp.name);
                imports.sig(imp.signature);
            }
            write_section(sections, kSectionImports, imports.bytes);
        }
        {
            Writer exports;
            exports.u32(static_cast<std::uint32_t>(module.exports.size()));
            for (const Export &ex : module.exports)
            {
                exports.str(ex.name);
                exports.u32(ex.function);
            }
            write_section(sections, kSectionExports, exports.bytes);
        }
        {
            Writer functions;
            functions.u32(static_cast<std::uint32_t>(module.functions.size()));
            for (const Function &fn : module.functions)
            {
                functions.str(fn.name);
                functions.sig(fn.signature);
                functions.u32(static_cast<std::uint32_t>(fn.locals.size()));
                for (TypeId type : fn.locals)
                {
                    functions.u8(static_cast<std::uint8_t>(type.value));
                }
                functions.u32(fn.code_offset);
                functions.u32(fn.code_count);
                functions.u32(fn.max_stack);
                std::uint32_t flags = fn.flags;
                if (!fn.cell_slots.empty() || !fn.capture_slots.empty())
                {
                    flags |= kFunctionFlagCells;
                }
                functions.u32(flags);
                if ((flags & kFunctionFlagCells) != 0)
                {
                    functions.u16(static_cast<std::uint16_t>(fn.cell_slots.size()));
                    for (std::uint16_t slot : fn.cell_slots)
                    {
                        functions.u16(slot);
                    }
                    functions.u16(static_cast<std::uint16_t>(fn.capture_slots.size()));
                    for (std::size_t slot = 0; slot < fn.capture_slots.size(); ++slot)
                    {
                        functions.u16(fn.capture_slots[slot]);
                        std::uint16_t from = slot < fn.capture_from.size() ? fn.capture_from[slot] : 0;
                        functions.u16(from);
                    }
                }
            }
            write_section(sections, kSectionFunctions, functions.bytes);
        }
        {
            Writer code;
            code.u32(static_cast<std::uint32_t>(module.code.size()));
            for (const Instruction &ins : module.code)
            {
                code.u8(static_cast<std::uint8_t>(ins.op));
                code.u8(ins.flags);
                code.u16(ins.a);
                code.u32(ins.b);
            }
            write_section(sections, kSectionCode, code.bytes);
        }
        {
            Writer constants;
            constants.u32(static_cast<std::uint32_t>(module.constants.size()));
            for (const ConstantValue &value : module.constants)
            {
                constants.constant(module, value);
            }
            write_section(sections, kSectionConstants, constants.bytes);
        }
        {
            Writer lines;
            lines.u32(static_cast<std::uint32_t>(module.functions.size()));
            for (const Function &fn : module.functions)
            {
                lines.u32(static_cast<std::uint32_t>(fn.lines.size()));
                for (const LineInfo &line : fn.lines)
                {
                    lines.u32(line.line);
                    lines.u32(line.column);
                }
            }
            bool write_locals = false;
            for (const Function &fn : module.functions)
            {
                if (fn.source_index != 0 || !fn.local_debug.empty())
                {
                    write_locals = true;
                    break;
                }
            }
            if (write_locals)
            {
                lines.u32(static_cast<std::uint32_t>(module.functions.size()));
                for (const Function &fn : module.functions)
                {
                    lines.u16(fn.source_index);
                    lines.u32(static_cast<std::uint32_t>(fn.local_debug.size()));
                    for (const LocalDebug &local : fn.local_debug)
                    {
                        lines.str(local.name);
                        lines.u8(static_cast<std::uint8_t>(local.type.value));
                        lines.u32(local.slot);
                        lines.u32(local.start);
                        lines.u32(local.end);
                    }
                }
            }
            write_section(sections, kSectionLines, lines.bytes);
        }
        const bool write_types = module.types.size() > kTypePrimitiveCount;
        if (write_types)
        {
            Writer types;
            types.u16(static_cast<std::uint16_t>(module.types.size() - kTypePrimitiveCount));
            for (std::size_t index = kTypePrimitiveCount; index < module.types.size(); ++index)
            {
                const ModuleType &desc = module.types[index];
                types.u8(static_cast<std::uint8_t>(desc.form));
                types.str(desc.name);
                types.u16(static_cast<std::uint16_t>(desc.children.size()));
                for (TypeId child : desc.children)
                {
                    types.u8(static_cast<std::uint8_t>(child.value));
                }
                types.u16(static_cast<std::uint16_t>(desc.fields.size()));
                for (const StructFieldDesc &field : desc.fields)
                {
                    types.str(field.name);
                    types.u8(static_cast<std::uint8_t>(field.type.value));
                    types.u16(field.word_offset);
                    types.u16(field.word_count);
                }
                types.u16(static_cast<std::uint16_t>(desc.members.size()));
                for (const std::string &member : desc.members)
                {
                    types.str(member);
                }
                types.u16(desc.word_count);
                if (desc.form == TypeForm::Class)
                {
                    types.u16(desc.base);
                    for (std::uint16_t method : desc.methods)
                    {
                        types.u16(method);
                    }
                }
            }
            write_section(sections, kSectionTypes, types.bytes);
        }
        const bool write_attributes = !module.attribute_types.empty();
        if (write_attributes)
        {
            Writer attrs;
            auto write_values = [&](const std::vector<AttributeValue> &values) {
                attrs.u16(static_cast<std::uint16_t>(values.size()));
                for (const AttributeValue &value : values)
                {
                    attrs.u32(value.type_index);
                    attrs.u16(static_cast<std::uint16_t>(value.args.size()));
                    for (const AttributeArgValue &arg : value.args)
                    {
                        attrs.str(arg.name);
                        attrs.constant(module, arg.value);
                    }
                }
            };
            auto write_params = [&](const std::vector<ParamRecord> &params) {
                attrs.u16(static_cast<std::uint16_t>(params.size()));
                for (const ParamRecord &param : params)
                {
                    attrs.str(param.name);
                    attrs.u8(param.has_default ? 1 : 0);
                    if (param.has_default)
                    {
                        attrs.constant(module, param.default_value);
                    }
                    write_values(param.attributes);
                }
            };
            attrs.u32(static_cast<std::uint32_t>(module.attribute_types.size()));
            for (const AttributeTypeDecl &decl : module.attribute_types)
            {
                attrs.str(decl.name);
                attrs.u16(static_cast<std::uint16_t>(decl.param_names.size()));
                for (std::size_t i = 0; i < decl.param_names.size(); ++i)
                {
                    attrs.str(decl.param_names[i]);
                    attrs.u8(static_cast<std::uint8_t>(decl.param_types[i].value));
                }
            }
            attrs.u32(static_cast<std::uint32_t>(module.states.size()));
            for (const StateField &field : module.states)
            {
                write_values(field.attributes);
            }
            attrs.u32(static_cast<std::uint32_t>(module.types.size()));
            for (const ModuleType &desc : module.types)
            {
                write_values(desc.attributes);
                attrs.u8(desc.exported ? 1 : 0);
                attrs.u16(static_cast<std::uint16_t>(desc.fields.size()));
                for (const StructFieldDesc &field : desc.fields)
                {
                    write_values(field.attributes);
                }
                attrs.u16(static_cast<std::uint16_t>(desc.members.size()));
                for (std::size_t i = 0; i < desc.members.size(); ++i)
                {
                    if (i < desc.member_attributes.size())
                    {
                        write_values(desc.member_attributes[i]);
                    }
                    else
                    {
                        attrs.u16(0);
                    }
                }
            }
            attrs.u32(static_cast<std::uint32_t>(module.functions.size()));
            for (const Function &fn : module.functions)
            {
                write_values(fn.attributes);
                write_params(fn.parameters);
            }
            attrs.u32(static_cast<std::uint32_t>(module.imports.size()));
            for (const HostImport &imp : module.imports)
            {
                write_values(imp.attributes);
                write_params(imp.parameters);
            }
            write_section(sections, kSectionAttributes, attrs.bytes);
        }
        Writer header;
        header.bytes.push_back('L');
        header.bytes.push_back('U');
        header.bytes.push_back('X');
        header.bytes.push_back('M');
        header.u16(module.format_major);
        header.u16(module.format_minor);
        header.u32(module.flags);
        std::uint32_t section_count = kSectionCount;
        if (write_types)
        {
            ++section_count;
        }
        if (write_attributes)
        {
            ++section_count;
        }
        header.u32(section_count);
        header.u64(static_cast<std::uint64_t>(32 + sections.size()));
        header.u64(0);

        std::vector<std::uint8_t> out;
        out.reserve(header.bytes.size() + sections.size());
        out.insert(out.end(), header.bytes.begin(), header.bytes.end());
        out.insert(out.end(), sections.begin(), sections.end());
        return out;
    }

    ModuleLoadResult load_module(const std::uint8_t *data, std::size_t length,
                                 const ModuleLimits &limits)
    {
        ModuleLoadResult result;
        auto bad = [&](const std::string &message) {
            result.status = LoadStatus::BadModule;
            result.message = message;
            return result;
        };
        auto unsupported = [&](const std::string &message) {
            result.status = LoadStatus::UnsupportedFormat;
            result.message = message;
            return result;
        };

        if (length < 32)
        {
            return bad("module file is truncated");
        }
        if (length > limits.max_file_bytes)
        {
            return bad("module file exceeds configured size limit");
        }
        if (data[0] != 'L' || data[1] != 'U' || data[2] != 'X' || data[3] != 'M')
        {
            return bad("bad module magic");
        }

        Reader header(data, length);
        header.pos = 4;
        std::uint16_t major = 0;
        std::uint16_t minor = 0;
        std::uint32_t flags = 0;
        std::uint32_t section_count = 0;
        std::uint64_t total_size = 0;
        std::uint64_t reserved = 0;
        if (!header.u16(major) || !header.u16(minor) || !header.u32(flags) ||
            !header.u32(section_count) || !header.u64(total_size) || !header.u64(reserved))
        {
            return bad("module header is truncated");
        }
        if (major != 1 || minor > 0)
        {
            return unsupported("unsupported module format version");
        }
        if ((flags & ~1u) != 0)
        {
            return unsupported("module uses unknown feature flags");
        }
        if (reserved != 0)
        {
            return bad("module header reserved field is nonzero");
        }
        if (total_size != static_cast<std::uint64_t>(length))
        {
            return bad("module size does not match header");
        }
        if (section_count == 0 || section_count > limits.max_sections)
        {
            return bad("invalid module section count");
        }
        header.pos = 32;

        struct SectionRange
        {
            std::size_t offset = 0;
            std::size_t size = 0;
            bool present = false;
        };
        SectionRange ranges[kMaxSectionId + 1];
        for (std::uint32_t i = 0; i < section_count; ++i)
        {
            std::uint32_t id = 0;
            std::uint32_t sec_reserved = 0;
            std::uint64_t size = 0;
            if (!header.u32(id) || !header.u32(sec_reserved) || !header.u64(size))
            {
                return bad("module section header is truncated");
            }
            if (id == 0 || id > kMaxSectionId)
            {
                return bad("module contains unknown section id");
            }
            if (sec_reserved != 0)
            {
                return bad("module section header reserved field is nonzero");
            }
            if (ranges[id].present)
            {
                return bad("module contains duplicate section");
            }
            if (size > header.remaining())
            {
                return bad("module section extends past end of file");
            }
            ranges[id].present = true;
            ranges[id].offset = header.pos;
            ranges[id].size = static_cast<std::size_t>(size);
            header.pos += static_cast<std::size_t>(size);
            std::size_t pad = (8 - (static_cast<std::size_t>(size) % 8)) % 8;
            if (pad > header.remaining())
            {
                return bad("module section padding is truncated");
            }
            for (std::size_t p = 0; p < pad; ++p)
            {
                if (data[header.pos + p] != 0)
                {
                    return bad("module section padding is not zero");
                }
            }
            header.pos += pad;
        }
        if (header.pos != length)
        {
            return bad("module contains trailing bytes after sections");
        }
        for (std::uint32_t id = 1; id <= kSectionCount; ++id)
        {
            if (!ranges[id].present)
            {
                return bad("module is missing a required section");
            }
        }

        auto reader_for = [&](std::uint32_t id) {
            return Reader(data + ranges[id].offset, ranges[id].size);
        };

        Module module;
        module.format_major = major;
        module.format_minor = minor;
        module.flags = flags;
        init_primitive_types(module);
        const bool has_type_section = ranges[kSectionTypes].present;

        {
            Reader info = reader_for(kSectionInfo);
            if (!info.str(module.name, limits.max_string_bytes, false) ||
                !info.str(module.source_hash, 256, false) || !info.finish())
            {
                return bad(info.error);
            }
            if (!valid_source_hash(module.source_hash))
            {
                return bad("module source hash is malformed");
            }
        }
        {
            Reader sources = reader_for(kSectionSources);
            std::uint32_t count = 0;
            if (!sources.u32(count))
            {
                return bad(sources.error);
            }
            if (count == 0 || count > limits.max_sources)
            {
                return bad("invalid module source count");
            }
            for (std::uint32_t i = 0; i < count; ++i)
            {
                std::string name;
                if (!sources.str(name, limits.max_string_bytes, false))
                {
                    return bad(sources.error);
                }
                module.sources.push_back(std::move(name));
            }
            if (!sources.finish())
            {
                return bad(sources.error);
            }
        }
        if (has_type_section)
        {
            Reader types = reader_for(kSectionTypes);
            std::uint16_t extra = 0;
            if (!types.u16(extra))
            {
                return bad(types.error);
            }
            if (static_cast<std::uint32_t>(kTypePrimitiveCount) + extra > kMaxModuleTypes)
            {
                return bad("module type table exceeds 256 types");
            }
            const std::uint16_t final_count =
                static_cast<std::uint16_t>(kTypePrimitiveCount + extra);
            module.types.reserve(final_count);
            for (std::uint16_t n = 0; n < extra; ++n)
            {
                ModuleType desc;
                std::uint8_t form = 0;
                std::uint16_t child_count = 0;
                std::uint16_t field_count = 0;
                std::uint16_t member_count = 0;
                if (!types.u8(form) || !types.str(desc.name, limits.max_string_bytes, true) ||
                    !types.u16(child_count))
                {
                    return bad(types.error.empty() ? "type section is truncated" : types.error);
                }
                if (form < static_cast<std::uint8_t>(TypeForm::Optional) ||
                    form > static_cast<std::uint8_t>(TypeForm::Variant))
                {
                    return bad("type section has an unknown type form");
                }
                desc.form = static_cast<TypeForm>(form);
                if (child_count > kMaxModuleTypes)
                {
                    return bad("type has too many children");
                }
                for (std::uint16_t c = 0; c < child_count; ++c)
                {
                    std::uint8_t child = 0;
                    if (!types.u8(child))
                    {
                        return bad(types.error);
                    }
                    if (child >= final_count)
                    {
                        return bad("type references an unknown child index");
                    }
                    desc.children.push_back(TypeId{child});
                }
                if (!types.u16(field_count))
                {
                    return bad(types.error);
                }
                if (field_count > 64)
                {
                    return bad("struct has too many fields");
                }
                for (std::uint16_t f = 0; f < field_count; ++f)
                {
                    StructFieldDesc field;
                    std::uint8_t field_type = 0;
                    if (!types.str(field.name, limits.max_string_bytes, false) ||
                        !types.u8(field_type) || !types.u16(field.word_offset) ||
                        !types.u16(field.word_count))
                    {
                        return bad(types.error.empty() ? "type section is truncated" : types.error);
                    }
                    if (field_type >= final_count)
                    {
                        return bad("struct field references an unknown type");
                    }
                    field.type = TypeId{field_type};
                    desc.fields.push_back(std::move(field));
                }
                if (!types.u16(member_count))
                {
                    return bad(types.error);
                }
                if (member_count > 4096)
                {
                    return bad("enum has too many members");
                }
                for (std::uint16_t m = 0; m < member_count; ++m)
                {
                    std::string member;
                    if (!types.str(member, limits.max_string_bytes, false))
                    {
                        return bad(types.error);
                    }
                    desc.members.push_back(std::move(member));
                }
                if (!types.u16(desc.word_count))
                {
                    return bad(types.error);
                }
                if (desc.form == TypeForm::Class)
                {
                    if (!types.u16(desc.base))
                    {
                        return bad(types.error);
                    }
                    for (std::uint16_t m = 0; m < member_count; ++m)
                    {
                        std::uint16_t method = 0;
                        if (!types.u16(method))
                        {
                            return bad(types.error);
                        }
                        desc.methods.push_back(method);
                    }
                }
                if (desc.word_count > kStructMaxWords)
                {
                    return bad("struct word count exceeds 8");
                }
                module.types.push_back(std::move(desc));
            }
            if (!types.finish())
            {
                return bad(types.error);
            }
        }
        {
            Reader code = reader_for(kSectionCode);
            std::uint32_t count = 0;
            if (!code.u32(count))
            {
                return bad(code.error);
            }
            if (count > limits.max_code)
            {
                return bad("module code section exceeds configured limit");
            }
            if (static_cast<std::size_t>(count) * 8u > code.remaining())
            {
                return bad("module code section is truncated");
            }
            module.code.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                std::uint8_t op = 0;
                std::uint8_t flags8 = 0;
                std::uint16_t a = 0;
                std::uint32_t b = 0;
                if (!code.u8(op) || !code.u8(flags8) || !code.u16(a) || !code.u32(b))
                {
                    return bad(code.error);
                }
                Instruction ins;
                ins.op = static_cast<Op>(op);
                ins.flags = flags8;
                ins.a = a;
                ins.b = b;
                module.code.push_back(ins);
            }
            if (!code.finish())
            {
                return bad(code.error);
            }
        }
        {
            Reader constants = reader_for(kSectionConstants);
            std::uint32_t count = 0;
            if (!constants.u32(count))
            {
                return bad(constants.error);
            }
            if (count > limits.max_constants)
            {
                return bad("module constant count exceeds configured limit");
            }
            for (std::uint32_t i = 0; i < count; ++i)
            {
                ConstantValue value;
                if (!constants.constant(value, module, has_type_section, limits, 0))
                {
                    return bad(constants.error);
                }
                module.constants.push_back(std::move(value));
            }
            if (!constants.finish())
            {
                return bad(constants.error);
            }
        }
        {
            Reader states = reader_for(kSectionStates);
            std::uint32_t count = 0;
            if (!states.u32(count))
            {
                return bad(states.error);
            }
            if (count > limits.max_states)
            {
                return bad("module state count exceeds configured limit");
            }
            for (std::uint32_t i = 0; i < count; ++i)
            {
                StateField field;
                std::uint8_t type_raw = 0;
                std::uint8_t state_flags = 0;
                std::uint32_t formerly_count = 0;
                if (!states.str(field.name, limits.max_string_bytes, false) ||
                    !states.u8(type_raw) || !states.u8(state_flags) ||
                    !states.u32(formerly_count))
                {
                    return bad(states.error);
                }
                if (type_raw >= module.types.size())
                {
                    if (type_raw > static_cast<std::uint8_t>(TypeKind::String) && !has_type_section)
                    {
                        return bad("module is missing type section");
                    }
                    return bad("state field has unknown type");
                }
                field.type = TypeId{type_raw};
                if ((state_flags & ~7u) != 0)
                {
                    return bad("state field has unknown flags");
                }
                field.has_default = (state_flags & 1) != 0;
                field.serializable = (state_flags & 2) != 0;
                field.abi_compatible = (state_flags & 4) != 0;
                if (formerly_count > limits.max_states)
                {
                    return bad("state field has too many formerly names");
                }
                for (std::uint32_t j = 0; j < formerly_count; ++j)
                {
                    std::string old_name;
                    if (!states.str(old_name, limits.max_string_bytes, false))
                    {
                        return bad(states.error);
                    }
                    field.formerly.push_back(std::move(old_name));
                }
                if (!states.constant(field.default_value, module, has_type_section, limits, 0))
                {
                    return bad(states.error);
                }
                if (field.default_value.type != field.type)
                {
                    return bad("state default type does not match field type");
                }
                module.states.push_back(std::move(field));
            }
            if (!states.finish())
            {
                return bad(states.error);
            }
        }
        {
            Reader imports = reader_for(kSectionImports);
            std::uint32_t count = 0;
            if (!imports.u32(count))
            {
                return bad(imports.error);
            }
            if (count > limits.max_imports)
            {
                return bad("module import count exceeds configured limit");
            }
            for (std::uint32_t i = 0; i < count; ++i)
            {
                HostImport imp;
                if (!imports.str(imp.name, limits.max_string_bytes, false) ||
                    !imports.sig(imp.signature, module, has_type_section, limits))
                {
                    return bad(imports.error);
                }
                module.imports.push_back(std::move(imp));
            }
            if (!imports.finish())
            {
                return bad(imports.error);
            }
        }
        {
            Reader functions = reader_for(kSectionFunctions);
            std::uint32_t count = 0;
            if (!functions.u32(count))
            {
                return bad(functions.error);
            }
            if (count > limits.max_functions)
            {
                return bad("module function count exceeds configured limit");
            }
            for (std::uint32_t i = 0; i < count; ++i)
            {
                Function fn;
                std::uint32_t local_count = 0;
                if (!functions.str(fn.name, limits.max_string_bytes, false) ||
                    !functions.sig(fn.signature, module, has_type_section, limits) ||
                    !functions.u32(local_count))
                {
                    return bad(functions.error);
                }
                if (local_count > limits.max_locals || local_count > functions.remaining())
                {
                    return bad("function local table is invalid");
                }
                for (std::uint32_t j = 0; j < local_count; ++j)
                {
                    TypeId type = kTypeNone;
                    if (!functions.type_id(module, has_type_section, type))
                    {
                        return bad(functions.error);
                    }
                    fn.locals.push_back(type);
                }
                if (fn.locals.size() < fn.signature.params.size())
                {
                    return bad("function local table is missing parameters");
                }
                for (std::size_t p = 0; p < fn.signature.params.size(); ++p)
                {
                    if (fn.locals[p] != fn.signature.params[p])
                    {
                        return bad("function parameter types do not match local table");
                    }
                }
                if (!functions.u32(fn.code_offset) || !functions.u32(fn.code_count) ||
                    !functions.u32(fn.max_stack) || !functions.u32(fn.flags))
                {
                    return bad(functions.error);
                }
                if ((fn.flags & ~kFunctionFlagCells) != 0)
                {
                    return bad("function has unknown flags");
                }
                if ((fn.flags & kFunctionFlagCells) != 0)
                {
                    std::uint16_t cell_count = 0;
                    if (!functions.u16(cell_count))
                    {
                        return bad(functions.error.empty() ? "function cell table is truncated"
                                                           : functions.error);
                    }
                    if (cell_count > local_count)
                    {
                        return bad("function cell table is invalid");
                    }
                    for (std::uint16_t n = 0; n < cell_count; ++n)
                    {
                        std::uint16_t slot = 0;
                        if (!functions.u16(slot))
                        {
                            return bad(functions.error);
                        }
                        if (slot >= local_count)
                        {
                            return bad("function cell slot is out of range");
                        }
                        fn.cell_slots.push_back(slot);
                    }
                    std::uint16_t capture_count = 0;
                    if (!functions.u16(capture_count))
                    {
                        return bad(functions.error.empty() ? "function capture table is truncated"
                                                           : functions.error);
                    }
                    if (capture_count > cell_count)
                    {
                        return bad("function capture table is invalid");
                    }
                    for (std::uint16_t n = 0; n < capture_count; ++n)
                    {
                        std::uint16_t slot = 0;
                        std::uint16_t from = 0;
                        if (!functions.u16(slot) || !functions.u16(from))
                        {
                            return bad(functions.error);
                        }
                        if (slot >= local_count)
                        {
                            return bad("function capture slot is out of range");
                        }
                        fn.capture_slots.push_back(slot);
                        fn.capture_from.push_back(from);
                    }
                }
                if (fn.max_stack == 0 || fn.max_stack > limits.max_stack)
                {
                    return bad("function max_stack is out of range");
                }
                if (fn.code_count == 0)
                {
                    return bad("function has empty code");
                }
                module.functions.push_back(std::move(fn));
            }
            if (!functions.finish())
            {
                return bad(functions.error);
            }
        }
        {
            Reader exports = reader_for(kSectionExports);
            std::uint32_t count = 0;
            if (!exports.u32(count))
            {
                return bad(exports.error);
            }
            if (count > limits.max_exports)
            {
                return bad("module export count exceeds configured limit");
            }
            for (std::uint32_t i = 0; i < count; ++i)
            {
                Export ex;
                if (!exports.str(ex.name, limits.max_string_bytes, false) ||
                    !exports.u32(ex.function))
                {
                    return bad(exports.error);
                }
                if (ex.function >= module.functions.size())
                {
                    return bad("export references an invalid function");
                }
                module.exports.push_back(std::move(ex));
            }
            if (!exports.finish())
            {
                return bad(exports.error);
            }
        }
        {
            Reader lines = reader_for(kSectionLines);
            std::uint32_t count = 0;
            if (!lines.u32(count))
            {
                return bad(lines.error);
            }
            if (count != module.functions.size())
            {
                return bad("line table function count mismatch");
            }
            for (std::uint32_t i = 0; i < count; ++i)
            {
                std::uint32_t line_count = 0;
                if (!lines.u32(line_count))
                {
                    return bad(lines.error);
                }
                // Zero encodes a stripped table; partial tables are invalid.
                if (line_count != 0 && line_count != module.functions[i].code_count)
                {
                    return bad("line table entry count mismatch");
                }
                module.functions[i].lines.reserve(line_count);
                for (std::uint32_t j = 0; j < line_count; ++j)
                {
                    std::uint32_t line = 0;
                    std::uint32_t column = 0;
                    if (!lines.u32(line) || !lines.u32(column))
                    {
                        return bad(lines.error);
                    }
                    if (line == 0 || column == 0)
                    {
                        return bad("line table contains an invalid location");
                    }
                    module.functions[i].lines.push_back(LineInfo{line, column});
                }
            }
            if (lines.remaining() != 0)
            {
                std::uint32_t function_count = 0;
                if (!lines.u32(function_count) || function_count != module.functions.size())
                {
                    return bad("line table debug trailer does not match");
                }
                for (Function &fn : module.functions)
                {
                    std::uint16_t source_index = 0;
                    std::uint32_t local_count = 0;
                    if (!lines.u16(source_index) || !lines.u32(local_count) ||
                        local_count > limits.max_locals)
                    {
                        return bad(lines.error.empty() ? "line table debug trailer is truncated"
                                                       : lines.error);
                    }
                    if (!module.sources.empty() && source_index >= module.sources.size())
                    {
                        return bad("debug source index is out of range");
                    }
                    fn.source_index = source_index;
                    fn.local_debug.resize(local_count);
                    for (LocalDebug &local : fn.local_debug)
                    {
                        std::uint8_t type_raw = 0;
                        if (!lines.str(local.name, limits.max_string_bytes, false) ||
                            !lines.u8(type_raw) || !lines.u32(local.slot) ||
                            !lines.u32(local.start) || !lines.u32(local.end))
                        {
                            return bad(lines.error);
                        }
                        local.type = TypeId{type_raw};
                        if (!type_index_valid(module, local.type))
                        {
                            return bad("debug local type is invalid");
                        }
                    }
                }
            }
            if (!lines.finish())
            {
                return bad(lines.error);
            }
        }

        if (ranges[kSectionAttributes].present)
        {
            Reader attrs = reader_for(kSectionAttributes);
            auto read_values = [&](std::vector<AttributeValue> &values) -> bool {
                std::uint16_t count = 0;
                if (!attrs.u16(count))
                {
                    return false;
                }
                values.resize(count);
                for (AttributeValue &value : values)
                {
                    std::uint16_t arg_count = 0;
                    if (!attrs.u32(value.type_index) || !attrs.u16(arg_count))
                    {
                        return false;
                    }
                    if (value.type_index >= module.attribute_types.size())
                    {
                        attrs.error = "attribute type index is out of range";
                        return false;
                    }
                    const AttributeTypeDecl &decl = module.attribute_types[value.type_index];
                    if (arg_count != decl.param_names.size())
                    {
                        attrs.error = "attribute argument count does not match its type";
                        return false;
                    }
                    value.args.resize(arg_count);
                    for (std::size_t i = 0; i < value.args.size(); ++i)
                    {
                        if (!attrs.str(value.args[i].name, limits.max_string_bytes, true) ||
                            !attrs.constant(value.args[i].value, module, has_type_section, limits,
                                            0))
                        {
                            return false;
                        }
                        if (value.args[i].name != decl.param_names[i] ||
                            value.args[i].value.type != decl.param_types[i])
                        {
                            attrs.error = "attribute argument does not match its type";
                            return false;
                        }
                    }
                }
                return true;
            };
            auto read_params = [&](std::vector<ParamRecord> &params) -> bool {
                std::uint16_t count = 0;
                if (!attrs.u16(count))
                {
                    return false;
                }
                params.resize(count);
                for (ParamRecord &param : params)
                {
                    std::uint8_t has_default = 0;
                    if (!attrs.str(param.name, limits.max_string_bytes, false) || !attrs.u8(has_default))
                    {
                        return false;
                    }
                    param.has_default = has_default != 0;
                    if (param.has_default &&
                        !attrs.constant(param.default_value, module, has_type_section, limits, 0))
                    {
                        return false;
                    }
                    if (!read_values(param.attributes))
                    {
                        return false;
                    }
                }
                return true;
            };
            auto remember_formerly = [&](const std::vector<AttributeValue> &values,
                                         std::vector<std::string> &formerly) {
                for (const AttributeValue &value : values)
                {
                    const std::string &name = module.attribute_types[value.type_index].name;
                    if (name == "formerly" ||
                        (name.size() >= 9 && name.compare(name.size() - 9, 9, ".formerly") == 0))
                    {
                        if (!value.args.empty())
                        {
                            formerly.push_back(value.args[0].value.string);
                        }
                    }
                }
            };
            std::uint32_t type_count = 0;
            if (!attrs.u32(type_count) || type_count > limits.max_functions)
            {
                return bad(attrs.error.empty() ? "attribute section is truncated" : attrs.error);
            }
            module.attribute_types.resize(type_count);
            for (AttributeTypeDecl &decl : module.attribute_types)
            {
                std::uint16_t param_count = 0;
                if (!attrs.str(decl.name, limits.max_string_bytes, false) || !attrs.u16(param_count))
                {
                    return bad(attrs.error);
                }
                decl.param_names.resize(param_count);
                decl.param_types.resize(param_count);
                for (std::size_t i = 0; i < param_count; ++i)
                {
                    std::uint8_t type_raw = 0;
                    if (!attrs.str(decl.param_names[i], limits.max_string_bytes, false) || !attrs.u8(type_raw))
                    {
                        return bad(attrs.error);
                    }
                    decl.param_types[i] = TypeId{type_raw};
                    if (!type_index_valid(module, decl.param_types[i]))
                    {
                        return bad("attribute parameter type is invalid");
                    }
                }
            }
            std::uint32_t state_count = 0;
            if (!attrs.u32(state_count) || state_count != module.states.size())
            {
                return bad("attribute section state count does not match");
            }
            for (StateField &field : module.states)
            {
                if (!read_values(field.attributes))
                {
                    return bad(attrs.error);
                }
            }
            std::uint32_t described = 0;
            if (!attrs.u32(described) || described != module.types.size())
            {
                return bad("attribute section type count does not match");
            }
            for (ModuleType &desc : module.types)
            {
                if (!read_values(desc.attributes))
                {
                    return bad(attrs.error);
                }
                remember_formerly(desc.attributes, desc.formerly);
                std::uint8_t exported = 0;
                if (!attrs.u8(exported))
                {
                    return bad(attrs.error);
                }
                desc.exported = exported != 0;
                std::uint16_t field_count = 0;
                if (!attrs.u16(field_count) || field_count != desc.fields.size())
                {
                    return bad("attribute section field count does not match");
                }
                for (StructFieldDesc &field : desc.fields)
                {
                    if (!read_values(field.attributes))
                    {
                        return bad(attrs.error);
                    }
                    remember_formerly(field.attributes, field.formerly);
                }
                std::uint16_t member_count = 0;
                if (!attrs.u16(member_count) || member_count != desc.members.size())
                {
                    return bad("attribute section member count does not match");
                }
                desc.member_attributes.resize(member_count);
                desc.member_formerly.resize(member_count);
                for (std::size_t i = 0; i < member_count; ++i)
                {
                    if (!read_values(desc.member_attributes[i]))
                    {
                        return bad(attrs.error);
                    }
                    remember_formerly(desc.member_attributes[i], desc.member_formerly[i]);
                }
            }
            std::uint32_t function_count = 0;
            if (!attrs.u32(function_count) || function_count != module.functions.size())
            {
                return bad("attribute section function count does not match");
            }
            for (Function &fn : module.functions)
            {
                if (!read_values(fn.attributes))
                {
                    return bad(attrs.error);
                }
                remember_formerly(fn.attributes, fn.formerly);
                if (!read_params(fn.parameters))
                {
                    return bad(attrs.error);
                }
            }
            std::uint32_t import_count = 0;
            if (!attrs.u32(import_count) || import_count != module.imports.size())
            {
                return bad("attribute section import count does not match");
            }
            for (HostImport &imp : module.imports)
            {
                if (!read_values(imp.attributes) || !read_params(imp.parameters))
                {
                    return bad(attrs.error);
                }
            }
            if (!attrs.finish())
            {
                return bad(attrs.error);
            }
        }

        std::string verify_error;
        if (!verify_module(module, limits, verify_error))
        {
            return bad("module verification failed: " + verify_error);
        }

        result.status = LoadStatus::Ok;
        result.module = std::move(module);
        return result;
    }

    namespace
    {
        bool struct_words_ok(const Module &module, TypeId id, const std::vector<std::uint64_t> &words,
                             std::size_t base, std::string &error)
        {
            if (!type_index_valid(module, id) || type_form(module, id) != TypeForm::Struct)
            {
                error = "struct constant has an invalid type";
                return false;
            }
            const ModuleType &desc = module.types[id.value];
            if (base + desc.word_count > words.size())
            {
                error = "struct constant is missing words";
                return false;
            }
            for (const StructFieldDesc &field : desc.fields)
            {
                if (!type_index_valid(module, field.type))
                {
                    error = "struct field type is invalid";
                    return false;
                }
                if (static_cast<std::size_t>(field.word_offset) + field.word_count > desc.word_count)
                {
                    error = "struct field layout is out of range";
                    return false;
                }
                TypeForm form = type_form(module, field.type);
                if (form == TypeForm::Struct)
                {
                    if (!struct_words_ok(module, field.type, words, base + field.word_offset, error))
                    {
                        return false;
                    }
                }
                else if (field.type == TypeKind::Bool)
                {
                    if (words[base + field.word_offset] > 1)
                    {
                        error = "struct Bool word is invalid";
                        return false;
                    }
                }
                else if (form == TypeForm::Enum)
                {
                    if (words[base + field.word_offset] >=
                        module.types[field.type.value].members.size())
                    {
                        error = "struct enum ordinal is invalid";
                        return false;
                    }
                }
            }
            return true;
        }

        bool constant_ok(const Module &module, const ConstantValue &value, std::string &error, int depth)
        {
            if (depth > 64)
            {
                error = "constant nesting is too deep";
                return false;
            }
            if (!type_index_valid(module, value.type))
            {
                error = "constant has an invalid type";
                return false;
            }
            if (is_primitive(value.type))
            {
                if (value.type == TypeKind::String && !is_valid_utf8(value.string))
                {
                    error = "string constant is not valid UTF-8";
                    return false;
                }
                return true;
            }
            const ModuleType &desc = module.types[value.type.value];
            switch (desc.form)
            {
            case TypeForm::Enum:
                if (value.tag >= desc.members.size())
                {
                    error = "enum constant ordinal is out of range";
                    return false;
                }
                return true;
            case TypeForm::Variant:
                error = "payload enums cannot be serialized as constants";
                return false;
            case TypeForm::Struct:
                if (value.words.size() != desc.word_count)
                {
                    error = "struct constant word count does not match the type";
                    return false;
                }
                return struct_words_ok(module, value.type, value.words, 0, error);
            case TypeForm::Optional:
                if (desc.children.size() != 1)
                {
                    error = "optional type is malformed";
                    return false;
                }
                if (value.tag > 1)
                {
                    error = "optional constant tag is invalid";
                    return false;
                }
                if (value.tag == 0)
                {
                    return value.items.empty();
                }
                if (value.items.size() != 1 || value.items[0].type != desc.children[0])
                {
                    error = "optional constant does not match its inner type";
                    return false;
                }
                return constant_ok(module, value.items[0], error, depth + 1);
            case TypeForm::Result:
                if (desc.children.size() != 2 || value.tag > 1 || value.items.size() != 1)
                {
                    error = "result constant does not match its type";
                    return false;
                }
                if (value.items[0].type != desc.children[value.tag == 1 ? 0 : 1])
                {
                    error = "result constant payload has the wrong type";
                    return false;
                }
                return constant_ok(module, value.items[0], error, depth + 1);
            case TypeForm::Tuple:
                if (value.items.size() != desc.children.size())
                {
                    error = "tuple constant length does not match its type";
                    return false;
                }
                for (std::size_t i = 0; i < value.items.size(); ++i)
                {
                    if (value.items[i].type != desc.children[i] ||
                        !constant_ok(module, value.items[i], error, depth + 1))
                    {
                        if (error.empty())
                        {
                            error = "tuple constant element has the wrong type";
                        }
                        return false;
                    }
                }
                return true;
            case TypeForm::Array:
                if (desc.children.size() != 1)
                {
                    error = "array constant does not match its type";
                    return false;
                }
                for (const ConstantValue &item : value.items)
                {
                    if (item.type != desc.children[0] ||
                        !constant_ok(module, item, error, depth + 1))
                    {
                        if (error.empty())
                        {
                            error = "array constant element has the wrong type";
                        }
                        return false;
                    }
                }
                return true;
            case TypeForm::Map:
                if (desc.children.size() != 2 || (value.items.size() % 2) != 0)
                {
                    error = "map constant does not match its type";
                    return false;
                }
                for (std::size_t i = 0; i < value.items.size(); i += 2)
                {
                    if (value.items[i].type != desc.children[0] ||
                        value.items[i + 1].type != desc.children[1] ||
                        !constant_ok(module, value.items[i], error, depth + 1) ||
                        !constant_ok(module, value.items[i + 1], error, depth + 1))
                    {
                        if (error.empty())
                        {
                            error = "map constant entry has the wrong type";
                        }
                        return false;
                    }
                }
                return true;
            case TypeForm::Class:
                error = "class values are not constants";
                return false;
            case TypeForm::Function:
                return value.items.empty() && value.words.empty() && value.tag == 0;
            case TypeForm::Handle:
                return value.items.empty() && value.words.empty() && value.tag == 0;
            case TypeForm::Primitive:
                break;
            }
            error = "constant has an invalid type";
            return false;
        }

        bool validate_type_table(const Module &module, std::string &error)
        {
            if (module.types.size() < kTypePrimitiveCount || module.types.size() > kMaxModuleTypes)
            {
                error = "module type table is missing its primitive types";
                return false;
            }
            const TypeKind kinds[] = {TypeKind::None, TypeKind::Bool, TypeKind::Int, TypeKind::Float,
                                      TypeKind::String};
            for (std::uint16_t i = 0; i < kTypePrimitiveCount; ++i)
            {
                const ModuleType &desc = module.types[i];
                if (desc.form != TypeForm::Primitive || desc.primitive != kinds[i] ||
                    desc.name != type_name(kinds[i]) || !desc.children.empty() ||
                    !desc.fields.empty() || !desc.members.empty() || desc.word_count != 0)
                {
                    error = "primitive type table is malformed";
                    return false;
                }
            }
            std::unordered_set<std::string> names;
            for (std::uint16_t i = 0; i < kTypePrimitiveCount; ++i)
            {
                names.insert(module.types[i].name);
            }
            for (std::size_t index = kTypePrimitiveCount; index < module.types.size(); ++index)
            {
                const ModuleType &desc = module.types[index];
                if (desc.word_count > kStructMaxWords)
                {
                    error = "struct word count exceeds 8";
                    return false;
                }
                for (TypeId child : desc.children)
                {
                    if (!type_index_valid(module, child))
                    {
                        error = "type references an unknown child index";
                        return false;
                    }
                }
                if (!desc.name.empty())
                {
                    if (!is_valid_utf8(desc.name))
                    {
                        error = "type name is not valid UTF-8";
                        return false;
                    }
                    if (!names.insert(desc.name).second)
                    {
                        error = "duplicate type name '" + desc.name + "'";
                        return false;
                    }
                }
                if (desc.form == TypeForm::Optional)
                {
                    if (desc.children.size() != 1 || !desc.fields.empty() || !desc.members.empty() ||
                        desc.word_count != 0 || !desc.name.empty())
                    {
                        error = "optional type is malformed";
                        return false;
                    }
                }
                else if (desc.form == TypeForm::Result)
                {
                    if (desc.children.size() != 2 || !desc.fields.empty() || !desc.members.empty() ||
                        desc.word_count != 0 || !desc.name.empty())
                    {
                        error = "result type is malformed";
                        return false;
                    }
                }
                else if (desc.form == TypeForm::Tuple)
                {
                    if (desc.children.empty() || !desc.fields.empty() || !desc.members.empty() ||
                        desc.word_count != 0 || !desc.name.empty())
                    {
                        error = "tuple type is malformed";
                        return false;
                    }
                }
                else if (desc.form == TypeForm::Array)
                {
                    if (desc.children.size() != 1 || !desc.fields.empty() || !desc.members.empty() ||
                        desc.word_count != 0 || !desc.name.empty())
                    {
                        error = "array type is malformed";
                        return false;
                    }
                }
                else if (desc.form == TypeForm::Map)
                {
                    if (desc.children.size() != 2 || !desc.fields.empty() || !desc.members.empty() ||
                        desc.word_count != 0 || !desc.name.empty())
                    {
                        error = "map type is malformed";
                        return false;
                    }
                    TypeId key = desc.children[0];
                    bool key_ok = is_primitive(key) && (key == TypeKind::Int || key == TypeKind::Bool ||
                                                        key == TypeKind::String);
                    if (!key_ok && type_index_valid(module, key) &&
                        module.types[key.value].form == TypeForm::Enum)
                    {
                        key_ok = true;
                    }
                    if (!key_ok)
                    {
                        error = "map keys must be Int, Bool, String, or an enum";
                        return false;
                    }
                }
                else if (desc.form == TypeForm::Enum || desc.form == TypeForm::Variant)
                {
                    const bool payload = desc.form == TypeForm::Variant;
                    if (desc.name.empty() || desc.members.empty() || !desc.fields.empty() ||
                        (payload ? desc.word_count != 0 || desc.children.size() != desc.members.size() ||
                                       !std::all_of(desc.children.begin(), desc.children.end(), [&](TypeId t) {
                                           const auto form = type_form(module, t);
                                           return is_primitive(t) || form == TypeForm::Enum ||
                                                  form == TypeForm::Struct;
                                       }) ||
                                       std::none_of(desc.children.begin(), desc.children.end(),
                                                    [](TypeId t) { return t != kTypeNone; })
                                 : desc.word_count != 1 || !desc.children.empty()))
                    {
                        error = "enum type is malformed";
                        return false;
                    }
                    std::unordered_set<std::string> members;
                    for (const std::string &member : desc.members)
                    {
                        if (member.empty() || !is_valid_utf8(member) || !members.insert(member).second)
                        {
                            error = "enum '" + desc.name + "' has a duplicate or invalid member";
                            return false;
                        }
                    }
                }
                else if (desc.form == TypeForm::Class)
                {
                    if (desc.name.empty() || !desc.children.empty() || desc.word_count != 0 ||
                        desc.methods.size() != desc.members.size())
                    {
                        error = "class type is malformed";
                        return false;
                    }
                    if (desc.base != 0xFFFF)
                    {
                        if (!type_index_valid(module, TypeId{desc.base}) ||
                            module.types[desc.base].form != TypeForm::Class)
                        {
                            error = "class '" + desc.name + "' has an invalid base";
                            return false;
                        }
                        TypeId cursor{desc.base};
                        for (int guard = 0; guard < 64; ++guard)
                        {
                            if (cursor.value == index)
                            {
                                error = "class '" + desc.name + "' inherits from itself";
                                return false;
                            }
                            std::uint16_t next = module.types[cursor.value].base;
                            if (next == 0xFFFF)
                            {
                                break;
                            }
                            if (!type_index_valid(module, TypeId{next}))
                            {
                                error = "class '" + desc.name + "' has an invalid base";
                                return false;
                            }
                            cursor = TypeId{next};
                        }
                    }
                    std::unordered_set<std::string> fields;
                    std::size_t inherited = 0;
                    if (desc.base != 0xFFFF)
                    {
                        inherited = module.types[desc.base].fields.size();
                        if (desc.fields.size() < inherited)
                        {
                            error = "class '" + desc.name + "' is missing inherited fields";
                            return false;
                        }
                    }
                    for (std::size_t f = 0; f < desc.fields.size(); ++f)
                    {
                        const StructFieldDesc &field = desc.fields[f];
                        if (field.name.empty() || !is_valid_utf8(field.name) ||
                            !fields.insert(field.name).second)
                        {
                            error = "class '" + desc.name + "' has a duplicate or invalid field";
                            return false;
                        }
                        if (!type_index_valid(module, field.type) || field.word_count != 0)
                        {
                            error = "class '" + desc.name + "' has an invalid field";
                            return false;
                        }
                        if (field.word_offset >= module.constants.size() ||
                            module.constants[field.word_offset].type != field.type)
                        {
                            error = "class field default does not match its type";
                            return false;
                        }
                        if (f < inherited &&
                            (module.types[desc.base].fields[f].name != field.name ||
                             module.types[desc.base].fields[f].type != field.type))
                        {
                            error = "class '" + desc.name + "' changed an inherited field";
                            return false;
                        }
                    }
                    std::unordered_set<std::string> methods;
                    for (std::size_t m = 0; m < desc.members.size(); ++m)
                    {
                        if (desc.members[m].empty() || !methods.insert(desc.members[m]).second)
                        {
                            error = "class '" + desc.name + "' has a duplicate method";
                            return false;
                        }
                        if (desc.methods[m] >= module.functions.size())
                        {
                            error = "class '" + desc.name + "' method is out of range";
                            return false;
                        }
                    }
                }
                else if (desc.form == TypeForm::Struct)
                {
                    if (desc.name.empty() || !desc.children.empty() || !desc.members.empty())
                    {
                        error = "struct type is malformed";
                        return false;
                    }
                    std::unordered_set<std::string> fields;
                    for (const StructFieldDesc &field : desc.fields)
                    {
                        if (field.name.empty() || !is_valid_utf8(field.name) ||
                            !fields.insert(field.name).second)
                        {
                            error = "struct '" + desc.name + "' has a duplicate or invalid field";
                            return false;
                        }
                        if (!type_index_valid(module, field.type))
                        {
                            error = "struct field references an unknown type";
                            return false;
                        }
                    }
                }
                else if (desc.form == TypeForm::Function)
                {
                    if (desc.children.empty() || !desc.fields.empty() || !desc.members.empty() ||
                        desc.word_count != 0 || !desc.name.empty())
                    {
                        error = "function type is malformed";
                        return false;
                    }
                }
                else if (desc.form == TypeForm::Handle)
                {
                    if (desc.name.empty() || !desc.children.empty() || !desc.fields.empty() ||
                        !desc.members.empty() || desc.word_count != 0)
                    {
                        error = "handle type is malformed";
                        return false;
                    }
                }
                else
                {
                    error = "type section has an unknown type form";
                    return false;
                }
            }

            std::vector<char> color(module.types.size(), 0);
            auto visit = [&](auto &&self, std::size_t index) -> bool {
                if (color[index] == 1)
                {
                    error = "struct '" + module.types[index].name + "' contains a cycle";
                    return false;
                }
                if (color[index] == 2)
                {
                    return true;
                }
                color[index] = 1;
                if (module.types[index].form == TypeForm::Struct)
                {
                    for (const StructFieldDesc &field : module.types[index].fields)
                    {
                        if (type_form(module, field.type) == TypeForm::Struct)
                        {
                            if (!self(self, field.type.value))
                            {
                                return false;
                            }
                        }
                    }
                }
                color[index] = 2;
                return true;
            };
            for (std::size_t index = 0; index < module.types.size(); ++index)
            {
                if (!visit(visit, index))
                {
                    return false;
                }
            }

            for (std::size_t index = kTypePrimitiveCount; index < module.types.size(); ++index)
            {
                const ModuleType &desc = module.types[index];
                if (desc.form != TypeForm::Struct)
                {
                    continue;
                }
                std::uint16_t cursor = 0;
                for (const StructFieldDesc &field : desc.fields)
                {
                    std::uint16_t words = 0;
                    TypeForm form = type_form(module, field.type);
                    if (field.type == TypeKind::Int || field.type == TypeKind::Float ||
                        field.type == TypeKind::Bool || form == TypeForm::Enum)
                    {
                        words = 1;
                    }
                    else if (form == TypeForm::Struct)
                    {
                        words = module.types[field.type.value].word_count;
                    }
                    else
                    {
                        error = "struct '" + desc.name + "' has a field type that is not allowed";
                        return false;
                    }
                    if (field.word_count != words || field.word_offset != cursor)
                    {
                        error = "struct '" + desc.name + "' has an inconsistent field layout";
                        return false;
                    }
                    if (static_cast<std::uint32_t>(cursor) + words > kStructMaxWords)
                    {
                        error = "struct word count exceeds 8";
                        return false;
                    }
                    cursor = static_cast<std::uint16_t>(cursor + words);
                }
                if (cursor != desc.word_count)
                {
                    error = "struct '" + desc.name + "' word count does not match its fields";
                    return false;
                }
            }
            return true;
        }
    } // namespace

    bool verify_module(const Module &module, const ModuleLimits &limits, std::string &error)
    {
        auto fail = [&](const std::string &message) {
            error = message;
            return false;
        };

        if (!validate_type_table(module, error))
        {
            return false;
        }
        if (module.name.empty() || !is_valid_utf8(module.name))
        {
            return fail("invalid module name");
        }
        if (module.sources.empty())
        {
            return fail("module has no source names");
        }
        for (const std::string &source : module.sources)
        {
            if (source.empty() || !is_valid_utf8(source))
            {
                return fail("invalid source name");
            }
        }

        std::unordered_set<std::string> names;
        for (const StateField &field : module.states)
        {
            if (field.name.empty() || !is_valid_utf8(field.name))
            {
                return fail("invalid state name");
            }
            if (!names.insert("s:" + field.name).second)
            {
                return fail("duplicate state name");
            }
            if (!type_index_valid(module, field.type) || field.default_value.type != field.type)
            {
                return fail("state default does not match field type");
            }
            if (!constant_ok(module, field.default_value, error, 0))
            {
                return false;
            }
        }
        names.clear();
        for (const HostImport &imp : module.imports)
        {
            if (imp.name.empty() || !is_valid_utf8(imp.name))
            {
                return fail("invalid import name");
            }
            if (!names.insert(imp.name).second)
            {
                return fail("duplicate import name");
            }
            for (TypeId type : imp.signature.params)
            {
                if (!is_abi_type(module, type))
                {
                    return fail("invalid import parameter type");
                }
            }
            if (!is_abi_return(module, imp.signature.ret))
            {
                return fail("invalid import return type");
            }
        }
        names.clear();
        for (const Function &fn : module.functions)
        {
            if (fn.name.empty() || !is_valid_utf8(fn.name))
            {
                return fail("invalid function name");
            }
            if (!names.insert(fn.name).second)
            {
                return fail("duplicate function name");
            }
            for (const HostImport &imp : module.imports)
            {
                if (imp.name == fn.name)
                {
                    return fail("function name collides with an import name");
                }
            }
            if (fn.locals.size() < fn.signature.params.size())
            {
                return fail("function local table is too short");
            }
            for (std::size_t i = 0; i < fn.signature.params.size(); ++i)
            {
                if (fn.locals[i] != fn.signature.params[i])
                {
                    return fail("function parameter types do not match locals");
                }
            }
            for (TypeId type : fn.signature.params)
            {
                if (!type_index_valid(module, type))
                {
                    return fail("invalid function parameter type");
                }
            }
            if (!type_index_valid(module, fn.signature.ret))
            {
                return fail("invalid function return type");
            }
            for (TypeId type : fn.locals)
            {
                if (!type_index_valid(module, type))
                {
                    return fail("invalid function local type");
                }
            }
            if ((fn.flags & ~kFunctionFlagCells) != 0)
            {
                return fail("function has unknown flags");
            }
            if ((fn.flags & kFunctionFlagCells) == 0 &&
                (!fn.cell_slots.empty() || !fn.capture_slots.empty()))
            {
                return fail("function cell table is missing");
            }
            if (fn.capture_slots.size() != fn.capture_from.size())
            {
                return fail("function capture table is invalid");
            }
            std::unordered_set<std::uint16_t> cell_set;
            for (std::uint16_t slot : fn.cell_slots)
            {
                if (slot >= fn.locals.size() || !cell_set.insert(slot).second)
                {
                    return fail("function cell slot is out of range");
                }
            }
            for (std::uint16_t slot : fn.capture_slots)
            {
                if (cell_set.find(slot) == cell_set.end())
                {
                    return fail("function capture is not a cell");
                }
            }
        }
        names.clear();
        for (const Export &ex : module.exports)
        {
            if (ex.name.empty() || !is_valid_utf8(ex.name))
            {
                return fail("invalid export name");
            }
            if (!names.insert(ex.name).second)
            {
                return fail("duplicate export name");
            }
            if (ex.function >= module.functions.size())
            {
                return fail("export references an invalid function");
            }
            const Function &fn = module.functions[ex.function];
            for (TypeId type : fn.signature.params)
            {
                if (!is_abi_type(module, type))
                {
                    return fail("export parameter type is not boundary-compatible");
                }
            }
            if (!is_abi_return(module, fn.signature.ret))
            {
                return fail("export return type is not boundary-compatible");
            }
        }
        for (const ConstantValue &value : module.constants)
        {
            if (!constant_ok(module, value, error, 0))
            {
                return false;
            }
        }

        std::uint32_t expected_offset = 0;
        for (const Function &fn : module.functions)
        {
            if (fn.code_offset != expected_offset)
            {
                return fail("function code ranges must be contiguous");
            }
            if (fn.code_count == 0 ||
                static_cast<std::uint64_t>(fn.code_offset) + fn.code_count > module.code.size())
            {
                return fail("function code range is out of bounds");
            }
            if (!fn.lines.empty() && fn.lines.size() != fn.code_count)
            {
                return fail("function line table length mismatch");
            }
            if (fn.max_stack == 0 || fn.max_stack > limits.max_stack)
            {
                return fail("function max_stack is out of range");
            }
            expected_offset = fn.code_offset + fn.code_count;
        }
        if (expected_offset != module.code.size())
        {
            return fail("function code ranges do not cover the code section");
        }

        for (const Function &fn : module.functions)
        {
            const std::uint32_t count = fn.code_count;
            const std::uint32_t offset = fn.code_offset;
            std::vector<char> visited(count, 0);
            std::vector<std::vector<TypeId>> stacks(count);
            std::vector<std::uint32_t> worklist;
            visited[0] = 1;
            worklist.push_back(0);

            auto enqueue = [&](std::uint32_t rel, const std::vector<TypeId> &stack) -> bool {
                if (rel >= count)
                {
                    return fail("control flow falls past the end of a function");
                }
                if (!visited[rel])
                {
                    visited[rel] = 1;
                    stacks[rel] = stack;
                    worklist.push_back(rel);
                    return true;
                }
                if (stacks[rel] != stack)
                {
                    return fail("inconsistent operand stack types at control-flow join");
                }
                return true;
            };

            while (!worklist.empty())
            {
                std::uint32_t rel = worklist.back();
                worklist.pop_back();
                std::vector<TypeId> stack = stacks[rel];
                const Instruction &ins = module.code[offset + rel];
                if (ins.flags != 0)
                {
                    return fail("instruction has nonzero reserved flags");
                }
                auto push = [&](TypeId type) -> bool {
                    stack.push_back(type);
                    if (stack.size() > fn.max_stack || stack.size() > limits.max_stack)
                    {
                        return fail("operand stack exceeds declared max_stack");
                    }
                    return true;
                };
                auto pop = [&](TypeId expected) -> bool {
                    if (stack.empty())
                    {
                        return fail("operand stack underflow");
                    }
                    TypeId actual = stack.back();
                    stack.pop_back();
                    if (actual != expected && !is_subclass(module, actual, expected))
                    {
                        return fail("operand stack type mismatch");
                    }
                    return true;
                };
                auto pop_any = [&]() -> bool {
                    if (stack.empty())
                    {
                        return fail("operand stack underflow");
                    }
                    stack.pop_back();
                    return true;
                };

                bool falls_through = true;
                switch (ins.op)
                {
                case Op::Nop:
                    break;
                case Op::PushConst:
                    if (ins.b >= module.constants.size())
                    {
                        return fail("constant index out of range");
                    }
                    if (!push(module.constants[ins.b].type))
                    {
                        return false;
                    }
                    break;
                case Op::PushBool:
                    if (ins.a > 1)
                    {
                        return fail("PushBool operand is invalid");
                    }
                    if (!push(TypeKind::Bool))
                    {
                        return false;
                    }
                    break;
                case Op::LoadLocal:
                    if (ins.a >= fn.locals.size())
                    {
                        return fail("local index out of range");
                    }
                    if (!push(fn.locals[ins.a]))
                    {
                        return false;
                    }
                    break;
                case Op::StoreLocal:
                    if (ins.a >= fn.locals.size())
                    {
                        return fail("local index out of range");
                    }
                    if (!pop(fn.locals[ins.a]))
                    {
                        return false;
                    }
                    break;
                case Op::LoadState:
                    if (ins.a >= module.states.size())
                    {
                        return fail("state index out of range");
                    }
                    if (!push(module.states[ins.a].type))
                    {
                        return false;
                    }
                    break;
                case Op::StoreState:
                    if (ins.a >= module.states.size())
                    {
                        return fail("state index out of range");
                    }
                    if (!pop(module.states[ins.a].type))
                    {
                        return false;
                    }
                    break;
                case Op::Pop:
                    if (!pop_any())
                    {
                        return false;
                    }
                    break;
                case Op::AddInt:
                case Op::SubInt:
                case Op::MulInt:
                case Op::DivInt:
                case Op::ModInt:
                    if (!pop(TypeKind::Int) || !pop(TypeKind::Int) || !push(TypeKind::Int))
                    {
                        return false;
                    }
                    break;
                case Op::NegInt:
                    if (!pop(TypeKind::Int) || !push(TypeKind::Int))
                    {
                        return false;
                    }
                    break;
                case Op::AddFloat:
                case Op::SubFloat:
                case Op::MulFloat:
                case Op::DivFloat:
                    if (!pop(TypeKind::Float) || !pop(TypeKind::Float) || !push(TypeKind::Float))
                    {
                        return false;
                    }
                    break;
                case Op::NegFloat:
                    if (!pop(TypeKind::Float) || !push(TypeKind::Float))
                    {
                        return false;
                    }
                    break;
                case Op::AddString:
                    if (!pop(TypeKind::String) || !pop(TypeKind::String) ||
                        !push(TypeKind::String))
                    {
                        return false;
                    }
                    break;
                case Op::EqInt:
                case Op::NeInt:
                case Op::LtInt:
                case Op::LeInt:
                case Op::GtInt:
                case Op::GeInt:
                    if (!pop(TypeKind::Int) || !pop(TypeKind::Int) || !push(TypeKind::Bool))
                    {
                        return false;
                    }
                    break;
                case Op::EqFloat:
                case Op::NeFloat:
                case Op::LtFloat:
                case Op::LeFloat:
                case Op::GtFloat:
                case Op::GeFloat:
                    if (!pop(TypeKind::Float) || !pop(TypeKind::Float) || !push(TypeKind::Bool))
                    {
                        return false;
                    }
                    break;
                case Op::EqBool:
                case Op::NeBool:
                    if (!pop(TypeKind::Bool) || !pop(TypeKind::Bool) || !push(TypeKind::Bool))
                    {
                        return false;
                    }
                    break;
                case Op::EqString:
                case Op::NeString:
                case Op::LtString:
                case Op::LeString:
                case Op::GtString:
                case Op::GeString:
                    if (!pop(TypeKind::String) || !pop(TypeKind::String) || !push(TypeKind::Bool))
                    {
                        return false;
                    }
                    break;
                case Op::NotBool:
                    if (!pop(TypeKind::Bool) || !push(TypeKind::Bool))
                    {
                        return false;
                    }
                    break;
                case Op::IntToFloat:
                    if (!pop(TypeKind::Int) || !push(TypeKind::Float))
                    {
                        return false;
                    }
                    break;
                case Op::Jump:
                {
                    if (ins.b < offset || ins.b >= offset + count)
                    {
                        return fail("jump target is outside the function");
                    }
                    if (!enqueue(ins.b - offset, stack))
                    {
                        return false;
                    }
                    falls_through = false;
                    break;
                }
                case Op::JumpIfFalse:
                case Op::JumpIfTrue:
                {
                    if (!pop(TypeKind::Bool))
                    {
                        return false;
                    }
                    if (ins.b < offset || ins.b >= offset + count)
                    {
                        return fail("conditional jump target is outside the function");
                    }
                    if (!enqueue(ins.b - offset, stack))
                    {
                        return false;
                    }
                    break;
                }
                case Op::Call:
                case Op::CallHost:
                {
                    const FunctionSig *sig = nullptr;
                    if (ins.op == Op::Call)
                    {
                        if (ins.b >= module.functions.size())
                        {
                            return fail("call target is out of range");
                        }
                        sig = &module.functions[ins.b].signature;
                    }
                    else
                    {
                        if (ins.b >= module.imports.size())
                        {
                            return fail("host call target is out of range");
                        }
                        sig = &module.imports[ins.b].signature;
                    }
                    for (auto it = sig->params.rbegin(); it != sig->params.rend(); ++it)
                    {
                        if (stack.empty())
                        {
                            return fail("operand stack underflow");
                        }
                        TypeId actual = stack.back();
                        stack.pop_back();
                        if (actual != *it && !is_subclass(module, actual, *it))
                        {
                            return fail("operand stack type mismatch");
                        }
                    }
                    if (!push(sig->ret))
                    {
                        return false;
                    }
                    break;
                }
                case Op::Return:
                {
                    if (!pop(fn.signature.ret))
                    {
                        return false;
                    }
                    if (!stack.empty())
                    {
                        return fail("operand stack is not empty at return");
                    }
                    falls_through = false;
                    break;
                }
                case Op::ReturnNone:
                {
                    if (fn.signature.ret != TypeKind::None || ins.a != 0 || ins.b != 0)
                    {
                        return fail("ReturnNone is only valid in a None-returning function");
                    }
                    if (!stack.empty())
                    {
                        return fail("operand stack is not empty at return");
                    }
                    falls_through = false;
                    break;
                }
                case Op::Dup:
                {
                    if (ins.a != 0 || ins.b != 0)
                    {
                        return fail("Dup has a reserved operand");
                    }
                    if (stack.empty())
                    {
                        return fail("operand stack underflow");
                    }
                    if (!push(stack.back()))
                    {
                        return false;
                    }
                    break;
                }
                case Op::NewStruct:
                case Op::GetField:
                case Op::MakeEnum:
                case Op::MakeVariant:
                case Op::TestVariant:
                case Op::UnpackVariant:
                case Op::EqValue:
                case Op::NeValue:
                case Op::MakeSome:
                case Op::MakeNone:
                case Op::IsNone:
                case Op::UnwrapOpt:
                case Op::MakeOk:
                case Op::MakeErr:
                case Op::IsOk:
                case Op::UnwrapOk:
                case Op::ReturnIfErr:
                case Op::MakeTuple:
                case Op::GetTuple:
                {
                    if (ins.b >= module.types.size())
                    {
                        return fail("type index out of range");
                    }
                    TypeId type{static_cast<std::uint16_t>(ins.b)};
                    const ModuleType &desc = module.types[type.value];
                    auto take = [&](TypeId &out) -> bool {
                        if (stack.empty())
                        {
                            return fail("operand stack underflow");
                        }
                        out = stack.back();
                        stack.pop_back();
                        return true;
                    };
                    if (ins.op == Op::NewStruct)
                    {
                        if (desc.form != TypeForm::Struct)
                        {
                            return fail("NewStruct type is not a struct");
                        }
                        for (auto it = desc.fields.rbegin(); it != desc.fields.rend(); ++it)
                        {
                            if (!pop(it->type))
                            {
                                return false;
                            }
                        }
                        if (!push(type))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::GetField)
                    {
                        if (desc.form != TypeForm::Struct || ins.a >= desc.fields.size())
                        {
                            return fail("GetField is invalid");
                        }
                        if (!pop(type) || !push(desc.fields[ins.a].type))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::MakeEnum)
                    {
                        if (desc.form != TypeForm::Enum || ins.a >= desc.members.size())
                        {
                            return fail("MakeEnum is invalid");
                        }
                        if (!push(type))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::MakeVariant || ins.op == Op::TestVariant ||
                             ins.op == Op::UnpackVariant)
                    {
                        if (desc.form != TypeForm::Variant || ins.flags != 0 ||
                            ins.a >= desc.children.size())
                            return fail("invalid payload enum instruction");
                        const TypeId payload = desc.children[ins.a];
                        if (ins.op == Op::MakeVariant)
                        {
                            if ((payload != kTypeNone && !pop(payload)) || !push(type))
                                return fail("invalid payload enum constructor stack");
                        }
                        else if (ins.op == Op::TestVariant)
                        {
                            if (!pop(type) || !push(kTypeBool)) return false;
                        }
                        else if (payload == kTypeNone || !pop(type) || !push(payload))
                            return fail("invalid payload enum extraction");
                    }
                    else if (ins.op == Op::EqValue || ins.op == Op::NeValue)
                    {
                        TypeId right;
                        TypeId left;
                        if (!take(right) || !take(left))
                        {
                            return false;
                        }
                        if (left != right)
                        {
                            return fail("equality operands have different types");
                        }
                        if (!push(TypeKind::Bool))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::MakeSome)
                    {
                        if (desc.form != TypeForm::Optional || desc.children.size() != 1 ||
                            !pop(desc.children[0]) || !push(type))
                        {
                            return fail(desc.form == TypeForm::Optional ? "operand stack type mismatch"
                                                                        : "MakeSome type is not optional");
                        }
                    }
                    else if (ins.op == Op::MakeNone)
                    {
                        if (desc.form != TypeForm::Optional || ins.a != 0 || !push(type))
                        {
                            return fail("MakeNone type is not optional");
                        }
                    }
                    else if (ins.op == Op::IsNone)
                    {
                        if (desc.form != TypeForm::Optional || !pop(type) || !push(TypeKind::Bool))
                        {
                            return fail("IsNone operand is not optional");
                        }
                    }
                    else if (ins.op == Op::UnwrapOpt)
                    {
                        if (desc.form != TypeForm::Optional || desc.children.size() != 1 ||
                            !pop(type) || !push(desc.children[0]))
                        {
                            return fail("UnwrapOpt operand is not optional");
                        }
                    }
                    else if (ins.op == Op::MakeOk || ins.op == Op::MakeErr)
                    {
                        TypeId payload = desc.children.size() == 2
                                             ? desc.children[ins.op == Op::MakeOk ? 0 : 1]
                                             : TypeId{};
                        if (desc.form != TypeForm::Result || desc.children.size() != 2 ||
                            !pop(payload) || !push(type))
                        {
                            return fail("result constructor is invalid");
                        }
                    }
                    else if (ins.op == Op::IsOk)
                    {
                        if (desc.form != TypeForm::Result || !pop(type) || !push(TypeKind::Bool))
                        {
                            return fail("IsOk operand is not a result");
                        }
                    }
                    else if (ins.op == Op::UnwrapOk)
                    {
                        if (desc.form != TypeForm::Result || desc.children.size() != 2 ||
                            !pop(type) || !push(desc.children[0]))
                        {
                            return fail("UnwrapOk operand is not a result");
                        }
                    }
                    else if (ins.op == Op::ReturnIfErr)
                    {
                        if (desc.form != TypeForm::Result || desc.children.size() != 2 ||
                            fn.signature.ret != type)
                        {
                            return fail("ReturnIfErr type does not match the function result");
                        }
                        TypeId inner;
                        if (!take(inner))
                        {
                            return false;
                        }
                        if (!type_index_valid(module, inner) ||
                            type_form(module, inner) != TypeForm::Result ||
                            module.types[inner.value].children.size() != 2 ||
                            module.types[inner.value].children[1] != desc.children[1])
                        {
                            return fail("ReturnIfErr error type does not match");
                        }
                        if (!push(module.types[inner.value].children[0]))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::MakeTuple)
                    {
                        if (desc.form != TypeForm::Tuple || ins.a != desc.children.size())
                        {
                            return fail("MakeTuple type does not match its elements");
                        }
                        for (auto it = desc.children.rbegin(); it != desc.children.rend(); ++it)
                        {
                            if (!pop(*it))
                            {
                                return false;
                            }
                        }
                        if (!push(type))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::GetTuple)
                    {
                        if (desc.form != TypeForm::Tuple || ins.a >= desc.children.size() ||
                            !pop(type) || !push(desc.children[ins.a]))
                        {
                            return fail("GetTuple is invalid");
                        }
                    }
                    break;
                }
                case Op::NewArray:
                case Op::ArrayGet:
                case Op::ArraySet:
                case Op::ArrayPush:
                case Op::ArrayLen:
                case Op::NewMap:
                case Op::MapGet:
                case Op::MapSet:
                case Op::MapGetOpt:
                case Op::MapLen:
                case Op::MapKeyAt:
                case Op::MapValueAt:
                {
                    if (ins.b >= module.types.size())
                    {
                        return fail("type index out of range");
                    }
                    TypeId type{static_cast<std::uint16_t>(ins.b)};
                    const ModuleType &desc = module.types[type.value];
                    auto take = [&](TypeId &out) -> bool {
                        if (stack.empty())
                        {
                            return fail("operand stack underflow");
                        }
                        out = stack.back();
                        stack.pop_back();
                        return true;
                    };
                    if (ins.op == Op::NewArray)
                    {
                        if (desc.form != TypeForm::Array || desc.children.size() != 1)
                        {
                            return fail("NewArray type is not an array");
                        }
                        for (std::uint16_t i = 0; i < ins.a; ++i)
                        {
                            if (!pop(desc.children[0]))
                            {
                                return false;
                            }
                        }
                        if (!push(type))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::NewMap)
                    {
                        if (desc.form != TypeForm::Map || ins.a != 0)
                        {
                            return fail("NewMap type is not a map");
                        }
                        if (!push(type))
                        {
                            return false;
                        }
                    }
                    else if (ins.op == Op::ArrayLen || ins.op == Op::MapLen)
                    {
                        TypeForm want = ins.op == Op::ArrayLen ? TypeForm::Array : TypeForm::Map;
                        if (desc.form != want || !pop(type) || !push(TypeKind::Int))
                        {
                            return fail("collection length is invalid");
                        }
                    }
                    else if (ins.op == Op::ArrayGet || ins.op == Op::ArraySet || ins.op == Op::ArrayPush)
                    {
                        if (desc.form != TypeForm::Array || desc.children.empty())
                        {
                            return fail("array operation type is not an array");
                        }
                        if (ins.op == Op::ArrayPush)
                        {
                            if (!pop(desc.children[0]) || !pop(type))
                            {
                                return false;
                            }
                        }
                        else if (ins.op == Op::ArrayGet)
                        {
                            if (!pop(TypeKind::Int) || !pop(type) || !push(desc.children[0]))
                            {
                                return false;
                            }
                        }
                        else if (!pop(desc.children[0]) || !pop(TypeKind::Int) || !pop(type))
                        {
                            return false;
                        }
                    }
                    else
                    {
                        if (desc.form != TypeForm::Map || desc.children.size() != 2)
                        {
                            return fail("map operation type is not a map");
                        }
                        TypeId key = desc.children[0];
                        TypeId mapped = desc.children[1];
                        if (ins.op == Op::MapGet)
                        {
                            if (!pop(key) || !pop(type) || !push(mapped))
                            {
                                return false;
                            }
                        }
                        else if (ins.op == Op::MapGetOpt)
                        {
                            TypeId optional = TypeKind::None;
                            bool found_optional = false;
                            for (std::size_t i = 0; i < module.types.size(); ++i)
                            {
                                const ModuleType &candidate = module.types[i];
                                if (candidate.form == TypeForm::Optional &&
                                    candidate.children.size() == 1 && candidate.children[0] == mapped)
                                {
                                    optional = TypeId{static_cast<std::uint16_t>(i)};
                                    found_optional = true;
                                    break;
                                }
                            }
                            if (!found_optional || !pop(key) || !pop(type) || !push(optional))
                            {
                                return fail("MapGetOpt optional type is missing");
                            }
                        }
                        else if (ins.op == Op::MapSet)
                        {
                            if (!pop(mapped) || !pop(key) || !pop(type))
                            {
                                return false;
                            }
                        }
                        else if (ins.op == Op::MapKeyAt)
                        {
                            if (!pop(TypeKind::Int) || !pop(type) || !push(key))
                            {
                                return false;
                            }
                        }
                        else if (!pop(TypeKind::Int) || !pop(type) || !push(mapped))
                        {
                            return false;
                        }
                    }
                    break;
                }
                case Op::NewObject:
                {
                    if (ins.a != 0 || ins.b >= module.types.size() ||
                        module.types[ins.b].form != TypeForm::Class || !push(TypeId{static_cast<std::uint16_t>(ins.b)}))
                    {
                        return fail("NewObject is invalid");
                    }
                    break;
                }
                case Op::GetObjectField:
                {
                    if (ins.b >= module.types.size() || module.types[ins.b].form != TypeForm::Class ||
                        ins.a >= module.types[ins.b].fields.size())
                    {
                        return fail("GetObjectField is invalid");
                    }
                    TypeId object = TypeId{static_cast<std::uint16_t>(ins.b)};
                    if (stack.empty())
                    {
                        return fail("operand stack underflow");
                    }
                    TypeId actual = stack.back();
                    stack.pop_back();
                    if (!is_subclass(module, actual, object) && actual != object)
                    {
                        return fail("GetObjectField receiver has the wrong type");
                    }
                    if (!push(module.types[ins.b].fields[ins.a].type))
                    {
                        return false;
                    }
                    break;
                }
                case Op::SetObjectField:
                {
                    if (ins.b >= module.types.size() || module.types[ins.b].form != TypeForm::Class ||
                        ins.a >= module.types[ins.b].fields.size())
                    {
                        return fail("SetObjectField is invalid");
                    }
                    TypeId field_type = module.types[ins.b].fields[ins.a].type;
                    TypeId object = TypeId{static_cast<std::uint16_t>(ins.b)};
                    if (!pop(field_type))
                    {
                        return false;
                    }
                    if (stack.empty())
                    {
                        return fail("operand stack underflow");
                    }
                    TypeId actual = stack.back();
                    stack.pop_back();
                    if (actual != object && !is_subclass(module, actual, object))
                    {
                        return fail("SetObjectField receiver has the wrong type");
                    }
                    break;
                }
                case Op::CallMethod:
                {
                    if (ins.a >= module.types.size() || module.types[ins.a].form != TypeForm::Class ||
                        ins.b >= module.types[ins.a].methods.size())
                    {
                        return fail("CallMethod is invalid");
                    }
                    const Function &method =
                        module.functions[module.types[ins.a].methods[ins.b]];
                    if (method.signature.params.empty())
                    {
                        return fail("CallMethod target has no receiver");
                    }
                    for (std::size_t i = method.signature.params.size(); i > 1; --i)
                    {
                        if (!pop(method.signature.params[i - 1]))
                        {
                            return false;
                        }
                    }
                    if (stack.empty())
                    {
                        return fail("operand stack underflow");
                    }
                    TypeId actual = stack.back();
                    stack.pop_back();
                    TypeId self = method.signature.params[0];
                    if (actual != self && !is_subclass(module, actual, self) &&
                        !is_subclass(module, self, actual))
                    {
                        return fail("CallMethod receiver has the wrong type");
                    }
                    if (!push(method.signature.ret))
                    {
                        return false;
                    }
                    break;
                }
                case Op::Assert:
                {
                    if (ins.a != 0)
                    {
                        return fail("Assert has a reserved operand");
                    }
                    if (ins.b != 0)
                    {
                        if (ins.b >= module.constants.size() ||
                            module.constants[ins.b].type != TypeKind::String)
                        {
                            return fail("Assert message is not a string constant");
                        }
                    }
                    if (!pop(TypeKind::Bool))
                    {
                        return false;
                    }
                    break;
                }
                case Op::StringLen:
                {
                    if (ins.a != 0 || ins.b != 0 || !pop(TypeKind::String) || !push(TypeKind::Int))
                    {
                        return fail("StringLen is invalid");
                    }
                    break;
                }
                case Op::StringGet:
                {
                    if (ins.a != 0 || ins.b != 0 || !pop(TypeKind::Int) || !pop(TypeKind::String) ||
                        !push(TypeKind::String))
                    {
                        return fail("StringGet is invalid");
                    }
                    break;
                }
                case Op::NewClosure:
                {
                    if (ins.a >= module.types.size() ||
                        module.types[ins.a].form != TypeForm::Function ||
                        ins.b >= module.functions.size())
                    {
                        return fail("NewClosure is invalid");
                    }
                    const ModuleType &fn_type = module.types[ins.a];
                    const Function &target = module.functions[ins.b];
                    if (fn_type.children.size() != target.signature.params.size() + 1 ||
                        fn_type.children.back() != target.signature.ret)
                    {
                        return fail("NewClosure type does not match the function");
                    }
                    for (std::size_t p = 0; p < target.signature.params.size(); ++p)
                    {
                        if (fn_type.children[p] != target.signature.params[p])
                        {
                            return fail("NewClosure type does not match the function");
                        }
                    }
                    if (!push(TypeId{ins.a}))
                    {
                        return false;
                    }
                    break;
                }
                case Op::CallValue:
                {
                    if (ins.b >= module.types.size() ||
                        module.types[ins.b].form != TypeForm::Function ||
                        module.types[ins.b].children.empty())
                    {
                        return fail("CallValue is invalid");
                    }
                    const ModuleType &fn_type = module.types[ins.b];
                    for (std::size_t p = fn_type.children.size() - 1; p > 0; --p)
                    {
                        if (!pop(fn_type.children[p - 1]))
                        {
                            return false;
                        }
                    }
                    if (!pop(TypeId{static_cast<std::uint16_t>(ins.b)}) || !push(fn_type.children.back()))
                    {
                        return false;
                    }
                    break;
                }
                case Op::Wait:
                {
                    if (ins.a != 0 || ins.b != 0)
                    {
                        return fail("Wait has a reserved operand");
                    }
                    break;
                }
                case Op::RenewCell:
                {
                    if (ins.b != 0 || ins.a >= fn.locals.size())
                    {
                        return fail("RenewCell is invalid");
                    }
                    bool found = false;
                    for (std::uint16_t slot : fn.cell_slots)
                    {
                        if (slot == ins.a)
                        {
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                    {
                        return fail("RenewCell target is not a cell");
                    }
                    break;
                }
                default:
                    return fail("unknown bytecode opcode");
                }

                if (falls_through)
                {
                    if (!enqueue(rel + 1, stack))
                    {
                        return false;
                    }
                }
            }
        }

        return true;
    }

} // namespace lucid
