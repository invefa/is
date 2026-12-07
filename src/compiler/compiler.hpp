#pragma once
#include "report/result.hpp"
#include "compiler/syntax/sugar.hpp"
#include "vm/vm.hpp"
#include <optional>
#include <string_view>

namespace islang {
class Sources;

enum class CompileMode { run, emit };
enum class COutput { native, stack };

[[nodiscard]] Result<Artifact>    compile(const Sources& sources, std::vector<Diag>* warnings = nullptr,
                                          CompileMode mode = CompileMode::run);
[[nodiscard]] std::optional<Diag> emit_c(const Sources& sources, std::ostream& output,
                                        std::vector<Diag>* warnings = nullptr, COutput mode = COutput::native);
[[nodiscard]] std::optional<Diag> emit_prim(const Sources& sources, std::ostream& output,
                              std::vector<Diag>* warnings = nullptr, const parser::Sugars& sugars = {});
[[nodiscard]] std::optional<Diag> inspect(const Sources& sources, std::ostream& output,
                                          std::vector<Diag>* warnings = nullptr);
[[nodiscard]] Result<Artifact>    compile(std::string_view source);
[[nodiscard]] std::optional<Diag> inspect(std::string_view source, std::ostream& output);
} // namespace islang
