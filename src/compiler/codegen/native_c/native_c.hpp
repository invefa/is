#pragma once

#include "compiler/semantic/linkage.hpp"
#include "compiler/semantic/lexical_scope.hpp"
#include "compiler/semantic/semnode.hpp"
#include <iosfwd>

namespace islang {
struct CheckedProjection;
Status codegen_native_c(const SemTree& entry, const Compctx& ctx, const Bindings& bindings,
                        std::span<const FnExport> exports, const CheckedProjection& checked,
                        bool executable, std::ostream& output);
} // namespace islang
