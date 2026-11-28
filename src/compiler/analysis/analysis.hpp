#pragma once
#include <iosfwd>
#include <string_view>

namespace islang {
class Sources;

// Write a versioned report for editor integrations without executing the program.
void analyze(std::string_view source, std::ostream& output);
void analyze(const Sources& sources, std::ostream& output);
} // namespace islang
