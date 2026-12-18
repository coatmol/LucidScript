#include "runtime.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace lucid
{
    namespace rt
    {
        namespace
        {
            std::string json_escape(const std::string &text)
            {
                std::string out;
                out.reserve(text.size() + 2);
                out.push_back('"');
                for (unsigned char c : text)
                {
                    switch (c)
                    {
                    case '"':
                        out += "\\\"";
                        break;
                    case '\\':
                        out += "\\\\";
                        break;
                    case '\b':
                        out += "\\b";
                        break;
                    case '\f':
                        out += "\\f";
                        break;
                    case '\n':
                        out += "\\n";
                        break;
                    case '\r':
                        out += "\\r";
                        break;
                    case '\t':
                        out += "\\t";
                        break;
                    default:
                        if (c < 0x20)
                        {
                            char buf[8];
                            std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                            out += buf;
                        }
                        else
                        {
                            out.push_back(static_cast<char>(c));
                        }
                        break;
                    }
                }
                out.push_back('"');
                return out;
            }

            const char *type_kind_lower(TypeKind type)
            {
                switch (type)
                {
                case TypeKind::None:
                    return "none";
                case TypeKind::Bool:
                    return "bool";
                case TypeKind::Int:
                    return "int";
                case TypeKind::Float:
                    return "float";
                case TypeKind::String:
                    return "string";
                }
                return "none";
            }

            std::string type_json(const Module &module, TypeId type)
            {
                if (!type_index_valid(module, type))
                {
                    return "{\"kind\":\"none\"}";
                }
                const ModuleType &desc = module.types[type.value];
                if (desc.form == TypeForm::Primitive)
                {
                    return std::string("{\"kind\":\"") + type_kind_lower(desc.primitive) + "\"}";
                }
                if (desc.form == TypeForm::Optional && !desc.children.empty())
                {
                    return std::string("{\"kind\":\"optional\",\"of\":") +
                           type_json(module, desc.children[0]) + "}";
                }
                if (desc.form == TypeForm::Tuple)
                {
                    std::string out = "{\"kind\":\"tuple\",\"items\":[";
                    for (std::size_t i = 0; i < desc.children.size(); ++i)
                    {
                        if (i > 0)
                        {
                            out.push_back(',');
                        }
                        out += type_json(module, desc.children[i]);
                    }
                    out += "]}";
                    return out;
                }
                if (desc.form == TypeForm::Result && desc.children.size() >= 2)
                {
                    return std::string("{\"kind\":\"result\",\"ok\":") +
                           type_json(module, desc.children[0]) + ",\"error\":" +
                           type_json(module, desc.children[1]) + "}";
                }
                if (desc.form == TypeForm::Array && !desc.children.empty())
                {
                    return std::string("{\"kind\":\"array\",\"of\":") +
                           type_json(module, desc.children[0]) + "}";
                }
                if (desc.form == TypeForm::Map && desc.children.size() >= 2)
                {
                    return std::string("{\"kind\":\"map\",\"key\":") +
                           type_json(module, desc.children[0]) + ",\"value\":" +
                           type_json(module, desc.children[1]) + "}";
                }
                if (desc.form == TypeForm::Struct)
                {
                    return std::string("{\"kind\":\"struct\",\"name\":") +
                           json_escape(module.name + "." + desc.name) + "}";
                }
                if (desc.form == TypeForm::Enum)
                {
                    return std::string("{\"kind\":\"enum\",\"name\":") +
                           json_escape(module.name + "." + desc.name) + "}";
                }
                return "{\"kind\":\"none\"}";
            }

            std::string signature_json(const Module &module, const FunctionSig &sig)
            {
                std::string out = "{\"params\":[";
                for (std::size_t i = 0; i < sig.params.size(); ++i)
                {
                    if (i > 0)
                    {
                        out.push_back(',');
                    }
                    out += type_json(module, sig.params[i]);
                }
                out += "],\"returns\":";
                out += type_json(module, sig.ret);
                out.push_back('}');
                return out;
            }

            std::string constant_json(const Module &module, const ConstantValue &value);

            std::string words_json(const Module &module, TypeId type,
                                   const std::vector<std::uint64_t> &words, std::size_t &offset)
            {
                if (!type_index_valid(module, type) || offset > words.size())
                {
                    return "null";
                }
                const ModuleType &desc = module.types[type.value];
                if (desc.form == TypeForm::Primitive)
                {
                    if (offset >= words.size())
                    {
                        return "null";
                    }
                    std::uint64_t bits = words[offset++];
                    if (desc.primitive == TypeKind::Bool)
                    {
                        return bits != 0 ? "true" : "false";
                    }
                    if (desc.primitive == TypeKind::Float)
                    {
                        double number = 0.0;
                        std::memcpy(&number, &bits, 8);
                        if (!std::isfinite(number))
                        {
                            return "null";
                        }
                        char buffer[64];
                        std::snprintf(buffer, sizeof(buffer), "%.17g", number);
                        std::string text = buffer;
                        if (text.find('.') == std::string::npos && text.find('e') == std::string::npos &&
                            text.find('E') == std::string::npos)
                        {
                            text += ".0";
                        }
                        return text;
                    }
                    std::int64_t integer = 0;
                    std::memcpy(&integer, &bits, 8);
                    return std::to_string(integer);
                }
                if (desc.form == TypeForm::Enum)
                {
                    std::uint64_t ordinal = offset < words.size() ? words[offset++] : 0;
                    std::string member;
                    if (ordinal < desc.members.size())
                    {
                        member = desc.members[static_cast<std::size_t>(ordinal)];
                    }
                    return std::string("{\"kind\":\"enum\",\"type\":") +
                           json_escape(module.name + "." + desc.name) + ",\"member\":" +
                           json_escape(member) + "}";
                }
                if (desc.form == TypeForm::Struct)
                {
                    std::string out = std::string("{\"kind\":\"struct\",\"type\":") +
                                      json_escape(module.name + "." + desc.name) + ",\"fields\":[";
                    for (std::size_t i = 0; i < desc.fields.size(); ++i)
                    {
                        if (i > 0)
                        {
                            out.push_back(',');
                        }
                        out += "{\"name\":";
                        out += json_escape(desc.fields[i].name);
                        out += ",\"value\":";
                        out += words_json(module, desc.fields[i].type, words, offset);
                        out.push_back('}');
                    }
                    out += "]}";
                    return out;
                }
                return "null";
            }

            std::string constant_json(const Module &module, const ConstantValue &value)
            {
                if (is_primitive(value.type))
                {
                switch (primitive_kind(value.type))
                {
                case TypeKind::None:
                    return "null";
                case TypeKind::Bool:
                    return value.boolean ? "true" : "false";
                case TypeKind::Int:
                    return std::to_string(value.integer);
                case TypeKind::Float:
                {
                    if (!std::isfinite(value.floating))
                    {
                        return "null";
                    }
                    char buffer[64];
                    std::snprintf(buffer, sizeof(buffer), "%.17g", value.floating);
                    std::string text = buffer;
                    if (text.find('.') == std::string::npos &&
                        text.find('e') == std::string::npos &&
                        text.find('E') == std::string::npos)
                    {
                        text += ".0";
                    }
                    return text;
                }
                case TypeKind::String:
                    return json_escape(value.string);
                }
                return "null";
            }
            if (!type_index_valid(module, value.type))
            {
                return "null";
            }
            const ModuleType &desc = module.types[value.type.value];
            if (desc.form == TypeForm::Enum)
            {
                std::size_t ordinal = value.tag;
                std::string member = ordinal < desc.members.size() ? desc.members[ordinal] : "";
                return std::string("{\"kind\":\"enum\",\"type\":") +
                       json_escape(module.name + "." + desc.name) + ",\"member\":" +
                       json_escape(member) + "}";
            }
            if (desc.form == TypeForm::Struct)
            {
                std::size_t offset = 0;
                return words_json(module, value.type, value.words, offset);
            }
            if (desc.form == TypeForm::Optional)
            {
                if (value.tag == 0 || value.items.empty())
                {
                    return "{\"kind\":\"optional\",\"value\":{\"kind\":\"none\"}}";
                }
                return std::string("{\"kind\":\"optional\",\"value\":") +
                       constant_json(module, value.items[0]) + "}";
            }
            if (desc.form == TypeForm::Tuple)
            {
                std::string out = "{\"kind\":\"tuple\",\"items\":[";
                for (std::size_t i = 0; i < value.items.size(); ++i)
                {
                    if (i > 0)
                    {
                        out.push_back(',');
                    }
                    out += constant_json(module, value.items[i]);
                }
                out += "]}";
                return out;
            }
            if (desc.form == TypeForm::Result)
            {
                std::string payload = value.items.empty() ? "null" : constant_json(module, value.items[0]);
                return std::string("{\"kind\":\"result\",\"tag\":\"") +
                       (value.tag == 0 ? "err" : "ok") + "\",\"value\":" + payload + "}";
            }
            return "null";
            }
        } // namespace

        std::string manifest_json(const ModuleData &data)
        {
            const Module &module = data.module;
            std::string out;
            out.reserve(2048);
            out += "{\"schema\":\"lucid.manifest/1\",\"generator\":{\"name\":\"lucid\",\"version\":\"";
            out += std::to_string(LUCID_VERSION_MAJOR) + "." + std::to_string(LUCID_VERSION_MINOR) +
                   "." + std::to_string(LUCID_VERSION_PATCH);
            out += "\"},\"module\":{\"name\":";
            out += json_escape(module.name);
            out += ",\"format\":\"";
            out += std::to_string(module.format_major) + "." + std::to_string(module.format_minor);
            out += "\",\"source_hash\":";
            out += json_escape(module.source_hash);
            out += ",\"has_full_debug_info\":";
            out += (module.flags & LUCID_MODULE_HAS_FULL_DEBUG_INFO) ? "true" : "false";
            out += "},\"sources\":[";
            for (std::size_t i = 0; i < module.sources.size(); ++i)
            {
                if (i > 0)
                {
                    out.push_back(',');
                }
                out += "{\"path\":";
                out += json_escape(module.sources[i]);
                out.push_back('}');
            }
            out += "],\"attribute_types\":[],\"states\":[";
            for (std::size_t i = 0; i < module.states.size(); ++i)
            {
                const StateField &field = module.states[i];
                if (i > 0)
                {
                    out.push_back(',');
                }
                out += "{\"name\":";
                out += json_escape(data.qualified_states[i]);
                out += ",\"type\":";
                out += type_json(module, field.type);
                out += ",\"default\":";
                out += constant_json(module, field.default_value);
                out += ",\"serializable\":";
                out += field.serializable ? "true" : "false";
                out += ",\"abi_compatible\":";
                out += field.abi_compatible ? "true" : "false";
                out += ",\"attributes\":[]";
                if (!field.formerly.empty())
                {
                    out += ",\"formerly\":[";
                    for (std::size_t j = 0; j < field.formerly.size(); ++j)
                    {
                        if (j > 0)
                        {
                            out.push_back(',');
                        }
                        out += json_escape(field.formerly[j]);
                    }
                    out.push_back(']');
                }
                out.push_back('}');
            }
            out += "],\"structs\":[";
            bool first_struct = true;
            for (const ModuleType &type : module.types)
            {
                if (type.form != TypeForm::Struct)
                {
                    continue;
                }
                if (!first_struct)
                {
                    out.push_back(',');
                }
                first_struct = false;
                out += "{\"name\":";
                out += json_escape(module.name + "." + type.name);
                out += ",\"word_count\":";
                out += std::to_string(type.word_count);
                out += ",\"fields\":[";
                for (std::size_t i = 0; i < type.fields.size(); ++i)
                {
                    if (i > 0)
                    {
                        out.push_back(',');
                    }
                    out += "{\"name\":";
                    out += json_escape(type.fields[i].name);
                    out += ",\"type\":";
                    out += type_json(module, type.fields[i].type);
                    out += ",\"word\":";
                    out += std::to_string(type.fields[i].word_offset);
                    out.push_back('}');
                }
                out += "],\"attributes\":[]}";
            }
            out += "],\"enums\":[";
            bool first_enum = true;
            for (const ModuleType &type : module.types)
            {
                if (type.form != TypeForm::Enum)
                {
                    continue;
                }
                if (!first_enum)
                {
                    out.push_back(',');
                }
                first_enum = false;
                out += "{\"name\":";
                out += json_escape(module.name + "." + type.name);
                out += ",\"members\":[";
                for (std::size_t i = 0; i < type.members.size(); ++i)
                {
                    if (i > 0)
                    {
                        out.push_back(',');
                    }
                    out += "{\"name\":";
                    out += json_escape(type.members[i]);
                    out += ",\"ordinal\":";
                    out += std::to_string(i);
                    out += ",\"attributes\":[]}";
                }
                out += "],\"attributes\":[]}";
            }
            out += "],\"classes\":[],\"externs\":[";
            for (std::size_t i = 0; i < module.imports.size(); ++i)
            {
                const HostImport &imp = module.imports[i];
                if (i > 0)
                {
                    out.push_back(',');
                }
                out += "{\"kind\":\"function\",\"name\":";
                out += json_escape(data.qualified_imports[i]);
                out += ",\"signature\":";
                out += signature_json(module, imp.signature);
                out.push_back('}');
            }
            out += "],\"functions\":[";
            std::unordered_set<std::uint32_t> exported_functions;
            for (const Export &ex : module.exports)
            {
                exported_functions.insert(ex.function);
            }
            for (std::size_t i = 0; i < module.functions.size(); ++i)
            {
                const Function &fn = module.functions[i];
                if (i > 0)
                {
                    out.push_back(',');
                }
                out += "{\"name\":";
                out += json_escape(qualified_name(module.name, fn.name));
                out += ",\"exported\":";
                out += exported_functions.count(static_cast<std::uint32_t>(i)) ? "true" : "false";
                out += ",\"signature\":";
                out += signature_json(module, fn.signature);
                out += ",\"attributes\":[],\"may_suspend\":false}";
            }
            out += "],\"exports\":[";
            for (std::size_t i = 0; i < module.exports.size(); ++i)
            {
                const Export &ex = module.exports[i];
                if (i > 0)
                {
                    out.push_back(',');
                }
                out += "{\"name\":";
                out += json_escape(data.qualified_exports[i]);
                out += ",\"signature\":";
                out += signature_json(module, module.functions[ex.function].signature);
                out.push_back('}');
            }
            out += "],\"imports\":[";
            for (std::size_t i = 0; i < module.imports.size(); ++i)
            {
                const HostImport &imp = module.imports[i];
                if (i > 0)
                {
                    out.push_back(',');
                }
                out += "{\"name\":";
                out += json_escape(data.qualified_imports[i]);
                out += ",\"signature\":";
                out += signature_json(module, imp.signature);
                out.push_back('}');
            }
            out += "]}";
            return out;
        }

    } // namespace rt
} // namespace lucid
