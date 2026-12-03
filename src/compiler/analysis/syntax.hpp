#pragma once
#include "compiler/syntax/astnode.hpp"
#include <iosfwd>

namespace islang { struct SemanticTrace; }

namespace islang::analysis {
void write_syntax(std::ostream& out, const parser::Parsent& parsent, std::size_t source_size,
                  std::size_t node_count, const SemanticTrace& trace);
} // namespace islang::analysis
