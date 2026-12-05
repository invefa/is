#include "check.hpp"
#include "compiler/isprim/isprim.hpp"
#include "compiler/source/sources.hpp"
#include <algorithm>
#include <iterator>

namespace islang {
const Diag* CheckedModule::first_error() const {
    if (!parse_errors.empty())
        return &parse_errors.front();
    if (!semantic_errors.empty())
        return &semantic_errors.front();
    return nullptr;
}

CheckedModule check_module(const Sources& sources, CheckOptions options) {
    CheckedModule checked;
    if (sources.entry().error) {
        checked.parse_errors.push_back(*sources.entry().error);
        return checked;
    }
    checked.parse_errors = sources.diagnostics();
    if (options.mode == CheckMode::strict && !checked.parse_errors.empty())
        return checked;

    const auto may_load_more = std::ranges::any_of(sources.parsent().nodes, [](const auto& node) {
        return std::holds_alternative<parser::LexicalInput>(node.as) ||
               std::holds_alternative<parser::ExternalApplication>(node.as);
    });
    if (options.trace || may_load_more || sources.has_primitive_syntax())
        checked.trace.emplace();
    auto* trace = checked.trace ? &*checked.trace : nullptr;
    auto* diagnostics = options.mode == CheckMode::recovery ? &checked.semantic_errors : nullptr;
    auto* warnings = options.warnings ? &checked.warnings : nullptr;
    auto result = elaborate(sources.parsent(), trace, &sources, diagnostics, warnings);
    if (!result) {
        checked.semantic_errors.push_back(result.error());
    } else {
        checked.module = std::move(result).value();
        if (sources.has_primitive_syntax()) {
            const parser::Isprim primitive(sources.parsent(), &checked.module->ctx, trace);
            auto errors = primitive.check_sugars(sources);
            checked.semantic_errors.insert(checked.semantic_errors.end(),
                std::make_move_iterator(errors.begin()), std::make_move_iterator(errors.end()));
        }
    }
    if (!options.trace)
        checked.trace.reset();
    return checked;
}
} // namespace islang
