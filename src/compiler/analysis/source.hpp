#pragma once
#include "compiler/lexer/location.hpp"
#include <iosfwd>
#include <map>

namespace islang {
struct SourceFile;
class Sources;

namespace analysis {
void write_location(std::ostream& out, const SourceFile& file, Span span);
using DefinitionBodies = std::map<std::pair<std::size_t, std::size_t>, std::size_t>;
DefinitionBodies definition_bodies(const Sources& sources);
void write_definition(std::ostream& out, const SourceFile& file, Span span,
                      const DefinitionBodies& bodies);
std::map<std::size_t, Span> binding_sources(const Sources& sources);
}
}
