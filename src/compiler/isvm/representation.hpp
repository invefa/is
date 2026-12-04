#pragma once
#include "base/value.hpp"
#include "compiler/semantic/compent_ref.hpp"

namespace islang {
class Compctx;

namespace isvm {
ValueType type_representation(CompentRef type, const Compctx& ctx);
ValueType value_representation(CompentRef value, const Compctx& ctx);
} // namespace isvm
} // namespace islang
