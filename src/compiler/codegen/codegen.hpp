#pragma once
#include "compiler/lir/lir.hpp"
#include "report/result.hpp"
#include "vm/artifact.hpp"


namespace islang {
Result<Artifact> codegen(const lir::Module& module);
Status codegen_c(const lir::Module& module, std::ostream& output, Span end);
} // namespace islang
