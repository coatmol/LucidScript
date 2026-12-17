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
            std::size_t index = 0;
            std::string message;
            std::uint32_t error_line = 1;
            std::uint32_t error_column = 1;
            std::uint32_t error_start = 0;
            std::uint32_t error_end = 0;

            explicit Parser(const std::vector<Token> &input) : tokens(input) {}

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

            bool fail(const std::string &text)
            {
                if (message.empty())
                {
                    const Token &token = peek();
                    message = text;
                    error_line = token.line;
                    error_column = token.column;
                    error_start = static_cast<std::uint32_t>(token.start);
                    error_end = static_cast<std::uint32_t>(token.end);
                }
                return false;
            }

            bool expect(TokenKind kind, const char *what)
            {
                if (check(kind))
                {
                    advance();
                    return true;
                }
                return fail(std::string("expected ") + what + " but found " + token_kind_name(peek().kind));
            }

            bool expect_newline()
            {
                if (check(TokenKind::Newline))
                {
                    advance();
                    return true;
                }
                return fail(std::string("expected end of line but found ") + token_kind_name(peek().kind));
            }

            bool parse_type(std::string &out)
            {
                if (!check(TokenKind::Identifier) && !check(TokenKind::KwNone))
                {
                    return fail("expected a type name");
                }
                const Token &token = advance();
                if (token.text != "Int" && token.text != "Float" && token.text != "Bool" &&
                    token.text != "String" && token.text != "None")
                {
                    // Accept it here; the compiler reports unknown types with a
                    // source location.
                }
                out = token.text;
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
                return parse_or();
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
                    std::string op;
                    std::uint32_t op_start = 0;
                    std::uint32_t op_line = 0;
                    std::uint32_t op_column = 0;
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
                    op_start = static_cast<std::uint32_t>(op_token.start);
                    op_line = op_token.line;
                    op_column = op_token.column;
                    ExprPtr right = parse_additive();
                    if (!right)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Binary, op_token);
                    expr->text = op;
                    expr->start = left->start;
                    expr->end = right->end;
                    (void)op_start;
                    (void)op_line;
                    (void)op_column;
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
                if (check(TokenKind::Minus))
                {
                    const Token &op = advance();
                    ExprPtr operand = parse_unary();
                    if (!operand)
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Unary, op);
                    expr->text = "-";
                    expr->start = static_cast<std::uint32_t>(op.start);
                    expr->end = operand->end;
                    expr->children.push_back(std::move(operand));
                    return expr;
                }
                return parse_primary();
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
                    return expr;
                }
                if (token.kind == TokenKind::FloatLiteral)
                {
                    advance();
                    auto expr = make_expr(ExprKind::FloatLiteral, token);
                    char *end = nullptr;
                    expr->float_value = std::strtod(token.text.c_str(), &end);
                    expr->text = token.text;
                    return expr;
                }
                if (token.kind == TokenKind::StringLiteral)
                {
                    advance();
                    auto expr = make_expr(ExprKind::StringLiteral, token);
                    expr->text = token.text;
                    return expr;
                }
                if (token.kind == TokenKind::KwTrue || token.kind == TokenKind::KwFalse)
                {
                    advance();
                    auto expr = make_expr(ExprKind::BoolLiteral, token);
                    expr->bool_value = token.kind == TokenKind::KwTrue;
                    return expr;
                }
                if (token.kind == TokenKind::KwNone)
                {
                    advance();
                    return make_expr(ExprKind::NoneLiteral, token);
                }
                if (token.kind == TokenKind::Identifier)
                {
                    advance();
                    if (check(TokenKind::LParen))
                    {
                        advance();
                        auto expr = make_expr(ExprKind::Call, token);
                        expr->text = token.text;
                        if (!check(TokenKind::RParen))
                        {
                            while (true)
                            {
                                ExprPtr arg = parse_expr();
                                if (!arg)
                                {
                                    return nullptr;
                                }
                                expr->children.push_back(std::move(arg));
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
                        expr->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        return expr;
                    }
                    auto expr = make_expr(ExprKind::Name, token);
                    expr->text = token.text;
                    return expr;
                }
                if (token.kind == TokenKind::LParen)
                {
                    advance();
                    ExprPtr inner = parse_expr();
                    if (!inner)
                    {
                        return nullptr;
                    }
                    if (!expect(TokenKind::RParen, "')'"))
                    {
                        return nullptr;
                    }
                    auto expr = make_expr(ExprKind::Group, token);
                    expr->start = static_cast<std::uint32_t>(token.start);
                    expr->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                    expr->children.push_back(std::move(inner));
                    return expr;
                }
                fail(std::string("expected an expression but found ") + token_kind_name(token.kind));
                return nullptr;
            }

            bool parse_params(std::vector<Param> &params)
            {
                if (!expect(TokenKind::LParen, "'('"))
                {
                    return false;
                }
                if (!check(TokenKind::RParen))
                {
                    while (true)
                    {
                        if (!check(TokenKind::Identifier))
                        {
                            return fail("expected a parameter name");
                        }
                        const Token &name = advance();
                        Param param;
                        param.name = name.text;
                        param.line = name.line;
                        param.column = name.column;
                        if (!expect(TokenKind::Colon, "':'"))
                        {
                            return false;
                        }
                        if (!parse_type(param.type_name))
                        {
                            return false;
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

            bool parse_block(std::vector<StmtPtr> &body)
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
                    StmtPtr stmt = parse_statement();
                    if (!stmt)
                    {
                        return false;
                    }
                    body.push_back(std::move(stmt));
                }
                if (!expect(TokenKind::Dedent, "end of block"))
                {
                    return false;
                }
                return true;
            }

            StmtPtr parse_if(const Token &if_token)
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
                if (!parse_block(stmt->body))
                {
                    return nullptr;
                }
                stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);

                if (check(TokenKind::KwElif))
                {
                    const Token &elif_token = advance();
                    StmtPtr nested = parse_if(elif_token);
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
                    if (!parse_block(stmt->else_body))
                    {
                        return nullptr;
                    }
                    stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                }
                return stmt;
            }

            StmtPtr parse_statement()
            {
                const Token &token = peek();
                if (token.kind == TokenKind::KwIf)
                {
                    advance();
                    return parse_if(token);
                }
                if (token.kind == TokenKind::KwWhile)
                {
                    advance();
                    auto stmt = std::make_unique<Stmt>();
                    stmt->kind = StmtKind::While;
                    stmt->line = token.line;
                    stmt->column = token.column;
                    stmt->start = static_cast<std::uint32_t>(token.start);
                    stmt->expr = parse_expr();
                    if (!stmt->expr)
                    {
                        return nullptr;
                    }
                    if (!parse_block(stmt->body))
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
                    if (!check(TokenKind::Newline))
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
                if (token.kind == TokenKind::Identifier)
                {
                    if (check(TokenKind::Colon, 1) || check(TokenKind::Assign, 1))
                    {
                        const Token &name = advance();
                        auto stmt = std::make_unique<Stmt>();
                        stmt->kind = StmtKind::Assign;
                        stmt->line = name.line;
                        stmt->column = name.column;
                        stmt->start = static_cast<std::uint32_t>(name.start);
                        stmt->name = name.text;
                        if (match(TokenKind::Colon))
                        {
                            stmt->has_type = true;
                            if (!parse_type(stmt->type_name))
                            {
                                return nullptr;
                            }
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
                fail(std::string("expected a statement but found ") + token_kind_name(token.kind));
                return nullptr;
            }

            StmtPtr parse_function(bool exported, bool is_extern, const Token &start_token)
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
                stmt->exported = exported;
                stmt->is_extern = is_extern;
                if (!parse_params(stmt->params))
                {
                    return nullptr;
                }
                if (!expect(TokenKind::Arrow, "'->'"))
                {
                    return nullptr;
                }
                stmt->has_type = true;
                if (!parse_type(stmt->type_name))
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
                if (!parse_block(stmt->body))
                {
                    return nullptr;
                }
                stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                return stmt;
            }

            bool parse_module(AstModule &module)
            {
                while (!check(TokenKind::EndOfFile))
                {
                    if (check(TokenKind::Newline))
                    {
                        advance();
                        continue;
                    }
                    const Token &token = peek();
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
                        if (!expect(TokenKind::Colon, "':'"))
                        {
                            return false;
                        }
                        stmt->has_type = true;
                        if (!parse_type(stmt->type_name))
                        {
                            return false;
                        }
                        if (match(TokenKind::Assign))
                        {
                            stmt->expr = parse_expr();
                            if (!stmt->expr)
                            {
                                return false;
                            }
                        }
                        if (!expect_newline())
                        {
                            return false;
                        }
                        stmt->end = static_cast<std::uint32_t>(tokens[index - 1].end);
                        module.items.push_back(std::move(stmt));
                        continue;
                    }
                    if (token.kind == TokenKind::KwExtern)
                    {
                        advance();
                        if (check(TokenKind::KwExport))
                        {
                            return fail("'extern' functions cannot be exported");
                        }
                        StmtPtr stmt = parse_function(false, true, token);
                        if (!stmt)
                        {
                            return false;
                        }
                        module.items.push_back(std::move(stmt));
                        continue;
                    }
                    if (token.kind == TokenKind::KwExport)
                    {
                        advance();
                        if (check(TokenKind::KwExtern))
                        {
                            return fail("'extern' functions cannot be exported");
                        }
                        StmtPtr stmt = parse_function(true, false, token);
                        if (!stmt)
                        {
                            return false;
                        }
                        module.items.push_back(std::move(stmt));
                        continue;
                    }
                    if (token.kind == TokenKind::KwDef)
                    {
                        StmtPtr stmt = parse_function(false, false, token);
                        if (!stmt)
                        {
                            return false;
                        }
                        module.items.push_back(std::move(stmt));
                        continue;
                    }
                    fail(std::string("expected a top-level declaration but found ") +
                         token_kind_name(token.kind));
                    return false;
                }
                return true;
            }
        };
    } // namespace

    ParseResult parse(const std::vector<Token> &tokens)
    {
        ParseResult result;
        if (tokens.empty())
        {
            result.message = "empty token stream";
            return result;
        }
        Parser parser(tokens);
        if (!parser.parse_module(result.module))
        {
            result.ok = false;
            result.message = parser.message;
            result.line = parser.error_line;
            result.column = parser.error_column;
            result.start = parser.error_start;
            result.end = parser.error_end;
            return result;
        }
        result.ok = true;
        return result;
    }

} // namespace lucid
