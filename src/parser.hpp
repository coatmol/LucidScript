#pragma once

#include "ast.hpp"
#include "lexer.hpp"

#include <string>
#include <vector>

namespace lucid
{

    ParseResult parse(const std::vector<Token> &tokens, bool keep_incomplete = false);

} // namespace lucid
