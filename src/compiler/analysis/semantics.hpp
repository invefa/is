#pragma once
#include "compiler/semantic/elaborate.hpp"
#include <iosfwd>

namespace islang::analysis {
void write_semantics(std::ostream& out, const Module& module, Occurrences& occurrences,
                     const Sources& sources);
} // namespace islang::analysis
