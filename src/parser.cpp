#include "parser.hpp"

#include <cstdlib>
#include <limits>
#include <utility>

namespace lucid
{
    namespace
    {
        struct Parser
        {
            const std::vector<Token> &tokens;
            bool keep_incomplete = false;
            std::size_t index = 0;
            std::string message;
            std::string code = "error";
            std::string explanation;
            std::string suggestion;
            std::uint32_t suggestion_start = 0;
            std::uint32_t suggestion_end = 0;
            std::uint32_t error_line = 1;
            std::uint32_t error_column = 1;
            std::uint32_t error_start = 0;
            std::uint32_t error_end = 0;
            std::vector<Diagnostic> errors;

            Parser(const std::vector<Token> &input, bool incomplete)
                : tokens(input), keep_incomplete(incomplete) {}

            const Token &peek(std::size_t ahead = 0) const
            {
                std::size_t i = index + ahead;
                if (i >= tokens.size())
                {
                    return tokens.back();
                }
                return tokens[i];
            }

            const Token &advance()
            {
                const Token &token = peek();
                if (index < tokens.size() - 1)
                {
                    ++index;
                }
                return token;
            }

            bool check(TokenKind kind, std::size_t ahead = 0) const
            {
                return peek(ahead).kind == kind;
            }

            bool match(TokenKind kind)
            {
                if (check(kind))
                {
                    advance();
                    return true;
                }
                return false;
            }

            bool fail(const std::string &text, const std::string &error_code = "error",
                      const std::string &why = {}, const std::string &edit = {},
                      std::uint32_t edit_start = 0, std::uint32_t edit_end = 0)
            {
                if (message.empty())
                {
                    const Token &token = peek();
                    message = text;
                    code = error_code;
                    explanation = why;
                    suggestion = edit;
                    suggestion_start = edit_start;
                    suggestion_end = edit_end;
                    error_line = token.line;
                    error_column = token.column;
                    error_start = static_cast<std::uint32_t>(token.start);
                    error_end = static_cast<std::uint32_t>(token.end);
                }
                return false;
            }

            void capture_error()
            {
                if (message.empty())
                {
                    return;
                }
                Diagnostic diagnostic;
                diagnostic.valid = true;
                diagnostic.code = code;
                diagnostic.message = message;
                diagnostic.explanation = explanation;
                diagnostic.line = error_line;
                diagnostic.column = error_column;
                diagnostic.start = error_start;
                diagnostic.end = error_end;
                if (!suggestion.empty() || suggestion_start != suggestion_end)
                {
                    DiagnosticEdit edit;
                    edit.start = suggestion_start;
                    edit.end = suggestion_end;
                    edit.replacement = suggestion;
                    diagnostic.suggestions.push_back(std::move(edit));
                }
                errors.push_back(std::move(diagnostic));
                message.clear();
                code = "error";
                explanation.clear();
                suggestion.clear();
                suggestion_start = 0;
                suggestion_end = 0;
            }

            bool top_declaration(TokenKind kind) const
            {
                return kind == TokenKind::KwImport || kind == TokenKind::KwFrom ||
                       kind == TokenKind::KwExport || kind == TokenKind::KwExtern ||
                       kind == TokenKind::KwState || kind == TokenKind::KwClass ||
                       kind == TokenKind::KwStruct || kind == TokenKind::KwEnum ||
                       kind == TokenKind::KwDef || kind == TokenKind::KwAttribute ||
                       kind == TokenKind::At || kind == TokenKind::Identifier;
            }

            void synchronize()
            {
                std::size_t before = index;
                while (!check(TokenKind::EndOfFile))
                {
                    if (check(TokenKind::Newline))
                    {
                        advance();
                        if (top_declaration(peek().kind))
                        {
                            break;
                        }
                        continue;
                    }
                    if (top_declaration(peek().kind) && peek().column == 1 && index != before)
                    {
                        break;
                    }
                    if (index >= tokens.size() - 1)
                    {
                        break;
                    }
                    advance();
                }
                if (index == before && !check(TokenKind::EndOfFile))
                {
                    advance();
                }
            }

            bool line_boundary() const
            {
                if (check(TokenKind::EndOfFile) || check(TokenKind::KwEnd) ||
                    check(TokenKind::KwElif) || check(TokenKind::KwElse) ||
                    check(TokenKind::Dedent))
                {
                    return true;
                }
                if (index == 0)
                {
                    return false;
                }
                const TokenKind previous = tokens[index - 1].kind;
                return previous == TokenKind::Newline || previous == TokenKind::Indent ||
                       previous == TokenKind::Dedent;
            }

            // Skip the rest of a broken statement, stopping before the next line
            // or the block keyword that closes the enclosing construct.
            void sync_line()
            {
                if (line_boundary())
                {
                    return;
                }
                while (!check(TokenKind::EndOfFile))
                {
                    if (check(TokenKind::KwEnd) || check(TokenKind::KwElif) ||
                        check(TokenKind::KwElse) || check(TokenKind::Dedent))
                    {
                        return;
                    }
                    if (check(TokenKind::Newline))
                    {
                        advance();
                        return;
                    }
                    advance();
                }
            }

            void recover_statement(std::size_t before)
            {
                capture_error();
                if (!line_boundary())
                {
                    if (index == before && !check(TokenKind::EndOfFile))
                    {
                        advance();
                    }
                    sync_line();
                }
                else if (index == before && !check(TokenKind::EndOfFile) &&
                         !check(TokenKind::KwEnd) && !check(TokenKind::Dedent))
                {
                    advance();
                    sync_line();
                }
            }

            bool expect(TokenKind kind, const char *what)
            {
                if (check(kind))
                {
                    advance();
                    return true;
                }
                const std::string expected(what);
                if (expected == "':'")
                {
                    const Token &token = peek();
                    return fail(std::string("expected ") + what + " but found " +
                                    token_kind_name(token.kind),
                                "missing-colon", "A colon is required here.", ":",
                                static_cast<std::uint32_t>(token.start),
                                static_cast<std::uint32_t>(token.start));
                }
                return fail(std::string("expected ") + what + " but found " +
                            token_kind_name(peek().kind));
            }

            bool parse_type_parameters(std::vector<std::string> &params)
            {
                if (!match(TokenKind::Less)) return true;
                do
                {
                    if (!expect(TokenKind::Identifier, "a type parameter")) return false;
                    params.push_back(tokens[index - 1].text);
                } while (match(TokenKind::Comma));
                return expect(TokenKind::Greater, "'>'");
            }

            bool parse_import_alias(ImportAlias &alias)
            {
                if (!check(TokenKind::Identifier) || peek().text != "as")
                    return true;
                advance();
                if (!expect(TokenKind::Identifier, "an import alias"))
                    return false;
                const Token &name = tokens[index - 1];
                alias = {name.text, static_cast<std::uint32_t>(name.start)};
                return true;
            }

            bool expect_newline()
            {
                if (check(TokenKind::Newline))
                {
                    advance();
                    return true;
                }
                return fail(std::string("expected end of line but found " +
                                        std::string(token_kind_name(peek().kind))));
            }

            // Layout tokens are still produced so that legacy colon/indent
            // blocks keep working. The canonical 'end'-terminated syntax treats
            // indentation as cosmetic and skips these tokens.
            void skip_layout()
            {
                while (check(TokenKind::Newline) || check(TokenKind::Indent) ||
                       check(TokenKind::Dedent))
                {
                    advance();
                }
            }

            bool at_block_end() const
            {
                return check(TokenKind::KwEnd) || check(TokenKind::KwElif) ||
                       check(TokenKind::KwElse) || check(TokenKind::EndOfFile);
            }

            bool parse_type(std::string &out, TypeSpan &span)
            {
                span.start = static_cast<std::uint32_t>(peek().start);
                if (!parse_type(out))
                {
                    return false;
                }
                span.end = static_cast<std::uint32_t>(tokens[index - 1].end);
                return true;
            }

            bool parse_type(std::string &out)
            {
                if (!parse_type_atom(out))
                {
                    return false;
                }
                while (true)
                {
                    if (match(TokenKind::Question))
                    {
                        out += "?";
                        continue;
                    }
                    if (check(TokenKind::LBracket) && check(TokenKind::RBracket, 1))
                    {
                        advance();
                        advance();
                        out = "Array<" + out + ">";
                        continue;
                    }
                    break;
                }
                if (match(TokenKind::Arrow))
                {
                    std::string ret;
                    if (!parse_type(ret))
                    {
                        return false;
                    }
                    out += " -> " + ret;
                }
                return true;
            }

