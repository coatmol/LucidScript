#include "runtime.hpp"

#include <cmath>
#include <cstdio>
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

            std::string type_json(TypeKind type)
            {
                return std::string("{\"kind\":\"") + type_kind_lower(type) + "\"}";
            }

            std::string signature_json(const FunctionSig &sig)
            {
                std::string out = "{\"params\":[";
                for (std::size_t i = 0; i < sig.params.size(); ++i)
                {
                    if (i > 0)
                    {
                        out.push_back(',');
                    }
                    out += type_json(sig.params[i]);
                }
                out += "],\"returns\":";
                out += type_json(sig.ret);
                out.push_back('}');
                return out;
            }

            std::string constant_json(const ConstantValue &value)
            {
                switch (value.type)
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
                out += type_json(field.type);
                out += ",\"default\":";
                out += constant_json(field.default_value);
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
            out += "],\"structs\":[],\"enums\":[],\"classes\":[],\"externs\":[";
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
                out += signature_json(imp.signature);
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
                out += signature_json(fn.signature);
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
                out += signature_json(module.functions[ex.function].signature);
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
                out += signature_json(imp.signature);
                out.push_back('}');
            }
            out += "]}";
            return out;
        }

    } // namespace rt
} // namespace lucid
