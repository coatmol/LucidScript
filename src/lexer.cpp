#include "lexer.hpp"

#include "module.hpp"

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <unordered_map>

namespace lucid
{
    namespace
    {
        struct LexerState
        {
            const std::string &source;
            std::size_t pos = 0;
            std::uint32_t line = 1;
            std::uint32_t column = 1;
            std::vector<Token> tokens;
            std::vector<Token> comments;
            std::vector<std::uint32_t> indents{0};
            bool at_line_start = true;
            bool line_has_tokens = false;
            std::string message;
            std::uint32_t error_line = 1;
            std::uint32_t error_column = 1;
            std::size_t error_start = 0;
            std::size_t error_end = 0;

            explicit LexerState(const std::string &text) : source(text) {}

            bool fail(const std::string &text, std::size_t start)
            {
                if (message.empty())
                {
                    message = text;
                    error_line = line;
                    error_column = column;
                    error_start = start;
                    error_end = pos > start ? pos : start + 1;
                }
                return false;
            }

            char peek(std::size_t ahead = 0) const
            {
                if (pos + ahead >= source.size())
                {
                    return '\0';
                }
                return source[pos + ahead];
            }

            void advance()
            {
                if (pos >= source.size())
                {
                    return;
                }
                char c = source[pos++];
                if (c == '\n')
                {
                    ++line;
                    column = 1;
                }
                else
                {
                    ++column;
                }
            }

            void push(TokenKind kind, std::string text, std::uint32_t start_line,
                      std::uint32_t start_column, std::size_t start)
            {
                Token token;
                token.kind = kind;
                token.text = std::move(text);
                token.line = start_line;
                token.column = start_column;
                token.start = start;
                token.end = pos;
                tokens.push_back(std::move(token));
                line_has_tokens = true;
            }

            void comment()
            {
                const auto start = pos;
                const auto col = column;
                while (peek() != '\0' && peek() != '\n')
                {
                    advance();
                }
                const auto end = pos > start && source[pos - 1] == '\r' ? pos - 1 : pos;
                comments.push_back({TokenKind::Comment, {}, line, col, start, end});
            }

            bool is_ident_start(char c) const
            {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
            }

            bool is_ident_continue(char c) const
            {
                return is_ident_start(c) || (c >= '0' && c <= '9');
            }

            static bool is_keyword(const std::string &text, TokenKind &kind)
            {
                static const std::unordered_map<std::string, TokenKind> keywords = {
                    {"def", TokenKind::KwDef},
                    {"export", TokenKind::KwExport},
                    {"extern", TokenKind::KwExtern},
                    {"state", TokenKind::KwState},
                    {"if", TokenKind::KwIf},
                    {"elif", TokenKind::KwElif},
                    {"else", TokenKind::KwElse},
                    {"while", TokenKind::KwWhile},
                    {"for", TokenKind::KwFor},
                    {"in", TokenKind::KwIn},
                    {"do", TokenKind::KwDo},
                    {"then", TokenKind::KwThen},
                    {"end", TokenKind::KwEnd},
                    {"break", TokenKind::KwBreak},
                    {"continue", TokenKind::KwContinue},
                    {"return", TokenKind::KwReturn},
                    {"pass", TokenKind::KwPass},
                    {"assert", TokenKind::KwAssert},
                    {"wait", TokenKind::KwWait},
                    {"True", TokenKind::KwTrue},
                    {"False", TokenKind::KwFalse},
                    {"None", TokenKind::KwNone},
                    {"and", TokenKind::KwAnd},
                    {"or", TokenKind::KwOr},
                    {"not", TokenKind::KwNot},
                    {"is", TokenKind::KwIs},
                    {"struct", TokenKind::KwStruct},
                    {"enum", TokenKind::KwEnum},
                    {"class", TokenKind::KwClass},
                    {"super", TokenKind::KwSuper},
                    {"lambda", TokenKind::KwLambda},
                    {"const", TokenKind::KwConst},
                    {"handle", TokenKind::KwHandle},
                    {"import", TokenKind::KwImport},
                    {"from", TokenKind::KwFrom},
                    {"attribute", TokenKind::KwAttribute}};
                auto it = keywords.find(text);
                if (it == keywords.end())
                {
                    return false;
                }
                kind = it->second;
                return true;
            }

