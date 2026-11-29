#pragma once
#include "compiler/compctx.hpp"
#include "occurrence.hpp"
#include "report/result.hpp"

namespace islang {
Result<CompentRef> evaluate(EntRef use, Compctx& ctx, Evaluations* trace = nullptr);
}
