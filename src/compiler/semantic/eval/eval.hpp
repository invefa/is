#pragma once
#include "compiler/compctx.hpp"
#include "compiler/semantic/occurrence.hpp"
#include "report/result.hpp"

namespace islang {
Result<CompentRef> evaluate(EntRef use, Compctx& ctx, Evaluations* trace = nullptr);
}
