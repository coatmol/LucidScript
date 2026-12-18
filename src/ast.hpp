#pragma once

#include "module.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lucid
{

    enum class ExprKind
    {
        IntLiteral,
        FloatLiteral,
        BoolLiteral,
        NoneLiteral,
        StringLiteral,
        Name,
        Unary,
        PostfixUnary,
        Binary,
        Call,
        Member,
        Index,
        TupleLiteral,
        ArrayLiteral,
        Group,
        Lambda
    };

    struct Expr;
    using ExprPtr = std::unique_ptr<Expr>;

    struct Expr
    {
        ExprKind kind = ExprKind::NoneLiteral;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        std::uint32_t start = 0;
        std::uint32_t end = 0;

        std::string text; // identifier, operator, or literal text
        std::int64_t int_value = 0;
        double float_value = 0.0;
        bool bool_value = false;
        std::vector<ExprPtr> children;
        std::vector<std::string> names;
        std::vector<std::uint32_t> name_starts;
        std::vector<std::string> type_arguments;
    };

    struct AttrArg
    {
        std::string name;
        ExprPtr expr;
    };

    struct AttrUse
    {
        std::string name;
        std::vector<AttrArg> args;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        std::uint32_t start = 0;
        std::uint32_t end = 0;
    };

    struct TypeSpan
    {
        std::uint32_t start = 0, end = 0;
    };

    struct Param
    {
        std::string name;
        std::string type_name;
        TypeSpan type_span;
        std::uint32_t name_start = 0;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        ExprPtr default_value;
        std::vector<AttrUse> attributes;
    };

    enum class StmtKind
    {
        State,
        ExternDef,
        FunctionDef,
        StructDef,
        EnumDef,
        Match,
        MatchArm,
        If,
        While,
        For,
        Break,
        Continue,
        Return,
        Pass,
        Assert,
        Wait,
        Assign,
        ExprStmt,
        ClassDef,
        Import,
        HandleDef,
        AttributeDef
    };

    struct Stmt;
    using StmtPtr = std::unique_ptr<Stmt>;

    struct ImportAlias
    {
        std::string name;
        std::uint32_t start = 0;
    };

    struct Stmt
    {
        StmtKind kind = StmtKind::Pass;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        std::uint32_t start = 0;
        std::uint32_t end = 0;

        std::string name;
        std::string type_name; // annotation or return type (empty if absent)
        TypeSpan type_span;
        std::uint32_t name_start = 0;
        bool has_type = false;
        bool exported = false;
        bool is_extern = false;
        bool is_const = false;

        ExprPtr expr;
        ExprPtr target;
        std::vector<Param> params; // function params or struct fields
        std::vector<std::string> type_parameters;
        std::vector<std::string> names; // for-loop vars, enum members, destructuring
        std::vector<std::uint32_t> name_starts;
        ImportAlias module_alias;
        std::vector<ImportAlias> import_aliases;
        std::vector<std::vector<AttrUse>> member_attributes;
        std::vector<Param> enum_payloads; // one optional payload type per member
        std::vector<AttrUse> attributes;
        std::vector<StmtPtr> body;
        std::vector<StmtPtr> else_body;
    };

    struct AstModule
    {
        std::vector<StmtPtr> items;
    };

    struct ParseResult
    {
        bool ok = false;
        AstModule module;
        std::string message;
        std::string code = "error";
        std::string explanation;
        std::string suggestion;
        std::uint32_t suggestion_start = 0;
        std::uint32_t suggestion_end = 0;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::vector<Diagnostic> diagnostics;
    };

} // namespace lucid
