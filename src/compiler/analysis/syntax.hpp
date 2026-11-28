#pragma once
#include "compiler/parser/astnode.hpp"
#include <iosfwd>

namespace islang::analysis {
void write_syntax(std::ostream& out, const parser::Parsent& parsent, std::size_t source_size);
} // namespace islang::analysis
