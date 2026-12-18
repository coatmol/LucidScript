#pragma once

// Header-only helpers for application-agnostic hosts built on the public C API.

#include <lucid/lucid.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace lucid_host
{

    inline void print_value(FILE *out, const lucid_value &value)
    {
        switch (value.kind)
        {
        case LUCID_VALUE_NONE:
            std::fputs("None", out);
            break;
        case LUCID_VALUE_BOOL:
            std::fputs(value.as.boolean ? "true" : "false", out);
            break;
        case LUCID_VALUE_INT:
            std::fprintf(out, "%lld", static_cast<long long>(value.as.integer));
            break;
        case LUCID_VALUE_FLOAT:
            std::fprintf(out, "%.17g", value.as.floating);
            break;
        case LUCID_VALUE_STRING:
            if (value.as.string.data && value.as.string.length > 0)
            {
                std::fwrite(value.as.string.data, 1, value.as.string.length, out);
            }
            break;
        case LUCID_VALUE_STRUCT:
            std::fputs("struct(", out);
            for (uint32_t i = 0; i < value.as.structure.word_count && i < LUCID_STRUCT_MAX_WORDS; ++i)
            {
                if (i > 0)
                {
                    std::fputs(", ", out);
                }
                std::fprintf(out, "%llu", static_cast<unsigned long long>(value.as.structure.words[i]));
            }
            std::fputc(')', out);
            break;
        default:
            std::fputs("<opaque>", out);
            break;
        }
    }

    inline void print_data_value(FILE *out, const lucid_data_value &value)
    {
        switch (value.kind)
        {
        case LUCID_DATA_NONE:
            std::fputs("None", out);
            break;
        case LUCID_DATA_BOOL:
            std::fputs(value.as.boolean ? "true" : "false", out);
            break;
        case LUCID_DATA_INT:
            std::fprintf(out, "%lld", static_cast<long long>(value.as.integer));
            break;
        case LUCID_DATA_FLOAT:
            std::fprintf(out, "%.17g", value.as.floating);
            break;
        case LUCID_DATA_STRING:
            if (value.as.string.data && value.as.string.length > 0)
            {
                std::fwrite(value.as.string.data, 1, value.as.string.length, out);
            }
            break;
        default:
            std::fputs("<opaque>", out);
            break;
        }
    }

    inline std::string value_to_string(const lucid_value &value)
    {
        switch (value.kind)
        {
        case LUCID_VALUE_NONE:
            return "None";
        case LUCID_VALUE_BOOL:
            return value.as.boolean ? "true" : "false";
        case LUCID_VALUE_INT:
            return std::to_string(value.as.integer);
        case LUCID_VALUE_FLOAT:
        {
            char buffer[64];
            std::snprintf(buffer, sizeof(buffer), "%.17g", value.as.floating);
            return buffer;
        }
        case LUCID_VALUE_STRING:
            if (!value.as.string.data)
            {
                return std::string();
            }
            return std::string(value.as.string.data, value.as.string.length);
        default:
            return "<opaque>";
        }
    }

    inline bool parse_typed_value(lucid_type_kind kind, const char *text, lucid_value &out,
                                  std::string &error)
    {
        switch (kind)
        {
        case LUCID_TYPE_NONE:
            if (std::strcmp(text, "None") == 0 || std::strcmp(text, "none") == 0)
            {
                out = lucid_value_none();
                return true;
            }
            error = "expected None";
            return false;
        case LUCID_TYPE_BOOL:
            if (std::strcmp(text, "true") == 0 || std::strcmp(text, "1") == 0)
            {
                out = lucid_value_bool(1);
                return true;
            }
            if (std::strcmp(text, "false") == 0 || std::strcmp(text, "0") == 0)
            {
                out = lucid_value_bool(0);
                return true;
            }
            error = "expected true or false";
            return false;
        case LUCID_TYPE_INT:
        {
            errno = 0;
            char *end = nullptr;
            long long parsed = std::strtoll(text, &end, 10);
            if (errno != 0 || !end || *end != '\0')
            {
                error = "invalid integer '" + std::string(text) + "'";
                return false;
            }
            out = lucid_value_int(static_cast<int64_t>(parsed));
            return true;
        }
        case LUCID_TYPE_FLOAT:
        {
            errno = 0;
            char *end = nullptr;
            double parsed = std::strtod(text, &end);
            if (errno != 0 || !end || *end != '\0')
            {
                error = "invalid float '" + std::string(text) + "'";
                return false;
            }
            out = lucid_value_float(parsed);
            return true;
        }
        case LUCID_TYPE_STRING:
            out = lucid_value_string(lucid_str{text, std::strlen(text)});
            return true;
        default:
            error = "unsupported argument type";
            return false;
        }
    }

    struct GenericBinding
    {
        int mode = 0; // 0 = print, 1 = echo
        FILE *out = nullptr;
    };

    inline lucid_status generic_callback(void *context, const lucid_value *arguments,
                                         uint32_t argument_count, lucid_value *result,
                                         lucid_error *error)
    {
        GenericBinding *binding = static_cast<GenericBinding *>(context);
        if (!binding || !result)
        {
            lucid_error_set_message(error, LUCID_ERR_INVALID_ARGUMENT,
                                    "invalid generic host binding");
            return LUCID_ERR_INVALID_ARGUMENT;
        }
        *result = lucid_value_none();
        if (binding->mode == 0)
        {
            for (uint32_t i = 0; i < argument_count; ++i)
            {
                if (i > 0)
                {
                    std::fputc(' ', binding->out ? binding->out : stdout);
                }
                print_value(binding->out ? binding->out : stdout, arguments[i]);
            }
            std::fputc('\n', binding->out ? binding->out : stdout);
            return LUCID_OK;
        }
        if (binding->mode == 1)
        {
            if (argument_count != 1)
            {
                lucid_error_set_message(error, LUCID_ERR_INVALID_ARGUMENT,
                                        "echo expects one argument");
                return LUCID_ERR_INVALID_ARGUMENT;
            }
            *result = arguments[0];
            return LUCID_OK;
        }
        lucid_error_set_message(error, LUCID_ERR_INVALID_ARGUMENT, "unknown host binding mode");
        return LUCID_ERR_INVALID_ARGUMENT;
    }

    struct GenericHost
    {
        std::vector<GenericBinding> bindings;
        std::vector<lucid_host_import> imports;
    };

    inline bool simple_name_is(lucid_str qualified, const char *simple)
    {
        if (!qualified.data)
        {
            return false;
        }
        std::string name(qualified.data, qualified.length);
        std::size_t dot = name.rfind('.');
        std::string last = dot == std::string::npos ? name : name.substr(dot + 1);
        return last == simple;
    }

    inline lucid_status setup_generic_host(lucid_runtime *runtime, lucid_module module,
                                           FILE *out, GenericHost &host)
    {
        uint32_t count = 0;
        lucid_status status = lucid_module_import_count(runtime, module, &count, nullptr);
        if (status != LUCID_OK)
        {
            return status;
        }
        host.bindings.clear();
        host.imports.clear();
        host.bindings.resize(count);
        host.imports.reserve(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            lucid_import_info info;
            status = lucid_module_get_import_info(runtime, module, i, &info, nullptr);
            if (status != LUCID_OK)
            {
                return status;
            }
            if (info.kind != LUCID_IMPORT_FUNCTION)
            {
                continue;
            }
            if (simple_name_is(info.name, "print"))
            {
                host.bindings[i].mode = 0;
                host.bindings[i].out = out;
                host.imports.push_back(
                    lucid_host_import{info.name, generic_callback, &host.bindings[i]});
            }
            else if (simple_name_is(info.name, "echo"))
            {
                host.bindings[i].mode = 1;
                host.bindings[i].out = out;
                host.imports.push_back(
                    lucid_host_import{info.name, generic_callback, &host.bindings[i]});
            }
        }
        return LUCID_OK;
    }

} // namespace lucid_host
