#pragma once
#include "compiler/compctx.hpp"
#include "compiler/semantic/occurrence.hpp"
#include "report/result.hpp"

namespace islang {
struct RuntimeDependency {
    Span span;
    std::string message;

    Diag diagnostic() const { return {DiagId::runtime_dependency, span, message}; }
};

using EvaluationFailure = std::variant<Diag, RuntimeDependency>;

template <class T>
using EvaluationResult = Result<T, EvaluationFailure>;

Diag evaluation_diagnostic(const EvaluationFailure& failure);
EvaluationResult<CompentRef> evaluate(EntRef use, Compctx& ctx, Evaluations* trace = nullptr);
}
