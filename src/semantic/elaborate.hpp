#pragma once
#include "diagnostics/result.hpp"
#include "entity.hpp"
#include "syntax/tree.hpp"

namespace islang {
struct Module {
    Entities entities;
    Bindings bindings;
    Scope    entry;
};

Result<Module> elaborate(const syntax::Tree& tree);
} // namespace islang
