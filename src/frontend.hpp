#pragma once
#include "diagnostic.hpp"
#include <optional>
#include <string_view>

namespace islang {
[[nodiscard]] std::optional<Diagnostic> inspect(std::string_view source, std::ostream& output);
}
