#pragma once
#include "compiler/lexer/location.hpp"
#include <iosfwd>

namespace islang {
struct SourceFile;

namespace analysis {
void write_location(std::ostream& out, const SourceFile& file, Span span);
void write_definition(std::ostream& out, const SourceFile& file, Span span);
}
}
