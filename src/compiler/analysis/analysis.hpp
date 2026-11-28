#pragma once
#include <iosfwd>
#include <string_view>

namespace islang {
// Write a versioned report for editor integrations without executing the program.
void analyze(std::string_view source, std::ostream& output);
} // namespace islang
