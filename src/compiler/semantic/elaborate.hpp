#pragma once
#include "report/result.hpp"
#include "compiler/compctx.hpp"
#include "compiler/parser/astnode.hpp"

namespace islang {
struct Module {
    Compctx  ctx;
    Bindings bindings;
    SemTree  entry;
};

Result<Module> elaborate(const parser::Parsent& parsent);
} // namespace islang
