#pragma once
#include "base/linkage.hpp"
#include "compent_ref.hpp"
#include "report/result.hpp"
#include <span>

namespace islang {
class Compctx;

struct FnExport {
    Abi         abi;
    std::string symbol;
    EntRef      target;
    Span        symbol_span;
};

Status validate_exports(std::span<const FnExport> exports, const Compctx& ctx,
                        std::vector<Diag>* diagnostics);
} // namespace islang
