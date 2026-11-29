#include "compiler.hpp"
#include "compiler/source/sources.hpp"
#include "compiler/parser/isprim.hpp"
#include "compiler/semantic/elaborate.hpp"
#include "compiler/project/project.hpp"
#include "compiler/codegen/codegen.hpp"
#include <ostream>

namespace islang {
namespace {
Result<Module> elaborate_source(const Sources& sources, std::vector<Diag>* warnings,
                                SemanticTrace* trace = nullptr) {
    if (sources.entry().error)
        return *sources.entry().error;
    if (!sources.diagnostics().empty())
        return sources.diagnostics().front();
    return elaborate(sources.parsent(), trace, &sources, nullptr, warnings);
}
} // namespace

Result<Artifact> compile(const Sources& sources, std::vector<Diag>* warnings) {
    auto result = elaborate_source(sources, warnings);
    if (!result)
        return result.error();
    const auto& module = *result;
    if (module.entry_error)
        return *module.entry_error;
    auto        end    = sources.entry().text.size();
    auto        lir    = project(module.entry, module.ctx, {end, end});
    if (!lir)
        return lir.error();
    return codegen(*lir);
}

std::optional<Diag> emit_prim(const Sources& sources, std::ostream& output,
                              std::vector<Diag>* warnings) {
    SemanticTrace trace;
    auto module = elaborate_source(sources, warnings, &trace);
    if (!module)
        return module.error();
    parser::Isprim writer(sources.parsent(), &module->ctx, &trace);
    output << writer.file(sources.entry().is_module());
    return {};
}

std::optional<Diag> inspect(const Sources& sources, std::ostream& output,
                            std::vector<Diag>* warnings) {
    auto result = elaborate_source(sources, warnings);
    if (!result)
        return result.error();
    const auto& module = *result;
    for (const auto& binding : module.bindings) {
        const auto& name = binding.name;
        const auto  id   = binding.target;
        output << name << " = #" << static_cast<std::size_t>(id);
        if (auto structure = std::get_if<Struct>(&module.ctx[id]))
            output << " struct fields=" << structure->fields.size();
        else if (auto union_type = std::get_if<Union>(&module.ctx[id]))
            output << " union regions=" << union_type->regions.size();
        else if (auto enum_type = std::get_if<Enum>(&module.ctx[id]))
            output << " enum variants=" << enum_type->variants.size();
        output << '\n';
    }
    return {};
}

Result<Artifact> compile(std::string_view source) {
    return compile(Sources(source));
}

std::optional<Diag> inspect(std::string_view source, std::ostream& output) {
    return inspect(Sources(source), output);
}
} // namespace islang
