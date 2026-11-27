#pragma once
#include "compiler/lir/lir.hpp"
#include "report/result.hpp"
#include "vm/artifact.hpp"

namespace islang {
Result<Artifact> codegen(const lir::Module& module);
} // namespace islang
