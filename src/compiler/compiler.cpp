#include "compiler.hpp"
#include "syntax/parser.hpp"
#include "semantic/elaborate.hpp"
#include "project/project.hpp"
#include <ostream>

namespace islang {
namespace {
Result<Module> analyze(std::string_view source) {
    auto tree = parse(source);
    if (!tree)
        return tree.error();
    return elaborate(*tree);
}
} // namespace

Result<Program> compile(std::string_view source) {
    auto result = analyze(source);
    if (!result)
        return result.error();
    const auto& module = *result;
    return project(module.entry, module.entities, {source.size(), source.size()});
}

std::optional<Diagnostic> inspect(std::string_view source, std::ostream& output) {
    auto result = analyze(source);
    if (!result)
        return result.error();
    const auto& module = *result;
    for (const auto& [name, id] : module.bindings) {
        output << name << " = #" << static_cast<std::size_t>(id);
        if (auto structure = std::get_if<Structure>(&module.entities[id]))
            output << " struct fields=" << structure->fields.size();
        output << '\n';
    }
    return {};
}
} // namespace islang
