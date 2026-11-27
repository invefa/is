#include "compiler.hpp"
#include "compiler/parser/parser.hpp"
#include "compiler/semantic/elaborate.hpp"
#include "compiler/project/project.hpp"
#include "compiler/codegen/codegen.hpp"
#include <ostream>

namespace islang {
namespace {
Result<Module> elaborate_source(std::string_view source) {
    auto parsent = parse(source);
    if (!parsent)
        return parsent.error();
    return elaborate(*parsent);
}
} // namespace

Result<Artifact> compile(std::string_view source) {
    auto result = elaborate_source(source);
    if (!result)
        return result.error();
    const auto& module = *result;
    auto        lir    = project(module.entry, module.ctx, {source.size(), source.size()});
    if (!lir)
        return lir.error();
    return codegen(*lir);
}

std::optional<Diag> inspect(std::string_view source, std::ostream& output) {
    auto result = elaborate_source(source);
    if (!result)
        return result.error();
    const auto& module = *result;
    for (const auto& [name, id] : module.bindings) {
        output << name << " = #" << static_cast<std::size_t>(id);
        if (auto structure = std::get_if<Struct>(&module.ctx[id]))
            output << " struct fields=" << structure->fields.size();
        output << '\n';
    }
    return {};
}
} // namespace islang