            bool lex_string()
            {
                char quote = peek();
                std::size_t start = pos;
                std::uint32_t start_line = line;
                std::uint32_t start_column = column;
                advance();
                std::string value;
                while (true)
                {
                    char c = peek();
                    if (c == '\0')
                    {
                        return fail("unterminated string literal", start);
                    }
                    if (c == quote)
                    {
                        advance();
                        break;
                    }
                    if (c == '\n' || c == '\r')
                    {
                        return fail("unterminated string literal", start);
                    }
                    if (c == '\\')
                    {
                        advance();
                        char escape = peek();
                        if (escape == '\0')
                        {
                            return fail("unterminated string escape", start);
                        }
                        advance();
                        switch (escape)
                        {
                        case 'n':
                            value.push_back('\n');
                            break;
                        case 'r':
                            value.push_back('\r');
                            break;
                        case 't':
                            value.push_back('\t');
                            break;
                        case '\\':
                            value.push_back('\\');
                            break;
                        case '\'':
                            value.push_back('\'');
                            break;
                        case '"':
                            value.push_back('"');
                            break;
                        case '0':
                            value.push_back('\0');
                            break;
                        case 'a':
                            value.push_back('\a');
                            break;
                        case 'b':
                            value.push_back('\b');
                            break;
                        case 'f':
                            value.push_back('\f');
                            break;
                        case 'v':
                            value.push_back('\v');
                            break;
                        case 'x':
                        {
                            int hi = hex_value(peek(0));
                            int lo = hex_value(peek(1));
                            if (hi < 0 || lo < 0)
                            {
                                return fail("invalid hexadecimal escape", start);
                            }
                            value.push_back(static_cast<char>((hi << 4) | lo));
                            advance();
                            advance();
                            break;
                        }
                        case 'u':
                        {
                            std::uint32_t cp = 0;
                            for (int i = 0; i < 4; ++i)
                            {
                                int digit = hex_value(peek(static_cast<std::size_t>(i)));
                                if (digit < 0)
                                {
                                    return fail("invalid unicode escape", start);
                                }
                                cp = (cp << 4) | static_cast<std::uint32_t>(digit);
                            }
                            for (int i = 0; i < 4; ++i)
                            {
                                advance();
                            }
                            if (cp >= 0xD800 && cp <= 0xDFFF)
                            {
                                return fail("unicode escape is a surrogate", start);
                            }
                            append_utf8(value, cp);
                            break;
                        }
                        default:
                            return fail("invalid string escape", start);
                        }
                        continue;
                    }
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        return fail("control character in string literal", start);
                    }
                    value.push_back(c);
                    advance();
                }
                if (!is_valid_utf8(value))
                {
                    return fail("string literal is not valid UTF-8", start);
                }
                push(TokenKind::StringLiteral, std::move(value), start_line, start_column, start);
                return true;
            }

            static int hex_value(char c)
            {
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
            }

