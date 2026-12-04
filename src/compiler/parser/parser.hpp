#pragma once
#include "report/result.hpp"
#include "compiler/syntax/astnode.hpp"
#include "compiler/syntax/sugar.hpp"
#include <span>

namespace islang {
Result<parser::Parsent> parse(std::string_view source);
Result<parser::ParsentRef> parse_fragment(std::span<const parser::Lexeme> input,
    parser::Parsent& parsent, std::size_t& consumed, bool named = false, bool nested = false);
Result<parser::Scope> parse_into(std::string_view source, std::size_t origin,
                                 parser::Parsent& parsent, std::vector<Diag>* diagnostics = nullptr,
                                 parser::FileControls* controls = nullptr);
}
