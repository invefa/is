#pragma once
#include "report/result.hpp"
#include "compiler/compctx.hpp"
#include "compiler/semantic/linkage.hpp"
#include "compiler/lir/lir.hpp"

namespace islang {
Result<lir::Module> project(const SemTree& entry, const Compctx& ctx, Span end,
                            std::span<const FnExport> exports = {});
}
