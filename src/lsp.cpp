#include "compiler.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <iostream>
#endif

namespace lucid
{
    namespace
    {
        namespace fs = std::filesystem;
        using Bytes = std::size_t;
        struct Span
        {
            Bytes start = 0, end = 0;
            bool contains(Bytes at) const { return start <= at && at < end; }
        };

        int hex(char c)
        {
            if ('0' <= c && c <= '9') return c - '0';
            if ('a' <= c && c <= 'f') return c - 'a' + 10;
            if ('A' <= c && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        void append_utf8(std::string &out, unsigned cp)
        {
            if (cp < 0x80)
            {
                out += static_cast<char>(cp);
                return;
            }
            const int count = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            static constexpr unsigned prefix[] = {0, 0xC0, 0xE0, 0xF0};
            out += static_cast<char>(prefix[count] | (cp >> (6 * count)));
            for (int i = count - 1; i >= 0; --i) out += static_cast<char>(0x80 | ((cp >> (6 * i)) & 63));
        }

        struct Json
        {
            enum class Kind
            {
                Null,
                Boolean,
                Number,
                String,
                Array,
                Object
            };
            Kind kind = Kind::Null;
            std::string text;
            std::vector<Json> items;
            std::map<std::string, Json> fields;

            const Json &operator[](std::string_view key) const
            {
                static const Json missing;
                auto it = fields.find(std::string(key));
                return it == fields.end() ? missing : it->second;
            }

            std::optional<Bytes> integer() const
            {
                Bytes n = 0;
                auto end = text.data() + text.size();
                auto parsed = std::from_chars(text.data(), end, n);
                if (kind == Kind::Number && parsed.ec == std::errc{} && parsed.ptr == end) return n;
                return std::nullopt;
            }

            std::optional<std::int64_t> signed_integer() const
            {
                std::int64_t n = 0;
                auto end = text.data() + text.size();
                auto parsed = std::from_chars(text.data(), end, n);
                if (kind == Kind::Number && parsed.ec == std::errc{} && parsed.ptr == end) return n;
                return std::nullopt;
            }
        };

        class JsonReader
        {
            std::string_view input;
            Bytes at = 0;

            char peek() const { return at < input.size() ? input[at] : '\0'; }
            bool take(char c)
            {
                if (peek() != c || at == input.size()) return false;
                ++at;
                return true;
            }
            void space()
            {
                while (std::isspace(static_cast<unsigned char>(peek()))) ++at;
            }
            bool hex4(unsigned &cp)
            {
                cp = 0;
                for (int i = 0; i < 4; ++i)
                {
                    int digit = hex(peek());
                    if (digit < 0) return false;
                    cp = (cp << 4) | static_cast<unsigned>(digit);
                    ++at;
                }
                return true;
            }
            bool string(std::string &out)
            {
                if (!take('"')) return false;
                while (at < input.size())
                {
                    unsigned char c = static_cast<unsigned char>(input[at++]);
                    if (c == '"') return true;
                    if (c < 32) return false;
                    if (c != '\\')
                    {
                        out += static_cast<char>(c);
                        continue;
                    }
                    if (at == input.size()) return false;
                    switch (input[at++])
                    {
                    case '"':
                        out += '"';
                        break;
                    case '\\':
                        out += '\\';
                        break;
                    case '/':
                        out += '/';
                        break;
                    case 'b':
                        out += '\b';
                        break;
                    case 'f':
                        out += '\f';
                        break;
                    case 'n':
                        out += '\n';
                        break;
                    case 'r':
                        out += '\r';
                        break;
                    case 't':
                        out += '\t';
                        break;
                    case 'u': {
                        unsigned cp;
                        if (!hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF)
                        {
                            unsigned low;
                            if (!take('\\') || !take('u') || !hex4(low) || low < 0xDC00 || low > 0xDFFF)
                                return false;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        }
                        if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        return false;
                    }
                }
                return false;
            }
            bool value(Json &out, unsigned depth)
            {
                if (depth > 128) return false;
                space();
                if (take('{') || take('['))
                {
                    const bool object = input[at - 1] == '{';
                    out.kind = object ? Json::Kind::Object : Json::Kind::Array;
                    const char close = object ? '}' : ']';
                    space();
                    if (take(close)) return true;
                    do
                    {
                        space();
                        std::string key;
                        if (object)
                        {
                            if (!string(key)) return false;
                            space();
                            if (!take(':')) return false;
                        }
                        Json child;
                        if (!value(child, depth + 1)) return false;
                        if (object)
                            out.fields.emplace(std::move(key), std::move(child));
                        else
                            out.items.push_back(std::move(child));
                        space();
                    } while (take(','));
                    return take(close);
                }
                if (peek() == '"')
                {
                    out.kind = Json::Kind::String;
                    return string(out.text);
                }
                for (std::string_view literal : {"true", "false", "null"})
                {
                    if (input.substr(at, literal.size()) == literal)
                    {
                        at += literal.size();
                        out.kind = literal == "null" ? Json::Kind::Null : Json::Kind::Boolean;
                        out.text = literal;
                        return true;
                    }
                }
                const Bytes start = at;
                take('-');
                auto digits = [&] {
                    const Bytes first = at;
                    while ('0' <= peek() && peek() <= '9') ++at;
                    return at != first;
                };
                if (!take('0') && !digits()) return false;
                if (take('.') && !digits()) return false;
                if (take('e') || take('E'))
                {
                    if (!take('+')) take('-');
                    if (!digits()) return false;
                }
                out.kind = Json::Kind::Number;
                out.text = input.substr(start, at - start);
                return true;
            }

          public:
            explicit JsonReader(std::string_view body) : input(body) {}
            bool parse(Json &out)
            {
                if (!value(out, 0)) return false;
                space();
                return at == input.size();
            }
        };

        std::string quote(std::string_view text)
        {
            std::string out = "\"";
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
                    if (c < 32)
                    {
                        constexpr char digits[] = "0123456789abcdef";
                        out += "\\u00";
                        out += digits[c >> 4];
                        out += digits[c & 15];
                    }
                    else
                        out += static_cast<char>(c);
                    break;
                }
            }
            return out + '"';
        }

        void append_item(std::string &array, const std::string &item)
        {
            if (array.size() > 1) array += ',';
            array += item;
        }

        bool read_message(std::istream &input, std::string &body)
        {
            std::string line;
            Bytes size = 0;
            constexpr std::string_view prefix = "Content-Length:";
            while (std::getline(input, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) break;
                if (line.compare(0, prefix.size(), prefix) != 0) continue;
                const auto begin = line.find_first_not_of(" \t", prefix.size());
                if (begin == std::string::npos) return false;
                auto parsed = std::from_chars(line.data() + begin, line.data() + line.size(), size);
                if (parsed.ec != std::errc{} || size > 64 * 1024 * 1024) return false;
            }
            if (!input || size == 0) return false;
            body.resize(size);
            return static_cast<bool>(input.read(body.data(), static_cast<std::streamsize>(size)));
        }

        void send(std::ostream &out, const std::string &body)
        {
            out << "Content-Length: " << body.size() << "\r\n\r\n" << body << std::flush;
        }

        struct Position
        {
            Bytes line = 0, character = 0;
        };

        // All protocol offsets pass through this index. The compiler and
        // symbol index exclusively use half-open UTF-8 byte spans.
        struct LineIndex
        {
            std::vector<Bytes> starts{0};
            explicit LineIndex(std::string_view text = {})
            {
                for (Bytes i = 0; i < text.size(); ++i)
                {
                    if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
                    if (text[i] == '\n' || text[i] == '\r') starts.push_back(i + 1);
                }
            }

            static Bytes width(std::string_view text, Bytes i)
            {
                const auto c = static_cast<unsigned char>(text[i]);
                const Bytes n = c < 0xC2 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c <= 0xF4 ? 4 : 1;
                if (n > text.size() - i) return 1;
                for (Bytes j = 1; j < n; ++j)
                    if ((static_cast<unsigned char>(text[i + j]) & 0xC0) != 0x80) return 1;
                return n;
            }

            Bytes line_end(std::string_view text, Bytes line) const
            {
                Bytes end = line + 1 < starts.size() ? starts[line + 1] : text.size();
                while (end > starts[line] && (text[end - 1] == '\n' || text[end - 1] == '\r')) --end;
                return end;
            }

            std::optional<Bytes> offset(std::string_view text, const Json &at) const
            {
                auto line = at["line"].integer(), character = at["character"].integer();
                if (!line || !character || *line >= starts.size()) return {};
                const Bytes end = line_end(text, *line);
                Bytes i = starts[*line], units = 0;
                while (i < end && units < *character)
                {
                    const Bytes n = width(text, i);
                    units += n == 4 ? 2 : 1;
                    if (units > *character) return {}; // middle of a surrogate pair
                    i += n;
                }
                return i;
            }

            Position position(std::string_view text, Bytes at) const
            {
                at = std::min(at, text.size());
                const Bytes line = std::upper_bound(starts.begin(), starts.end(), at) - starts.begin() - 1;
                const Bytes end = std::min(at, line_end(text, line));
                Bytes units = 0;
                for (Bytes i = starts[line]; i < end;)
                {
                    const Bytes n = width(text, i);
                    if (n > end - i) break;
                    units += n == 4 ? 2 : 1;
                    i += n;
                }
                return {line, units};
            }

            Bytes compiler_offset(std::string_view text, Bytes line, Bytes byte_column) const
            {
                if (!line || line > starts.size()) return text.size();
                const Bytes start = starts[line - 1], end = line_end(text, line - 1);
                return start + std::min(byte_column ? byte_column - 1 : 0, end - start);
            }
        };

        std::string position_json(Position pos)
        {
            return "{\"line\":" + std::to_string(pos.line) +
                   ",\"character\":" + std::to_string(pos.character) + "}";
        }

        fs::path path_for_uri(std::string_view uri)
        {
            constexpr std::string_view protocol = "file://";
            if (uri.substr(0, protocol.size()) != protocol) return {};
            uri.remove_prefix(protocol.size());
            std::string path;
            for (Bytes i = 0; i < uri.size(); ++i)
            {
                if (uri[i] == '%' && i + 2 < uri.size())
                {
                    const int a = hex(uri[i + 1]), b = hex(uri[i + 2]);
                    if (a >= 0 && b >= 0)
                    {
                        if (a == 0 && b == 0) return {};
                        path += static_cast<char>(a * 16 + b);
                        i += 2;
                        continue;
                    }
                }
                path += uri[i];
            }
            if (path.compare(0, 10, "localhost/") == 0) path.erase(0, 9);
            if (!path.empty() && path.front() != '/') path.insert(0, "//");
            if (path.size() > 2 && path[0] == '/' && path[2] == ':') path.erase(0, 1);
            if (!is_valid_utf8(path)) return {};
            return fs::path(std::u8string(path.begin(), path.end())).lexically_normal();
        }

        std::string path_string(const fs::path &path)
        {
            const auto utf8 = path.generic_u8string();
            return std::string(utf8.begin(), utf8.end());
        }

        std::string uri_for_path(const fs::path &path)
        {
            const auto text = path_string(path);
            std::string uri = text.compare(0, 2, "//") == 0     ? "file:"
                              : !text.empty() && text[0] == '/' ? "file://"
                                                                : "file:///";
            constexpr char digits[] = "0123456789ABCDEF";
            for (unsigned char c : text)
            {
                if ((std::isalnum(c) && c < 128) || c == '/' || c == ':' || c == '-' || c == '_' ||
                    c == '.' || c == '~')
                    uri += static_cast<char>(c);
                else
                {
                    uri += '%';
                    uri += digits[c >> 4];
                    uri += digits[c & 15];
                }
            }
            return uri;
        }

        std::string path_key(const fs::path &path)
        {
            std::string key = path_string(path);
#ifdef _WIN32
            for (char &c : key)
                if ('A' <= c && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
#endif
            return key;
        }

        enum class Kind
        {
            Import,
            Type,
            Class,
            Enum,
            Struct,
            Parameter,
            Local,
            Field,
            EnumMember,
            Function,
            Method,
            Attribute,
            State,
            External,
            Self
        };

        constexpr std::string_view token_legend =
            R"(["namespace","type","class","enum","interface","struct","typeParameter","parameter","variable","property","enumMember","function","method","keyword","modifier","comment","string","number","decorator"])";

        int semantic_kind(Kind kind)
        {
            switch (kind)
            {
            case Kind::Import:
                return 0;
            case Kind::Type:
                return 1;
            case Kind::Class:
                return 2;
            case Kind::Enum:
                return 3;
            case Kind::Struct:
                return 5;
            case Kind::Parameter:
            case Kind::Self:
                return 7;
            case Kind::Local:
            case Kind::State:
                return 8;
            case Kind::Field:
                return 9;
            case Kind::EnumMember:
                return 10;
            case Kind::Function:
            case Kind::External:
                return 11;
            case Kind::Method:
                return 12;
            case Kind::Attribute:
                return 18;
            }
            return -1;
        }

        bool type_kind(Kind kind)
        {
            return kind == Kind::Type || kind == Kind::Class || kind == Kind::Enum || kind == Kind::Struct;
        }

        bool call_kind(Kind kind)
        {
            return kind == Kind::Function || kind == Kind::External || kind == Kind::Method ||
                   kind == Kind::Attribute;
        }

        bool primitive(std::string_view name)
        {
            return name == "Int" || name == "Float" || name == "String" || name == "Bool" || name == "Void" ||
                   name == "None" || name == "Array" || name == "Map" || name == "Result";
        }

        std::optional<Kind> declaration_kind(StmtKind kind, bool member)
        {
            switch (kind)
            {
            case StmtKind::Import: return Kind::Import;
            case StmtKind::ClassDef: return Kind::Class;
            case StmtKind::StructDef: return Kind::Struct;
            case StmtKind::EnumDef: return Kind::Enum;
            case StmtKind::HandleDef: return Kind::Type;
            case StmtKind::AttributeDef: return Kind::Attribute;
            case StmtKind::State: return member ? Kind::Field : Kind::State;
            case StmtKind::FunctionDef: return member ? Kind::Method : Kind::Function;
            case StmtKind::ExternDef: return Kind::External;
            default: return {};
            }
        }

        struct BuiltinMethod
        {
            std::string name, result, parameter;

            std::string signature() const { return result + " " + name + "(" + parameter + ")"; }
        };

        std::vector<BuiltinMethod> builtin_methods(const std::string &type)
        {
            if (type == "String") return {{"len", "Int", {}}};
            if (type.starts_with("Array<") && type.ends_with('>'))
                return {{"len", "Int", {}}, {"push", "Void", type.substr(6, type.size() - 7) + " value"}};
            if (type.starts_with("Map<") && type.ends_with('>'))
            {
                Bytes depth = 0;
                for (Bytes i = 4; i + 1 < type.size(); ++i)
                {
                    if (type[i] == '(' || type[i] == '<')
                        ++depth;
                    else if ((type[i] == ')' || (type[i] == '>' && type[i - 1] != '-')) && depth)
                        --depth;
                    else if (type[i] == ',' && !depth)
                    {
                        const auto value = type.find_first_not_of(' ', i + 1);
                        return {{"len", "Int", {}},
                                {"get", type.substr(value, type.size() - value - 1) + "?",
                                 type.substr(4, i - 4) + " key"}};
                    }
                }
            }
            return {};
        }

        struct Document;
        struct Symbol
        {
            Document *document = nullptr;
            Symbol *parent = nullptr;
            Document *imported = nullptr;
            Symbol *alias_target = nullptr;
            const Stmt *statement = nullptr;
            const std::vector<AttrUse> *attributes = nullptr;
            std::string name, qualified, type;
            Kind kind = Kind::Local;
            Span name_span, extent, scope;
            Bytes visible = 0;
            bool exported = false;
            bool inferred = false;
            bool state_namespace = false;
            std::vector<Symbol *> children;
        };

        struct Occurrence
        {
            Span span;
            Symbol *symbol = nullptr;
            bool declaration = false;
            bool qualified = false;
        };

        struct Expression
        {
            const Expr *expr;
            std::string type;
            Symbol *symbol;
        };

        struct Call
        {
            const Expr *expr;
            Symbol *callee;
            Bytes first_arg;
        };

        struct Document
        {
            fs::path path;
            std::string key, uri, name, text;
            std::optional<std::int64_t> version;
            bool open = false, disk_present = false;
            fs::file_time_type mtime{};
            std::uintmax_t size = 0;
            Bytes revision = 0;
            LineIndex lines;
            LexResult lexed;
            ParseResult parsed;
            Diagnostic lex_error;
            std::vector<const Token *> tokens; // no layout; points into cached lexed tokens
            std::map<std::string, Document *> dependencies;
            std::map<std::string, Bytes> analysis_key;
            SourceAnalysis analysis;
            std::map<std::string, Symbol *> globals;
            std::map<std::string, Symbol *> imported_names;
            std::vector<Symbol *> roots, locals;
            std::map<Bytes, Occurrence> occurrences;
            std::map<Bytes, BuiltinMethod> builtin_members;
            std::set<Bytes> type_tokens;
            std::vector<Span> annotations;
            std::vector<Span> loops;
            std::vector<Expression> expressions;
            std::vector<Call> calls;
            Symbol *state_ns = nullptr;

            void parse_text(std::string contents, Bytes serial)
            {
                text = std::move(contents);
                revision = serial;
                lines = LineIndex(text);
                lexed = lex(text, true);
                lex_error = {};
                if (!lexed.ok || !is_valid_utf8(text))
                {
                    lex_error.valid = true;
                    lex_error.code = "lex-error";
                    lex_error.message = lexed.ok ? "source is not valid UTF-8" : lexed.message;
                    lex_error.line = lexed.line;
                    lex_error.column = lexed.column;
                    lex_error.start = static_cast<std::uint32_t>(lexed.start);
                    lex_error.end = static_cast<std::uint32_t>(lexed.end);
                }
                parsed = parse(lexed.tokens, true);
                tokens.clear();
                for (const Token &token : lexed.tokens)
                    if (token.kind >= TokenKind::Identifier && token.end > token.start)
                        tokens.push_back(&token);
            }

            std::string range(Span span) const
            {
                return "{\"start\":" + position_json(lines.position(text, span.start)) +
                       ",\"end\":" + position_json(lines.position(text, span.end)) + "}";
            }

            std::string location(Span span) const
            {
                return "{\"uri\":" + quote(uri) + ",\"range\":" + range(span) + "}";
            }

            std::string edit(Span span, std::string_view replacement) const
            {
                return "{\"range\":" + range(span) + ",\"newText\":" + quote(replacement) + "}";
            }

            Bytes token_after(Bytes at) const
            {
                return std::lower_bound(tokens.begin(), tokens.end(), at,
                                        [](const Token *token, Bytes pos) { return token->start < pos; }) -
                       tokens.begin();
            }

            const Occurrence *at(Bytes pos) const
            {
                auto it = occurrences.upper_bound(pos);
                if (it == occurrences.begin()) return nullptr;
                const auto &entry = std::prev(it)->second;
                return entry.span.contains(pos) ? &entry : nullptr;
            }

            std::string inferred_type(const Expr &expr) const
            {
                auto found = analysis.expression_types.find(&expr);
                if (found == analysis.expression_types.end()) return {};
                return type_name(analysis.compilation.module, found->second);
            }

            const ModuleType *expression_type(const Expr *expr) const
            {
                auto found = analysis.expression_types.find(expr);
                const auto &module = analysis.compilation.module;
                if (found == analysis.expression_types.end() || !type_index_valid(module, found->second))
                    return nullptr;
                return &module.types[found->second.value];
            }
        };

        Span span_of(const Token &token)
        {
            return {token.start, token.end};
        }
        Span name_span(Bytes offset, std::string_view name)
        {
            return {offset, offset + name.size()};
        }

        Span diagnostic_span(const Document &doc, Bytes start, Bytes end, Bytes line, Bytes byte_column)
        {
            if (start == 0 && end == 0 && line)
            {
                start = doc.lines.compiler_offset(doc.text, line, byte_column);
                const Bytes i = doc.token_after(start);
                end = i < doc.tokens.size() && doc.tokens[i]->start == start ? doc.tokens[i]->end : start;
            }
            return {start, std::max(start, end)};
        }

        std::string signature(Kind kind, const Stmt &stmt)
        {
            if (!call_kind(kind) && kind != Kind::Struct) return {};
            std::string result = kind == Kind::Attribute ? "@"
                                 : kind == Kind::Struct
                                     ? ""
                                     : (stmt.type_name.empty() ? "Void" : stmt.type_name) + " ";
            result += stmt.name + "(";
            for (Bytes i = 0; i < stmt.params.size(); ++i)
            {
                if (i) result += ", ";
                result += stmt.params[i].type_name + " " + stmt.params[i].name;
            }
            return result + ")";
        }

        std::string signature(const Symbol &symbol)
        {
            return symbol.statement ? signature(symbol.kind, *symbol.statement) : std::string{};
        }

        struct CatalogDeclaration
        {
            std::string name, container, detail;
            Position start, end;
            Kind kind;
            bool exported;
        };

        struct CatalogSource
        {
            fs::file_time_type mtime;
            std::uintmax_t size;
            std::string uri;
            std::vector<CatalogDeclaration> declarations;
            std::vector<std::string> imports;
        };

        // Keep discovered files out of the binding/analysis graph. Only open
        // files and actual imports participate in diagnostics and references.
        class SourceCatalog
        {
            using Paths = std::map<std::string, fs::path>;
            static constexpr Bytes file_limit = 256, entry_limit = 8192, depth_limit = 8;
            static constexpr Bytes source_limit = 256 * 1024;
            std::vector<fs::path> roots;
            std::optional<Paths> workspace_paths;
            std::map<std::string, CatalogSource> cache;

            static Paths scan(const std::vector<fs::path> &roots, bool recursive)
            {
                std::deque<std::pair<fs::path, Bytes>> directories;
                std::set<std::string> visited;
                for (const auto &root : roots)
                    if (visited.insert(path_key(root)).second) directories.emplace_back(root, 0);
                Paths files;
                Bytes entries = 0;
                while (!directories.empty() && entries < entry_limit && files.size() < file_limit)
                {
                    auto [directory, depth] = std::move(directories.front());
                    directories.pop_front();
                    std::error_code error;
                    fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, error);
                    for (; !error && it != fs::directory_iterator{} &&
                           entries < entry_limit && files.size() < file_limit; it.increment(error))
                    {
                        ++entries;
                        const auto &path = it->path();
                        const auto name = path_string(path.filename());
                        if (name.starts_with('.') || !is_valid_utf8(name)) continue;
                        std::error_code status_error;
                        const auto status = it->symlink_status(status_error);
                        if (status_error) continue;
                        if (fs::is_regular_file(status) && path.extension() == ".luc")
                            files.try_emplace(path_key(path), path);
                        else if (recursive && depth < depth_limit && fs::is_directory(status) &&
                                 visited.insert(path_key(path)).second)
                            directories.emplace_back(path, depth + 1);
                    }
                }
                return files;
            }

          public:
            void configure(const Json &params)
            {
                roots.clear();
                for (const auto &folder : params["workspaceFolders"].items)
                {
                    auto path = path_for_uri(folder["uri"].text);
                    if (path.is_absolute()) roots.push_back(std::move(path));
                    if (roots.size() == 64) break;
                }
                if (roots.empty())
                {
                    auto path = path_for_uri(params["rootUri"].text);
                    if (path.empty() && params["rootUri"].kind == Json::Kind::Null &&
                        params["rootPath"].kind == Json::Kind::String &&
                        is_valid_utf8(params["rootPath"].text))
                    {
                        const auto &text = params["rootPath"].text;
                        path = fs::path(std::u8string(text.begin(), text.end())).lexically_normal();
                    }
                    if (path.is_absolute()) roots.push_back(std::move(path));
                }
                workspace_paths.reset();
            }

            const Paths &workspace_files()
            {
                if (!workspace_paths) workspace_paths = scan(roots, true);
                return *workspace_paths;
            }

            static Paths siblings(const fs::path &directory)
            {
                return directory.empty() ? Paths{} : scan({directory}, false);
            }

            void invalidate(const fs::path &path)
            {
                cache.erase(path_key(path));
                workspace_paths.reset();
            }

            static std::vector<std::string> imports(const AstModule &module)
            {
                std::vector<std::string> names;
                for (const auto &item : module.items)
                    if (item->kind == StmtKind::Import) names.push_back(item->name);
                return names;
            }

            static std::vector<CatalogDeclaration> declarations(const AstModule &module,
                                                                const LineIndex &lines, std::string_view text)
            {
                std::vector<CatalogDeclaration> found;
                auto add = [&](Kind kind, const std::string &name, const std::string &container,
                               std::string detail, Bytes start, bool exported = false) {
                    if (!name.empty() && found.size() < 2048)
                        found.push_back({name, container, std::move(detail), lines.position(text, start),
                                         lines.position(text, start + name.size()), kind, exported});
                };
                auto statement = [&](const Stmt &stmt, const std::string &container) {
                    const auto kind = declaration_kind(stmt.kind, !container.empty());
                    if (!kind || *kind == Kind::Import) return;
                    auto detail = signature(*kind, stmt);
                    if (*kind == Kind::Class)
                    {
                        detail = stmt.name + "()";
                        for (const auto &member : stmt.body)
                            if (member->kind == StmtKind::FunctionDef && member->name == "init")
                            {
                                detail = signature(Kind::Method, *member);
                                detail.replace(0, detail.find('('), stmt.name);
                                break;
                            }
                    }
                    if (detail.empty()) detail = type_kind(*kind) ? stmt.name : stmt.type_name;
                    add(*kind, stmt.name, container, std::move(detail), stmt.name_start, stmt.exported);
                };
                for (const auto &item : module.items)
                {
                    statement(*item, "");
                    if (item->kind == StmtKind::ClassDef)
                        for (const auto &member : item->body) statement(*member, item->name);
                    else if (item->kind == StmtKind::StructDef)
                        for (const auto &field : item->params)
                            add(Kind::Field, field.name, item->name, field.type_name, field.name_start);
                    else if (item->kind == StmtKind::EnumDef)
                        for (Bytes i = 0; i < item->names.size() && i < item->name_starts.size(); ++i)
                            add(Kind::EnumMember, item->names[i], item->name, item->name, item->name_starts[i]);
                }
                return found;
            }

            const CatalogSource *read(const fs::path &path)
            {
                std::error_code error;
                if (!fs::is_regular_file(fs::symlink_status(path, error)) || error) return nullptr;
                const auto time = fs::last_write_time(path, error);
                if (error) return nullptr;
                const auto size = fs::file_size(path, error);
                if (error || size > source_limit) return nullptr;
                auto key = path_key(path);
                auto existing = cache.find(key);
                if (existing != cache.end() && existing->second.size == size && existing->second.mtime == time)
                    return &existing->second;
                std::ifstream input(path, std::ios::binary);
                if (!input) return nullptr;
                std::string text(static_cast<Bytes>(size) + 1, '\0');
                input.read(text.data(), static_cast<std::streamsize>(text.size()));
                if (input.bad() || static_cast<std::uintmax_t>(input.gcount()) != size) return nullptr;
                text.resize(static_cast<Bytes>(size));
                if (!is_valid_utf8(text)) return nullptr;
                auto parsed = parse(lex(text).tokens, true);
                if (cache.size() >= file_limit && existing == cache.end()) cache.erase(cache.begin());
                CatalogSource source{time, size, uri_for_path(path),
                                     declarations(parsed.module, LineIndex(text), text), imports(parsed.module)};
                return &cache.insert_or_assign(std::move(key), std::move(source)).first->second;
            }
        };

        class Workspace
        {
            Bytes serial = 0;
            bool dirty = false;
            std::deque<Symbol> symbols;

            Document &store(const fs::path &path, const std::string &uri)
            {
                const auto key = path.empty() ? uri : path_key(path);
                auto [it, fresh] = documents.try_emplace(key);
                Document &doc = it->second;
                if (fresh)
                {
                    doc.path = path;
                    doc.key = key;
                    doc.uri = uri;
                    doc.name = path.empty() ? "main" : path_string(path.stem());
                }
                return doc;
            }

            Document *disk(const fs::path &path)
            {
                const auto key = path_key(path);
                auto old = documents.find(key);
                if (old != documents.end() && old->second.open) return &old->second;
                std::error_code error;
                if (!fs::is_regular_file(path, error)) return nullptr;
                const auto time = fs::last_write_time(path, error);
                if (error) return nullptr;
                const auto size = fs::file_size(path, error);
                if (error) return nullptr;
                Document &doc = store(path, uri_for_path(path));
                if (doc.disk_present && doc.mtime == time && doc.size == size) return &doc;
                std::ifstream input(path, std::ios::binary);
                if (!input) return nullptr;
                std::ostringstream buffer;
                buffer << input.rdbuf();
                std::string contents = buffer.str();
                doc.disk_present = true;
                doc.mtime = time;
                doc.size = size;
                if (!doc.revision || contents != doc.text)
                {
                    doc.parse_text(std::move(contents), ++serial);
                    dirty = true;
                }
                return &doc;
            }

            void discover(Document &doc, std::set<Document *> &reachable)
            {
                if (!reachable.insert(&doc).second) return;
                std::map<std::string, Document *> dependencies;
                for (const auto &stmt : doc.parsed.module.items)
                {
                    if (stmt->kind != StmtKind::Import || doc.path.empty()) continue;
                    Document *dep = disk(doc.path.parent_path() / (stmt->name + ".luc"));
                    if (dep)
                    {
                        dependencies.emplace(stmt->name, dep);
                        discover(*dep, reachable);
                    }
                }
                dirty |= dependencies != doc.dependencies;
                doc.dependencies = std::move(dependencies);
            }

            void compile(Document &doc)
            {
                std::map<std::string, Document *> units;
                std::function<void(const std::string &, Document &)> collect;
                collect = [&](const std::string &name, Document &unit) {
                    if (!units.emplace(name, &unit).second) return;
                    for (auto &[dep_name, dep] : unit.dependencies) collect(dep_name, *dep);
                };
                collect(doc.name, doc);
                std::map<std::string, Bytes> key;
                for (const auto &[name, unit] : units) key.emplace(unit->key + '\n' + name, unit->revision);
                if (doc.analysis_key == key) return;
                doc.analysis_key = std::move(key);
                doc.analysis = analyze_source(doc.name, [&](const std::string &name) -> ParsedSource {
                    auto unit = units.find(name);
                    if (unit == units.end()) return {};
                    Document &source = *unit->second;
                    return {source.key, &source.parsed, source.lex_error.valid ? &source.lex_error : nullptr};
                });
            }

            static void bind(Document &doc, Span span, Symbol *symbol, bool decl = false,
                             bool qualified = false)
            {
                if (symbol && span.start < span.end)
                    doc.occurrences[span.start] = {span, symbol, decl, qualified};
            }

            Symbol *add(Document &doc, Symbol *parent, std::string name, Kind kind, Span at, Span extent,
                        std::string type = {}, const Stmt *stmt = nullptr,
                        const std::vector<AttrUse> *attrs = nullptr, bool exported = false)
            {
                auto &symbol = symbols.emplace_back();
                symbol.document = &doc;
                symbol.parent = parent;
                symbol.name = std::move(name);
                symbol.qualified = (parent ? parent->qualified : doc.name) + "." + symbol.name;
                symbol.kind = kind;
                symbol.name_span = at;
                symbol.extent = {std::min(at.start, extent.start), std::max(at.end, extent.end)};
                symbol.type = std::move(type);
                symbol.statement = stmt;
                symbol.attributes = attrs;
                symbol.exported = exported;
                bind(doc, at, &symbol, true);
                if (parent) parent->children.push_back(&symbol);
                return &symbol;
            }

            void declare(Document &doc, const Stmt &stmt, Symbol *owner = nullptr)
            {
                const auto classified = declaration_kind(stmt.kind, owner != nullptr);
                if (!classified) return;
                const Kind kind = *classified;
                Bytes start = stmt.attributes.empty() ? stmt.start : stmt.attributes.front().start - 1;
                if (stmt.type_span.end && stmt.type_span.start < start) start = stmt.type_span.start;
                if (kind == Kind::Import)
                {
                    auto *source = add(doc, nullptr, stmt.name, kind,
                                       name_span(stmt.name_start, stmt.name), {start, stmt.end},
                                       "module", &stmt);
                    auto dep = doc.dependencies.find(stmt.name);
                    if (dep != doc.dependencies.end()) source->imported = dep->second;
                    if (stmt.names.empty())
                    {
                        auto *binding = source;
                        if (!stmt.module_alias.name.empty())
                        {
                            const auto &alias = stmt.module_alias;
                            binding = add(doc, nullptr, alias.name, kind, name_span(alias.start, alias.name),
                                          {start, stmt.end}, "module", &stmt);
                            binding->alias_target = source;
                            binding->imported = source->imported;
                        }
                        doc.globals.try_emplace(binding->name, binding);
                    }
                    return;
                }
                auto *symbol = add(doc, owner, stmt.name, kind, name_span(stmt.name_start, stmt.name),
                                   {start, stmt.end}, type_kind(kind) ? stmt.name : stmt.type_name, &stmt,
                                   &stmt.attributes, stmt.exported || (owner && owner->exported));
                if (!owner)
                {
                    doc.globals.try_emplace(symbol->name, symbol);
                    doc.roots.push_back(symbol);
                }
                if (kind == Kind::Class)
                {
                    for (const auto &member : stmt.body) declare(doc, *member, symbol);
                }
                if (kind == Kind::Enum)
                {
                    for (Bytes i = 0; i < stmt.names.size() && i < stmt.name_starts.size(); ++i)
                    {
                        const auto span = name_span(stmt.name_starts[i], stmt.names[i]);
                        const auto *attrs =
                            i < stmt.member_attributes.size() ? &stmt.member_attributes[i] : nullptr;
                        add(doc, symbol, stmt.names[i], Kind::EnumMember, span, span, stmt.name, nullptr,
                            attrs, symbol->exported);
                    }
                }
                if (kind == Kind::Struct || call_kind(kind))
                {
                    for (const Param &param : stmt.params)
                    {
                        const bool field = kind == Kind::Struct;
                        const auto span = name_span(param.name_start, param.name);
                        auto *child = add(doc, symbol, param.name, field ? Kind::Field : Kind::Parameter,
                                          span, {param.type_span.start, span.end}, param.type_name, nullptr,
                                          &param.attributes,
                                          (field || kind == Kind::Attribute) && symbol->exported);
                        if (!field)
                        {
                            child->scope = body_scope(doc, stmt);
                            doc.locals.push_back(child);
                        }
                    }
                }
                if (kind == Kind::Method)
                {
                    auto *self = add(doc, symbol, "self", Kind::Self, {}, symbol->name_span, owner->name);
                    self->scope = body_scope(doc, stmt);
                    doc.locals.push_back(self);
                }
            }

            static Symbol *global(const Document &doc, const std::string &name)
            {
                auto symbol = doc.globals.find(name);
                if (symbol != doc.globals.end()) return symbol->second;
                auto imported = doc.imported_names.find(name);
                return imported == doc.imported_names.end() ? nullptr : imported->second;
            }

            static Symbol *local(const Document &doc, const std::string &name, Bytes at)
            {
                for (auto it = doc.locals.rbegin(); it != doc.locals.rend(); ++it)
                    if ((*it)->name == name && (*it)->scope.contains(at) && (*it)->visible <= at) return *it;
                return nullptr;
            }

            static Symbol *lookup(const Document &doc, const std::string &name, Bytes at)
            {
                if (auto *symbol = local(doc, name, at)) return symbol;
                if (auto *symbol = global(doc, name)) return symbol;
                return name == "state" ? doc.state_ns : nullptr;
            }

            static Symbol *exported(const Document &doc, const std::string &name)
            {
                auto symbol = doc.globals.find(name);
                return symbol != doc.globals.end() && symbol->second->exported ? symbol->second : nullptr;
            }

            static Symbol *named_type(const Document &doc, const std::string &name)
            {
                auto dot = name.find('.');
                Symbol *symbol = nullptr;
                if (dot == std::string::npos)
                    symbol = global(doc, name);
                else
                {
                    const auto mod = name.substr(0, dot);
                    if (mod == doc.name)
                        symbol = global(doc, name.substr(dot + 1));
                    else
                    {
                        auto *binding = global(doc, mod);
                        if (binding && binding->kind == Kind::Import && binding->imported)
                            symbol = exported(*binding->imported, name.substr(dot + 1));
                        else if (auto dep = doc.dependencies.find(mod); dep != doc.dependencies.end())
                            symbol = exported(*dep->second, name.substr(dot + 1)); // inferred canonical type
                    }
                }
                if (symbol && symbol->alias_target) symbol = symbol->alias_target;
                return symbol && type_kind(symbol->kind) ? symbol : nullptr;
            }

            static std::map<std::string, Symbol *> members(Symbol *receiver)
            {
                std::map<std::string, Symbol *> result;
                if (!receiver) return result;
                if (receiver->alias_target) receiver = receiver->alias_target;
                if (receiver->kind == Kind::Import)
                {
                    if (receiver->imported)
                    {
                        for (const auto &[name, symbol] : receiver->imported->globals)
                        {
                            if (receiver->state_namespace ? symbol->kind == Kind::State
                                                          : symbol->exported && symbol->kind != Kind::State)
                                result.emplace(name, symbol);
                        }
                        if (!receiver->state_namespace) result.emplace("state", receiver->imported->state_ns);
                    }
                    return result;
                }
                std::set<Symbol *> seen;
                for (auto *type = receiver; type && seen.insert(type).second;)
                {
                    for (auto *child : type->children)
                        if (child->kind == Kind::Field || child->kind == Kind::Method ||
                            child->kind == Kind::EnumMember)
                            result.try_emplace(child->name, child);
                    type = type->kind == Kind::Class && type->statement
                               ? named_type(*type->document, type->statement->type_name)
                               : nullptr;
                }
                return result;
            }

            static Symbol *member(Symbol *receiver, const std::string &name)
            {
                auto choices = members(receiver);
                auto result = choices.find(name);
                return result == choices.end() ? nullptr : result->second;
            }

            static Span body_scope(const Document &doc, const Stmt &stmt)
            {
                return {stmt.start, stmt.end + (stmt.end == doc.text.size() ? 1u : 0u)};
            }

            void import_names(Document &doc)
            {
                for (const auto &item : doc.parsed.module.items)
                {
                    if (item->kind != StmtKind::Import || item->names.empty()) continue;
                    auto dep = doc.dependencies.find(item->name);
                    if (dep == doc.dependencies.end()) continue;
                    for (Bytes i = 0; i < item->names.size() && i < item->name_starts.size(); ++i)
                    {
                        const auto &name = item->names[i];
                        if (auto *target = exported(*dep->second, name))
                        {
                            bind(doc, name_span(item->name_starts[i], name), target, false, true);
                            const auto &alias = item->import_aliases[i];
                            auto *binding = target;
                            if (!alias.name.empty())
                            {
                                const auto span = name_span(alias.start, alias.name);
                                binding = add(doc, nullptr, alias.name, target->kind, span, span,
                                              target->type, target->statement, target->attributes);
                                binding->alias_target = target;
                            }
                            doc.imported_names.emplace(binding->name, binding);
                        }
                    }
                }
            }

            void type_uses(Document &doc, TypeSpan type)
            {
                if (type.start >= type.end) return;
                doc.annotations.push_back({type.start, type.end});
                for (Bytes i = doc.token_after(type.start);
                     i < doc.tokens.size() && doc.tokens[i]->start < type.end; ++i)
                {
                    const auto &token = *doc.tokens[i];
                    if (i + 2 < doc.tokens.size() && doc.tokens[i + 1]->kind == TokenKind::Dot &&
                        doc.tokens[i + 2]->start < type.end)
                    {
                        const auto &part = *doc.tokens[i + 2];
                        auto *ns = global(doc, token.text);
                        if (ns && ns->kind == Kind::Import)
                        {
                            bind(doc, span_of(token), ns);
                            auto *target = member(ns, part.text);
                            if (target && type_kind(target->kind))
                                bind(doc, span_of(part), target, false, true);
                        }
                        i += 2;
                    }
                    else if (auto *target = named_type(doc, token.text))
                        bind(doc, span_of(token), target);
                    else if (primitive(token.text))
                        doc.type_tokens.insert(token.start);
                }
            }

            Expression expression(Document &doc, const Expr &expr, Symbol *function)
            {
                Expression info{&expr, doc.inferred_type(expr), nullptr};
                std::vector<Expression> children;
                if (expr.kind == ExprKind::Lambda)
                {
                    const auto *type = doc.expression_type(&expr);
                    for (Bytes i = 0; i < expr.names.size() && i < expr.name_starts.size(); ++i)
                    {
                        auto span = name_span(expr.name_starts[i], expr.names[i]);
                        auto *param =
                            add(doc, function, expr.names[i], Kind::Parameter, span, span,
                                type && type->form == TypeForm::Function && i + 1 < type->children.size()
                                    ? type_name(doc.analysis.compilation.module, type->children[i])
                                    : "");
                        param->scope = {expr.start, expr.end};
                        param->visible = expr.start;
                        doc.locals.push_back(param);
                    }
                }
                for (const auto &child : expr.children) children.push_back(expression(doc, *child, function));
                if (expr.kind == ExprKind::Name || (expr.kind == ExprKind::Call && !expr.text.empty()))
                {
                    info.symbol = lookup(doc, expr.text, expr.start);
                    if (!info.symbol && expr.text == "super" && function && function->parent)
                        info.symbol = named_type(doc, function->parent->statement->type_name);
                    else
                        bind(doc, name_span(expr.start, expr.text), info.symbol);
                }
                else if (expr.kind == ExprKind::Member && !children.empty())
                {
                    const auto &base = children.front();
                    auto *receiver = receiver_for(doc, base);
                    if (base.symbol == receiver && receiver &&
                        (receiver->kind == Kind::Class || receiver->kind == Kind::Struct) &&
                        (base.expr->kind == ExprKind::Name || base.expr->kind == ExprKind::Member))
                        receiver = nullptr; // a class or struct name is not an instance
                    info.symbol = member(receiver, expr.text);
                    const Bytes name_start = expr.end - expr.text.size();
                    bind(doc, name_span(name_start, expr.text), info.symbol, false, true);
                    if (!info.symbol)
                        for (auto method : builtin_methods(base.type))
                            if (method.name == expr.text)
                                doc.builtin_members.insert_or_assign(name_start, std::move(method));
                }
                if (expr.kind == ExprKind::Call)
                {
                    Symbol *callee =
                        expr.text.empty() && !children.empty() ? children[0].symbol : info.symbol;
                    if (auto *init = callee && callee->kind == Kind::Class ? member(callee, "init") : nullptr)
                        callee = init;
                    if (callee && (call_kind(callee->kind) || callee->kind == Kind::Struct))
                        doc.calls.push_back({&expr, callee, expr.text.empty() ? 1u : 0u});
                    if (info.type.empty())
                    {
                        if (auto *target =
                                expr.text.empty() && !children.empty() ? children[0].symbol : info.symbol)
                            info.type = target->type;
                    }
                }
                else if (info.type.empty())
                {
                    if (info.symbol) info.type = info.symbol->type;
                    if (expr.kind == ExprKind::Group && !children.empty())
                    {
                        info.type = children[0].type;
                        info.symbol = children[0].symbol;
                    }
                    if (expr.kind == ExprKind::IntLiteral) info.type = "Int";
                    if (expr.kind == ExprKind::FloatLiteral) info.type = "Float";
                    if (expr.kind == ExprKind::StringLiteral) info.type = "String";
                    if (expr.kind == ExprKind::BoolLiteral) info.type = "Bool";
                    if (expr.kind == ExprKind::NoneLiteral) info.type = "None";
                }
                if (expr.start < expr.end) doc.expressions.push_back(info);
                return info;
            }

            static Symbol *receiver_for(const Document &doc, const Expression &base)
            {
                if (base.symbol && (base.symbol->kind == Kind::Import || type_kind(base.symbol->kind)))
                    return base.symbol;
                if (auto *type = named_type(doc, base.type)) return type;
                if (base.symbol && base.symbol->alias_target)
                    return named_type(*base.symbol->alias_target->document, base.symbol->type);
                return base.symbol ? named_type(*base.symbol->document, base.symbol->type) : nullptr;
            }

            void attributes(Document &doc, const std::vector<AttrUse> &attrs, Symbol *function)
            {
                for (const auto &attr : attrs)
                {
                    Bytes i = doc.token_after(attr.start);
                    Symbol *target = nullptr;
                    if (i < doc.tokens.size())
                    {
                        const auto &token = *doc.tokens[i];
                        target = global(doc, token.text);
                        if (target && target->kind == Kind::Import && i + 2 < doc.tokens.size() &&
                            doc.tokens[i + 1]->kind == TokenKind::Dot)
                        {
                            bind(doc, span_of(token), target);
                            i += 2;
                            target = member(target, doc.tokens[i]->text);
                        }
                        if (target && target->kind == Kind::Attribute)
                            bind(doc, span_of(*doc.tokens[i]), target, false,
                                 i != doc.token_after(attr.start));
                        else
                            target = nullptr;
                    }
                    for (const auto &arg : attr.args)
                    {
                        if (!arg.expr) continue;
                        if (target && !arg.name.empty())
                        {
                            auto at = doc.token_after(arg.expr->start);
                            if (at >= 2 && doc.tokens[at - 1]->kind == TokenKind::Colon)
                                for (auto *param : target->children)
                                    if (param->name == arg.name)
                                        bind(doc, span_of(*doc.tokens[at - 2]), param, false, true);
                        }
                        expression(doc, *arg.expr, function);
                    }
                }
            }

            void visit(Document &doc, const Stmt &stmt, Symbol *function = nullptr, Span scope = {})
            {
                if (stmt.kind == StmtKind::FunctionDef || stmt.kind == StmtKind::ExternDef)
                {
                    if (const auto *occ = doc.at(stmt.name_start))
                    {
                        function = occ->symbol;
                        scope = body_scope(doc, stmt);
                    }
                }
                type_uses(doc, stmt.type_span);
                attributes(doc, stmt.attributes, function);
                for (const auto &param : stmt.params)
                {
                    type_uses(doc, param.type_span);
                    attributes(doc, param.attributes, function);
                    if (param.default_value) expression(doc, *param.default_value, function);
                }
                for (const auto &attrs : stmt.member_attributes) attributes(doc, attrs, function);
                for (const auto &payload : stmt.enum_payloads) type_uses(doc, payload.type_span);
                if (stmt.kind == StmtKind::MatchArm)
                {
                    scope = body_scope(doc, stmt);
                    if (function && stmt.expr && stmt.expr->kind == ExprKind::Call &&
                        stmt.expr->text.empty() && stmt.expr->children.size() == 2 &&
                        stmt.expr->children[1]->kind == ExprKind::Name)
                    {
                        expression(doc, *stmt.expr->children.front(), function);
                        const auto &binding = *stmt.expr->children[1];
                        if (binding.text != "_")
                        {
                            const auto span = name_span(binding.start, binding.text);
                            auto *symbol = add(doc, function, binding.text, Kind::Local, span, span,
                                               doc.inferred_type(binding));
                            symbol->scope = scope;
                            symbol->visible = stmt.expr->end;
                            doc.locals.push_back(symbol);
                        }
                        for (const auto &child : stmt.body) visit(doc, *child, function, scope);
                        return;
                    }
                }
                std::string type = stmt.type_name;
                if (stmt.expr)
                {
                    auto inferred = expression(doc, *stmt.expr, function).type;
                    if (type.empty()) type = std::move(inferred);
                }
                if (stmt.target) expression(doc, *stmt.target, function);

                if (function && stmt.kind == StmtKind::Assign && !stmt.target)
                {
                    auto assign = [&](const std::string &name, Span name_at, std::string assigned_type) {
                        auto *symbol = lookup(doc, name, name_at.start);
                        if (!symbol || (symbol->kind != Kind::State && symbol->kind != Kind::Local &&
                                        symbol->kind != Kind::Parameter && symbol->kind != Kind::Self))
                        {
                            symbol = add(doc, function, name, Kind::Local, name_at, {stmt.start, stmt.end},
                                         std::move(assigned_type), &stmt, &stmt.attributes);
                            symbol->inferred = !stmt.has_type && !symbol->type.empty();
                            symbol->visible = stmt.end;
                            symbol->scope = scope;
                            doc.locals.push_back(symbol);
                        }
                        else
                            bind(doc, name_at, symbol);
                    };
                    if (stmt.names.empty())
                        assign(stmt.name, name_span(stmt.name_start, stmt.name), type);
                    else
                    {
                        const auto *tuple = doc.expression_type(stmt.expr.get());
                        for (Bytes i = 0; i < stmt.names.size() && i < stmt.name_starts.size(); ++i)
                            assign(stmt.names[i], name_span(stmt.name_starts[i], stmt.names[i]),
                                   tuple && tuple->form == TypeForm::Tuple && i < tuple->children.size()
                                       ? type_name(doc.analysis.compilation.module, tuple->children[i])
                                       : "");
                    }
                }
                if (function && stmt.kind == StmtKind::For)
                {
                    scope = body_scope(doc, stmt);
                    const Expr *iterated = stmt.expr.get();
                    const bool numeric =
                        iterated && iterated->kind == ExprKind::Call && iterated->text == "range";
                    if (iterated && iterated->kind == ExprKind::Call && iterated->text == "enumerate" &&
                        iterated->children.size() == 1)
                        iterated = iterated->children.front().get();
                    const auto *collection = doc.expression_type(iterated);
                    const bool pair = stmt.names.size() == 2;
                    for (Bytes i = 0; i < stmt.names.size() && i < stmt.name_starts.size(); ++i)
                    {
                        auto at = name_span(stmt.name_starts[i], stmt.names[i]);
                        std::string element;
                        if (numeric)
                            element = "Int";
                        else if (collection && collection->form == TypeForm::Array &&
                                 !collection->children.empty())
                            element = pair && i == 0 ? "Int"
                                                     : type_name(doc.analysis.compilation.module,
                                                                 collection->children.front());
                        else if (collection && collection->form == TypeForm::Map &&
                                 i < collection->children.size())
                            element = type_name(doc.analysis.compilation.module, collection->children[i]);
                        else if (iterated && doc.inferred_type(*iterated) == "String")
                            element = pair && i == 0 ? "Int" : "String";
                        auto *symbol =
                            add(doc, function, stmt.names[i], Kind::Local, at, at, std::move(element));
                        symbol->scope = scope;
                        symbol->visible = stmt.expr ? stmt.expr->end : at.end;
                        doc.locals.push_back(symbol);
                    }
                }
                if (stmt.kind == StmtKind::For || stmt.kind == StmtKind::While)
                    doc.loops.push_back({stmt.expr ? stmt.expr->end : stmt.start, stmt.end});
                for (const auto &child : stmt.body) visit(doc, *child, function, scope);
                for (const auto &child : stmt.else_body) visit(doc, *child, function, scope);
            }

            void index()
            {
                symbols.clear();
                for (auto &[key, doc] : documents)
                {
                    doc.globals.clear();
                    doc.imported_names.clear();
                    doc.roots.clear();
                    doc.locals.clear();
                    doc.occurrences.clear();
                    doc.builtin_members.clear();
                    doc.type_tokens.clear();
                    doc.annotations.clear();
                    doc.loops.clear();
                    doc.expressions.clear();
                    doc.calls.clear();
                    doc.state_ns = add(doc, nullptr, "state", Kind::Import, {}, {}, "namespace");
                    doc.state_ns->state_namespace = true;
                    doc.state_ns->imported = &doc;
                    for (const auto &stmt : doc.parsed.module.items) declare(doc, *stmt);
                }
                for (auto &[key, doc] : documents) import_names(doc);
                for (auto &[key, doc] : documents)
                    for (const auto &stmt : doc.parsed.module.items) visit(doc, *stmt);
            }

          public:
            std::map<std::string, Document> documents;
            SourceCatalog catalog;

            bool watched(const Json &changes)
            {
                bool changed = false;
                for (const auto &event : changes.items)
                {
                    const auto type = event["type"].integer();
                    if (!type || *type < 1 || *type > 3) continue;
                    const auto path = path_for_uri(event["uri"].text);
                    if (path.empty() || path.extension() != ".luc") continue;
                    catalog.invalidate(path);
                    const auto found = documents.find(path_key(path));
                    if (found != documents.end() && !found->second.open)
                        found->second.disk_present = false;
                    changed = true;
                }
                return changed;
            }

            Document *get(const std::string &uri)
            {
                auto path = path_for_uri(uri);
                auto found = documents.find(path.empty() ? uri : path_key(path));
                return found == documents.end() ? nullptr : &found->second;
            }

            void open(const std::string &uri, std::string text, std::optional<std::int64_t> version)
            {
                auto &doc = store(path_for_uri(uri), uri);
                doc.open = true;
                doc.disk_present = false;
                doc.uri = uri;
                doc.version = version;
                doc.parse_text(std::move(text), ++serial);
                dirty = true;
            }

            bool change(Document &doc, const Json &changes, std::optional<std::int64_t> version)
            {
                if (!doc.open || changes.kind != Json::Kind::Array ||
                    (version && doc.version && *version <= *doc.version))
                    return false;
                std::string text = doc.text;
                for (const auto &change : changes.items)
                {
                    if (change["text"].kind != Json::Kind::String) return false;
                    const auto &range = change["range"];
                    if (range.kind == Json::Kind::Null)
                        text = change["text"].text;
                    else
                    {
                        LineIndex index(text);
                        auto start = index.offset(text, range["start"]),
                             end = index.offset(text, range["end"]);
                        if (!start || !end || *end < *start) return false;
                        text.replace(*start, *end - *start, change["text"].text);
                    }
                }
                if (version) doc.version = version;
                if (text != doc.text)
                {
                    doc.parse_text(std::move(text), ++serial);
                    dirty = true;
                }
                return true;
            }

            void close(Document &doc)
            {
                doc.open = false;
                doc.version.reset();
                if (!doc.path.empty()) doc.uri = uri_for_path(doc.path);
                dirty = true;
            }

            bool refresh()
            {
                std::set<Document *> reachable;
                for (auto &[key, doc] : documents)
                    if (doc.open) discover(doc, reachable);
                for (auto it = documents.begin(); it != documents.end();)
                {
                    if (!reachable.count(&it->second))
                    {
                        it = documents.erase(it);
                        dirty = true;
                    }
                    else
                        ++it;
                }
                if (!dirty) return false;
                for (auto &[key, doc] : documents) compile(doc);
                index();
                dirty = false;
                return true;
            }

            static Symbol *resolve(const Document &doc, const Token &token)
            {
                if (const auto *occ = doc.at(token.start)) return occ->symbol;
                const auto i = doc.token_after(token.start);
                if (i && doc.tokens[i - 1]->kind == TokenKind::Dot)
                    return member(receiver_before(doc, i - 1), token.text);
                return lookup(doc, token.text, token.start);
            }

            static Symbol *receiver_before(const Document &doc, Bytes dot_index)
            {
                if (dot_index == 0) return nullptr;
                const auto &prior = *doc.tokens[dot_index - 1];
                // Choose the receiver expression that ends just before the
                // dot, including nested calls and indexed expressions.
                const Expression *best = nullptr;
                for (const auto &info : doc.expressions)
                    if (info.expr->end == prior.end && (!best || info.expr->start < best->expr->start))
                        best = &info;
                if (best)
                    if (auto *type = receiver_for(doc, *best)) return type;
                if (prior.kind != TokenKind::Identifier && prior.kind != TokenKind::KwState)
                {
                    if (prior.kind != TokenKind::RParen) return nullptr;
                    // When a trailing dot prevented parsing the statement,
                    // recover the receiver of an otherwise complete call.
                    Bytes depth = 1, i = dot_index - 1;
                    while (i > 0 && depth)
                    {
                        --i;
                        if (doc.tokens[i]->kind == TokenKind::RParen) ++depth;
                        if (doc.tokens[i]->kind == TokenKind::LParen) --depth;
                    }
                    if (depth || !i || doc.tokens[i - 1]->kind != TokenKind::Identifier) return nullptr;
                    auto *callee = resolve(doc, *doc.tokens[i - 1]);
                    if (!callee) return nullptr;
                    return type_kind(callee->kind) ? callee : named_type(*callee->document, callee->type);
                }
                // A trailing '.' may have prevented creation of any AST
                // for this statement. Resolve its identifier chain instead.
                if (auto *symbol = resolve(doc, prior))
                {
                    if (symbol->kind == Kind::Import || type_kind(symbol->kind)) return symbol;
                    return named_type(*symbol->document, symbol->type);
                }
                return nullptr;
            }

            static std::string receiver_type_before(const Document &doc, Bytes dot_index)
            {
                if (!dot_index) return {};
                const Token &token = *doc.tokens[dot_index - 1];
                const Expression *best = nullptr;
                for (const auto &info : doc.expressions)
                    if (!info.type.empty() && info.expr->end == token.end &&
                        (!best || info.expr->start < best->expr->start))
                        best = &info;
                if (best) return best->type;
                if (token.kind == TokenKind::StringLiteral) return "String";
                if (token.kind == TokenKind::Identifier)
                    if (auto *symbol = resolve(doc, token); symbol && !call_kind(symbol->kind))
                        return symbol->type;
                return {};
            }

            static std::map<std::string, Symbol *> completions(const Document &doc, Bytes at,
                                                               std::optional<Bytes> dot)
            {
                if (dot)
                {
                    auto result = members(receiver_before(doc, *dot));
                    if (*dot > 0)
                    {
                        const Token &prior = *doc.tokens[*dot - 1];
                        if (prior.kind == TokenKind::Identifier)
                        {
                            const auto *direct = resolve(doc, prior);
                            if (direct && (direct->kind == Kind::Class || direct->kind == Kind::Struct))
                                return {};
                        }
                    }
                    const auto *self = local(doc, "self", at);
                    const auto *owner = self && self->parent ? self->parent->parent : nullptr;
                    for (auto it = result.begin(); it != result.end();)
                    {
                        const Symbol &symbol = *it->second;
                        if (symbol.kind == Kind::Method && symbol.name == "init")
                            it = result.erase(it);
                        else if (symbol.kind == Kind::Field && symbol.parent->kind == Kind::Class &&
                                 !subclass_of(owner, symbol.parent))
                            it = result.erase(it);
                        else
                            ++it;
                    }
                    return result;
                }
                std::map<std::string, Symbol *> result = doc.imported_names;
                for (const auto &[name, symbol] : doc.globals) result[name] = symbol;
                for (auto *symbol : doc.locals)
                    if (symbol->scope.contains(at) && symbol->visible <= at) result[symbol->name] = symbol;
                return result;
            }

            static Symbol *visible(const Document &doc, const std::string &name, Bytes at)
            {
                return lookup(doc, name, at);
            }

            static bool subclass_of(const Symbol *candidate, const Symbol *base)
            {
                std::set<const Symbol *> visited;
                for (auto *type = candidate;
                     type && type->kind == Kind::Class && visited.insert(type).second;)
                {
                    if (type == base) return true;
                    type =
                        type->statement ? named_type(*type->document, type->statement->type_name) : nullptr;
                }
                return false;
            }

            static bool member_collision(Symbol &symbol, const std::string &name)
            {
                if (!symbol.parent) return false;
                if (auto *other = member(symbol.parent, name); other && other != &symbol) return true;
                // Also avoid introducing an override or disconnecting one.
                if (symbol.parent->kind != Kind::Class) return false;
                auto *base = named_type(*symbol.parent->document, symbol.parent->statement->type_name);
                return member(base, symbol.name) || member(base, name);
            }
        };

        Span diag_range(const Document &doc, const Diagnostic &diag)
        {
            return diagnostic_span(doc, diag.start, diag.end, diag.line, diag.column);
        }

        std::string related(const Document &doc, Span span, std::string_view message)
        {
            return "{\"location\":" + doc.location(span) + ",\"message\":" + quote(message) + "}";
        }

        std::string diagnostic_json(const Document &doc, const Diagnostic &diag, const Workspace &workspace)
        {
            const Document *origin = &doc;
            auto source = workspace.documents.find(diag.source_name);
            if (source != workspace.documents.end()) origin = &source->second;
            Span span = diag_range(doc, diag);
            std::string message = diag.message;
            std::string notes = "[";
            if (origin != &doc)
            {
                span = {};
                // Attach dependency errors to the importing declaration instead
                // of placing a foreign byte offset in the current document.
                for (const auto &stmt : doc.parsed.module.items)
                {
                    if (stmt->kind != StmtKind::Import) continue;
                    auto dep = doc.dependencies.find(stmt->name);
                    if (dep == doc.dependencies.end()) continue;
                    if (dep->second == origin || span.end == 0)
                        span = name_span(stmt->name_start, stmt->name);
                    if (dep->second == origin) break;
                }
                message = origin->name + ": " + message;
                append_item(notes, related(*origin, diag_range(*origin, diag), diag.message));
            }
            if (!diag.explanation.empty()) message += "\n" + diag.explanation;
            for (const auto &note : diag.notes)
                append_item(notes,
                            related(*origin,
                                    diagnostic_span(*origin, note.start, note.end, note.line, note.column),
                                    note.label));
            std::string out = "{\"range\":" + doc.range(span) +
                              ",\"severity\":" + (diag.severity == "warning" ? "2" : "1") +
                              ",\"source\":\"lucid\",\"message\":" + quote(message) +
                              ",\"code\":" + quote(diag.code);
            if (notes.size() > 1) out += ",\"relatedInformation\":" + notes + "]";
            if (origin == &doc && !diag.suggestions.empty())
            {
                std::string edits = "[";
                for (const auto &edit : diag.suggestions)
                    append_item(edits, doc.edit({edit.start, edit.end}, edit.replacement));
                out += ",\"data\":{\"suggestions\":" + edits + "]}";
            }
            return out + "}";
        }

        void publish(std::ostream &out, const Workspace &workspace, const Document &doc, bool closed = false)
        {
            std::string items = "[";
            if (!closed)
            {
                for (const auto &diag : doc.analysis.compilation.diagnostics)
                    append_item(items, diagnostic_json(doc, diag, workspace));
                for (const auto &warning : doc.analysis.compilation.warnings)
                    if (warning.source_name == doc.key)
                        append_item(items, diagnostic_json(doc, warning, workspace));
            }
            std::string params = "{\"uri\":" + quote(doc.uri);
            if (!closed && doc.version) params += ",\"version\":" + std::to_string(*doc.version);
            send(out, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\","
                      "\"params\":" +
                          params + ",\"diagnostics\":" + items + "]}}");
        }

        const Expression *expression_at(const Document &doc, Bytes at)
        {
            const Expression *best = nullptr;
            for (const auto &info : doc.expressions)
                if (Span{info.expr->start, info.expr->end}.contains(at) &&
                    (!best || info.expr->end - info.expr->start < best->expr->end - best->expr->start))
                    best = &info;
            return best;
        }

        std::string attribute_text(const Document &doc, const AttrUse &attr)
        {
            std::string result = "@" + attr.name + "(";
            for (Bytes i = 0; i < attr.args.size(); ++i)
            {
                if (i) result += ", ";
                const auto &arg = attr.args[i];
                if (!arg.name.empty()) result += arg.name + ": ";
                if (arg.expr && arg.expr->end <= doc.text.size())
                    result += doc.text.substr(arg.expr->start, arg.expr->end - arg.expr->start);
            }
            return result + ")";
        }

        std::string hover(const Document &doc, Bytes at)
        {
            Span span;
            std::string content;
            if (const auto *occ = doc.at(at))
            {
                const auto &symbol = *occ->symbol;
                span = occ->span;
                content = signature(symbol);
                if (!content.empty())
                    content += "\n" + symbol.qualified;
                else
                {
                    content = symbol.qualified;
                    if (!symbol.type.empty()) content += ": " + symbol.type;
                }
                if (symbol.attributes)
                    for (const auto &attr : *symbol.attributes)
                        content += "\n" + attribute_text(*symbol.document, attr);
            }
            else if (const auto *info = expression_at(doc, at); info && !info->type.empty())
            {
                span = {info->expr->start, info->expr->end};
                content = doc.text.substr(span.start, span.end - span.start) + ": " + info->type;
            }
            else
            {
                auto i = doc.token_after(at + 1);
                if (i && span_of(*doc.tokens[i - 1]).contains(at))
                {
                    const Token &token = *doc.tokens[i - 1];
                    auto builtin = doc.builtin_members.find(token.start);
                    if (builtin != doc.builtin_members.end())
                    {
                        span = span_of(token);
                        content = builtin->second.signature();
                    }
                    else if (doc.type_tokens.count(token.start))
                    {
                        span = span_of(token);
                        content = token.text;
                    }
                }
            }
            if (content.empty()) return "null";
            return "{\"contents\":{\"kind\":\"plaintext\",\"value\":" + quote(content) +
                   "},\"range\":" + doc.range(span) + "}";
        }

        std::string definition(const Document &doc, Bytes at)
        {
            const auto *occ = doc.at(at);
            if (!occ) return "null";
            const Symbol &symbol = *occ->symbol;
            if (symbol.state_namespace) return "null";
            if (occ->declaration && symbol.alias_target)
            {
                const auto &target = *symbol.alias_target;
                if (target.kind == Kind::Import && target.imported)
                    return target.imported->location({});
                return target.document->location(target.name_span);
            }
            if (symbol.kind == Kind::Import && occ->declaration && symbol.imported)
                return symbol.imported->location({});
            if (symbol.kind == Kind::Self && symbol.parent && symbol.parent->parent)
                return symbol.document->location(symbol.parent->parent->name_span);
            return symbol.document->location(symbol.name_span);
        }

        bool ident_char(char c)
        {
            return ('A' <= c && c <= 'Z') || ('a' <= c && c <= 'z') || ('0' <= c && c <= '9') || c == '_';
        }

        int completion_kind(Kind kind)
        {
            switch (kind)
            {
            case Kind::Import:
                return 9;
            case Kind::Type:
            case Kind::Class:
                return 7;
            case Kind::Struct:
                return 22;
            case Kind::Enum:
                return 13;
            case Kind::EnumMember:
                return 20;
            case Kind::Field:
                return 5;
            case Kind::Attribute:
                return 3;
            case Kind::Function:
            case Kind::External:
                return 3;
            case Kind::Method:
                return 2;
            default:
                return 6;
            }
        }

        bool in_comment(const Document &doc, Bytes at)
        {
            return std::any_of(doc.lexed.comments.begin(), doc.lexed.comments.end(),
                               [&](const Token &token) { return token.start <= at && at <= token.end; });
        }

        std::string auto_import_edit(const Document &doc, Span replacement, const std::string &module,
                                     const std::string &name)
        {
            auto separate = [&](Bytes anchor) { return anchor < replacement.start || anchor > replacement.end; };
            for (const auto &stmt : doc.parsed.module.items)
            {
                if (stmt->kind != StmtKind::Import || stmt->name != module || stmt->names.empty()) continue;
                const auto &alias = stmt->import_aliases.back();
                const auto end = alias.name.empty() ? stmt->name_starts.back() + stmt->names.back().size()
                                                     : alias.start + alias.name.size();
                if (separate(end)) return doc.edit({end, end}, ", " + name);
            }
            auto anchor = Bytes{0};
            const auto first_break = doc.text.find_first_of("\r\n");
            const auto newline = first_break == std::string::npos || doc.text[first_break] == '\n' ? "\n"
                                 : doc.text.substr(first_break, 2) == "\r\n" ? "\r\n" : "\r";
            std::string before;
            if (!separate(anchor))
            {
                // Inserting before the first token would overlap a first-line
                // completion. Use a later top-level boundary if there is one.
                for (const auto &stmt : doc.parsed.module.items)
                {
                    auto start = stmt->attributes.empty() ? stmt->start : stmt->attributes.front().start;
                    if (stmt->type_span.end) start = std::min(start, stmt->type_span.start);
                    const auto line = doc.lines.position(doc.text, start).line;
                    if (separate(doc.lines.starts[line]))
                    {
                        anchor = doc.lines.starts[line];
                        break;
                    }
                }
                if (!separate(anchor))
                {
                    if (doc.parsed.module.items.empty() || !separate(doc.text.size()) ||
                        doc.tokens.back()->end > doc.parsed.module.items.back()->end)
                        return {};
                    anchor = doc.text.size();
                    if (doc.text.back() != '\r' && doc.text.back() != '\n') before = newline;
                }
            }
            return doc.edit({anchor, anchor}, before + "from " + module + " import " + name + newline);
        }

        void auto_imports(Workspace &workspace, const Document &doc, Span replacement, Bytes at,
                          bool type_site, bool decorator, bool type_or_keyword,
                          const std::map<std::string, Symbol *> &choices, std::set<std::string> &seen,
                          std::string &result)
        {
            if (!doc.path.is_absolute() || replacement.start == at) return;
            const auto prefix = std::string_view(doc.text).substr(replacement.start, at - replacement.start);
            if (const auto *occ = doc.at(replacement.start); occ && occ->declaration) return;
            auto files = SourceCatalog::siblings(doc.path.parent_path());
            for (const auto &[key, source] : workspace.documents)
                if (source.open && !source.path.empty() && source.path.extension() == ".luc" &&
                    path_key(source.path.parent_path()) == path_key(doc.path.parent_path()))
                    files.try_emplace(key, source.path);

            std::set<std::string> explicitly_imported;
            for (const auto &stmt : doc.parsed.module.items)
                if (stmt->kind == StmtKind::Import)
                    for (Bytes i = 0; i < stmt->names.size(); ++i)
                        if (stmt->import_aliases[i].name.empty())
                            explicitly_imported.insert(stmt->names[i]);

            // Follow source import declarations only. A candidate importing
            // this document (even indirectly) would introduce a cycle.
            std::map<std::string, bool> accessibility;
            std::function<bool(const fs::path &)> accessible = [&](const fs::path &path) {
                const auto key = path_key(path);
                if (key == doc.key) return false;
                const auto known = accessibility.find(key);
                if (known != accessibility.end()) return known->second;
                if (accessibility.size() >= 256) return false;
                auto result = accessibility.emplace(key, false).first;
                std::vector<std::string> imports;
                const auto found = workspace.documents.find(key);
                if (found != workspace.documents.end())
                    imports = SourceCatalog::imports(found->second.parsed.module);
                else if (const auto *source = workspace.catalog.read(path))
                    imports = source->imports;
                else
                    return false;
                for (const auto &name : imports)
                    if (!accessible(path.parent_path() / (name + ".luc"))) return false;
                return result->second = true;
            };

            Bytes count = 0;
            for (const auto &[key, path] : files)
            {
                if (key == doc.key) continue;
                const auto module = path_string(path.stem());
                const auto tokens = lex(module);
                if (!tokens.ok || tokens.tokens.empty() || tokens.tokens.front().kind != TokenKind::Identifier ||
                    tokens.tokens.front().text != module)
                    continue;
                std::map<std::string, std::string> pending;
                auto offer = [&](const std::vector<CatalogDeclaration> &declarations) {
                    for (const auto &symbol : declarations)
                    {
                        const auto &name = symbol.name;
                        if (!symbol.container.empty() || !symbol.exported || !name.starts_with(prefix) ||
                            decorator != (symbol.kind == Kind::Attribute) ||
                            ((type_site || type_or_keyword) && !type_kind(symbol.kind)) ||
                            choices.count(name) || explicitly_imported.count(name) || seen.count(name) ||
                            primitive(name) || name == "self" || name == "state" ||
                            name == "Some" || name == "Ok" || name == "Err")
                            continue;
                        const auto edit = auto_import_edit(doc, replacement, module, name);
                        if (edit.empty()) continue;
                        const auto detail = symbol.detail.empty() ? module : symbol.detail + " (from " + module + ")";
                        pending.try_emplace(name, "{\"label\":" + quote(name) + ",\"kind\":" +
                                                std::to_string(completion_kind(symbol.kind)) +
                                                ",\"detail\":" + quote(detail) +
                                                ",\"textEdit\":" + doc.edit(replacement, name) +
                                                ",\"additionalTextEdits\":[" + edit + "]}");
                        if (count + pending.size() == 64) break;
                    }
                };
                const auto found = workspace.documents.find(key);
                if (found != workspace.documents.end())
                    offer(SourceCatalog::declarations(found->second.parsed.module, found->second.lines,
                                                      found->second.text));
                else if (const auto *source = workspace.catalog.read(path))
                    offer(source->declarations);
                if (pending.empty() || !accessible(path)) continue;
                for (const auto &[name, item] : pending)
                {
                    seen.insert(name);
                    append_item(result, item);
                    ++count;
                }
                if (count == 64) break;
            }
        }

        std::string completion(Workspace &workspace, const Document &doc, Bytes at)
        {
            if (in_comment(doc, at)) return "[]";
            Bytes start = at, end = at;
            while (start && ident_char(doc.text[start - 1])) --start;
            while (end < doc.text.size() && ident_char(doc.text[end])) ++end;
            const auto token_index = doc.token_after(start);
            const Token *prev = token_index ? doc.tokens[token_index - 1] : nullptr;
            if (prev && prev->kind == TokenKind::StringLiteral && span_of(*prev).contains(at)) return "[]";
            std::optional<Bytes> dot;
            const auto pos = doc.lines.position(doc.text, at);
            const Bytes line_start = doc.lines.starts[pos.line];
            const bool same_line = prev && prev->start >= line_start;
            if (same_line && prev->kind == TokenKind::Dot) dot = token_index - 1;
            const bool decorator = same_line && prev->kind == TokenKind::At;
            const bool import_site =
                same_line && (prev->kind == TokenKind::KwImport || prev->kind == TokenKind::KwFrom);
            bool type_site =
                same_line && (prev->kind == TokenKind::Arrow || prev->kind == TokenKind::KwExtern ||
                              prev->kind == TokenKind::KwConst);
            for (const auto &span : doc.annotations) type_site |= span.start <= start && start <= span.end;

            bool in_function = false, in_class = false;
            for (const auto *root : doc.roots)
            {
                if (!root->extent.contains(at) && !(at == doc.text.size() && root->extent.end == at))
                    continue;
                in_function |= root->kind == Kind::Function &&
                               doc.lines.position(doc.text, root->name_span.start).line < pos.line;
                in_class |= root->kind == Kind::Class || root->kind == Kind::Struct;
                for (const auto *child : root->children)
                    in_function |=
                        child->kind == Kind::Method &&
                        (child->extent.contains(at) || (at == doc.text.size() && child->extent.end == at)) &&
                        doc.lines.position(doc.text, child->name_span.start).line < pos.line;
            }
            const bool line_head = std::all_of(doc.text.begin() + line_start, doc.text.begin() + start,
                                               [](char c) { return c == ' ' || c == '\t'; });
            type_site |= line_head && in_class && !in_function;
            if (!in_function && same_line)
            {
                // Incomplete parameter lists don't necessarily have AST
                // nodes yet. Recognize declaration headers from the lexer.
                const Bytes first = doc.token_after(line_start);
                bool initializer = false, declaration_params = false, default_value = false;
                for (Bytes i = first; i < token_index; ++i)
                {
                    switch (doc.tokens[i]->kind)
                    {
                    case TokenKind::Assign:
                        if (!declaration_params)
                            initializer = true;
                        else
                            default_value = true;
                        break;
                    case TokenKind::LParen:
                        if (!initializer && i >= first + 2 &&
                            doc.tokens[i - 1]->kind == TokenKind::Identifier)
                            declaration_params = true;
                        break;
                    case TokenKind::RParen:
                        declaration_params = false;
                        break;
                    case TokenKind::Comma:
                        default_value = false;
                        break;
                    default:
                        break;
                    }
                }
                type_site |= declaration_params && !default_value &&
                             (prev->kind == TokenKind::LParen || prev->kind == TokenKind::Comma ||
                              prev->kind == TokenKind::Colon);
            }
            std::string result = "[";
            std::set<std::string> seen;
            auto add = [&](std::string label, int kind, const std::string &detail) {
                if (!seen.insert(label).second) return;
                append_item(result, "{\"label\":" + quote(label) + ",\"kind\":" + std::to_string(kind) +
                                        ",\"detail\":" + quote(detail) +
                                        ",\"textEdit\":" + doc.edit({start, end}, label) + "}");
            };
            const auto choices = Workspace::completions(doc, at, dot);
            for (const auto &[name, symbol] : choices)
            {
                if (import_site && symbol->kind != Kind::Import) continue;
                if (decorator && symbol->kind != Kind::Attribute && symbol->kind != Kind::Import) continue;
                if (!decorator && symbol->kind == Kind::Attribute && !dot) continue;
                if (type_site && !type_kind(symbol->kind) && symbol->kind != Kind::Import) continue;
                if (!dot && line_head && !in_function && !decorator && !type_kind(symbol->kind) &&
                    symbol->kind != Kind::Import)
                    continue;
                if (!dot && !type_site && !in_function && !in_class && !line_head &&
                    (symbol->kind == Kind::Local || symbol->kind == Kind::Parameter))
                    continue;
                auto detail = signature(*symbol);
                add(name, completion_kind(symbol->kind), detail.empty() ? symbol->type : detail);
            }
            if (dot && !type_site)
                for (const auto &method : builtin_methods(Workspace::receiver_type_before(doc, *dot)))
                    add(method.name, 2, method.signature());
            if (!dot && !decorator && !import_site)
            {
                if (type_site || line_head)
                    for (const char *name :
                         {"Int", "Float", "Bool", "String", "Void", "Array", "Map", "Result"})
                        add(name, 7, "built-in type");
                if (!type_site)
                {
                    auto keyword = [&](const char *name) { add(name, 14, "keyword"); };
                    if (in_function)
                    {
                        if (line_head)
                        {
                            for (const char *name :
                                 {"if", "while", "for", "return", "pass", "assert", "wait"})
                                keyword(name);
                            if (std::any_of(doc.loops.begin(), doc.loops.end(),
                                            [&](Span span) { return span.contains(at); }))
                            {
                                keyword("break");
                                keyword("continue");
                            }
                        }
                        else if (prev &&
                                 (prev->kind == TokenKind::KwReturn || prev->kind == TokenKind::KwIf ||
                                  prev->kind == TokenKind::KwWhile || prev->kind == TokenKind::Assign ||
                                  prev->kind == TokenKind::LParen || prev->kind == TokenKind::Comma))
                            for (const char *name : {"True", "False", "None", "not", "lambda"}) keyword(name);
                    }
                    else if (!in_class && line_head)
                        for (const char *name : {"class", "struct", "enum", "extern", "export", "const",
                                                 "import", "from", "attribute"})
                            keyword(name);
                }
            }
            const auto first = doc.token_after(line_start);
            const bool import_line = first < doc.tokens.size() && doc.tokens[first]->start <= start &&
                                     (doc.tokens[first]->kind == TokenKind::KwImport ||
                                      doc.tokens[first]->kind == TokenKind::KwFrom);
            const auto after = doc.token_after(at + 1);
            const bool string_site = after && doc.tokens[after - 1]->kind == TokenKind::StringLiteral &&
                                     span_of(*doc.tokens[after - 1]).contains(at);
            if (!dot && !import_line && !string_site)
                auto_imports(workspace, doc, {start, end}, at, type_site, decorator,
                             line_head && !in_function && !decorator, choices, seen, result);
            return result + "]";
        }

        std::string semantic_tokens(const Document &doc)
        {
            std::map<Bytes, std::pair<Span, int>> entries;
            for (const auto &[offset, occ] : doc.occurrences)
                entries.emplace(offset, std::make_pair(occ.span, semantic_kind(occ.symbol->kind)));
            for (const auto &comment : doc.lexed.comments)
                entries.emplace(comment.start, std::make_pair(span_of(comment), 15));
            for (const auto *token : doc.tokens)
            {
                int kind = -1;
                if (doc.builtin_members.count(token->start))
                    kind = 12;
                else if (doc.type_tokens.count(token->start))
                    kind = 1;
                else if (token->kind >= TokenKind::KwDef && token->kind <= TokenKind::KwAttribute)
                    kind = 13;
                else if (token->kind == TokenKind::StringLiteral)
                    kind = 16;
                else if (token->kind == TokenKind::IntLiteral || token->kind == TokenKind::FloatLiteral)
                    kind = 17;
                else if (token->kind == TokenKind::At)
                    kind = 18;
                if (kind >= 0) entries.emplace(token->start, std::make_pair(span_of(*token), kind));
            }
            std::string data = "[";
            Position previous;
            for (const auto &[offset, entry] : entries)
            {
                const auto &[span, kind] = entry;
                const auto first = doc.lines.position(doc.text, span.start);
                const auto last = doc.lines.position(doc.text, span.end);
                for (Bytes line = first.line; line <= last.line; ++line)
                {
                    const Bytes column = line == first.line ? first.character : 0;
                    const Bytes end =
                        line == last.line
                            ? last.character
                            : doc.lines.position(doc.text, doc.lines.line_end(doc.text, line)).character;
                    if (end <= column) continue;
                    const Bytes dl = line - previous.line;
                    const Bytes dc = dl ? column : column - previous.character;
                    append_item(data, std::to_string(dl) + "," + std::to_string(dc) + "," +
                                          std::to_string(end - column) + "," + std::to_string(kind) + ",0");
                    previous = {line, column};
                }
            }
            return "{\"data\":" + data + "]}";
        }

        std::optional<Span> request_range(const Document &doc, const Json &json)
        {
            auto start = doc.lines.offset(doc.text, json["start"]);
            auto end = doc.lines.offset(doc.text, json["end"]);
            if (!start || !end || *end < *start) return {};
            return Span{*start, *end};
        }

        std::string quickfixes(const Workspace &workspace, const Document &doc, const Json &params)
        {
            const auto requested = request_range(doc, params["range"]);
            if (!requested) return "[]";
            const auto &only = params["context"]["only"];
            if (only.kind == Json::Kind::Array &&
                std::none_of(only.items.begin(), only.items.end(),
                             [](const Json &kind) { return kind.text == "quickfix" || kind.text.empty(); }))
                return "[]";
            std::string result = "[";
            auto add = [&](const Diagnostic &diag) {
                if (!diag.source_name.empty() && diag.source_name != doc.key) return;
                const auto span = diag_range(doc, diag);
                if (requested->end < span.start || span.end < requested->start) return;
                for (const auto &suggestion : diag.suggestions)
                {
                    if (suggestion.start > suggestion.end || suggestion.end > doc.text.size()) continue;
                    const std::string title = suggestion.replacement.empty()
                                                  ? "Remove text: " + diag.message
                                                  : "Apply suggestion: " + suggestion.replacement;
                    append_item(result,
                                "{\"title\":" + quote(title) + ",\"kind\":\"quickfix\",\"diagnostics\":[" +
                                    diagnostic_json(doc, diag, workspace) + "],\"edit\":{\"changes\":{" +
                                    quote(doc.uri) + ":[" +
                                    doc.edit({suggestion.start, suggestion.end}, suggestion.replacement) +
                                    "]}}}");
                }
            };
            for (const auto &diag : doc.analysis.compilation.diagnostics) add(diag);
            for (const auto &diag : doc.analysis.compilation.warnings) add(diag);
            return result + "]";
        }

        Symbol *call_target(Symbol *symbol)
        {
            if (!symbol) return nullptr;
            if (symbol->kind == Kind::Class)
                for (auto *child : symbol->children)
                    if (child->kind == Kind::Method && child->name == "init") return child;
            return call_kind(symbol->kind) || symbol->kind == Kind::Struct ? symbol : nullptr;
        }

        std::string signature_help(const Document &doc, Bytes at)
        {
            if (in_comment(doc, at)) return "null";
            struct Frame
            {
                TokenKind open;
                Bytes token, argument;
            };
            std::vector<Frame> stack;
            for (Bytes i = 0; i < doc.tokens.size() && doc.tokens[i]->start < at; ++i)
            {
                const auto kind = doc.tokens[i]->kind;
                if (kind == TokenKind::LParen || kind == TokenKind::LBracket)
                    stack.push_back({kind, i, 0});
                else if (kind == TokenKind::RParen || kind == TokenKind::RBracket)
                {
                    if (!stack.empty() &&
                        ((kind == TokenKind::RParen && stack.back().open == TokenKind::LParen) ||
                         (kind == TokenKind::RBracket && stack.back().open == TokenKind::LBracket)))
                        stack.pop_back();
                }
                else if (kind == TokenKind::Comma && !stack.empty())
                    ++stack.back().argument;
            }
            for (auto frame = stack.rbegin(); frame != stack.rend(); ++frame)
            {
                if (frame->open != TokenKind::LParen || !frame->token) continue;
                const Token &callee = *doc.tokens[frame->token - 1];
                if (callee.kind != TokenKind::Identifier) continue;
                const auto *occ = doc.at(callee.start);
                if (occ && occ->declaration) continue;
                auto *resolved = Workspace::resolve(doc, callee);
                auto *target = call_target(resolved);
                std::string params = "[";
                std::string label;
                Bytes count = 0;
                if (target && target->statement)
                {
                    for (const auto &param : target->statement->params)
                        append_item(params, "{\"label\":" + quote(param.type_name + " " + param.name) + "}");
                    count = target->statement->params.size();
                    label = signature(*target);
                    if (resolved && resolved->kind == Kind::Class)
                        label.replace(0, label.find('('), resolved->name);
                }
                else if (resolved && resolved->kind == Kind::Class)
                    label = resolved->name + "()";
                else if (frame->token >= 2 && doc.tokens[frame->token - 2]->kind == TokenKind::Dot)
                {
                    for (const auto &method :
                         builtin_methods(Workspace::receiver_type_before(doc, frame->token - 2)))
                    {
                        if (method.name != callee.text) continue;
                        label = method.signature();
                        if (!method.parameter.empty())
                        {
                            append_item(params, "{\"label\":" + quote(method.parameter) + "}");
                            count = 1;
                        }
                        break;
                    }
                }
                if (label.empty()) continue;
                const auto active = count ? std::min(frame->argument, count - 1) : 0;
                return "{\"signatures\":[{\"label\":" + quote(label) + ",\"parameters\":" + params +
                       "]}],\"activeSignature\":0,\"activeParameter\":" + std::to_string(active) + "}";
            }
            return "null";
        }

        int document_symbol_kind(Kind kind)
        {
            switch (kind)
            {
            case Kind::Function:
            case Kind::External:
                return 12;
            case Kind::Method:
                return 6;
            case Kind::Class:
                return 5;
            case Kind::Struct:
                return 23;
            case Kind::Enum:
                return 10;
            case Kind::EnumMember:
                return 22;
            case Kind::State:
            case Kind::Field:
                return 8;
            case Kind::Type:
                return 26;
            case Kind::Attribute:
                return 12;
            default:
                return 0;
            }
        }

        std::string document_symbol(const Document &doc, const Symbol &symbol)
        {
            const auto kind = document_symbol_kind(symbol.kind);
            std::string result = "{\"name\":" + quote(symbol.name) + ",\"kind\":" + std::to_string(kind) +
                                 ",\"range\":" + doc.range(symbol.extent) +
                                 ",\"selectionRange\":" + doc.range(symbol.name_span);
            auto detail = signature(symbol);
            if (detail.empty()) detail = symbol.type;
            if (!detail.empty()) result += ",\"detail\":" + quote(detail);
            std::string children = "[";
            for (const auto *child : symbol.children)
                if (document_symbol_kind(child->kind)) append_item(children, document_symbol(doc, *child));
            if (children.size() > 1) result += ",\"children\":" + children + "]";
            return result + "}";
        }

        std::string document_symbols(const Document &doc)
        {
            std::string result = "[";
            for (const auto *symbol : doc.roots) append_item(result, document_symbol(doc, *symbol));
            return result + "]";
        }

        std::string workspace_symbols(Workspace &workspace, const std::string &query)
        {
            auto fold = [](std::string value) {
                for (char &c : value)
                    if ('A' <= c && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                return value;
            };
            const auto needle = fold(query);
            std::string result = "[";
            Bytes count = 0;
            constexpr Bytes result_limit = 200;
            auto add = [&](const std::vector<CatalogDeclaration> &declarations, const std::string &uri,
                           const std::string &module) {
                for (const auto &symbol : declarations)
                {
                    if (fold(symbol.name).find(needle) == std::string::npos) continue;
                    const auto container = symbol.container.empty() ? module : module + "." + symbol.container;
                    append_item(result, "{\"name\":" + quote(symbol.name) + ",\"kind\":" +
                                            std::to_string(document_symbol_kind(symbol.kind)) +
                                            ",\"containerName\":" + quote(container) +
                                            ",\"location\":{\"uri\":" + quote(uri) +
                                            ",\"range\":{\"start\":" +
                                            position_json(symbol.start) +
                                            ",\"end\":" + position_json(symbol.end) + "}}}");
                    if (++count == result_limit) break;
                }
            };
            for (const auto &[key, doc] : workspace.documents)
            {
                if (!doc.open) continue;
                add(SourceCatalog::declarations(doc.parsed.module, doc.lines, doc.text), doc.uri, doc.name);
                if (count == result_limit) return result + "]";
            }
            for (const auto &[key, path] : workspace.catalog.workspace_files())
            {
                const auto found = workspace.documents.find(key);
                if (found != workspace.documents.end())
                {
                    const auto &doc = found->second;
                    if (!doc.open)
                        add(SourceCatalog::declarations(doc.parsed.module, doc.lines, doc.text), doc.uri, doc.name);
                }
                else if (const auto *source = workspace.catalog.read(path))
                    add(source->declarations, source->uri, path_string(path.stem()));
                if (count == result_limit) break;
            }
            return result + "]";
        }

        std::string references(const Workspace &workspace, const Document &doc, Bytes at,
                               bool include_declaration)
        {
            const auto *occ = doc.at(at);
            if (!occ) return "[]";
            std::string result = "[";
            for (const auto &[key, source] : workspace.documents)
                for (const auto &[pos, use] : source.occurrences)
                    if (use.symbol == occ->symbol && (include_declaration || !use.declaration))
                        append_item(result, source.location(use.span));
            return result + "]";
        }

        std::string document_highlights(const Document &doc, Bytes at)
        {
            const auto *selected = doc.at(at);
            if (!selected) return "[]";
            std::string result = "[";
            for (const auto &[pos, use] : doc.occurrences)
                if (use.symbol == selected->symbol)
                    append_item(result, "{\"range\":" + doc.range(use.span) + ",\"kind\":1}");
            return result + "]";
        }

        bool renameable(const Symbol &symbol)
        {
            if (symbol.alias_target) return true;
            if (symbol.exported) return false;
            return type_kind(symbol.kind) || symbol.kind == Kind::Local || symbol.kind == Kind::Parameter ||
                   symbol.kind == Kind::Field || symbol.kind == Kind::EnumMember ||
                   (symbol.kind == Kind::Method && symbol.name != "init");
        }

        bool rename_member(Kind kind)
        {
            return kind == Kind::Field || kind == Kind::Method || kind == Kind::EnumMember;
        }

        bool member_rename_collision(const Workspace &workspace, Symbol &symbol, const std::string &name)
        {
            if (Workspace::member_collision(symbol, name)) return true;
            if (!symbol.parent || symbol.parent->kind != Kind::Class) return false;
            // Renaming to or from a descendant's member would change dispatch.
            for (const auto &[key, source] : workspace.documents)
                for (const auto *root : source.roots)
                    if (root != symbol.parent && Workspace::subclass_of(root, symbol.parent))
                        for (const auto *child : root->children)
                            if ((child->kind == Kind::Method || child->kind == Kind::Field) &&
                                (child->name == symbol.name || child->name == name))
                                return true;
            return false;
        }

        const Occurrence *rename_target(const Document &doc, Bytes at)
        {
            const auto *occ = doc.at(at);
            return occ && renameable(*occ->symbol) ? occ : nullptr;
        }

        std::string prepare_rename(const Workspace &workspace, const Document &doc, Bytes at)
        {
            const auto *occ = rename_target(doc, at);
            if (!occ || (rename_member(occ->symbol->kind) &&
                         member_rename_collision(workspace, *occ->symbol, occ->symbol->name)))
                return "null";
            return "{\"range\":" + doc.range(occ->span) +
                   ",\"placeholder\":" + quote(occ->symbol->name) + "}";
        }

        std::string rename(const Workspace &workspace, const Document &doc, Bytes at, const std::string &name)
        {
            const auto *occ = rename_target(doc, at);
            if (!occ) return "null";
            const auto lexed = lex(name);
            if (!lexed.ok || lexed.tokens.empty() || lexed.tokens[0].kind != TokenKind::Identifier ||
                lexed.tokens[0].text != name || primitive(name) || name == "self" || name == "Some" ||
                name == "Ok" || name == "Err")
                return "null";
            const auto &symbol = *occ->symbol;
            if (symbol.alias_target && name == "state") return "null";
            if (name == symbol.name) return "{\"changes\":{}}";
            const bool member = rename_member(symbol.kind);
            if (member)
            {
                if (symbol.kind == Kind::Method && name == "init") return "null";
                if (member_rename_collision(workspace, *occ->symbol, name)) return "null";
            }
            else
            {
                const auto &source = *symbol.document;
                if (auto *other = Workspace::visible(source, name, symbol.name_span.start);
                    other && other != &symbol)
                    return "null";
                for (auto *local : source.locals)
                {
                    if (local == &symbol || local->name != name) continue;
                    // Include later declarations and nested scopes: a rename
                    // must not introduce a second binding or capture a use.
                    if (symbol.scope.end && symbol.scope.start < local->scope.end &&
                        local->scope.start < symbol.scope.end)
                        return "null";
                }
            }
            std::string changes = "{";
            for (const auto &[key, source] : workspace.documents)
            {
                std::string edits = "[";
                for (const auto &[pos, use] : source.occurrences)
                {
                    if (use.symbol == &symbol)
                    {
                        if (!member && !use.qualified)
                        {
                            auto *other = Workspace::visible(source, name, pos);
                            if (other && other != &symbol) return "null";
                        }
                        append_item(edits, source.edit(use.span, name));
                    }
                    else if (!use.qualified && use.symbol->name == name && &source == symbol.document &&
                             symbol.scope.contains(pos))
                        return "null";
                }
                if (edits.size() > 1) append_item(changes, quote(source.uri) + ":" + edits + "]");
            }
            return "{\"changes\":" + changes + "}}";
        }

        std::string inlay_hints(const Document &doc, const Json &params)
        {
            const auto range = request_range(doc, params["range"]);
            if (!range) return "[]";
            struct Hint
            {
                Bytes at;
                std::string label;
                int kind;
            };
            std::vector<Hint> hints;
            for (const auto *symbol : doc.locals)
                if (symbol->inferred && range->contains(symbol->name_span.end))
                    hints.push_back({symbol->name_span.end, ": " + symbol->type, 1});
            for (const auto &call : doc.calls)
            {
                if (!call.callee->statement) continue;
                const auto &parameters = call.callee->statement->params;
                for (Bytes i = call.first_arg; i < call.expr->children.size(); ++i)
                {
                    const auto &arg = *call.expr->children[i];
                    const Bytes index = i - call.first_arg;
                    if (index >= parameters.size() || !range->contains(arg.start)) continue;
                    const auto &name = parameters[index].name;
                    if (name.empty() ||
                        ((arg.kind == ExprKind::Name || arg.kind == ExprKind::Member) && arg.text == name))
                        continue;
                    hints.push_back({arg.start, name + ":", 2});
                }
            }
            std::stable_sort(hints.begin(), hints.end(),
                             [](const Hint &a, const Hint &b) { return a.at < b.at; });
            std::string result = "[";
            for (const auto &hint : hints)
                append_item(result, "{\"position\":" + position_json(doc.lines.position(doc.text, hint.at)) +
                                        ",\"label\":" + quote(hint.label) +
                                        ",\"kind\":" + std::to_string(hint.kind) +
                                        (hint.kind == 2 ? ",\"paddingRight\":true}" : "}"));
            return result + "]";
        }

        std::string capabilities()
        {
            return "{\"capabilities\":{\"textDocumentSync\":2,\"positionEncoding\":\"utf-16\","
                   "\"hoverProvider\":true,\"definitionProvider\":true,"
                   "\"completionProvider\":{\"triggerCharacters\":[\".\"]},"
                   "\"semanticTokensProvider\":{\"legend\":{\"tokenTypes\":" +
                   std::string(token_legend) +
                   ",\"tokenModifiers\":[]},\"full\":true},"
                   "\"codeActionProvider\":{\"codeActionKinds\":[\"quickfix\"]},"
                   "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
                   "\"documentSymbolProvider\":true,\"referencesProvider\":true,"
                   "\"workspaceSymbolProvider\":true,\"documentHighlightProvider\":true,"
                   "\"renameProvider\":{\"prepareProvider\":true},\"inlayHintProvider\":true}}";
        }
    } // namespace

    int run_language_server(std::istream &input, std::ostream &output)
    {
#ifdef _WIN32
        // Content-Length is in bytes. CRT newline translation would corrupt
        // framing and alter a document's actual source on Windows pipes.
        if (&input == &std::cin) _setmode(_fileno(stdin), _O_BINARY);
        if (&output == &std::cout) _setmode(_fileno(stdout), _O_BINARY);
#endif
        Workspace workspace;
        std::string body;
        bool shutdown = false;
        bool register_watch = false;
        while (read_message(input, body))
        {
            Json message;
            if (!JsonReader(body).parse(message)) continue;
            const auto &method = message["method"].text;
            if (method.empty()) continue; // Responses to server requests are not requests.
            const auto &params = message["params"];
            const auto &id = message["id"];
            auto reply = [&](const std::string &result) {
                if (!message.fields.count("id")) return;
                const std::string ident = id.kind == Json::Kind::Number   ? id.text
                                          : id.kind == Json::Kind::String ? quote(id.text)
                                                                          : "null";
                send(output, "{\"jsonrpc\":\"2.0\",\"id\":" + ident + ",\"result\":" + result + "}");
            };
            if (method == "exit") return 0;
            if (method == "shutdown")
            {
                shutdown = true;
                reply("null");
                continue;
            }
            if (shutdown)
            {
                reply("null");
                continue;
            }
            if (method == "initialize")
            {
                workspace.catalog.configure(params);
                const auto &dynamic = params["capabilities"]["workspace"]["didChangeWatchedFiles"]["dynamicRegistration"];
                register_watch = dynamic.kind == Json::Kind::Boolean && dynamic.text == "true";
                reply(capabilities());
                continue;
            }
            if (method == "initialized")
            {
                if (register_watch)
                    send(output, R"({"jsonrpc":"2.0","id":"lucid-watch-files","method":"client/registerCapability","params":{"registrations":[{"id":"lucid-watch-files","method":"workspace/didChangeWatchedFiles","registerOptions":{"watchers":[{"globPattern":"**/*.luc"}]}}]}})");
                register_watch = false;
                continue;
            }
            if (method == "workspace/didChangeWatchedFiles")
            {
                if (workspace.watched(params["changes"]))
                {
                    workspace.refresh();
                    for (const auto &[key, source] : workspace.documents)
                        if (source.open) publish(output, workspace, source);
                }
                continue;
            }
            if (method == "workspace/symbol")
            {
                if (workspace.refresh())
                    for (const auto &[key, source] : workspace.documents)
                        if (source.open) publish(output, workspace, source);
                reply(workspace_symbols(workspace, params["query"].text));
                continue;
            }
            const auto &text_document = params["textDocument"];
            const auto &uri = text_document["uri"].text;
            if (uri.empty())
            {
                reply("null");
                continue;
            }
            auto *doc = workspace.get(uri);
            const auto version = text_document["version"].signed_integer();
            if (method == "textDocument/didOpen" || method == "textDocument/didChange" ||
                method == "textDocument/didClose")
            {
                if (method == "textDocument/didOpen")
                {
                    if (text_document["text"].kind != Json::Kind::String) continue;
                    workspace.open(uri, text_document["text"].text, version);
                }
                else if (!doc || !doc->open)
                    continue;
                else if (method == "textDocument/didClose")
                {
                    publish(output, workspace, *doc, true);
                    workspace.close(*doc);
                }
                else if (!workspace.change(*doc, params["contentChanges"], version))
                    continue;
                const bool changed = workspace.refresh();
                for (const auto &[key, source] : workspace.documents)
                    if (source.open && (changed || source.uri == uri)) publish(output, workspace, source);
                continue;
            }
            // Detect changes to imported disk buffers without re-reading
            // contents or re-parsing unchanged files during language requests.
            if (workspace.refresh())
                for (const auto &[key, source] : workspace.documents)
                    if (source.open) publish(output, workspace, source);
            doc = workspace.get(uri);
            const auto at = doc ? doc->lines.offset(doc->text, params["position"]) : std::nullopt;
            if (doc && method == "textDocument/semanticTokens/full")
                reply(semantic_tokens(*doc));
            else if (doc && method == "textDocument/codeAction")
                reply(quickfixes(workspace, *doc, params));
            else if (doc && method == "textDocument/documentSymbol")
                reply(document_symbols(*doc));
            else if (doc && method == "textDocument/inlayHint")
                reply(inlay_hints(*doc, params));
            else if (doc && at && method == "textDocument/hover")
                reply(hover(*doc, *at));
            else if (doc && at && method == "textDocument/definition")
                reply(definition(*doc, *at));
            else if (doc && at && method == "textDocument/completion")
                reply(completion(workspace, *doc, *at));
            else if (doc && at && method == "textDocument/signatureHelp")
                reply(signature_help(*doc, *at));
            else if (doc && at && method == "textDocument/references")
                reply(
                    references(workspace, *doc, *at, params["context"]["includeDeclaration"].text == "true"));
            else if (doc && at && method == "textDocument/rename")
                reply(rename(workspace, *doc, *at, params["newName"].text));
            else if (doc && at && method == "textDocument/prepareRename")
                reply(prepare_rename(workspace, *doc, *at));
            else if (doc && at && method == "textDocument/documentHighlight")
                reply(document_highlights(*doc, *at));
            else
                reply("null");
        }
        return 0;
    }
} // namespace lucid
