#include "elaborator.hpp"
#include "compiler/source/sources.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_mod(parser::ParsentRef ref, Span span, const semantic::LexicalScope& env) {
    if (!sources)
        return Diag{DiagId::invalid_module, span, "mod requires a source file path"};
    auto imported = sources->resolve_import(ref);
    if (!imported)
        return imported.error();
    auto [id, segments] = *imported;
    auto known = modules.find(id);
    if (known == modules.end()) {
        const auto& file = sources->file(id);
        if (file.error)
            return *file.error;
        semantic::LexicalScope local{&builtins};
        const auto extent = Span{file.origin, file.origin + file.text.size()};
        if (!file.is_module())
            return Diag{DiagId::invalid_module, span, "mod requires a module, not a script"};
        if (!active_modules.insert(id).second)
            return Diag{DiagId::invalid_module, span,
                        "cyclic module dependency on '" + path_text(file.path) + "'"};
        auto result = space(file.root, local, extent, true);
        active_modules.erase(id);
        if (result)
            record(extent, *result, OccurrenceRole::definition);
        known = modules.emplace(id, std::move(result)).first;
    }
    if (!known->second)
        return known->second.error();

    const auto& syntax = std::get<parser::Mod>(parsent[ref].as);
    const auto& file = sources->file(id);
    const auto declaration = Span{file.origin, file.origin};
    if (segments)
        record(syntax.path[segments - 1].span, *known->second, OccurrenceRole::reference, declaration);
    if (syntax.string_span)
        record(*syntax.string_span, *known->second, OccurrenceRole::reference, declaration);
    return select_members(*known->second, std::span{syntax.path}.subspan(segments), env);
}
} // namespace islang
