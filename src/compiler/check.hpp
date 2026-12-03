#pragma once
#include "compiler/semantic/elab/elaborate.hpp"

namespace islang {
enum class CheckMode { strict, recovery };

struct CheckOptions {
    CheckMode mode{CheckMode::strict};
    bool trace{};
    bool warnings{};
};

struct CheckedModule {
    std::optional<Module> module;
    std::optional<SemanticTrace> trace;
    std::vector<Diag> parse_errors;
    std::vector<Diag> semantic_errors;
    std::vector<Diag> warnings;

    const Diag* first_error() const;
};

CheckedModule check_module(const Sources& sources, CheckOptions options = {});
} // namespace islang
