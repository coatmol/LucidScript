#include "compiler.hpp"

#include "lexer.hpp"
#include "parser.hpp"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace lucid
{
    namespace
    {
        struct Json
        {
            enum class Kind
            {
                Null,
                Bool,
                Number,
                String,
                Array,
                Object
            };
            Kind kind = Kind::Null;
            bool boolean = false;
            double number = 0;
            std::string text;
            std::vector<Json> items;
            std::vector<std::pair<std::string, Json>> fields;

            const Json *field(const std::string &name) const
            {
                for (const auto &entry : fields)
                {
                    if (entry.first == name)
                    {
                        return &entry.second;
                    }
                }
                return nullptr;
            }
        };

        class JsonParser
        {
        public:
            explicit JsonParser(const std::string &text) : text(text)
            {
            }

            bool parse(Json &out)
            {
                skip();
                if (!value(out))
                {
                    return false;
                }
                skip();
                return index == text.size();
            }

        private:
            const std::string &text;
            std::size_t index = 0;

            void skip()
            {
                while (index < text.size() && std::isspace(static_cast<unsigned char>(text[index])))
                {
                    ++index;
                }
            }

            bool value(Json &out)
            {
                skip();
                if (index >= text.size())
                {
                    return false;
                }
                char c = text[index];
                if (c == '{')
                {
                    return object(out);
                }
                if (c == '[')
                {
                    return array(out);
                }
                if (c == '"')
                {
                    return string(out.text) && (out.kind = Json::Kind::String, true);
                }
                if (c == 't' || c == 'f')
                {
                    return boolean(out);
                }
                if (c == 'n')
                {
                    return literal("null") && (out.kind = Json::Kind::Null, true);
                }
                return number(out);
            }

            bool literal(const char *word)
            {
                for (std::size_t i = 0; word[i] != '\0'; ++i)
                {
                    if (index >= text.size() || text[index] != word[i])
                    {
                        return false;
                    }
                    ++index;
                }
                return true;
            }

            bool boolean(Json &out)
            {
                if (literal("true"))
                {
                    out.kind = Json::Kind::Bool;
                    out.boolean = true;
                    return true;
                }
                return literal("false") && (out.kind = Json::Kind::Bool, out.boolean = false, true);
            }

            bool number(Json &out)
            {
                std::size_t start = index;
                if (index < text.size() && text[index] == '-')
                {
                    ++index;
                }
                if (index >= text.size() || !std::isdigit(static_cast<unsigned char>(text[index])))
                {
                    return false;
                }
                while (index < text.size() && std::isdigit(static_cast<unsigned char>(text[index])))
                {
                    ++index;
                }
                out.kind = Json::Kind::Number;
                out.number = std::stod(text.substr(start, index - start));
                return true;
            }

            bool string(std::string &out)
            {
                if (index >= text.size() || text[index] != '"')
                {
                    return false;
                }
                ++index;
                out.clear();
                while (index < text.size())
                {
                    char c = text[index++];
                    if (c == '"')
                    {
                        return true;
                    }
                    if (c == '\\' && index < text.size())
                    {
                        char escaped = text[index++];
                        if (escaped == 'n')
                        {
                            out.push_back('\n');
                        }
                        else if (escaped == 'r')
                        {
                            out.push_back('\r');
                        }
                        else if (escaped == 't')
                        {
                            out.push_back('\t');
                        }
                        else
                        {
                            out.push_back(escaped);
                        }
                    }
                    else
                    {
                        out.push_back(c);
                    }
                }
                return false;
            }

            bool object(Json &out)
            {
                ++index;
                out.kind = Json::Kind::Object;
                skip();
                if (index < text.size() && text[index] == '}')
                {
                    ++index;
                    return true;
                }
                while (index < text.size())
                {
                    std::string key;
                    Json child;
                    if (!string(key))
                    {
                        return false;
                    }
                    skip();
                    if (index >= text.size() || text[index++] != ':')
                    {
                        return false;
                    }
                    if (!value(child))
                    {
                        return false;
                    }
                    out.fields.emplace_back(std::move(key), std::move(child));
                    skip();
                    if (index < text.size() && text[index] == ',')
                    {
                        ++index;
                        continue;
                    }
                    if (index < text.size() && text[index] == '}')
                    {
                        ++index;
                        return true;
                    }
                    return false;
                }
                return false;
            }

            bool array(Json &out)
            {
                ++index;
                out.kind = Json::Kind::Array;
                skip();
                if (index < text.size() && text[index] == ']')
                {
                    ++index;
                    return true;
                }
                while (index < text.size())
                {
                    Json child;
                    if (!value(child))
                    {
                        return false;
                    }
                    out.items.push_back(std::move(child));
                    skip();
                    if (index < text.size() && text[index] == ',')
                    {
                        ++index;
                        continue;
                    }
                    if (index < text.size() && text[index] == ']')
                    {
                        ++index;
                        return true;
                    }
                    return false;
                }
                return false;
            }
        };

        std::string json_escape(const std::string &text)
        {
            std::string out;
            out.push_back('"');
            for (unsigned char c : text)
            {
                if (c == '"' || c == '\\')
                {
                    out.push_back('\\');
                    out.push_back(static_cast<char>(c));
                }
                else if (c == '\n')
                {
                    out += "\\n";
                }
                else if (c < 0x20)
                {
                    out.push_back(' ');
                }
                else
                {
                    out.push_back(static_cast<char>(c));
                }
            }
            out.push_back('"');
            return out;
        }

        void write_message(std::ostream &output, const std::string &body)
        {
            output << "Content-Length: " << body.size() << "\r\n\r\n" << body;
            output.flush();
        }

        bool read_message(std::istream &input, std::string &body)
        {
            std::string line;
            std::size_t length = 0;
            while (std::getline(input, line))
            {
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                if (line.empty())
                {
                    break;
                }
                const std::string prefix = "Content-Length:";
                if (line.compare(0, prefix.size(), prefix) == 0)
                {
                    length = static_cast<std::size_t>(std::stoul(line.substr(prefix.size())));
                }
            }
            if (!input || length == 0)
            {
                return false;
            }
            body.assign(length, '\0');
            input.read(&body[0], static_cast<std::streamsize>(length));
            return static_cast<std::size_t>(input.gcount()) == length;
        }

        std::uint32_t utf16_length(const std::string &text, std::size_t begin, std::size_t end)
        {
            std::uint32_t count = 0;
            for (std::size_t i = begin; i < end && i < text.size();)
            {
                unsigned char c = static_cast<unsigned char>(text[i]);
                std::size_t width = 1;
                if ((c & 0x80u) == 0)
                {
                    width = 1;
                }
                else if ((c & 0xE0u) == 0xC0u)
                {
                    width = 2;
                }
                else if ((c & 0xF0u) == 0xE0u)
                {
                    width = 3;
                }
                else
                {
                    width = 4;
                    count += 1;
                }
                count += 1;
                i += width;
            }
            return count;
        }

        std::size_t byte_at(const std::string &text, std::uint32_t line, std::uint32_t character)
        {
            std::uint32_t current = 0;
            std::size_t index = 0;
            while (index < text.size() && current + 1 < line)
            {
                if (text[index++] == '\n')
                {
                    ++current;
                }
            }
            std::size_t line_end = text.find('\n', index);
            if (line_end == std::string::npos)
            {
                line_end = text.size();
            }
            std::uint32_t seen = 0;
            while (index < line_end && seen < character)
            {
                unsigned char c = static_cast<unsigned char>(text[index]);
                std::size_t width = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
                index += width;
                seen += c >= 0xF0 ? 2 : 1;
            }
            return index;
        }

        std::string word_at(const std::string &text, std::size_t index)
        {
            if (index > text.size())
            {
                return {};
            }
            if (index == text.size() ||
                !std::isalnum(static_cast<unsigned char>(text[index])) && text[index] != '_')
            {
                if (index == 0)
                {
                    return {};
                }
                --index;
            }
            while (index > 0 && (std::isalnum(static_cast<unsigned char>(text[index - 1])) ||
                                 text[index - 1] == '_'))
            {
                --index;
            }
            std::size_t end = index;
            while (end < text.size() &&
                   (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_'))
            {
                ++end;
            }
            return text.substr(index, end - index);
        }

        struct Document
        {
            std::string text;
            Module module;
            bool compiled = false;
            Diagnostic diagnostic;
            std::vector<Diagnostic> diagnostics;
        };

        std::string file_path_from_uri(const std::string &uri)
        {
            std::string path = uri;
            if (path.compare(0, 8, "file:///") == 0)
            {
                path = path.substr(8);
            }
            else if (path.compare(0, 7, "file://") == 0)
            {
                path = path.substr(7);
            }
            else
            {
                return {};
            }
            std::string decoded;
            decoded.reserve(path.size());
            for (std::size_t i = 0; i < path.size(); ++i)
            {
                if (path[i] == '%' && i + 2 < path.size())
                {
                    auto hex = [](char c) -> int {
                        if (c >= '0' && c <= '9')
                        {
                            return c - '0';
                        }
                        if (c >= 'a' && c <= 'f')
                        {
                            return c - 'a' + 10;
                        }
                        if (c >= 'A' && c <= 'F')
                        {
                            return c - 'A' + 10;
                        }
                        return -1;
                    };
                    const int hi = hex(path[i + 1]);
                    const int lo = hex(path[i + 2]);
                    if (hi >= 0 && lo >= 0)
                    {
                        decoded.push_back(static_cast<char>((hi << 4) | lo));
                        i += 2;
                        continue;
                    }
                }
                decoded.push_back(path[i]);
            }
            return decoded;
        }

        std::string uri_for_path(const std::filesystem::path &path)
        {
            return "file:///" + path.generic_string();
        }

        bool read_text_file(const std::filesystem::path &path, std::string &text)
        {
            std::ifstream stream(path, std::ios::binary);
            if (!stream)
            {
                return false;
            }
            std::ostringstream buffer;
            buffer << stream.rdbuf();
            text = buffer.str();
            return true;
        }

        void analyze(Document &document, const std::string &name, const std::string &uri)
        {
            CompileOptions options;
            const std::string path = file_path_from_uri(uri);
            std::string source_name = name + ".luc";
            if (!path.empty())
            {
                const std::filesystem::path file(path);
                source_name = path;
                if (file.has_parent_path())
                {
                    options.base_directory = file.parent_path().string();
                }
            }
            CompileResult result = compile_source(document.text, name, source_name, options);
            document.compiled = result.ok;
            document.module = std::move(result.module);
            document.diagnostic = result.diagnostic;
            document.diagnostics = std::move(result.diagnostics);
            if (document.diagnostics.empty() && result.diagnostic.valid)
            {
                document.diagnostics.push_back(result.diagnostic);
            }
            document.diagnostics.insert(document.diagnostics.end(), result.warnings.begin(),
                                        result.warnings.end());
        }

        std::string diagnostics_json(const Document &document)
        {
            std::string out = "[";
            bool first = true;
            for (const Diagnostic &diagnostic : document.diagnostics)
            {
                if (!diagnostic.valid && diagnostic.message.empty())
                {
                    continue;
                }
                if (!first)
                {
                    out.push_back(',');
                }
                first = false;
                const bool warning = diagnostic.severity == "warning";
                out += "{\"range\":{\"start\":{\"line\":";
                out += std::to_string(diagnostic.line > 0 ? diagnostic.line - 1 : 0);
                out += ",\"character\":";
                out += std::to_string(diagnostic.column > 0 ? diagnostic.column - 1 : 0);
                out += "},\"end\":{\"line\":";
                out += std::to_string(diagnostic.line > 0 ? diagnostic.line - 1 : 0);
                out += ",\"character\":";
                out += std::to_string(diagnostic.column > 0 ? diagnostic.column : 1);
                out += "}},\"severity\":";
                out += warning ? "2" : "1";
                out += ",\"source\":\"lucid\",\"message\":";
                out += json_escape(diagnostic.message);
                out += ",\"code\":";
                out += json_escape(diagnostic.code);
                out += "}";
            }
            out.push_back(']');
            return out;
        }

        std::string signature_of(const Module &module, const Function &fn)
        {
            std::string out = type_name(module, fn.signature.ret);
            out.push_back(' ');
            out += fn.name;
            out.push_back('(');
            for (std::size_t i = 0; i < fn.signature.params.size(); ++i)
            {
                if (i > 0)
                {
                    out += ", ";
                }
                out += type_name(module, fn.signature.params[i]);
                if (i < fn.parameters.size())
                {
                    out.push_back(' ');
                    out += fn.parameters[i].name;
                }
            }
            out.push_back(')');
            return out;
        }

        struct SourceLocation
        {
            std::string uri;
            std::uint32_t line = 1;
            std::uint32_t column = 1;
        };

        void line_column_at(const std::string &text, std::size_t offset, std::uint32_t &line,
                            std::uint32_t &column)
        {
            line = 1;
            column = 1;
            for (std::size_t i = 0; i < offset && i < text.size(); ++i)
            {
                if (text[i] == '\n')
                {
                    ++line;
                    column = 1;
                }
                else
                {
                    ++column;
                }
            }
        }

        std::size_t find_word(const std::string &text, std::size_t from, std::size_t to,
                              const std::string &word)
        {
            for (std::size_t i = from; i + word.size() <= to && i + word.size() <= text.size(); ++i)
            {
                if (text.compare(i, word.size(), word) != 0)
                {
                    continue;
                }
                bool left = i == 0 || !(std::isalnum(static_cast<unsigned char>(text[i - 1])) ||
                                        text[i - 1] == '_');
                bool right = i + word.size() >= text.size() ||
                             !(std::isalnum(static_cast<unsigned char>(text[i + word.size()])) ||
                               text[i + word.size()] == '_');
                if (left && right)
                {
                    return i;
                }
            }
            return std::string::npos;
        }

        std::string qualifier_before(const std::string &text, std::size_t word_offset)
        {
            if (word_offset == 0)
            {
                return {};
            }
            std::size_t dot = word_offset;
            while (dot > 0 && std::isspace(static_cast<unsigned char>(text[dot - 1])))
            {
                --dot;
            }
            if (dot == 0 || text[dot - 1] != '.')
            {
                return {};
            }
            --dot;
            while (dot > 0 && std::isspace(static_cast<unsigned char>(text[dot - 1])))
            {
                --dot;
            }
            std::size_t end = dot;
            while (dot > 0 && (std::isalnum(static_cast<unsigned char>(text[dot - 1])) ||
                               text[dot - 1] == '_'))
            {
                --dot;
            }
            return text.substr(dot, end - dot);
        }

        const Document *document_named(const std::map<std::string, Document> &documents,
                                       const std::string &module_name)
        {
            const std::string suffix = "/" + module_name + ".luc";
            for (const auto &entry : documents)
            {
                if (entry.first.size() >= suffix.size() &&
                    entry.first.compare(entry.first.size() - suffix.size(), suffix.size(),
                                        suffix) == 0)
                {
                    return &entry.second;
                }
                if (entry.first == "file:///" + module_name + ".luc")
                {
                    return &entry.second;
                }
            }
            return nullptr;
        }

        bool lookup_in_module(const std::string &text, const std::string &uri, const AstModule &ast,
                              const std::string &name, const std::string &qualifier,
                              std::size_t offset, SourceLocation &out)
        {
            const Stmt *enclosing_fn = nullptr;
            const Stmt *enclosing_class = nullptr;
            const Stmt *enclosing_enum = nullptr;
            std::function<void(const std::vector<StmtPtr> &)> visit;
            visit = [&](const std::vector<StmtPtr> &body) {
                for (const StmtPtr &stmt : body)
                {
                    if (!stmt)
                    {
                        continue;
                    }
                    if (offset >= stmt->start && offset <= stmt->end)
                    {
                        if (stmt->kind == StmtKind::FunctionDef)
                        {
                            enclosing_fn = stmt.get();
                        }
                        else if (stmt->kind == StmtKind::ClassDef)
                        {
                            enclosing_class = stmt.get();
                        }
                        else if (stmt->kind == StmtKind::EnumDef)
                        {
                            enclosing_enum = stmt.get();
                        }
                    }
                    visit(stmt->body);
                    visit(stmt->else_body);
                }
            };
            visit(ast.items);
            auto accept = [&](std::uint32_t line, std::uint32_t column) {
                out.uri = uri;
                out.line = line;
                out.column = column;
                return true;
            };
            auto accept_offset = [&](std::size_t at) {
                std::uint32_t line = 1;
                std::uint32_t column = 1;
                line_column_at(text, at, line, column);
                return accept(line, column);
            };
            if (qualifier == "self" && enclosing_class)
            {
                for (const StmtPtr &member : enclosing_class->body)
                {
                    if (member && member->name == name)
                    {
                        return accept(member->line, member->column);
                    }
                }
            }
            if (!qualifier.empty())
            {
                for (const StmtPtr &item : ast.items)
                {
                    if (!item)
                    {
                        continue;
                    }
                    if (item->kind == StmtKind::EnumDef && item->name == qualifier)
                    {
                        std::size_t at = find_word(text, item->start, item->end, name);
                        if (at != std::string::npos)
                        {
                            return accept_offset(at);
                        }
                    }
                    if ((item->kind == StmtKind::ClassDef || item->kind == StmtKind::StructDef) &&
                        item->name == qualifier)
                    {
                        for (const StmtPtr &member : item->body)
                        {
                            if (member && member->name == name)
                            {
                                return accept(member->line, member->column);
                            }
                        }
                        for (const Param &field : item->params)
                        {
                            if (field.name == name)
                            {
                                return accept(field.line, field.column);
                            }
                        }
                    }
                }
            }
            if (qualifier.empty() && enclosing_fn)
            {
                for (const Param &param : enclosing_fn->params)
                {
                    if (param.name == name)
                    {
                        return accept(param.line, param.column);
                    }
                }
                std::function<bool(const std::vector<StmtPtr> &)> find_local;
                find_local = [&](const std::vector<StmtPtr> &body) {
                    for (const StmtPtr &stmt : body)
                    {
                        if (!stmt || stmt->start > offset)
                        {
                            continue;
                        }
                        if (stmt->kind == StmtKind::Assign && stmt->has_type && stmt->name == name)
                        {
                            return accept(stmt->line, stmt->column);
                        }
                        if (stmt->kind == StmtKind::For)
                        {
                            for (const std::string &loop_name : stmt->names)
                            {
                                if (loop_name == name)
                                {
                                    std::size_t at = find_word(text, stmt->start, stmt->end, name);
                                    if (at != std::string::npos)
                                    {
                                        return accept_offset(at);
                                    }
                                }
                            }
                        }
                        if (find_local(stmt->body) || find_local(stmt->else_body))
                        {
                            return true;
                        }
                    }
                    return false;
                };
                if (find_local(enclosing_fn->body))
                {
                    return true;
                }
            }
            if (qualifier.empty())
            {
                for (const StmtPtr &item : ast.items)
                {
                    if (!item)
                    {
                        continue;
                    }
                    if (item->kind == StmtKind::AttributeDef && item->name == name)
                    {
                        return accept(item->line, item->column);
                    }
                    if (item->kind == StmtKind::Import && item->name == name)
                    {
                        return accept(item->line, item->column);
                    }
                    if ((item->kind == StmtKind::ClassDef || item->kind == StmtKind::StructDef ||
                         item->kind == StmtKind::EnumDef || item->kind == StmtKind::HandleDef ||
                         item->kind == StmtKind::FunctionDef) &&
                        item->name == name)
                    {
                        return accept(item->line, item->column);
                    }
                    if (item->kind == StmtKind::EnumDef)
                    {
                        for (const std::string &member : item->names)
                        {
                            if (member == name)
                            {
                                std::size_t at = find_word(text, item->start, item->end, name);
                                if (at != std::string::npos)
                                {
                                    return accept_offset(at);
                                }
                            }
                        }
                    }
                    if (item->kind == StmtKind::ClassDef || item->kind == StmtKind::StructDef)
                    {
                        for (const StmtPtr &member : item->body)
                        {
                            if (member && member->name == name &&
                                (member->kind == StmtKind::State ||
                                 member->kind == StmtKind::FunctionDef))
                            {
                                return accept(member->line, member->column);
                            }
                        }
                        for (const Param &field : item->params)
                        {
                            if (field.name == name)
                            {
                                return accept(field.line, field.column);
                            }
                        }
                    }
                }
            }
            (void)enclosing_enum;
            return false;
        }

        const Function *find_function(const Module &module, const std::string &name)
        {
            for (const Function &fn : module.functions)
            {
                if (fn.name == name ||
                    (fn.name.size() > name.size() &&
                     fn.name.compare(fn.name.size() - name.size(), name.size(), name) == 0 &&
                     fn.name[fn.name.size() - name.size() - 1] == '.'))
                {
                    return &fn;
                }
            }
            return nullptr;
        }

        std::string qualify_name(const std::string &module_name, const std::string &name)
        {
            if (module_name.empty())
            {
                return name;
            }
            if (name.empty())
            {
                return module_name;
            }
            return module_name + "." + name;
        }

        std::string expr_text(const Expr *expr)
        {
            if (!expr)
            {
                return {};
            }
            if (!expr->text.empty())
            {
                return expr->text;
            }
            if (expr->kind == ExprKind::IntLiteral)
            {
                return std::to_string(expr->int_value);
            }
            if (expr->kind == ExprKind::BoolLiteral)
            {
                return expr->bool_value ? "True" : "False";
            }
            if (expr->kind == ExprKind::NoneLiteral)
            {
                return "None";
            }
            return {};
        }

        std::string attribute_text(const AttrUse &attr)
        {
            std::string out = "@" + attr.name + "(";
            for (std::size_t i = 0; i < attr.args.size(); ++i)
            {
                if (i > 0)
                {
                    out += ", ";
                }
                if (!attr.args[i].name.empty())
                {
                    out += attr.args[i].name + ": ";
                }
                out += expr_text(attr.args[i].expr.get());
            }
            out.push_back(')');
            return out;
        }

        std::string literal_type(ExprKind kind)
        {
            switch (kind)
            {
            case ExprKind::IntLiteral:
                return "Int";
            case ExprKind::FloatLiteral:
                return "Float";
            case ExprKind::BoolLiteral:
                return "Bool";
            case ExprKind::StringLiteral:
                return "String";
            case ExprKind::NoneLiteral:
                return "None";
            default:
                return {};
            }
        }

        struct HoverInfo
        {
            std::string qualified;
            std::string type_name;
            std::string signature;
            std::vector<const AttrUse *> attributes;
        };

        std::string render_hover(const HoverInfo &info)
        {
            std::string out = info.signature;
            if (out.empty())
            {
                out = info.qualified;
                if (!info.type_name.empty())
                {
                    if (!out.empty())
                    {
                        out += ": ";
                    }
                    out += info.type_name;
                }
            }
            else if (!info.qualified.empty())
            {
                out.push_back('\n');
                out += info.qualified;
            }
            for (const AttrUse *attr : info.attributes)
            {
                if (!attr)
                {
                    continue;
                }
                out.push_back('\n');
                out += attribute_text(*attr);
            }
            return out;
        }

        void add_attributes(HoverInfo &info, const std::vector<AttrUse> &attributes)
        {
            for (const AttrUse &attr : attributes)
            {
                info.attributes.push_back(&attr);
            }
        }

        std::string function_signature(const Stmt &fn)
        {
            std::string out = fn.type_name.empty() ? "Void" : fn.type_name;
            out.push_back(' ');
            out += fn.name;
            out.push_back('(');
            for (std::size_t i = 0; i < fn.params.size(); ++i)
            {
                if (i > 0)
                {
                    out += ", ";
                }
                if (!fn.params[i].type_name.empty())
                {
                    out += fn.params[i].type_name;
                    out.push_back(' ');
                }
                out += fn.params[i].name;
            }
            out.push_back(')');
            return out;
        }

        const Expr *smallest_expr(const Expr *expr, std::size_t offset, const Expr *best)
        {
            if (!expr)
            {
                return best;
            }
            if (offset >= expr->start && offset < expr->end)
            {
                if (!best || expr->end - expr->start <= best->end - best->start)
                {
                    best = expr;
                }
            }
            for (const ExprPtr &child : expr->children)
            {
                best = smallest_expr(child.get(), offset, best);
            }
            return best;
        }

        const Expr *expr_at(const std::vector<StmtPtr> &body, std::size_t offset)
        {
            const Expr *best = nullptr;
            for (const StmtPtr &stmt : body)
            {
                if (!stmt)
                {
                    continue;
                }
                best = smallest_expr(stmt->expr.get(), offset, best);
                best = smallest_expr(stmt->target.get(), offset, best);
                for (const Param &param : stmt->params)
                {
                    best = smallest_expr(param.default_value.get(), offset, best);
                }
                const Expr *inner = expr_at(stmt->body, offset);
                if (inner &&
                    (!best || inner->end - inner->start <= best->end - best->start))
                {
                    best = inner;
                }
                const Expr *otherwise = expr_at(stmt->else_body, offset);
                if (otherwise &&
                    (!best || otherwise->end - otherwise->start <= best->end - best->start))
                {
                    best = otherwise;
                }
            }
            return best;
        }

        std::string hover_text(const std::string &module_name, const AstModule &ast,
                               const Module *compiled, const std::string &name,
                               const std::string &qualifier, std::size_t offset)
        {
            const Stmt *enclosing_fn = nullptr;
            const Stmt *enclosing_class = nullptr;
            std::function<void(const std::vector<StmtPtr> &)> visit;
            visit = [&](const std::vector<StmtPtr> &body) {
                for (const StmtPtr &stmt : body)
                {
                    if (!stmt)
                    {
                        continue;
                    }
                    if (offset >= stmt->start && offset <= stmt->end)
                    {
                        if (stmt->kind == StmtKind::FunctionDef ||
                            stmt->kind == StmtKind::ExternDef)
                        {
                            enclosing_fn = stmt.get();
                        }
                        else if (stmt->kind == StmtKind::ClassDef)
                        {
                            enclosing_class = stmt.get();
                        }
                    }
                    visit(stmt->body);
                    visit(stmt->else_body);
                }
            };
            visit(ast.items);

            HoverInfo info;
            auto finish = [&]() { return render_hover(info); };
            if (qualifier == "self" && enclosing_class)
            {
                for (const StmtPtr &member : enclosing_class->body)
                {
                    if (!member || member->name != name)
                    {
                        continue;
                    }
                    info.qualified =
                        qualify_name(module_name, enclosing_class->name + "." + member->name);
                    info.type_name = member->type_name;
                    if (member->kind == StmtKind::FunctionDef)
                    {
                        info.signature = function_signature(*member);
                    }
                    add_attributes(info, member->attributes);
                    return finish();
                }
            }
            if (!qualifier.empty() && qualifier != "self")
            {
                for (const StmtPtr &item : ast.items)
                {
                    if (!item || item->name != qualifier)
                    {
                        continue;
                    }
                    if (item->kind == StmtKind::EnumDef)
                    {
                        for (const std::string &member : item->names)
                        {
                            if (member == name)
                            {
                                info.qualified =
                                    qualify_name(module_name, item->name + "." + name);
                                info.type_name = item->name;
                                return finish();
                            }
                        }
                    }
                    if (item->kind == StmtKind::ClassDef)
                    {
                        for (const StmtPtr &member : item->body)
                        {
                            if (member && member->name == name)
                            {
                                info.qualified =
                                    qualify_name(module_name, item->name + "." + name);
                                info.type_name = member->type_name;
                                if (member->kind == StmtKind::FunctionDef)
                                {
                                    info.signature = function_signature(*member);
                                }
                                add_attributes(info, member->attributes);
                                return finish();
                            }
                        }
                    }
                    if (item->kind == StmtKind::StructDef)
                    {
                        for (const Param &field : item->params)
                        {
                            if (field.name == name)
                            {
                                info.qualified =
                                    qualify_name(module_name, item->name + "." + name);
                                info.type_name = field.type_name;
                                add_attributes(info, field.attributes);
                                return finish();
                            }
                        }
                    }
                }
            }
            if (qualifier.empty() && enclosing_fn)
            {
                for (const Param &param : enclosing_fn->params)
                {
                    if (param.name == name)
                    {
                        info.qualified = qualify_name(
                            module_name, enclosing_fn->name + "." + param.name);
                        info.type_name = param.type_name;
                        add_attributes(info, param.attributes);
                        return finish();
                    }
                }
                const Stmt *local = nullptr;
                std::function<void(const std::vector<StmtPtr> &)> find_local;
                find_local = [&](const std::vector<StmtPtr> &body) {
                    for (const StmtPtr &stmt : body)
                    {
                        if (!stmt || stmt->start > offset)
                        {
                            continue;
                        }
                        if (stmt->kind == StmtKind::Assign && stmt->name == name)
                        {
                            local = stmt.get();
                        }
                        find_local(stmt->body);
                        find_local(stmt->else_body);
                    }
                };
                find_local(enclosing_fn->body);
                if (local)
                {
                    info.qualified =
                        qualify_name(module_name, enclosing_fn->name + "." + local->name);
                    info.type_name = local->type_name;
                    add_attributes(info, local->attributes);
                    return finish();
                }
                if (enclosing_fn->name == name)
                {
                    info.qualified = qualify_name(module_name, enclosing_fn->name);
                    info.type_name = enclosing_fn->type_name;
                    info.signature = function_signature(*enclosing_fn);
                    if (compiled)
                    {
                        if (const Function *fn = find_function(*compiled, name))
                        {
                            info.signature = signature_of(*compiled, *fn);
                        }
                    }
                    add_attributes(info, enclosing_fn->attributes);
                    return finish();
                }
            }
            if (qualifier.empty())
            {
                for (const StmtPtr &item : ast.items)
                {
                    if (!item || item->name != name)
                    {
                        continue;
                    }
                    info.qualified = qualify_name(module_name, item->name);
                    info.type_name = item->type_name;
                    if (item->kind == StmtKind::FunctionDef || item->kind == StmtKind::ExternDef)
                    {
                        info.signature = function_signature(*item);
                        if (compiled)
                        {
                            if (const Function *fn = find_function(*compiled, name))
                            {
                                info.signature = signature_of(*compiled, *fn);
                            }
                        }
                    }
                    else if (item->kind == StmtKind::ClassDef || item->kind == StmtKind::StructDef ||
                             item->kind == StmtKind::EnumDef || item->kind == StmtKind::HandleDef)
                    {
                        info.type_name = item->name;
                    }
                    add_attributes(info, item->attributes);
                    return finish();
                }
            }
            if (const Expr *expr = expr_at(ast.items, offset))
            {
                const std::string kind = literal_type(expr->kind);
                if (!kind.empty())
                {
                    info.type_name = kind;
                    info.qualified = expr_text(expr);
                    return finish();
                }
            }
            if (compiled)
            {
                if (const Function *fn = find_function(*compiled, name))
                {
                    info.signature = signature_of(*compiled, *fn);
                    info.qualified = fn->name;
                    return finish();
                }
            }
            return {};
        }

        int token_type_for(TokenKind kind, const std::string &text, const Module *module)
        {
            if (kind == TokenKind::StringLiteral)
            {
                return 17;
            }
            if (kind == TokenKind::IntLiteral || kind == TokenKind::FloatLiteral)
            {
                return 18;
            }
            if (kind >= TokenKind::KwDef && kind <= TokenKind::KwAttribute)
            {
                return 14;
            }
            if (kind == TokenKind::At)
            {
                return 19;
            }
            if (kind == TokenKind::Identifier && module)
            {
                for (const Function &fn : module->functions)
                {
                    if (fn.name == text)
                    {
                        return 12;
                    }
                }
                for (const ModuleType &type : module->types)
                {
                    if (type.name == text)
                    {
                        return type.form == TypeForm::Class ? 2 : 1;
                    }
                }
            }
            return -1;
        }
    } // namespace

    int run_language_server(std::istream &input, std::ostream &output)
    {
        std::map<std::string, Document> documents;
        std::string body;
        while (read_message(input, body))
        {
            Json message;
            JsonParser parser(body);
            if (!parser.parse(message) || message.kind != Json::Kind::Object)
            {
                continue;
            }
            const Json *method_field = message.field("method");
            if (!method_field || method_field->kind != Json::Kind::String)
            {
                continue;
            }
            const std::string method = method_field->text;
            const Json *id = message.field("id");
            const Json *params = message.field("params");
            auto reply = [&](const std::string &result) {
                if (!id)
                {
                    return;
                }
                std::string payload = "{\"jsonrpc\":\"2.0\",\"id\":";
                if (id->kind == Json::Kind::Number)
                {
                    payload += std::to_string(static_cast<long long>(id->number));
                }
                else if (id->kind == Json::Kind::String)
                {
                    payload += json_escape(id->text);
                }
                else
                {
                    payload += "null";
                }
                payload += ",\"result\":";
                payload += result;
                payload += "}";
                write_message(output, payload);
            };
            if (method == "initialize")
            {
                reply("{\"capabilities\":{\"textDocumentSync\":1,\"hoverProvider\":true,"
                      "\"definitionProvider\":true,\"completionProvider\":{\"triggerCharacters\":[\".\"]},"
                      "\"semanticTokensProvider\":{\"legend\":{\"tokenTypes\":[\"namespace\",\"type\","
                      "\"class\",\"enum\",\"interface\",\"struct\",\"typeParameter\",\"parameter\","
                      "\"variable\",\"property\",\"enumMember\",\"function\",\"method\",\"keyword\","
                      "\"modifier\",\"comment\",\"string\",\"number\",\"decorator\"],\"tokenModifiers\":[]},"
                      "\"full\":true}}}");
            }
            else if (method == "shutdown")
            {
                reply("null");
            }
            else if (method == "exit")
            {
                return 0;
            }
            else if ((method == "textDocument/didOpen" || method == "textDocument/didChange") &&
                     params)
            {
                const Json *doc = params->field("textDocument");
                const Json *uri = doc ? doc->field("uri") : nullptr;
                std::string text;
                if (method == "textDocument/didOpen")
                {
                    const Json *opened = doc ? doc->field("text") : nullptr;
                    if (opened && opened->kind == Json::Kind::String)
                    {
                        text = opened->text;
                    }
                }
                else
                {
                    const Json *changes = params->field("contentChanges");
                    if (changes && !changes->items.empty() &&
                        changes->items[0].field("text") &&
                        changes->items[0].field("text")->kind == Json::Kind::String)
                    {
                        text = changes->items[0].field("text")->text;
                    }
                }
                if (uri && uri->kind == Json::Kind::String)
                {
                    Document &document = documents[uri->text];
                    document.text = std::move(text);
                    std::string name = "main";
                    const std::size_t slash = uri->text.find_last_of('/');
                    if (slash != std::string::npos)
                    {
                        name = uri->text.substr(slash + 1);
                        const std::size_t dot = name.find('.');
                        if (dot != std::string::npos)
                        {
                            name = name.substr(0, dot);
                        }
                    }
                    analyze(document, name.empty() ? "main" : name, uri->text);
                    std::string note = "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\","
                                       "\"params\":{\"uri\":";
                    note += json_escape(uri->text);
                    note += ",\"diagnostics\":";
                    note += diagnostics_json(document);
                    note += "}}";
                    write_message(output, note);
                }
            }
            else if (method == "textDocument/hover" && params && id)
            {
                const Json *doc = params->field("textDocument");
                const Json *uri = doc ? doc->field("uri") : nullptr;
                const Json *position = params->field("position");
                std::string contents = "null";
                if (uri && position && position->field("line") && position->field("character"))
                {
                    auto found = documents.find(uri->text);
                    if (found != documents.end())
                    {
                        const std::size_t offset = byte_at(
                            found->second.text,
                            static_cast<std::uint32_t>(position->field("line")->number) + 1,
                            static_cast<std::uint32_t>(position->field("character")->number));
                        const std::string name = word_at(found->second.text, offset);
                        const std::string qualifier = qualifier_before(found->second.text, offset);
                        LexResult lexed = lex(found->second.text);
                        ParseResult parsed = lexed.ok ? parse(lexed.tokens) : ParseResult{};
                        std::string module_name = "main";
                        const std::size_t slash = uri->text.find_last_of('/');
                        if (slash != std::string::npos)
                        {
                            module_name = uri->text.substr(slash + 1);
                            const std::size_t dot = module_name.find('.');
                            if (dot != std::string::npos)
                            {
                                module_name = module_name.substr(0, dot);
                            }
                        }
                        std::string value;
                        if (parsed.ok)
                        {
                            value = hover_text(module_name, parsed.module,
                                               found->second.compiled ? &found->second.module
                                                                      : nullptr,
                                               name, qualifier, offset);
                        }
                        else if (found->second.compiled)
                        {
                            if (const Function *fn = find_function(found->second.module, name))
                            {
                                value = signature_of(found->second.module, *fn);
                            }
                        }
                        if (!value.empty())
                        {
                            contents = std::string("{\"contents\":{\"kind\":\"plaintext\",\"value\":") +
                                       json_escape(value) + "}}";
                        }
                    }
                }
                reply(contents);
            }
            else if (method == "textDocument/definition" && params && id)
            {
                const Json *doc = params->field("textDocument");
                const Json *uri = doc ? doc->field("uri") : nullptr;
                const Json *position = params->field("position");
                std::string result = "null";
                if (uri && position && position->field("line") && position->field("character"))
                {
                    auto found = documents.find(uri->text);
                    if (found != documents.end())
                    {
                        const std::size_t offset = byte_at(
                            found->second.text,
                            static_cast<std::uint32_t>(position->field("line")->number) + 1,
                            static_cast<std::uint32_t>(position->field("character")->number));
                        const std::string name = word_at(found->second.text, offset);
                        const std::string qualifier = qualifier_before(found->second.text, offset);
                        LexResult lexed = lex(found->second.text);
                        ParseResult parsed = lexed.ok ? parse(lexed.tokens) : ParseResult{};
                        SourceLocation location;
                        bool resolved = false;
                        if (parsed.ok && !qualifier.empty())
                        {
                            bool imported = false;
                            for (const StmtPtr &item : parsed.module.items)
                            {
                                if (item && item->kind == StmtKind::Import && item->name == qualifier)
                                {
                                    imported = true;
                                }
                            }
                            if (imported)
                            {
                                std::string other_text;
                                std::string other_uri;
                                if (const Document *other = document_named(documents, qualifier))
                                {
                                    other_text = other->text;
                                    for (const auto &entry : documents)
                                    {
                                        if (&entry.second == other)
                                        {
                                            other_uri = entry.first;
                                        }
                                    }
                                }
                                else
                                {
                                    const std::filesystem::path current(file_path_from_uri(uri->text));
                                    const std::filesystem::path sibling =
                                        current.parent_path() / (qualifier + ".luc");
                                    if (read_text_file(sibling, other_text))
                                    {
                                        other_uri = uri_for_path(sibling);
                                    }
                                }
                                if (!other_text.empty())
                                {
                                    LexResult other_lex = lex(other_text);
                                    ParseResult other_parsed =
                                        other_lex.ok ? parse(other_lex.tokens) : ParseResult{};
                                    if (other_parsed.ok)
                                    {
                                        resolved = lookup_in_module(other_text, other_uri,
                                                                    other_parsed.module, name, {},
                                                                    other_text.size(), location);
                                    }
                                }
                            }
                        }
                        if (!resolved && parsed.ok)
                        {
                            resolved = lookup_in_module(found->second.text, uri->text, parsed.module,
                                                        name, qualifier, offset, location);
                        }
                        if (!resolved && found->second.compiled)
                        {
                            if (const Function *fn = find_function(found->second.module, name))
                            {
                                location.uri = uri->text;
                                location.line = fn->lines.empty() ? 1 : fn->lines.front().line;
                                location.column = 1;
                                resolved = true;
                            }
                        }
                        if (resolved)
                        {
                            result = std::string("{\"uri\":") + json_escape(location.uri) +
                                     ",\"range\":{\"start\":{\"line\":" +
                                     std::to_string(location.line > 0 ? location.line - 1 : 0) +
                                     ",\"character\":" +
                                     std::to_string(location.column > 0 ? location.column - 1 : 0) +
                                     "},\"end\":{\"line\":" +
                                     std::to_string(location.line > 0 ? location.line - 1 : 0) +
                                     ",\"character\":" +
                                     std::to_string(location.column > 0 ? location.column : 1) +
                                     "}}}";
                        }
                    }
                }
                reply(result);
            }
            else if (method == "textDocument/completion" && params && id)
            {
                const Json *doc = params->field("textDocument");
                const Json *uri = doc ? doc->field("uri") : nullptr;
                std::string items = "[";
                bool first = true;
                auto add = [&](const std::string &label, int kind) {
                    if (!first)
                    {
                        items.push_back(',');
                    }
                    first = false;
                    items += "{\"label\":";
                    items += json_escape(label);
                    items += ",\"kind\":";
                    items += std::to_string(kind);
                    items += "}";
                };
                if (uri)
                {
                    auto found = documents.find(uri->text);
                    if (found != documents.end() && found->second.compiled)
                    {
                        for (const Function &fn : found->second.module.functions)
                        {
                            add(fn.name, 3);
                        }
                    }
                }
                add("if", 14);
                add("while", 14);
                add("return", 14);
                items.push_back(']');
                reply(items);
            }
            else if (method == "textDocument/semanticTokens/full" && params && id)
            {
                const Json *doc = params->field("textDocument");
                const Json *uri = doc ? doc->field("uri") : nullptr;
                std::string data = "[";
                if (uri)
                {
                    auto found = documents.find(uri->text);
                    if (found != documents.end())
                    {
                        LexResult lexed = lex(found->second.text);
                        std::uint32_t previous_line = 0;
                        std::uint32_t previous_char = 0;
                        bool any = false;
                        const Module *module =
                            found->second.compiled ? &found->second.module : nullptr;
                        for (const Token &token : lexed.tokens)
                        {
                            int type = token_type_for(token.kind, token.text, module);
                            if (type < 0 || token.line == 0)
                            {
                                continue;
                            }
                            std::uint32_t line = token.line - 1;
                            std::uint32_t character =
                                utf16_length(found->second.text, 0, token.start);
                            std::size_t line_start = found->second.text.rfind('\n', token.start);
                            line_start = line_start == std::string::npos ? 0 : line_start + 1;
                            character = utf16_length(found->second.text, line_start, token.start);
                            std::uint32_t length =
                                utf16_length(found->second.text, token.start, token.end);
                            std::uint32_t delta_line = line - previous_line;
                            std::uint32_t delta_char =
                                delta_line == 0 ? character - previous_char : character;
                            if (any)
                            {
                                data.push_back(',');
                            }
                            any = true;
                            data += std::to_string(delta_line) + "," + std::to_string(delta_char) +
                                    "," + std::to_string(length) + "," + std::to_string(type) +
                                    ",0";
                            previous_line = line;
                            previous_char = character;
                        }
                    }
                }
                data.push_back(']');
                reply(std::string("{\"data\":") + data + "}");
            }
            else if (id)
            {
                reply("null");
            }
        }
        return 0;
    }
} // namespace lucid