            bool parse_type_atom(std::string &out)
            {
                if (check(TokenKind::LParen))
                {
                    advance();
                    if (match(TokenKind::RParen))
                    {
                        out = "()";
                        return true;
                    }
                    std::string first;
                    if (!parse_type(first))
                    {
                        return false;
                    }
                    if (match(TokenKind::Comma))
                    {
                        out = "(" + first + ",";
                        while (!check(TokenKind::RParen) && !check(TokenKind::EndOfFile))
                        {
                            std::string item;
                            if (!parse_type(item))
                            {
                                return false;
                            }
                            out += " " + item + ",";
                            if (!match(TokenKind::Comma))
                            {
                                break;
                            }
                        }
                        if (!expect(TokenKind::RParen, "')'"))
                        {
                            return false;
                        }
                        out += ")";
                        return true;
                    }
                    if (!expect(TokenKind::RParen, "')'"))
                    {
                        return false;
                    }
                    if (first.find("->") != std::string::npos || first == "()")
                    {
                        out = "(" + first + ")";
                    }
                    else
                    {
                        out = first;
                    }
                    return true;
                }

                if (!check(TokenKind::Identifier) && !check(TokenKind::KwNone))
                {
                    return fail("expected a type name");
                }
                std::string name = advance().text;
                if (name == "Void")
                {
                    name = "None";
                }
                out = name;
                if (match(TokenKind::Less))
                {
                    out += "<";
                    while (true)
                    {
                        std::string arg;
                        if (!parse_type(arg))
                        {
                            return false;
                        }
                        out += arg;
                        if (match(TokenKind::Comma))
                        {
                            out += ", ";
                            continue;
                        }
                        break;
                    }
                    if (!expect(TokenKind::Greater, "'>'"))
                    {
                        return false;
                    }
                    out += ">";
                }
                while (match(TokenKind::Dot))
                {
                    if (!check(TokenKind::Identifier))
                    {
                        return fail("expected a name");
                    }
                    out += ".";
                    out += advance().text;
                }
                return true;
            }

            ExprPtr make_expr(ExprKind kind, const Token &token)
            {
                auto expr = std::make_unique<Expr>();
                expr->kind = kind;
                expr->line = token.line;
                expr->column = token.column;
                expr->start = static_cast<std::uint32_t>(token.start);
                expr->end = static_cast<std::uint32_t>(token.end);
                return expr;
            }

            ExprPtr parse_expr()
            {
                return parse_coalesce();
            }

            ExprPtr parse_coalesce()
            {
                ExprPtr left = parse_or();
                if (!left)
                {
                    return nullptr;
                }
                if (check(TokenKind::QuestionQuestion))
                {
                    const Token &op = advance();
                    ExprPtr right = parse_coalesce();
                    if (!right)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Binary, op);
                    expr->text = "??";
                    expr->start = left->start;
                    expr->end = right->end;
                    expr->children.push_back(std::move(left));
                    expr->children.push_back(std::move(right));
                    return expr;
                }
                return left;
            }

            ExprPtr parse_or()
            {
                ExprPtr left = parse_and();
                if (!left)
                {
                    return nullptr;
                }
                while (check(TokenKind::KwOr))
                {
                    const Token &op = advance();
                    ExprPtr right = parse_and();
                    if (!right)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Binary, op);
                    expr->text = "or";
                    expr->start = left->start;
                    expr->end = right->end;
                    expr->children.push_back(std::move(left));
                    expr->children.push_back(std::move(right));
                    left = std::move(expr);
                }
                return left;
            }

