#pragma once
#include "diagnostics/result.hpp"
#include "vm/vm.hpp"
#include <optional>
#include <string_view>

namespace islang {
[[nodiscard]] Result<Program>           compile(std::string_view source);
[[nodiscard]] std::optional<Diagnostic> inspect(std::string_view source, std::ostream& output);
} // namespace islang