            static void append_utf8(std::string &out, std::uint32_t cp)
            {
                if (cp <= 0x7F)
                {
                    out.push_back(static_cast<char>(cp));
                }
                else if (cp <= 0x7FF)
                {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else
                {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            }

            bool lex_number()
            {
                std::size_t start = pos;
                std::uint32_t start_line = line;
                std::uint32_t start_column = column;
                bool is_float = false;

                if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X'))
                {
                    advance();
                    advance();
                    std::string digits;
                    while (true)
                    {
                        char c = peek();
                        if (c == '_')
                        {
                            advance();
                            continue;
                        }
                        if (hex_value(c) >= 0)
                        {
                            digits.push_back(c);
                            advance();
                            continue;
                        }
                        break;
                    }
                    if (digits.empty())
                    {
                        return fail("expected hexadecimal digits", start);
                    }
                    unsigned long long value = 0;
                    for (char c : digits)
                    {
                        unsigned long long digit = static_cast<unsigned long long>(hex_value(c));
                        if (value > (std::numeric_limits<unsigned long long>::max() - digit) / 16ull)
                        {
                            return fail("integer literal is too large", start);
                        }
                        value = value * 16ull + digit;
                    }
                    if (value > static_cast<unsigned long long>(std::numeric_limits<std::int64_t>::max()))
                    {
                        return fail("integer literal is too large", start);
                    }
                    push(TokenKind::IntLiteral, std::to_string(value), start_line, start_column, start);
                    return true;
                }

                std::string text;
                while (true)
                {
                    char c = peek();
                    if (c == '_')
                    {
                        advance();
                        continue;
                    }
                    if (c >= '0' && c <= '9')
                    {
                        text.push_back(c);
                        advance();
                        continue;
                    }
                    break;
                }

                if (peek() == '.' && peek(1) >= '0' && peek(1) <= '9')
                {
                    is_float = true;
                    text.push_back('.');
                    advance();
                    while (true)
                    {
                        char c = peek();
                        if (c == '_')
                        {
                            advance();
                            continue;
                        }
                        if (c >= '0' && c <= '9')
                        {
                            text.push_back(c);
                            advance();
                            continue;
                        }
                        break;
                    }
                }

                if (peek() == 'e' || peek() == 'E')
                {
                    is_float = true;
                    text.push_back('e');
                    advance();
                    if (peek() == '+' || peek() == '-')
                    {
                        text.push_back(peek());
                        advance();
                    }
                    std::string exponent;
                    while (true)
                    {
                        char c = peek();
                        if (c == '_')
                        {
                            advance();
                            continue;
                        }
                        if (c >= '0' && c <= '9')
                        {
                            exponent.push_back(c);
                            advance();
                            continue;
                        }
                        break;
                    }
                    if (exponent.empty())
                    {
                        return fail("expected exponent digits", start);
                    }
                    text += exponent;
                }

                if (is_float)
                {
                    errno = 0;
                    char *end = nullptr;
                    double value = std::strtod(text.c_str(), &end);
                    if (end == text.c_str() || *end != '\0' || errno == ERANGE || !std::isfinite(value))
                    {
                        return fail("invalid floating-point literal", start);
                    }
                    push(TokenKind::FloatLiteral, text, start_line, start_column, start);
                    return true;
                }

                if (text.empty())
                {
                    return fail("expected digits", start);
                }
                unsigned long long value = 0;
                for (char c : text)
                {
                    unsigned long long digit = static_cast<unsigned long long>(c - '0');
                    if (value > (std::numeric_limits<unsigned long long>::max() - digit) / 10ull)
                    {
                        return fail("integer literal is too large", start);
                    }
                    value = value * 10ull + digit;
                }
                if (value > static_cast<unsigned long long>(std::numeric_limits<std::int64_t>::max()))
                {
                    return fail("integer literal is too large", start);
                }
                push(TokenKind::IntLiteral, std::to_string(value), start_line, start_column, start);
                return true;
            }

            bool lex_identifier()
            {
                std::size_t start = pos;
                std::uint32_t start_line = line;
                std::uint32_t start_column = column;
                std::string text;
                while (is_ident_continue(peek()))
                {
                    text.push_back(peek());
                    advance();
                }
                TokenKind kind = TokenKind::Identifier;
                if (is_keyword(text, kind))
                {
                    push(kind, text, start_line, start_column, start);
                }
                else
                {
                    push(TokenKind::Identifier, text, start_line, start_column, start);
                }
                return true;
            }

            bool run()
            {
                while (true)
                {
                    if (at_line_start)
                    {
                        at_line_start = false;
                        std::uint32_t indent = 0;
                        while (true)
                        {
                            char c = peek();
                            if (c == ' ')
                            {
                                ++indent;
                                advance();
                                continue;
                            }
                            if (c == '\t')
                            {
                                // Canonical LucidScript blocks are delimited by
                                // 'end', so indentation is cosmetic. Legacy
                                // colon blocks still use indentation tokens;
                                // treating a tab as four spaces keeps both
                                // styles usable.
                                indent += 4;
                                advance();
                                continue;
                            }
                            break;
                        }
                        char c = peek();
                        if (c == '\0')
                        {
                            break;
                        }
                        if (c == '\n' || c == '\r' || c == '#')
                        {
                            // Blank or comment-only line: consume it without
                            // changing the indentation stack.
                            if (c == '#')
                            {
                                comment();
                            }
                            while (peek() != '\0' && peek() != '\n')
                            {
                                advance();
                            }
                            if (peek() == '\n')
                            {
                                advance();
                            }
                            at_line_start = true;
                            continue;
                        }

                        if (indent > indents.back())
                        {
                            indents.push_back(indent);
                            push(TokenKind::Indent, "", line, 1, pos);
                        }
                        else if (indent < indents.back())
                        {
                            while (indent < indents.back())
                            {
                                indents.pop_back();
                                push(TokenKind::Dedent, "", line, 1, pos);
                            }
                            // A block written in the 'end' style may use any
                            // indentation it likes. Re-establish a level rather
                            // than rejecting the source; legacy parsers only
                            // see sources whose indentation is consistent.
                            if (indent > indents.back())
                            {
                                indents.push_back(indent);
                                push(TokenKind::Indent, "", line, 1, pos);
                            }
                        }
                        line_has_tokens = false;
                        continue;
                    }

                    char c = peek();
                    if (c == '\0')
                    {
                        break;
                    }
                    if (c == '\n')
                    {
                        if (line_has_tokens)
                        {
                            push(TokenKind::Newline, "", line, column, pos);
                        }
                        advance();
                        at_line_start = true;
                        continue;
                    }
                    if (c == '\r')
                    {
                        if (peek(1) == '\n')
                        {
                            if (line_has_tokens)
                            {
                                push(TokenKind::Newline, "", line, column, pos);
                            }
                            advance();
                            advance();
                            at_line_start = true;
                            continue;
                        }
                        return fail("carriage return without newline", pos);
                    }
                    if (c == ' ' || c == '\t')
                    {
                        advance();
                        continue;
                    }
                    if (c == '#')
                    {
                        char next = peek(1);
                        bool length_operator =
                            is_ident_start(next) || (next >= '0' && next <= '9') ||
                            next == '(' || next == '[' || next == '"' || next == '\'';
                        if (length_operator)
                        {
                            std::size_t start = pos;
                            std::uint32_t start_line = line;
                            std::uint32_t start_column = column;
                            advance();
                            push(TokenKind::Hash, "#", start_line, start_column, start);
                            continue;
                        }
                        comment();
                        continue;
                    }
                    if (c == '-' && peek(1) == '-')
                    {
                        comment();
                        continue;
                    }
                    if (c == '"' || c == '\'')
                    {
                        if (!lex_string())
                        {
                            return false;
                        }
                        continue;
                    }
                    if (is_ident_start(c))
                    {
                        if (!lex_identifier())
                        {
                            return false;
                        }
                        continue;
                    }
                    if (c >= '0' && c <= '9')
                    {
                        if (!lex_number())
                        {
                            return false;
                        }
                        continue;
                    }

                    std::size_t start = pos;
                    std::uint32_t start_line = line;
                    std::uint32_t start_column = column;
                    switch (c)
                    {
                    case '(':
                        advance();
                        push(TokenKind::LParen, "(", start_line, start_column, start);
                        break;
                    case ')':
                        advance();
                        push(TokenKind::RParen, ")", start_line, start_column, start);
                        break;
                    case '[':
                        advance();
                        push(TokenKind::LBracket, "[", start_line, start_column, start);
                        break;
                    case ']':
                        advance();
                        push(TokenKind::RBracket, "]", start_line, start_column, start);
                        break;
                    case '.':
                        advance();
                        push(TokenKind::Dot, ".", start_line, start_column, start);
                        break;
                    case '@':
                        advance();
                        push(TokenKind::At, "@", start_line, start_column, start);
                        break;
                    case ':':
                        advance();
                        push(TokenKind::Colon, ":", start_line, start_column, start);
                        break;
                    case ',':
                        advance();
                        push(TokenKind::Comma, ",", start_line, start_column, start);
                        break;
                    case '+':
                        advance();
                        push(TokenKind::Plus, "+", start_line, start_column, start);
                        break;
                    case '-':
                        advance();
                        if (peek() == '>')
                        {
                            advance();
                            push(TokenKind::Arrow, "->", start_line, start_column, start);
                        }
                        else
                        {
                            push(TokenKind::Minus, "-", start_line, start_column, start);
                        }
                        break;
                    case '*':
                        advance();
                        push(TokenKind::Star, "*", start_line, start_column, start);
                        break;
                    case '/':
                        advance();
                        if (peek() == '/')
                        {
                            advance();
                            push(TokenKind::SlashSlash, "//", start_line, start_column, start);
                        }
                        else
                        {
                            push(TokenKind::Slash, "/", start_line, start_column, start);
                        }
                        break;
                    case '%':
                        advance();
                        push(TokenKind::Percent, "%", start_line, start_column, start);
                        break;
                    case '=':
                        advance();
                        if (peek() == '=')
                        {
                            advance();
                            push(TokenKind::EqualEqual, "==", start_line, start_column, start);
                        }
                        else
                        {
                            push(TokenKind::Assign, "=", start_line, start_column, start);
                        }
                        break;
                    case '!':
                        advance();
                        if (peek() == '=')
                        {
                            advance();
                            push(TokenKind::BangEqual, "!=", start_line, start_column, start);
                        }
                        else
                        {
                            push(TokenKind::Bang, "!", start_line, start_column, start);
                        }
                        break;
                    case '?':
                        advance();
                        if (peek() == '?')
                        {
                            advance();
                            push(TokenKind::QuestionQuestion, "??", start_line, start_column,
                                 start);
                        }
                        else
                        {
                            push(TokenKind::Question, "?", start_line, start_column, start);
                        }
                        break;
                    case '<':
                        advance();
                        if (peek() == '=')
                        {
                            advance();
                            push(TokenKind::LessEqual, "<=", start_line, start_column, start);
                        }
                        else
                        {
                            push(TokenKind::Less, "<", start_line, start_column, start);
                        }
                        break;
                    case '>':
                        advance();
                        if (peek() == '=')
                        {
                            advance();
                            push(TokenKind::GreaterEqual, ">=", start_line, start_column, start);
                        }
                        else
                        {
                            push(TokenKind::Greater, ">", start_line, start_column, start);
                        }
                        break;
                    default:
                        return fail("unexpected character in source", start);
                    }
                }

                if (line_has_tokens)
                {
                    push(TokenKind::Newline, "", line, column, pos);
                }
                while (indents.size() > 1)
                {
                    indents.pop_back();
                    push(TokenKind::Dedent, "", line, column, pos);
                }
                push(TokenKind::EndOfFile, "", line, column, pos);
                return true;
            }
        };
    } // namespace

