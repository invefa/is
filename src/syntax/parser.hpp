#pragma once
#include "diagnostics/result.hpp"
#include "tree.hpp"

namespace islang {
Result<syntax::Tree> parse(std::string_view source);
}
