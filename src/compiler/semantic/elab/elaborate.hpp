#pragma once
#include "report/result.hpp"
#include "compiler/compctx.hpp"
#include "compiler/syntax/astnode.hpp"
#include "compiler/semantic/occurrence.hpp"
#include "compiler/semantic/linkage.hpp"

namespace islang {
class Sources;

struct Module {
    Compctx  ctx;
    Bindings bindings;
    SemTree  entry;
    std::shared_ptr<const parser::Parsent> syntax;
    std::optional<Diag> entry_error;
    std::vector<FnExport> native_exports;
};

Result<Module> elaborate(const parser::Parsent& parsent, SemanticTrace* trace = nullptr,
                         const Sources* sources = nullptr,
                         std::vector<Diag>* diagnostics = nullptr,
                         std::vector<Diag>* warnings = nullptr);
} // namespace islang