            ExprPtr parse_and()
            {
                ExprPtr left = parse_not();
                if (!left)
                {
                    return nullptr;
                }
                while (check(TokenKind::KwAnd))
                {
                    const Token &op = advance();
                    ExprPtr right = parse_not();
                    if (!right)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Binary, op);
                    expr->text = "and";
                    expr->start = left->start;
                    expr->end = right->end;
                    expr->children.push_back(std::move(left));
                    expr->children.push_back(std::move(right));
                    left = std::move(expr);
                }
                return left;
            }

            ExprPtr parse_not()
            {
                if (check(TokenKind::KwNot))
                {
                    const Token &op = advance();
                    ExprPtr operand = parse_not();
                    if (!operand)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Unary, op);
                    expr->text = "not";
                    expr->start = static_cast<std::uint32_t>(op.start);
                    expr->end = operand->end;
                    expr->children.push_back(std::move(operand));
                    return expr;
                }
                return parse_comparison();
            }

            ExprPtr parse_comparison()
            {
                ExprPtr left = parse_additive();
                if (!left)
                {
                    return nullptr;
                }
                while (true)
                {
                    if (check(TokenKind::KwIs))
                    {
                        const Token &is_token = advance();
                        bool negated = match(TokenKind::KwNot);
                        if (!expect(TokenKind::KwNone, "'None'"))
                        {
                            return nullptr;
                        }
                        auto expr = make_expr(ExprKind::Binary, is_token);
                        expr->text = negated ? "is not None" : "is None";
                        expr->start = left->start;
                        expr->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        expr->children.push_back(std::move(left));
                        left = std::move(expr);
                        continue;
                    }

                    std::string op;
                    switch (peek().kind)
                    {
                    case TokenKind::EqualEqual:
                        op = "==";
                        break;
                    case TokenKind::BangEqual:
                        op = "!=";
                        break;
                    case TokenKind::Less:
                        op = "<";
                        break;
                    case TokenKind::LessEqual:
                        op = "<=";
                        break;
                    case TokenKind::Greater:
                        op = ">";
                        break;
                    case TokenKind::GreaterEqual:
                        op = ">=";
                        break;
                    default:
                        return left;
                    }
                    const Token &op_token = advance();
                    ExprPtr right = parse_additive();
                    if (!right)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Binary, op_token);
                    expr->text = op;
                    expr->start = left->start;
                    expr->end = right->end;
                    expr->children.push_back(std::move(left));
                    expr->children.push_back(std::move(right));
                    left = std::move(expr);
                }
            }

            ExprPtr parse_additive()
            {
                ExprPtr left = parse_multiplicative();
                if (!left)
                {
                    return nullptr;
                }
                while (check(TokenKind::Plus) || check(TokenKind::Minus))
                {
                    const Token &op_token = advance();
                    ExprPtr right = parse_multiplicative();
                    if (!right)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Binary, op_token);
                    expr->text = op_token.text;
                    expr->start = left->start;
                    expr->end = right->end;
                    expr->children.push_back(std::move(left));
                    expr->children.push_back(std::move(right));
                    left = std::move(expr);
                }
                return left;
            }

            ExprPtr parse_multiplicative()
            {
                ExprPtr left = parse_unary();
                if (!left)
                {
                    return nullptr;
                }
                while (check(TokenKind::Star) || check(TokenKind::Slash) ||
                       check(TokenKind::SlashSlash) || check(TokenKind::Percent))
                {
                    const Token &op_token = advance();
                    ExprPtr right = parse_unary();
                    if (!right)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Binary, op_token);
                    expr->text = op_token.text;
                    expr->start = left->start;
                    expr->end = right->end;
                    expr->children.push_back(std::move(left));
                    expr->children.push_back(std::move(right));
                    left = std::move(expr);
                }
                return left;
            }

            ExprPtr parse_unary()
            {
                if (check(TokenKind::Minus) || check(TokenKind::KwNot) ||
                    check(TokenKind::Hash))
                {
                    const Token &op = advance();
                    ExprPtr operand = parse_unary();
                    if (!operand)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Unary, op);
                    expr->text = op.kind == TokenKind::Minus
                                     ? "-"
                                     : (op.kind == TokenKind::KwNot ? "not" : "#");
                    expr->start = static_cast<std::uint32_t>(op.start);
                    expr->end = operand->end;
                    expr->children.push_back(std::move(operand));
                    return expr;
                }
                return parse_primary();
            }

            ExprPtr parse_call_arguments(ExprPtr call)
            {
                if (!check(TokenKind::RParen))
                {
                    while (true)
                    {
                        ExprPtr arg = parse_expr();
                        if (!arg)
                        {
                            return nullptr;
                        }
                        call->children.push_back(std::move(arg));
                        if (match(TokenKind::Comma))
                        {
                            if (check(TokenKind::RParen))
                            {
                                break;
                            }
                            continue;
                        }
                        break;
                    }
                }
                if (!expect(TokenKind::RParen, "')'"))
                {
                    return nullptr;
                }
                call->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                return call;
            }

            ExprPtr parse_postfix(ExprPtr base)
            {
                if (!base)
                {
                    return nullptr;
                }
                while (true)
                {
                    if (base->kind == ExprKind::Name && check(TokenKind::Colon) &&
                        check(TokenKind::Colon, 1) && check(TokenKind::Less, 2))
                    {
                        advance();
                        advance();
                        const Token &open = advance();
                        auto call = make_expr(ExprKind::Call, open);
                        call->line = base->line;
                        call->column = base->column;
                        call->start = base->start;
                        call->text = base->text;
                        do
                        {
                            std::string type;
                            if (!parse_type(type)) return nullptr;
                            call->type_arguments.push_back(std::move(type));
                        } while (match(TokenKind::Comma));
                        if (!expect(TokenKind::Greater, "'>'") || !expect(TokenKind::LParen, "'('"))
                            return nullptr;
                        base = parse_call_arguments(std::move(call));
                        if (!base) return nullptr;
                        continue;
                    }
                    if (check(TokenKind::LParen))
                    {
                        const Token &open = advance();
                        if (base->kind == ExprKind::Name)
                        {
                            auto call = make_expr(ExprKind::Call, open);
                            call->line = base->line;
                            call->column = base->column;
                            call->start = base->start;
                            call->text = base->text;
                            ExprPtr result = parse_call_arguments(std::move(call));
                            if (!result)
                            {
                                return nullptr;
                            }
                            base = std::move(result);
                        }
                        else
                        {
                            auto call = make_expr(ExprKind::Call, open);
                            call->line = base->line;
                            call->column = base->column;
                            call->start = base->start;
                            call->text.clear();
                            call->children.push_back(std::move(base));
                            ExprPtr result = parse_call_arguments(std::move(call));
                            if (!result)
                            {
                                return nullptr;
                            }
                            base = std::move(result);
                        }
                        continue;
                    }
                    if (check(TokenKind::Dot))
                    {
                        advance();
                        if (!check(TokenKind::Identifier) && !check(TokenKind::KwState))
                        {
                            fail("expected a member name after '.'");
                            return nullptr;
                        }
                        const Token &name = advance();
                        auto member = make_expr(ExprKind::Member, name);
                        member->line = base->line;
                        member->column = base->column;
                        member->start = base->start;
                        member->text = name.text;
                        member->children.push_back(std::move(base));
                        base = std::move(member);
                        continue;
                    }
                    if (check(TokenKind::LBracket))
                    {
                        const Token &open = advance();
                        ExprPtr index_expr = parse_expr();
                        if (!index_expr)
                        {
                            return nullptr;
                        }
                        if (!expect(TokenKind::RBracket, "']'"))
                        {
                            return nullptr;
                        }
                        auto index_node = make_expr(ExprKind::Index, open);
                        index_node->line = base->line;
                        index_node->column = base->column;
                        index_node->start = base->start;
                        index_node->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        index_node->children.push_back(std::move(base));
                        index_node->children.push_back(std::move(index_expr));
                        base = std::move(index_node);
                        continue;
                    }
                    if (check(TokenKind::Bang))
                    {
                        const Token &op = advance();
                        auto postfix = make_expr(ExprKind::PostfixUnary, op);
                        postfix->line = base->line;
                        postfix->column = base->column;
                        postfix->start = base->start;
                        postfix->text = "!";
                        postfix->children.push_back(std::move(base));
                        base = std::move(postfix);
                        continue;
                    }
                    if (check(TokenKind::Question))
                    {
                        const Token &op = advance();
                        auto postfix = make_expr(ExprKind::PostfixUnary, op);
                        postfix->line = base->line;
                        postfix->column = base->column;
                        postfix->start = base->start;
                        postfix->text = "?";
                        postfix->children.push_back(std::move(base));
                        base = std::move(postfix);
                        continue;
                    }
                    break;
                }
                return base;
            }

            ExprPtr parse_primary()
            {
                const Token &token = peek();
                if (token.kind == TokenKind::IntLiteral)
                {
                    advance();
                    auto expr = make_expr(ExprKind::IntLiteral, token);
                    try
                    {
                        expr->int_value = static_cast<std::int64_t>(std::stoull(token.text));
                    }
                    catch (...)
                    {
                        fail("integer literal is too large");
                        return nullptr;
                    }
                    expr->text = token.text;
                    return parse_postfix(std::move(expr));
                }
                if (token.kind == TokenKind::FloatLiteral)
                {
                    advance();
                    auto expr = make_expr(ExprKind::FloatLiteral, token);
                    char *end = nullptr;
                    expr->float_value = std::strtod(token.text.c_str(), &end);
                    expr->text = token.text;
                    return parse_postfix(std::move(expr));
                }
                if (token.kind == TokenKind::StringLiteral)
                {
                    advance();
                    auto expr = make_expr(ExprKind::StringLiteral, token);
                    expr->text = token.text;
                    return parse_postfix(std::move(expr));
                }
                if (token.kind == TokenKind::KwTrue || token.kind == TokenKind::KwFalse)
                {
                    advance();
                    auto expr = make_expr(ExprKind::BoolLiteral, token);
                    expr->bool_value = token.kind == TokenKind::KwTrue;
                    return parse_postfix(std::move(expr));
                }
                if (token.kind == TokenKind::KwNone)
                {
                    advance();
                    return parse_postfix(make_expr(ExprKind::NoneLiteral, token));
                }
                if (token.kind == TokenKind::KwSuper)
                {
                    advance();
                    auto expr = make_expr(ExprKind::Name, token);
                    expr->text = "super";
                    return parse_postfix(std::move(expr));
                }
                if (token.kind == TokenKind::KwLambda)
                {
                    advance();
                    auto expr = make_expr(ExprKind::Lambda, token);
                    if (!check(TokenKind::Colon))
                    {
                        while (!check(TokenKind::EndOfFile))
                        {
                            if (!check(TokenKind::Identifier))
                            {
                                fail("expected a lambda parameter");
                                return nullptr;
                            }
                            const Token &param = advance();
                            expr->names.push_back(param.text);
                            expr->name_starts.push_back(static_cast<std::uint32_t>(param.start));
                            if (match(TokenKind::Comma))
                            {
                                continue;
                            }
                            break;
                        }
                    }
                    if (!expect(TokenKind::Colon, "':'"))
                    {
                        return nullptr;
                    }
                    ExprPtr body = parse_expr();
                    if (!body)
                    {
                        return nullptr;
                    }
                    expr->children.push_back(std::move(body));
                    expr->end = expr->children.back()->end;
                    return parse_postfix(std::move(expr));
                }
                if (token.kind == TokenKind::Identifier || token.kind == TokenKind::KwState)
                {
                    advance();
                    auto expr = make_expr(ExprKind::Name, token);
                    expr->text = token.text;
                    return parse_postfix(std::move(expr));
                }
                if (token.kind == TokenKind::LParen)
                {
                    advance();
                    if (match(TokenKind::RParen))
                    {
                        auto tuple = make_expr(ExprKind::TupleLiteral, token);
                        tuple->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        return parse_postfix(std::move(tuple));
                    }
                    ExprPtr first = parse_expr();
                    if (!first)
                    {
                        return nullptr;
                    }
                    if (match(TokenKind::Comma))
                    {
                        auto tuple = make_expr(ExprKind::TupleLiteral, token);
                        tuple->children.push_back(std::move(first));
                        while (!check(TokenKind::RParen) && !check(TokenKind::EndOfFile))
                        {
                            ExprPtr item = parse_expr();
                            if (!item)
                            {
                                return nullptr;
                            }
                            tuple->children.push_back(std::move(item));
                            if (!match(TokenKind::Comma))
                            {
                                break;
                            }
                        }
                        if (!expect(TokenKind::RParen, "')'"))
                        {
                            return nullptr;
                        }
                        tuple->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        return parse_postfix(std::move(tuple));
                    }
                    if (!expect(TokenKind::RParen, "')'"))
                    {
                        return nullptr;
                    }
                    auto group = make_expr(ExprKind::Group, token);
                    group->start = static_cast<std::uint32_t>(token.start);
                    group->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    group->children.push_back(std::move(first));
                    return parse_postfix(std::move(group));
                }
                if (token.kind == TokenKind::LBracket)
                {
                    advance();
                    auto array = make_expr(ExprKind::ArrayLiteral, token);
                    if (!check(TokenKind::RBracket))
                    {
                        while (true)
                        {
                            ExprPtr item = parse_expr();
                            if (!item)
                            {
                                return nullptr;
                            }
                            array->children.push_back(std::move(item));
                            if (match(TokenKind::Comma))
                            {
                                if (check(TokenKind::RBracket))
                                {
                                    break;
                                }
                                continue;
                            }
                            break;
                        }
                    }
                    if (!expect(TokenKind::RBracket, "']'"))
                    {
                        return nullptr;
                    }
                    array->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return parse_postfix(std::move(array));
                }
                if (token.kind == TokenKind::KwWait)
                {
                    fail("expected an expression but found 'wait'", "invalid-wait",
                         "`wait` is a statement. Put it on its own line.");
                }
                else
                {
                    fail(std::string("expected an expression but found " +
                                     std::string(token_kind_name(token.kind))));
                }
                return nullptr;
            }

            std::vector<AttrUse> lead_attributes;

            bool parse_attr_use(AttrUse &use)
            {
                if (!expect(TokenKind::At, "'@'"))
                {
                    return false;
                }
                if (!check(TokenKind::Identifier))
                {
                    return fail("expected an attribute name");
                }
                const Token name = advance();
                use.name = name.text;
                use.line = name.line;
                use.column = name.column;
                use.start = static_cast<std::uint32_t>(name.start);
                while (match(TokenKind::Dot))
                {
                    if (!check(TokenKind::Identifier))
                    {
                        return fail("expected an attribute name");
                    }
                    const Token part = advance();
                    use.name.push_back('.');
                    use.name += part.text;
                    use.end = static_cast<std::uint32_t>(part.end);
                }
                if (!expect(TokenKind::LParen, "'('"))
                {
                    return false;
                }
                if (!check(TokenKind::RParen))
                {
                    bool saw_named = false;
                    while (true)
                    {
                        AttrArg arg;
                        if (check(TokenKind::Identifier) && check(TokenKind::Colon, 1))
                        {
                            arg.name = advance().text;
                            advance();
                            saw_named = true;
                        }
                        else if (saw_named)
                        {
                            return fail("positional argument follows a named argument");
                        }
                        arg.expr = parse_expr();
                        if (!arg.expr)
                        {
                            return false;
                        }
                        use.args.push_back(std::move(arg));
                        if (!match(TokenKind::Comma))
                        {
                            break;
                        }
                        if (check(TokenKind::RParen))
                        {
                            break;
                        }
                    }
                }
                if (!expect(TokenKind::RParen, "')'"))
                {
                    return false;
                }
                use.end = static_cast<std::uint32_t>(tokens[index - 1].end);
                return true;
            }

            bool parse_attr_list(std::vector<AttrUse> &out)
            {
                skip_layout();
                while (check(TokenKind::At))
                {
                    AttrUse use;
                    if (!parse_attr_use(use))
                    {
                        return false;
                    }
                    if (check(TokenKind::Newline))
                    {
                        advance();
                    }
                    out.push_back(std::move(use));
                    skip_layout();
                }
                return true;
            }

            void give(Stmt &stmt)
            {
                if (lead_attributes.empty())
                {
                    return;
                }
                stmt.attributes.insert(stmt.attributes.end(),
                                       std::make_move_iterator(lead_attributes.begin()),
                                       std::make_move_iterator(lead_attributes.end()));
                lead_attributes.clear();
            }

            bool parse_params(std::vector<Param> &params)
            {
                if (!expect(TokenKind::LParen, "'('"))
                {
                    return false;
                }
                if (!check(TokenKind::RParen))
                {
                    bool legacy = check(TokenKind::Identifier) && check(TokenKind::Colon, 1);
                    while (true)
                    {
                        Param param;
                        if (!parse_attr_list(param.attributes))
                        {
                            return false;
                        }
                        if (legacy)
                        {
                            if (!check(TokenKind::Identifier))
                            {
                                return fail("expected a parameter name");
                            }
                            const Token &name = advance();
                            param.name = name.text;
                            param.name_start = static_cast<std::uint32_t>(name.start);
                            param.line = name.line;
                            param.column = name.column;
                            if (!expect(TokenKind::Colon, "':'"))
                            {
                                return false;
                            }
                            if (!parse_type(param.type_name, param.type_span))
                            {
                                return false;
                            }
                        }
                        else
                        {
                            if (!parse_type(param.type_name, param.type_span))
                            {
                                return false;
                            }
                            if (!check(TokenKind::Identifier))
                            {
                                return fail("expected a parameter name");
                            }
                            const Token &name = advance();
                            param.name = name.text;
                            param.name_start = static_cast<std::uint32_t>(name.start);
                            param.line = name.line;
                            param.column = name.column;
                        }
                        if (match(TokenKind::Assign))
                        {
                            param.default_value = parse_expr();
                            if (!param.default_value)
                            {
                                return false;
                            }
                        }
                        params.push_back(std::move(param));
                        if (match(TokenKind::Comma))
                        {
                            if (check(TokenKind::RParen))
                            {
                                break;
                            }
                            continue;
                        }
                        break;
                    }
                }
                if (!expect(TokenKind::RParen, "')'"))
                {
                    return false;
                }
                return true;
            }

            bool parse_body_until_end(std::vector<StmtPtr> &body)
            {
                skip_layout();
                while (!at_block_end())
                {
                    const std::size_t before = index;
                    StmtPtr stmt = parse_statement();
                    if (!stmt)
                    {
                        recover_statement(before);
                        if (index == before)
                        {
                            break;
                        }
                        skip_layout();
                        continue;
                    }
                    body.push_back(std::move(stmt));
                    skip_layout();
                }
                return true;
            }

            bool end_block(Stmt &stmt)
            {
                if (expect(TokenKind::KwEnd, "'end'"))
                {
                    stmt.end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return true;
                }
                if (!keep_incomplete || !check(TokenKind::EndOfFile))
                {
                    return false;
                }
                capture_error();
                stmt.end = static_cast<std::uint32_t>(peek().start);
                return true;
            }

            // The header of if/while/for failed. Keep parsing the body so later
            // statements still report their own errors, then consume this block's end.
            void abandon_open_block()
            {
                capture_error();
                sync_line();
                while (!check(TokenKind::EndOfFile))
                {
                    if (check(TokenKind::KwElif) || check(TokenKind::KwElse))
                    {
                        advance();
                        sync_line();
                    }
                    std::vector<StmtPtr> discarded;
                    parse_body_until_end(discarded);
                    if (check(TokenKind::KwElif) || check(TokenKind::KwElse))
                    {
                        continue;
                    }
                    break;
                }
                if (check(TokenKind::KwEnd))
                {
                    advance();
                }
                if (check(TokenKind::Newline))
                {
                    advance();
                }
            }

            bool parse_legacy_block(std::vector<StmtPtr> &body)
            {
                if (!expect(TokenKind::Colon, "':'"))
                {
                    return false;
                }
                if (!expect(TokenKind::Newline, "end of line"))
                {
                    return false;
                }
                if (!check(TokenKind::Indent))
                {
                    return fail("expected an indented block");
                }
                advance();
                while (!check(TokenKind::Dedent) && !check(TokenKind::EndOfFile))
                {
                    if (check(TokenKind::Newline))
                    {
                        advance();
                        continue;
                    }
                    const std::size_t before = index;
                    StmtPtr stmt = parse_statement();
                    if (!stmt)
                    {
                        recover_statement(before);
                        if (index == before)
                        {
                            break;
                        }
                        continue;
                    }
                    body.push_back(std::move(stmt));
                }
                if (!expect(TokenKind::Dedent, "end of block"))
                {
                    return false;
                }
                return true;
            }

            StmtPtr parse_if_legacy(const Token &if_token)
            {
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::If;
                stmt->line = if_token.line;
                stmt->column = if_token.column;
                stmt->start = static_cast<std::uint32_t>(if_token.start);
                stmt->expr = parse_expr();
                if (!stmt->expr)
                {
                    return nullptr;
                }
                if (!parse_legacy_block(stmt->body))
                {
                    return nullptr;
                }
                stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);

                if (check(TokenKind::KwElif))
                {
                    const Token &elif_token = advance();
                    StmtPtr nested = parse_if_legacy(elif_token);
                    if (!nested)
                    {
                        return nullptr;
                    }
                    stmt->end = nested->end;
                    stmt->else_body.push_back(std::move(nested));
                    return stmt;
                }
                if (check(TokenKind::KwElse))
                {
                    advance();
                    if (!parse_legacy_block(stmt->else_body))
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                }
                return stmt;
            }

            bool expect_then_or_newline()
            {
                if (match(TokenKind::KwThen))
                {
                    return true;
                }
                if (check(TokenKind::Newline))
                {
                    return true;
                }
                return fail("expected 'then' or end of line");
            }

            StmtPtr parse_if_new(const Token &if_token)
            {
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::If;
                stmt->line = if_token.line;
                stmt->column = if_token.column;
                stmt->start = static_cast<std::uint32_t>(if_token.start);
                stmt->expr = parse_expr();
                if (!stmt->expr)
                {
                    abandon_open_block();
                    return nullptr;
                }
                if (!expect_then_or_newline())
                {
                    abandon_open_block();
                    return nullptr;
                }
                parse_body_until_end(stmt->body);

                Stmt *tail = stmt.get();
                while (match(TokenKind::KwElif))
                {
                    const Token &elif_token = tokens[index - 1];
                    auto nested = std::make_unique<Stmt>();
                    nested->kind = StmtKind::If;
                    nested->line = elif_token.line;
                    nested->column = elif_token.column;
                    nested->start = static_cast<std::uint32_t>(elif_token.start);
                    nested->expr = parse_expr();
                    if (!nested->expr)
                    {
                        abandon_open_block();
                        return nullptr;
                    }
                    if (!expect_then_or_newline())
                    {
                        abandon_open_block();
                        return nullptr;
                    }
                    parse_body_until_end(nested->body);
                    tail->else_body.push_back(std::move(nested));
                    tail = tail->else_body.back().get();
                }
                if (match(TokenKind::KwElse))
                {
                    if (!expect_newline())
                    {
                        abandon_open_block();
                        return nullptr;
                    }
                    parse_body_until_end(tail->else_body);
                }
                if (!end_block(*stmt))
                {
                    return nullptr;
                }
                if (check(TokenKind::Newline))
                {
                    advance();
                }
                return stmt;
            }

            StmtPtr parse_if(const Token &if_token)
            {
                // Legacy form: if cond: <indented block>
                const std::size_t save = index;
                const std::string saved_message = message;
                const std::string saved_code = code;
                ExprPtr condition = parse_expr();
                if (!condition)
                {
                    abandon_open_block();
                    return nullptr;
                }
                const bool legacy = check(TokenKind::Colon);
                index = save;
                message = saved_message;
                code = saved_code;
                if (legacy)
                {
                    return parse_if_legacy(if_token);
                }
                return parse_if_new(if_token);
            }

            StmtPtr parse_while(const Token &while_token)
            {
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::While;
                stmt->line = while_token.line;
                stmt->column = while_token.column;
                stmt->start = static_cast<std::uint32_t>(while_token.start);
                stmt->expr = parse_expr();
                if (!stmt->expr)
                {
                    abandon_open_block();
                    return nullptr;
                }
                if (check(TokenKind::Colon))
                {
                    if (!parse_legacy_block(stmt->body))
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }
                if (!match(TokenKind::KwDo))
                {
                    if (!check(TokenKind::Newline))
                    {
                        fail("expected 'do' or end of line");
                        abandon_open_block();
                        return nullptr;
                    }
                }
                parse_body_until_end(stmt->body);
                if (!end_block(*stmt))
                {
                    return nullptr;
                }
                if (check(TokenKind::Newline))
                {
                    advance();
                }
                return stmt;
            }

            StmtPtr parse_for(const Token &for_token)
            {
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::For;
                stmt->line = for_token.line;
                stmt->column = for_token.column;
                stmt->start = static_cast<std::uint32_t>(for_token.start);
                while (true)
                {
                    if (!check(TokenKind::Identifier))
                    {
                        fail("expected a loop variable name");
                        abandon_open_block();
                        return nullptr;
                    }
                    stmt->name_starts.push_back(static_cast<std::uint32_t>(peek().start));
                    stmt->names.push_back(advance().text);
                    if (!match(TokenKind::Comma))
                    {
                        break;
                    }
                }
                if (!expect(TokenKind::KwIn, "'in'"))
                {
                    abandon_open_block();
                    return nullptr;
                }
                stmt->expr = parse_expr();
                if (!stmt->expr)
                {
                    abandon_open_block();
                    return nullptr;
                }
                if (!match(TokenKind::KwDo) && !check(TokenKind::Newline))
                {
                    fail("expected 'do' or end of line");
                    abandon_open_block();
                    return nullptr;
                }
                parse_body_until_end(stmt->body);
                if (!end_block(*stmt))
                {
                    return nullptr;
                }
                if (check(TokenKind::Newline))
                {
                    advance();
                }
                return stmt;
            }

            StmtPtr parse_local_or_assignment()
            {
                std::size_t save = index;
                std::string saved_message = message;
                std::uint32_t saved_line = error_line;
                std::uint32_t saved_column = error_column;
                std::uint32_t saved_start = error_start;
                std::uint32_t saved_end = error_end;

                // Canonical typed local: Type name = expression
                std::string type;
                TypeSpan type_span;
                if (parse_type(type, type_span) && check(TokenKind::Identifier) &&
                    check(TokenKind::Assign, 1))
                {
                    const Token &name = advance();
                    advance(); // '='
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::Assign;
                    stmt->line = name.line;
                    stmt->column = name.column;
                    stmt->start = static_cast<std::uint32_t>(name.start);
                    stmt->name = name.text;
                    stmt->name_start = static_cast<std::uint32_t>(name.start);
                    stmt->type_name = type;
                    stmt->type_span = type_span;
                    stmt->has_type = true;
                    stmt->expr = parse_expr();
                    if (!stmt->expr)
                    {
                        return nullptr;
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }

                index = save;
                message = saved_message;
                error_line = saved_line;
                error_column = saved_column;
                error_start = saved_start;
                error_end = saved_end;

                // Destructuring: a, b = expression
                if (check(TokenKind::Identifier))
                {
                    std::vector<std::string> names;
                    std::vector<std::uint32_t> starts;
                    while (check(TokenKind::Identifier))
                    {
                        starts.push_back(static_cast<std::uint32_t>(peek().start));
                        names.push_back(advance().text);
                        if (!match(TokenKind::Comma))
                        {
                            break;
                        }
                    }
                    if (names.size() >= 2 && match(TokenKind::Assign))
                    {
                        auto stmt = std::make_unique<Stmt>();
                        stmt->kind = StmtKind::Assign;
                        stmt->line = peek().line;
                        stmt->column = peek().column;
                        stmt->start = static_cast<std::uint32_t>(peek().start);
                        stmt->name = names.front();
                        stmt->name_start = starts.front();
                        stmt->name_starts = std::move(starts);
                        stmt->names = std::move(names);
                        stmt->expr = parse_expr();
                        if (!stmt->expr)
                        {
                            return nullptr;
                        }
                        if (!expect_newline())
                        {
                            return nullptr;
                        }
                        stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        return stmt;
                    }
                    index = save;
                    message = saved_message;
                    error_line = saved_line;
                    error_column = saved_column;
                    error_start = saved_start;
                    error_end = saved_end;
                }

                // Legacy typed local: name: Type = expression
                if (check(TokenKind::Identifier) && check(TokenKind::Colon, 1))
                {
                    const Token &name = advance();
                    advance(); // ':'
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::Assign;
                    stmt->line = name.line;
                    stmt->column = name.column;
                    stmt->start = static_cast<std::uint32_t>(name.start);
                    stmt->name = name.text;
                    stmt->name_start = static_cast<std::uint32_t>(name.start);
                    stmt->has_type = true;
                    if (!parse_type(stmt->type_name, stmt->type_span))
                    {
                        return nullptr;
                    }
                    if (!expect(TokenKind::Assign, "'='"))
                    {
                        return nullptr;
                    }
                    stmt->expr = parse_expr();
                    if (!stmt->expr)
                    {
                        return nullptr;
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }

                // Assignment: name = expression
                if (check(TokenKind::Identifier) && check(TokenKind::Assign, 1))
                {
                    const Token &name = advance();
                    advance(); // '='
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::Assign;
                    stmt->line = name.line;
                    stmt->column = name.column;
                    stmt->start = static_cast<std::uint32_t>(name.start);
                    stmt->name = name.text;
                    stmt->name_start = static_cast<std::uint32_t>(name.start);
                    stmt->expr = parse_expr();
                    if (!stmt->expr)
                    {
                        return nullptr;
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }

                // Expression statement, or an index assignment `a[i] = value`.
                ExprPtr expr = parse_expr();
                if (!expr)
                {
                    return nullptr;
                }
                if ((expr->kind == ExprKind::Index || expr->kind == ExprKind::Member) &&
                    match(TokenKind::Assign))
                {
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::Assign;
                    stmt->line = expr->line;
                    stmt->column = expr->column;
                    stmt->start = expr->start;
                    stmt->target = std::move(expr);
                    stmt->expr = parse_expr();
                    if (!stmt->expr)
                    {
                        return nullptr;
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }
                if (!expect_newline())
                {
                    return nullptr;
                }
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::ExprStmt;
                stmt->line = expr->line;
                stmt->column = expr->column;
                stmt->start = expr->start;
                stmt->end = expr->end;
                stmt->expr = std::move(expr);
                return stmt;
            }

            bool match_header() const
            {
                if (!check(TokenKind::Identifier) || peek().text != "match") return false;
                std::size_t end = 1;
                while (peek(end).kind != TokenKind::Newline &&
                       peek(end).kind != TokenKind::EndOfFile) ++end;
                return peek(end - 1).kind == TokenKind::Colon;
            }

            StmtPtr parse_match(const Token &token)
            {
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::Match;
                stmt->line = token.line;
                stmt->column = token.column;
                stmt->start = static_cast<std::uint32_t>(token.start);
                stmt->expr = parse_expr();
                if (!stmt->expr || !expect(TokenKind::Colon, "':'") || !expect_newline())
                    return nullptr;
                skip_layout();
                while (check(TokenKind::Identifier) && peek().text == "case")
                {
                    const Token &head = advance();
                    auto arm = std::make_unique<Stmt>();
                    arm->kind = StmtKind::MatchArm;
                    arm->line = head.line;
                    arm->column = head.column;
                    arm->start = static_cast<std::uint32_t>(head.start);
                    arm->expr = parse_expr();
                    if (!arm->expr || !parse_legacy_block(arm->body)) return nullptr;
                    arm->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    stmt->body.push_back(std::move(arm));
                    skip_layout();
                }
                if (stmt->body.empty())
                {
                    fail("match requires at least one case");
                    return nullptr;
                }
                if (!end_block(*stmt)) return nullptr;
                (void)match(TokenKind::Newline);
                return stmt;
            }

            StmtPtr parse_statement()
            {
                skip_layout();
                const Token &token = peek();
                if (match_header())
                {
                    advance();
                    return parse_match(token);
                }
                if (token.kind == TokenKind::KwIf)
                {
                    advance();
                    return parse_if(token);
                }
                if (token.kind == TokenKind::KwWhile)
                {
                    advance();
                    return parse_while(token);
                }
                if (token.kind == TokenKind::KwFor)
                {
                    advance();
                    return parse_for(token);
                }
                if (token.kind == TokenKind::KwWait)
                {
                    advance();
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::Wait;
                    stmt->line = token.line;
                    stmt->column = token.column;
                    stmt->start = static_cast<std::uint32_t>(token.start);
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }
                if (token.kind == TokenKind::KwAssert)
                {
                    advance();
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::Assert;
                    stmt->line = token.line;
                    stmt->column = token.column;
                    stmt->start = static_cast<std::uint32_t>(token.start);
                    stmt->expr = parse_expr();
                    if (!stmt->expr)
                    {
                        return nullptr;
                    }
                    if (match(TokenKind::Comma))
                    {
                        if (!check(TokenKind::StringLiteral))
                        {
                            fail("assert message must be a string");
                            return nullptr;
                        }
                        stmt->name = advance().text;
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }
                if (token.kind == TokenKind::KwBreak || token.kind == TokenKind::KwContinue ||
                    token.kind == TokenKind::KwPass)
                {
                    advance();
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = token.kind == TokenKind::KwBreak
                                     ? StmtKind::Break
                                     : (token.kind == TokenKind::KwContinue ? StmtKind::Continue
                                                                            : StmtKind::Pass);
                    stmt->line = token.line;
                    stmt->column = token.column;
                    stmt->start = static_cast<std::uint32_t>(token.start);
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }
                if (token.kind == TokenKind::KwReturn)
                {
                    advance();
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::Return;
                    stmt->line = token.line;
                    stmt->column = token.column;
                    stmt->start = static_cast<std::uint32_t>(token.start);
                    if (!check(TokenKind::Newline) && !check(TokenKind::KwEnd) &&
                        !check(TokenKind::EndOfFile) && !check(TokenKind::KwElif) &&
                        !check(TokenKind::KwElse))
                    {
                        stmt->expr = parse_expr();
                        if (!stmt->expr)
                        {
                            return nullptr;
                        }
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }
                if (token.kind == TokenKind::Identifier || token.kind == TokenKind::KwNone ||
                    token.kind == TokenKind::LParen)
                {
                    return parse_local_or_assignment();
                }
                if (token.kind == TokenKind::LBracket ||
                    token.kind == TokenKind::IntLiteral ||
                    token.kind == TokenKind::FloatLiteral ||
                    token.kind == TokenKind::StringLiteral ||
                    token.kind == TokenKind::KwTrue || token.kind == TokenKind::KwFalse ||
                    token.kind == TokenKind::KwSuper ||
                    token.kind == TokenKind::KwLambda ||
                    token.kind == TokenKind::Minus || token.kind == TokenKind::KwNot ||
                    token.kind == TokenKind::Hash)
                {
                    ExprPtr expr = parse_expr();
                    if (!expr)
                    {
                        return nullptr;
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::ExprStmt;
                    stmt->line = expr->line;
                    stmt->column = expr->column;
                    stmt->start = expr->start;
                    stmt->end = expr->end;
                    stmt->expr = std::move(expr);
                    return stmt;
                }
                fail(std::string("expected a statement but found " +
                                 std::string(token_kind_name(token.kind))));
                return nullptr;
            }

            StmtPtr parse_legacy_function(bool exported, bool is_extern,
                                          const Token &start_token)
            {
                if (!expect(TokenKind::KwDef, "'def'"))
                {
                    return nullptr;
                }
                if (!check(TokenKind::Identifier))
                {
                    fail("expected a function name");
                    return nullptr;
                }
                const Token &name = advance();
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = is_extern ? StmtKind::ExternDef : StmtKind::FunctionDef;
                stmt->line = start_token.line;
                stmt->column = start_token.column;
                stmt->start = static_cast<std::uint32_t>(start_token.start);
                stmt->name = name.text;
                stmt->name_start = static_cast<std::uint32_t>(name.start);
                stmt->exported = exported;
                stmt->is_extern = is_extern;
                if (!parse_type_parameters(stmt->type_parameters) || !parse_params(stmt->params))
                {
                    return nullptr;
                }
                if (!expect(TokenKind::Arrow, "'->'"))
                {
                    return nullptr;
                }
                stmt->has_type = true;
                if (!parse_type(stmt->type_name, stmt->type_span))
                {
                    return nullptr;
                }
                if (is_extern)
                {
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    return stmt;
                }
                if (!parse_legacy_block(stmt->body))
                {
                    return nullptr;
                }
                stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                return stmt;
            }

            StmtPtr parse_new_declaration(bool exported, bool is_extern, bool is_const,
                                          const Token &start_token)
            {
                std::string type;
                TypeSpan type_span;
                if (!parse_type(type, type_span))
                {
                    return nullptr;
                }
                if (!check(TokenKind::Identifier))
                {
                    fail("expected a declaration name");
                    return nullptr;
                }
                const Token &name = advance();
                auto stmt = std::make_unique<Stmt>();
                stmt->line = start_token.line;
                stmt->column = start_token.column;
                stmt->start = static_cast<std::uint32_t>(start_token.start);
                stmt->name = name.text;
                stmt->name_start = static_cast<std::uint32_t>(name.start);
                stmt->type_name = type;
                stmt->type_span = type_span;
                stmt->has_type = true;
                stmt->exported = exported;
                stmt->is_extern = is_extern;
                stmt->is_const = is_const;

                if (!parse_type_parameters(stmt->type_parameters)) return nullptr;
                if (!stmt->type_parameters.empty() && !check(TokenKind::LParen))
                {
                    fail("type parameters require a function declaration");
                    return nullptr;
                }
                if (check(TokenKind::LParen))
                {
                    stmt->kind = is_extern ? StmtKind::ExternDef : StmtKind::FunctionDef;
                    if (!parse_params(stmt->params))
                    {
                        return nullptr;
                    }
                    if (is_extern)
                    {
                        if (!expect_newline())
                        {
                            return nullptr;
                        }
                        stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        return stmt;
                    }
                    if (!expect_newline())
                    {
                        return nullptr;
                    }
                    if (!parse_body_until_end(stmt->body))
                    {
                        return nullptr;
                    }
                    if (!end_block(*stmt))
                    {
                        return nullptr;
                    }
                    if (check(TokenKind::Newline))
                    {
                        advance();
                    }
                    return stmt;
                }

                if (is_extern)
                {
                    fail("expected '(' after an extern declaration");
                    return nullptr;
                }
                stmt->kind = StmtKind::State;
                if (match(TokenKind::Assign))
                {
                    stmt->expr = parse_expr();
                    if (!stmt->expr)
                    {
                        return nullptr;
                    }
                }
                if (!expect_newline())
                {
                    return nullptr;
                }
                stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                return stmt;
            }

            StmtPtr parse_class(const Token &start_token, bool exported)
            {
                if (!check(TokenKind::Identifier))
                {
                    fail("expected a class name");
                    return nullptr;
                }
                const Token &name = advance();
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::ClassDef;
                stmt->line = start_token.line;
                stmt->column = start_token.column;
                stmt->start = static_cast<std::uint32_t>(start_token.start);
                stmt->name = name.text;
                stmt->name_start = static_cast<std::uint32_t>(name.start);
                stmt->exported = exported;
                if (match(TokenKind::LParen))
                {
                    if (!check(TokenKind::Identifier))
                    {
                        fail("expected a base class name");
                        return nullptr;
                    }
                    const Token &base = advance();
                    stmt->type_name = base.text;
                    stmt->type_span = {static_cast<std::uint32_t>(base.start),
                                       static_cast<std::uint32_t>(base.end)};
                    if (!expect(TokenKind::RParen, "')'"))
                    {
                        return nullptr;
                    }
                }
                if (!expect_newline())
                {
                    return nullptr;
                }
                skip_layout();
                while (!check(TokenKind::KwEnd) && !check(TokenKind::EndOfFile))
                {
                    const std::size_t before = index;
                    bool opened_method = false;
                    const bool parsed = [&]() -> bool {
                        std::vector<AttrUse> member_attributes;
                        if (!parse_attr_list(member_attributes))
                        {
                            return false;
                        }
                        std::string type_name;
                        TypeSpan type_span;
                        if (!parse_type(type_name, type_span))
                        {
                            return false;
                        }
                        if (!check(TokenKind::Identifier))
                        {
                            fail("expected a field or method name");
                            return false;
                        }
                        const Token &member = advance();
                        if (check(TokenKind::LParen))
                        {
                            opened_method = true;
                            auto method = std::make_unique<Stmt>();
                            method->kind = StmtKind::FunctionDef;
                            method->line = member.line;
                            method->column = member.column;
                            method->start = static_cast<std::uint32_t>(member.start);
                            method->name = member.text;
                            method->name_start = static_cast<std::uint32_t>(member.start);
                            method->type_name = type_name;
                            method->type_span = type_span;
                            method->has_type = true;
                            method->attributes = std::move(member_attributes);
                            if (!parse_params(method->params))
                            {
                                return false;
                            }
                            if (!expect_newline())
                            {
                                return false;
                            }
                            parse_body_until_end(method->body);
                            if (!end_block(*method))
                            {
                                return false;
                            }
                            stmt->body.push_back(std::move(method));
                        }
                        else
                        {
                            auto field = std::make_unique<Stmt>();
                            field->kind = StmtKind::State;
                            field->line = member.line;
                            field->column = member.column;
                            field->start = static_cast<std::uint32_t>(member.start);
                            field->name = member.text;
                            field->name_start = static_cast<std::uint32_t>(member.start);
                            field->type_name = type_name;
                            field->type_span = type_span;
                            field->has_type = true;
                            field->attributes = std::move(member_attributes);
                            if (!check(TokenKind::Assign))
                            {
                                std::string literal = "0";
                                if (type_name == "Float")
                                {
                                    literal = "0.0";
                                }
                                else if (type_name == "Bool")
                                {
                                    literal = "False";
                                }
                                else if (type_name == "String")
                                {
                                    literal = "\"\"";
                                }
                                else if (type_name.find('?') != std::string::npos)
                                {
                                    literal = "None";
                                }
                                const Token &token = peek();
                                fail(std::string("expected '=' but found ") +
                                         token_kind_name(token.kind),
                                     "missing-field-default",
                                     "A field needs a constant default.", " = " + literal,
                                     static_cast<std::uint32_t>(token.start),
                                     static_cast<std::uint32_t>(token.start));
                                return false;
                            }
                            advance();
                            field->expr = parse_expr();
                            if (!field->expr)
                            {
                                return false;
                            }
                            if (!expect_newline())
                            {
                                return false;
                            }
                            field->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                            stmt->body.push_back(std::move(field));
                        }
                        return true;
                    }();
                    if (!parsed)
                    {
                        if (opened_method)
                        {
                            capture_error();
                            sync_line();
                            std::vector<StmtPtr> discarded;
                            parse_body_until_end(discarded);
                            if (check(TokenKind::KwEnd))
                            {
                                advance();
                            }
                            if (check(TokenKind::Newline))
                            {
                                advance();
                            }
                        }
                        else
                        {
                            recover_statement(before);
                        }
                        if (index == before)
                        {
                            break;
                        }
                    }
                    skip_layout();
                }
                if (!end_block(*stmt))
                {
                    return nullptr;
                }
                if (check(TokenKind::Newline))
                {
                    advance();
                }
                return stmt;
            }

            StmtPtr parse_struct(const Token &start_token, bool exported)
            {
                if (!check(TokenKind::Identifier))
                {
                    fail("expected a struct name");
                    return nullptr;
                }
                const Token &name = advance();
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::StructDef;
                stmt->line = start_token.line;
                stmt->column = start_token.column;
                stmt->start = static_cast<std::uint32_t>(start_token.start);
                stmt->name = name.text;
                stmt->name_start = static_cast<std::uint32_t>(name.start);
                stmt->exported = exported;
                if (!parse_type_parameters(stmt->type_parameters) || !expect_newline())
                {
                    return nullptr;
                }
                skip_layout();
                while (!check(TokenKind::KwEnd) && !check(TokenKind::EndOfFile))
                {
                    const std::size_t before = index;
                    Param field;
                    bool parsed = true;
                    if (!parse_attr_list(field.attributes) ||
                        !parse_type(field.type_name, field.type_span))
                    {
                        parsed = false;
                    }
                    else if (!check(TokenKind::Identifier))
                    {
                        fail("expected a field name");
                        parsed = false;
                    }
                    else
                    {
                        const Token &field_name = advance();
                        field.name = field_name.text;
                        field.name_start = static_cast<std::uint32_t>(field_name.start);
                        field.line = field_name.line;
                        field.column = field_name.column;
                        stmt->params.push_back(std::move(field));
                        if (!expect_newline())
                        {
                            parsed = false;
                        }
                    }
                    if (!parsed)
                    {
                        recover_statement(before);
                        if (index == before)
                        {
                            break;
                        }
                    }
                    skip_layout();
                }
                if (!end_block(*stmt))
                {
                    return nullptr;
                }
                if (check(TokenKind::Newline))
                {
                    advance();
                }
                return stmt;
            }

            StmtPtr parse_enum(const Token &start_token, bool exported)
            {
                if (!check(TokenKind::Identifier))
                {
                    fail("expected an enum name");
                    return nullptr;
                }
                const Token &name = advance();
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::EnumDef;
                stmt->line = start_token.line;
                stmt->column = start_token.column;
                stmt->start = static_cast<std::uint32_t>(start_token.start);
                stmt->name = name.text;
                stmt->name_start = static_cast<std::uint32_t>(name.start);
                stmt->exported = exported;
                if (!expect_newline())
                {
                    return nullptr;
                }
                skip_layout();
                while (!check(TokenKind::KwEnd) && !check(TokenKind::EndOfFile))
                {
                    const std::size_t before = index;
                    std::vector<AttrUse> member_attributes;
                    bool parsed = true;
                    if (!parse_attr_list(member_attributes))
                    {
                        parsed = false;
                    }
                    else if (!check(TokenKind::Identifier))
                    {
                        fail("expected an enum member name");
                        parsed = false;
                    }
                    else
                    {
                        stmt->name_starts.push_back(static_cast<std::uint32_t>(peek().start));
                        stmt->names.push_back(advance().text);
                        stmt->member_attributes.push_back(std::move(member_attributes));
                        auto &payload = stmt->enum_payloads.emplace_back();
                        if (match(TokenKind::LParen))
                        {
                            payload.line = peek().line;
                            payload.column = peek().column;
                            parsed = parse_type(payload.type_name, payload.type_span) &&
                                     expect(TokenKind::RParen, "')'");
                        }
                        (void)match(TokenKind::Comma);
                        if (parsed && !expect_newline())
                        {
                            parsed = false;
                        }
                    }
                    if (!parsed)
                    {
                        recover_statement(before);
                        if (index == before)
                        {
                            break;
                        }
                    }
                    skip_layout();
                }
                if (!end_block(*stmt))
                {
                    return nullptr;
                }
                if (check(TokenKind::Newline))
                {
                    advance();
                }
                return stmt;
            }

            StmtPtr parse_handle(const Token &start_token, bool exported)
            {
                if (!expect(TokenKind::KwHandle, "'handle'"))
                {
                    return nullptr;
                }
                if (!check(TokenKind::Identifier))
                {
                    fail("expected a handle type name");
                    return nullptr;
                }
                const Token &name = advance();
                auto stmt = std::make_unique<Stmt>();
                stmt->kind = StmtKind::HandleDef;
                stmt->line = start_token.line;
                stmt->column = start_token.column;
                stmt->start = static_cast<std::uint32_t>(start_token.start);
                stmt->name = name.text;
                stmt->name_start = static_cast<std::uint32_t>(name.start);
                stmt->exported = exported;
                if (!expect_newline())
                {
                    return nullptr;
                }
                stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                return stmt;
            }

            bool parse_module(AstModule &module)
            {
                skip_layout();
                while (!check(TokenKind::EndOfFile))
                {
                    if (!parse_attr_list(lead_attributes))
                    {
                        { capture_error(); synchronize(); continue; }
                    }
                    if (check(TokenKind::EndOfFile))
                    {
                        if (!lead_attributes.empty())
                        {
                            return fail("attribute is not attached to a declaration");
                        }
                        break;
                    }
                    const Token &token = peek();
                    if (token.kind == TokenKind::KwAttribute ||
                        (token.kind == TokenKind::KwExport && check(TokenKind::KwAttribute, 1)))
                    {
                        bool exported = token.kind == TokenKind::KwExport;
                        if (exported)
                        {
                            advance();
                        }
                        if (!lead_attributes.empty())
                        {
                            return fail("an attribute declaration cannot have attributes");
                        }
                        const Token start = peek();
                        advance();
                        if (!check(TokenKind::Identifier))
                        {
                            return fail("expected an attribute name");
                        }
                        const Token name = advance();
                        auto stmt = std::make_unique<Stmt>();
                        stmt->kind = StmtKind::AttributeDef;
                        stmt->line = start.line;
                        stmt->column = start.column;
                        stmt->start = static_cast<std::uint32_t>(start.start);
                        stmt->name = name.text;
                        stmt->name_start = static_cast<std::uint32_t>(name.start);
                        stmt->exported = exported;
                        if (!parse_params(stmt->params))
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        for (const Param &param : stmt->params)
                        {
                            if (param.default_value)
                            {
                                return fail("attribute parameters cannot have defaults");
                            }
                            if (!param.attributes.empty())
                            {
                                return fail("attribute parameters cannot have attributes");
                            }
                        }
                        if (!expect_newline())
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwImport)
                    {
                        advance();
                        if (!check(TokenKind::Identifier))
                        {
                            return fail("expected a module name");
                        }
                        const Token &name = advance();
                        auto stmt = std::make_unique<Stmt>();
                        stmt->kind = StmtKind::Import;
                        stmt->line = token.line;
                        stmt->column = token.column;
                        stmt->start = static_cast<std::uint32_t>(token.start);
                        stmt->name = name.text;
                        stmt->name_start = static_cast<std::uint32_t>(name.start);
                        if (!parse_import_alias(stmt->module_alias) || !expect_newline())
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwFrom)
                    {
                        advance();
                        if (!check(TokenKind::Identifier))
                        {
                            return fail("expected a module name");
                        }
                        const Token &module_name = advance();
                        if (!expect(TokenKind::KwImport, "'import'"))
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        if (!check(TokenKind::Identifier))
                        {
                            return fail("expected a name to import");
                        }
                        auto stmt = std::make_unique<Stmt>();
                        stmt->kind = StmtKind::Import;
                        stmt->line = token.line;
                        stmt->column = token.column;
                        stmt->start = static_cast<std::uint32_t>(token.start);
                        stmt->name = module_name.text;
                        stmt->name_start = static_cast<std::uint32_t>(module_name.start);
                        bool valid = true;
                        do
                        {
                            if (!check(TokenKind::Identifier))
                            {
                                return fail("expected a name to import");
                            }
                            stmt->name_starts.push_back(static_cast<std::uint32_t>(peek().start));
                            stmt->names.push_back(advance().text);
                            valid = parse_import_alias(stmt->import_aliases.emplace_back());
                        } while (valid && match(TokenKind::Comma));
                        if (!valid || !expect_newline())
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwState)
                    {
                        advance();
                        if (!check(TokenKind::Identifier))
                        {
                            return fail("expected a state field name");
                        }
                        const Token &name = advance();
                        auto stmt = std::make_unique<Stmt>();
                        stmt->kind = StmtKind::State;
                        stmt->line = token.line;
                        stmt->column = token.column;
                        stmt->start = static_cast<std::uint32_t>(token.start);
                        stmt->name = name.text;
                        stmt->name_start = static_cast<std::uint32_t>(name.start);
                        if (!expect(TokenKind::Colon, "':'"))
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        stmt->has_type = true;
                        if (!parse_type(stmt->type_name, stmt->type_span))
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        if (match(TokenKind::Assign))
                        {
                            stmt->expr = parse_expr();
                            if (!stmt->expr)
                            {
                                { capture_error(); synchronize(); continue; }
                            }
                        }
                        if (!expect_newline())
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwExtern)
                    {
                        advance();
                        if (check(TokenKind::KwHandle))
                        {
                            StmtPtr stmt = parse_handle(token, false);
                            if (!stmt)
                            {
                                { capture_error(); synchronize(); continue; }
                            }
                            give(*stmt);
                        module.items.push_back(std::move(stmt));
                            skip_layout();
                            continue;
                        }
                        if (check(TokenKind::KwExport))
                        {
                            return fail("'extern' functions cannot be exported");
                        }
                        StmtPtr stmt = check(TokenKind::KwDef)
                                           ? parse_legacy_function(false, true, token)
                                           : parse_new_declaration(false, true, false, token);
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwExport)
                    {
                        advance();
                        if (check(TokenKind::KwExtern))
                        {
                            if (check(TokenKind::KwHandle, 1))
                            {
                                advance();
                                StmtPtr stmt = parse_handle(token, true);
                                if (!stmt)
                                {
                                    { capture_error(); synchronize(); continue; }
                                }
                                give(*stmt);
                        module.items.push_back(std::move(stmt));
                                skip_layout();
                                continue;
                            }
                            return fail("'extern' functions cannot be exported");
                        }
                        if (check(TokenKind::KwDef))
                        {
                            StmtPtr stmt = parse_legacy_function(true, false, token);
                            if (!stmt)
                            {
                                { capture_error(); synchronize(); continue; }
                            }
                            give(*stmt);
                        module.items.push_back(std::move(stmt));
                            skip_layout();
                            continue;
                        }
                        bool is_const = match(TokenKind::KwConst);
                        StmtPtr stmt;
                        if (check(TokenKind::KwStruct))
                        {
                            const Token &struct_token = advance();
                            stmt = parse_struct(struct_token, true);
                        }
                        else if (check(TokenKind::KwClass))
                        {
                            const Token &class_token = advance();
                            stmt = parse_class(class_token, true);
                        }
                        else if (check(TokenKind::KwEnum))
                        {
                            const Token &enum_token = advance();
                            stmt = parse_enum(enum_token, true);
                        }
                        else
                        {
                            stmt = parse_new_declaration(true, false, is_const, token);
                        }
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwDef)
                    {
                        StmtPtr stmt = parse_legacy_function(false, false, token);
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwClass)
                    {
                        advance();
                        StmtPtr stmt = parse_class(token, false);
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwStruct)
                    {
                        advance();
                        StmtPtr stmt = parse_struct(token, false);
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwEnum)
                    {
                        advance();
                        StmtPtr stmt = parse_enum(token, false);
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::KwConst)
                    {
                        advance();
                        StmtPtr stmt = parse_new_declaration(false, false, true, token);
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    if (token.kind == TokenKind::Identifier || token.kind == TokenKind::KwNone ||
                        token.kind == TokenKind::LParen)
                    {
                        StmtPtr stmt = parse_new_declaration(false, false, false, token);
                        if (!stmt)
                        {
                            { capture_error(); synchronize(); continue; }
                        }
                        give(*stmt);
                        module.items.push_back(std::move(stmt));
                        skip_layout();
                        continue;
                    }
                    fail(std::string("expected a top-level declaration but found " +
                                     std::string(token_kind_name(token.kind))));
                    capture_error();
                    synchronize();
                    continue;
                }
                return errors.empty();
            }
        };
    } // namespace

    ParseResult parse(const std::vector<Token> &tokens, bool keep_incomplete)
    {
        ParseResult result;
        if (tokens.empty())
        {
            result.message = "empty token stream";
            return result;
        }
        Parser parser(tokens, keep_incomplete);
        if (!parser.parse_module(result.module) || !parser.errors.empty())
        {
            result.ok = false;
            result.diagnostics = parser.errors;
            if (!parser.message.empty())
            {
                result.message = parser.message;
                result.code = parser.code;
                result.explanation = parser.explanation;
                result.suggestion = parser.suggestion;
                result.suggestion_start = parser.suggestion_start;
                result.suggestion_end = parser.suggestion_end;
                result.line = parser.error_line;
                result.column = parser.error_column;
                result.start = parser.error_start;
                result.end = parser.error_end;
            }
            else if (!result.diagnostics.empty())
            {
                const Diagnostic &diagnostic = result.diagnostics.front();
                result.message = diagnostic.message;
                result.code = diagnostic.code;
                result.explanation = diagnostic.explanation;
                result.line = diagnostic.line;
                result.column = diagnostic.column;
                result.start = diagnostic.start;
                result.end = diagnostic.end;
                if (!diagnostic.suggestions.empty())
                {
                    result.suggestion = diagnostic.suggestions.front().replacement;
                    result.suggestion_start = diagnostic.suggestions.front().start;
                    result.suggestion_end = diagnostic.suggestions.front().end;
                }
            }
            return result;
        }
        result.ok = true;
        return result;
    }

} // namespace lucid