    LexResult lex(const std::string &source, bool recover_lines)
    {
        LexResult result;
        LexerState state(source);
        if (!state.run())
        {
            result.ok = false;
            result.message = state.message;
            result.line = state.error_line;
            result.column = state.error_column;
            result.start = state.error_start;
            result.end = state.error_end;
            if (recover_lines)
            {
                do
                {
                    while (state.pos < source.size() && state.peek() != '\n')
                    {
                        state.advance();
                    }
                } while (!state.run());
            }
            else
            {
                state.tokens.push_back(
                    {TokenKind::EndOfFile, {}, state.line, state.column, state.pos, state.pos});
            }
        }
        else
        {
            result.ok = true;
        }
        result.tokens = std::move(state.tokens);
        result.comments = std::move(state.comments);
        return result;
    }

    const char *token_kind_name(TokenKind kind)
    {
        switch (kind)
        {
        case TokenKind::Comment:
            return "comment";
        case TokenKind::EndOfFile:
            return "end of file";
        case TokenKind::Newline:
            return "newline";
        case TokenKind::Indent:
            return "indent";
        case TokenKind::Dedent:
            return "dedent";
        case TokenKind::Identifier:
            return "identifier";
        case TokenKind::IntLiteral:
            return "integer literal";
        case TokenKind::FloatLiteral:
            return "float literal";
        case TokenKind::StringLiteral:
            return "string literal";
        case TokenKind::KwDef:
            return "'def'";
        case TokenKind::KwExport:
            return "'export'";
        case TokenKind::KwExtern:
            return "'extern'";
        case TokenKind::KwState:
            return "'state'";
        case TokenKind::KwIf:
            return "'if'";
        case TokenKind::KwElif:
            return "'elif'";
        case TokenKind::KwElse:
            return "'else'";
        case TokenKind::KwWhile:
            return "'while'";
        case TokenKind::KwFor:
            return "'for'";
        case TokenKind::KwIn:
            return "'in'";
        case TokenKind::KwDo:
            return "'do'";
        case TokenKind::KwThen:
            return "'then'";
        case TokenKind::KwEnd:
            return "'end'";
        case TokenKind::KwBreak:
            return "'break'";
        case TokenKind::KwContinue:
            return "'continue'";
        case TokenKind::KwReturn:
            return "'return'";
        case TokenKind::KwPass:
            return "'pass'";
        case TokenKind::KwTrue:
            return "'True'";
        case TokenKind::KwFalse:
            return "'False'";
        case TokenKind::KwNone:
            return "'None'";
        case TokenKind::KwAnd:
            return "'and'";
        case TokenKind::KwOr:
            return "'or'";
        case TokenKind::KwNot:
            return "'not'";
        case TokenKind::KwIs:
            return "'is'";
        case TokenKind::KwStruct:
            return "'struct'";
        case TokenKind::KwEnum:
            return "'enum'";
        case TokenKind::KwClass:
            return "'class'";
        case TokenKind::KwSuper:
            return "'super'";
        case TokenKind::KwLambda:
            return "'lambda'";
        case TokenKind::KwAssert:
            return "'assert'";
        case TokenKind::KwWait:
            return "'wait'";
        case TokenKind::KwConst:
            return "'const'";
        case TokenKind::KwHandle:
            return "'handle'";
        case TokenKind::KwImport:
            return "'import'";
        case TokenKind::KwFrom:
            return "'from'";
        case TokenKind::KwAttribute:
            return "'attribute'";
        case TokenKind::At:
            return "'@'";
        case TokenKind::LParen:
            return "'('";
        case TokenKind::RParen:
            return "')'";
        case TokenKind::LBracket:
            return "'['";
        case TokenKind::RBracket:
            return "']'";
        case TokenKind::Colon:
            return "':'";
        case TokenKind::Comma:
            return "','";
        case TokenKind::Dot:
            return "'.'";
        case TokenKind::Arrow:
            return "'->'";
        case TokenKind::Assign:
            return "'='";
        case TokenKind::Plus:
            return "'+'";
        case TokenKind::Minus:
            return "'-'";
        case TokenKind::Star:
            return "'*'";
        case TokenKind::Slash:
            return "'/'";
        case TokenKind::SlashSlash:
            return "'//'";
        case TokenKind::Percent:
            return "'%'";
        case TokenKind::EqualEqual:
            return "'=='";
        case TokenKind::BangEqual:
            return "'!='";
        case TokenKind::Bang:
            return "'!'";
        case TokenKind::Question:
            return "'?'";
        case TokenKind::QuestionQuestion:
            return "'??'";
        case TokenKind::Hash:
            return "'#'";
        case TokenKind::Less:
            return "'<'";
        case TokenKind::LessEqual:
            return "'<='";
        case TokenKind::Greater:
            return "'>'";
        case TokenKind::GreaterEqual:
            return "'>='";
        }
        return "<invalid token>";
    }

} // namespace lucid
