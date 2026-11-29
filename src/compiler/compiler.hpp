#pragma once
#include "report/result.hpp"
#include "vm/vm.hpp"
#include <optional>
#include <string_view>

namespace islang {
class Sources;

[[nodiscard]] Result<Artifact>    compile(const Sources& sources, std::vector<Diag>* warnings = nullptr);
[[nodiscard]] std::optional<Diag> emit_prim(const Sources& sources, std::ostream& output,
                              std::vector<Diag>* warnings = nullptr);
[[nodiscard]] std::optional<Diag> inspect(const Sources& sources, std::ostream& output,
                                          std::vector<Diag>* warnings = nullptr);
[[nodiscard]] Result<Artifact>    compile(std::string_view source);
[[nodiscard]] std::optional<Diag> inspect(std::string_view source, std::ostream& output);
} // namespace islang
