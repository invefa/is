#pragma once
#include "artifact.hpp"
#include "report/diag.hpp"
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
using RunResult = std::variant<std::monostate, std::int32_t, bool, Diag>;
[[nodiscard]] RunResult execute(const Artifact& artifact);
void                    disassemble(const Artifact& artifact, std::ostream& output);
} // namespace islang
