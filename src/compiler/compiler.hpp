#pragma once
#include "report/result.hpp"
#include "vm/vm.hpp"
#include <optional>
#include <string_view>

namespace islang {
[[nodiscard]] Result<Artifact>    compile(std::string_view source);
[[nodiscard]] std::optional<Diag> inspect(std::string_view source, std::ostream& output);
} // namespace islang
