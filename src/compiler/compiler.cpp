#include "compiler.hpp"
#include "check.hpp"
#include "compiler/source/sources.hpp"
#include "compiler/isprim/isprim.hpp"
#include "compiler/project/project.hpp"
#include "compiler/codegen/codegen.hpp"
#include <iomanip>
#include <iterator>
#include <ostream>

namespace islang {
namespace {
Result<CheckedModule> require_checked(const Sources& sources, std::vector<Diag>* warnings,
                                     bool trace = false) {
    auto checked = check_module(sources, {.trace = trace, .warnings = warnings != nullptr});
    if (warnings)
        warnings->insert(warnings->end(), std::make_move_iterator(checked.warnings.begin()),
                         std::make_move_iterator(checked.warnings.end()));
    if (const auto* error = checked.first_error())
        return *error;
    return checked;
}
} // namespace

Result<Artifact> compile(const Sources& sources, std::vector<Diag>* warnings,
                         CompileMode mode) {
    auto result = require_checked(sources, warnings);
    if (!result)
        return result.error();
    const auto& module = *result->module;
    if (module.entry_error && (mode == CompileMode::run || module.native_exports.empty()))
        return *module.entry_error;
    auto        end    = sources.entry().text.size();
    auto        lir    = project(module.entry, module.ctx, {end, end}, module.native_exports);
    if (!lir)
        return lir.error();
    return codegen(*lir);
}

std::optional<Diag> emit_prim(const Sources& sources, std::ostream& output,
                              std::vector<Diag>* warnings, const parser::Sugars& sugars) {
    auto checked = require_checked(sources, warnings, true);
    if (!checked)
        return checked.error();
    parser::Isprim writer(sources.parsent(), &checked->module->ctx, &*checked->trace, sugars);
    output << writer.file(sources.entry().is_module());
    return {};
}

std::optional<Diag> inspect(const Sources& sources, std::ostream& output,
                            std::vector<Diag>* warnings) {
    auto result = require_checked(sources, warnings);
    if (!result)
        return result.error();
    const auto& module = *result->module;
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
    for (const auto& item : module.native_exports)
        output << "export " << abi_name(item.abi) << ' ' << std::quoted(item.symbol)
               << " = #" << static_cast<std::size_t>(item.target.id) << '\n';
    return {};
}

Result<Artifact> compile(std::string_view source) {
    return compile(Sources(source));
}

std::optional<Diag> inspect(std::string_view source, std::ostream& output) {
    return inspect(Sources(source), output);
}
} // namespace islang
