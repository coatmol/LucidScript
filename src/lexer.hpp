#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lucid
{

    enum class TokenKind
    {
        EndOfFile,
        Newline,
        Indent,
        Dedent,

        Identifier,
        IntLiteral,
        FloatLiteral,
        StringLiteral,

        KwDef,
        KwExport,
        KwExtern,
        KwState,
        KwIf,
        KwElif,
        KwElse,
        KwWhile,
        KwFor,
        KwIn,
        KwDo,
        KwThen,
        KwEnd,
        KwBreak,
        KwContinue,
        KwReturn,
        KwPass,
        KwAssert,
        KwWait,
        KwTrue,
        KwFalse,
        KwNone,
        KwAnd,
        KwOr,
        KwNot,
        KwIs,
        KwStruct,
        KwEnum,
        KwClass,
        KwSuper,
        KwLambda,
        KwConst,
        KwHandle,
        KwImport,
        KwFrom,
        KwAttribute,

        At,

        LParen,
        RParen,
        LBracket,
        RBracket,
        Colon,
        Comma,
        Dot,
        Arrow,
        Assign,
        Plus,
        Minus,
        Star,
        Slash,
        SlashSlash,
        Percent,
        EqualEqual,
        BangEqual,
        Bang,
        Question,
        QuestionQuestion,
        Hash,
        Less,
        LessEqual,
        Greater,
        GreaterEqual,
        Comment
    };

    struct Token
    {
        TokenKind kind = TokenKind::EndOfFile;
        std::string text;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        std::size_t start = 0;
        std::size_t end = 0;
    };

    struct LexResult
    {
        bool ok = false;
        std::vector<Token> tokens;
        std::vector<Token> comments;
        std::string message;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        std::size_t start = 0;
        std::size_t end = 0;
    };

    LexResult lex(const std::string &source, bool recover_lines = false);

    const char *token_kind_name(TokenKind kind);

} // namespace lucid
