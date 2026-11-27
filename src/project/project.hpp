#pragma once
#include "diagnostics/result.hpp"
#include "semantic/entity.hpp"
#include "vm/vm.hpp"

namespace islang {
Result<Program> project(const Scope& entry, const Entities& entities, SourceSpan end);
}
