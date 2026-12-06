#include "elaborator.hpp"

namespace islang {
Result<parser::Declaration> Elaborator::resolve_binding(const parser::Declaration& decl,
                                                        const semantic::LexicalScope& env) {
    if (!decl.computed_name)
        return decl;
    auto computed = elaborate_compent(*decl.computed_name, env, Access::binding_name);
    if (!computed)
        return computed.error();
    const auto span = parsent[*decl.computed_name].span;
    const auto* name = std::get_if<Name>(&ctx[*computed]);
    if (!name || name->spelling.empty() || name->spelling == "_")
        return Diag{DiagId::invalid_operation, span, "computed binding requires a nonempty name"};
    auto binding = decl;
    binding.label = parser::Name{name->spelling, name->origin.value_or(span)};
    return binding;
}

Status Elaborator::establish_binding(const parser::Declaration& decl, CompentRef target,
                                     semantic::LexicalScope& env, bool unbind,
                                     std::optional<Span> capture_origin, bool implicit_capture) {
    if (auto status = check_constraint(decl.constraint, target, env); !status)
        return status.error();
    if (!decl.label)
        return std::monostate{};
    if (decl.expand_members && decl.label->text == "_") {
        // Preserve the backing field's access for positional construction.
        env.bindings.emplace_back("", target, std::nullopt, std::nullopt, false,
                                  decl.exported ? std::nullopt : env.composite_module);
        return std::monostate{};
    }
    const auto& name = *decl.label;
    auto previous = std::ranges::find(env.bindings, name.text, &Binding::name);
    Binding binding{name.text, target, name.span, unbind ? std::optional{target} : std::nullopt,
                    decl.computed_name.has_value(),
                    decl.exported ? std::nullopt : env.composite_module};
    if (previous == env.bindings.end()) {
        env.bindings.push_back(std::move(binding));
    } else {
        if (warnings && (implicit_capture || (!decl.constraint && !unbind))) {
            Diag warning{DiagId::duplicate_binding, name.span, implicit_capture
                ? "pattern capture replaces binding '" + name.text + "' in this scope"
                : "replacing binding '" + name.text + "' in this scope (use ':=' to acknowledge)",
                Severity::warning};
            if (capture_origin)
                warning.notes.push_back({*capture_origin, "capture declared here"});
            warnings->push_back(std::move(warning));
        }
        *previous = std::move(binding);
    }
    if (!implicit_capture)
        record(name.span, target, OccurrenceRole::binding);
    return std::monostate{};
}

CompentRef Elaborator::make_retained_binding(const parser::Declaration& decl, const parser::Name& source_name) {
    const auto id = ctx.add(Name{decl.label->text, {}, decl.label->span});
    if (source_name.text != "_")
        ctx.bind_name(id, id);
    record(source_name.span, id, OccurrenceRole::reference, decl.label->span);
    return id;
}

Result<std::optional<EntRef>> Elaborator::declaration(const parser::Declaration& syntax,
                                                      semantic::LexicalScope& env, Admission admission) {
    auto resolved = resolve_binding(syntax, env);
    if (!resolved)
        return resolved.error();
    const auto& decl = *resolved;
    bool constructed_region = false;
    const auto* self = retained_binding(decl, env);
    auto target = self ? Result<CompentRef>{make_retained_binding(decl, *self)}
                       : elaborate_compent(decl.target, env, Access::normal, &constructed_region);
    if (!target)
        return target.error();
    auto id = *target;
    if (auto status = establish_binding(decl, id, env, self != nullptr); !status)
        return status.error();
    // A struct collects newly constructed fields. A runtime declaration may also adopt
    // an unowned region returned by a compile-time scope.
    if ((constructed_region || admission == Admission::unowned) && adopt_region(id)) {
        const EntRef region{id, parsent[decl.target].span};
        if (decl.is_static && admission == Admission::unowned)
            if (auto status = promote_static_region(region); !status)
                return status.error();
        return std::optional{region};
    }
    if (admission == Admission::unowned && std::holds_alternative<Space>(ctx[id]))
        return std::optional{EntRef{id, parsent[decl.target].span}};
    return std::optional<EntRef>{};
}
} // namespace islang
