#pragma once
#include "report/result.hpp"
#include "compiler/compctx.hpp"
#include "compiler/semantic/linkage.hpp"
#include "compiler/lir/lir.hpp"
#include <map>

namespace islang {
enum class DefaultInit { skip, initialize, conditional };

struct CheckedProjection {
    std::vector<CompentRef> functions;
    std::map<const Default*, DefaultInit> defaults;
};

Result<CheckedProjection> check_projection(const SemTree& entry, const Compctx& ctx, Span end,
                                                  std::span<const FnExport> exports = {},
                                                  std::vector<Diag>* warnings = nullptr);
Result<lir::Module> project(const SemTree& entry, const Compctx& ctx, Span end,
                            std::span<const FnExport> exports = {},
                            std::vector<Diag>* warnings = nullptr);
}
