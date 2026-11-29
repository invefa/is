#pragma once
#include "compiler/lexer/location.hpp"
#include <iosfwd>
#include <map>

namespace islang {
struct SourceFile;
class Sources;

namespace analysis {
void write_location(std::ostream& out, const SourceFile& file, Span span);
void write_definition(std::ostream& out, const SourceFile& file, Span span);
std::map<std::size_t, Span> binding_sources(const Sources& sources);
}
}
