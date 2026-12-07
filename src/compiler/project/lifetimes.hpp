#pragma once

#include "compiler/lir/lir.hpp"
#include "compiler/semantic/compent_ref.hpp"
#include "report/result.hpp"

namespace islang {
class Compctx;
bool contains_pointer(CompentRef type, const Compctx& ctx);
Status check_lifetimes(const lir::Module& module);
}
