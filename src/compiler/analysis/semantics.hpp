#pragma once
#include "compiler/semantic/elab/elaborate.hpp"
#include <iosfwd>

namespace islang::analysis {
void write_semantics(std::ostream& out, const Module& module, SemanticTrace& trace,
                     const Sources& sources, bool editor = false);
} // namespace islang::analysis
