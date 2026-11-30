#pragma once
#include "report/result.hpp"
#include "compiler/syntax/astnode.hpp"
#include "compiler/syntax/sugar.hpp"

namespace islang {
Result<parser::Parsent> parse(std::string_view source);
Result<parser::Scope> parse_into(std::string_view source, std::size_t origin,
                                 parser::Parsent& parsent, std::vector<Diag>* diagnostics = nullptr,
                                 parser::FileControls* controls = nullptr);
}
