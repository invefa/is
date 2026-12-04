#include "elaborator.hpp"

namespace islang {
Status Elaborator::establish_binding(const parser::Declaration& decl, CompentRef target,
                                     semantic::LexicalScope& env, bool unbind) {
    if (auto status = check_constraint(decl.constraint, target, env); !status)
        return status.error();
    if (!decl.label)
        return std::monostate{};
    const auto& name = *decl.label;
    auto previous = std::ranges::find(env.bindings, name.text, &Binding::name);
    Binding binding{name.text, target, name.span, unbind ? std::optional{target} : std::nullopt};
    if (previous == env.bindings.end()) {
        env.bindings.push_back(std::move(binding));
    } else {
        if (!decl.constraint && !unbind && warnings)
            warnings->push_back({DiagId::duplicate_binding, name.span,
                                 "replacing binding '" + name.text + "' in this scope (use ':=' to acknowledge)",
                                 Severity::warning});
        *previous = std::move(binding);
    }
    record(name.span, target, OccurrenceRole::binding);
    return std::monostate{};
}

Result<std::optional<EntRef>> Elaborator::declaration(const parser::Declaration& decl,
                                                      semantic::LexicalScope& env, Admission admission) {
    bool constructed_region = false;
    const auto* self = unbinding(decl);
    auto target = self ? Result<CompentRef>{ctx.intern_name(self->text, {})}
                       : elaborate_compent(decl.target, env, Access::normal, &constructed_region);
    if (self)
        record(self->span, *target, OccurrenceRole::reference, decl.label->span);
    if (!target)
        return target.error();
    auto id = *target;
    if (auto status = establish_binding(decl, id, env, self != nullptr); !status)
        return status.error();
    // A struct collects newly constructed fields. A runtime declaration may also adopt
    // an unowned region returned by a compile-time scope.
    if ((constructed_region || admission == Admission::unowned) && adopt_region(id))
        return std::optional{EntRef{id, parsent[decl.target].span}};
    return std::optional<EntRef>{};
}
} // namespace islang
