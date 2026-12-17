#include "module_io.hpp"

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
        constexpr std::uint32_t kSectionCount = 9;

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
                for (TypeKind type : signature.params)
                {
                    u8(static_cast<std::uint8_t>(type));
                }
                u8(static_cast<std::uint8_t>(signature.ret));
            }
            void constant(const ConstantValue &value)
            {
                u8(static_cast<std::uint8_t>(value.type));
                switch (value.type)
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
            bool type(TypeKind &value)
            {
                std::uint8_t raw = 0;
                if (!u8(raw))
                {
                    return false;
                }
                if (raw > static_cast<std::uint8_t>(TypeKind::String))
                {
                    return fail("unknown type tag in module");
                }
                value = static_cast<TypeKind>(raw);
                return true;
            }
            bool sig(FunctionSig &signature, const ModuleLimits &limits)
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
                    TypeKind type = TypeKind::None;
                    if (!this->type(type))
                    {
                        return false;
                    }
                    if (!is_abi_type(type))
                    {
                        return fail("function parameter type is not boundary-compatible");
                    }
                    signature.params.push_back(type);
                }
                if (!type(signature.ret))
                {
                    return false;
                }
                if (!is_abi_return(signature.ret))
                {
                    return fail("function return type is not boundary-compatible");
                }
                return true;
            }
            bool constant(ConstantValue &value, const ModuleLimits &limits)
            {
                value = ConstantValue();
                value.type = TypeKind::None;
                if (!type(value.type))
                {
                    return false;
                }
                switch (value.type)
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
                return false;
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
                states.u8(static_cast<std::uint8_t>(field.type));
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
                states.constant(field.default_value);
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
                for (TypeKind type : fn.locals)
                {
                    functions.u8(static_cast<std::uint8_t>(type));
                }
                functions.u32(fn.code_offset);
                functions.u32(fn.code_count);
                functions.u32(fn.max_stack);
                functions.u32(fn.flags);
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
                constants.constant(value);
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
            write_section(sections, kSectionLines, lines.bytes);
        }

        Writer header;
        header.bytes.push_back('L');
        header.bytes.push_back('U');
        header.bytes.push_back('X');
        header.bytes.push_back('M');
        header.u16(module.format_major);
        header.u16(module.format_minor);
        header.u32(module.flags);
        header.u32(kSectionCount);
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
        SectionRange ranges[kSectionCount + 1];
        for (std::uint32_t i = 0; i < section_count; ++i)
        {
            std::uint32_t id = 0;
            std::uint32_t sec_reserved = 0;
            std::uint64_t size = 0;
            if (!header.u32(id) || !header.u32(sec_reserved) || !header.u64(size))
            {
                return bad("module section header is truncated");
            }
            if (id == 0 || id > kSectionCount)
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
                if (!constants.constant(value, limits))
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
                if (type_raw > static_cast<std::uint8_t>(TypeKind::String))
                {
                    return bad("state field has unknown type");
                }
                field.type = static_cast<TypeKind>(type_raw);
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
                if (!states.constant(field.default_value, limits))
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
                    !imports.sig(imp.signature, limits))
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
                    !functions.sig(fn.signature, limits) || !functions.u32(local_count))
                {
                    return bad(functions.error);
                }
                if (local_count > limits.max_locals || local_count > functions.remaining())
                {
                    return bad("function local table is invalid");
                }
                for (std::uint32_t j = 0; j < local_count; ++j)
                {
                    TypeKind type = TypeKind::None;
                    if (!functions.type(type))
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
                if (line_count != module.functions[i].code_count)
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
            if (!lines.finish())
            {
                return bad(lines.error);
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

    bool verify_module(const Module &module, const ModuleLimits &limits, std::string &error)
    {
        auto fail = [&](const std::string &message) {
            error = message;
            return false;
        };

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
            if (field.type > TypeKind::String || field.default_value.type != field.type)
            {
                return fail("state default does not match field type");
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
            for (TypeKind type : imp.signature.params)
            {
                if (!is_abi_type(type))
                {
                    return fail("invalid import parameter type");
                }
            }
            if (!is_abi_return(imp.signature.ret))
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
            for (TypeKind type : fn.signature.params)
            {
                if (!is_abi_type(type))
                {
                    return fail("invalid function parameter type");
                }
            }
            if (!is_abi_return(fn.signature.ret))
            {
                return fail("invalid function return type");
            }
            if (fn.flags != 0)
            {
                return fail("function has unknown flags");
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
        }
        for (const ConstantValue &value : module.constants)
        {
            if (value.type > TypeKind::String)
            {
                return fail("constant has an invalid type");
            }
            if (value.type == TypeKind::String && !is_valid_utf8(value.string))
            {
                return fail("string constant is not valid UTF-8");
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
            if (fn.lines.size() != fn.code_count)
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
            std::vector<std::vector<TypeKind>> stacks(count);
            std::vector<std::uint32_t> worklist;
            visited[0] = 1;
            worklist.push_back(0);

            auto enqueue = [&](std::uint32_t rel, const std::vector<TypeKind> &stack) -> bool {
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
                std::vector<TypeKind> stack = stacks[rel];
                const Instruction &ins = module.code[offset + rel];
                if (ins.flags != 0)
                {
                    return fail("instruction has nonzero reserved flags");
                }
                auto push = [&](TypeKind type) -> bool {
                    stack.push_back(type);
                    if (stack.size() > fn.max_stack || stack.size() > limits.max_stack)
                    {
                        return fail("operand stack exceeds declared max_stack");
                    }
                    return true;
                };
                auto pop = [&](TypeKind expected) -> bool {
                    if (stack.empty())
                    {
                        return fail("operand stack underflow");
                    }
                    TypeKind actual = stack.back();
                    stack.pop_back();
                    if (actual != expected)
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
                        if (!pop(*it))
                        {
                            return false;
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
