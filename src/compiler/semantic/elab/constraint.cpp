#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_constraint(parser::ParsentRef ref, const semantic::LexicalScope& env) {
    const auto& syntax = parsent[ref];
    if (syntax.span.begin == syntax.span.end)
        if (auto kind = kind_reference(parsent, ref))
            return builtin_kind(ctx, builtins, *kind);
    auto compent = resolve_compent(ref, env);
    if (!compent)
        return compent.error();
    return as_constraint(*compent);
}

Result<CompentRef> Elaborator::as_constraint(EntRef compent) {
    const auto& value = ctx[compent.id];
    if (auto prototype = std::get_if<FnProto>(&value))
        return prototype->signature;
    if (const auto* pack = std::get_if<Pack>(&value); pack && pack->parts.empty())
        return ctx.add(Patt{PattOp::pack});
    if (std::holds_alternative<Patt>(value) || std::holds_alternative<Concept>(value) ||
        ctx.is_type(compent.id))
        return compent.id;
    if (auto form = std::get_if<Form>(&value); form && form->parameters.size() == 1 &&
        form->tail == parser::ParameterTail::none)
        return compent.id;
    return Diag{DiagId::invalid_operation, compent.span,
                "constraint requires a type, pattern, concept or single-parameter form"};
}

Result<bool> Elaborator::matches_constraint(EntRef target, CompentRef constraint,
                                            ConceptMembers* evidence) {
    if (std::holds_alternative<Patt>(ctx[constraint])) {
        auto result = match_patt(constraint, target);
        if (!result)
            return result.error();
        return result->possible;
    }
    if (std::holds_alternative<Concept>(ctx[constraint])) {
        auto checked = check_concept(constraint, target.span, evidence != nullptr, target);
        if (!checked)
            return checked.error();
        if (evidence && checked->satisfied)
            evidence->insert(checked->members.begin(), checked->members.end());
        return checked->satisfied;
    }
    if (std::holds_alternative<Form>(ctx[constraint]))
        return test_concept_form(constraint, target, evidence);
    return ctx.type_of_value(target.id) == constraint;
}

Status Elaborator::check_constraint(const std::optional<parser::BindingConstraint>& constraint,
                                    CompentRef target, const semantic::LexicalScope& env) {
    if (!constraint || !constraint->term)
        return std::monostate{};
    const auto term = *constraint->term;
    const auto& node = parsent[term];
    auto value = elaborate_constraint(term, env);
    if (!value)
        return value.error();
    auto matched = matches_constraint({target, node.span}, *value);
    if (!matched)
        return matched.error();
    if (!*matched) {
        if (auto kind = constraint_kind(*value, ctx))
            return Diag{DiagId::invalid_operation, node.span,
                        "binding requires an entity of kind '" + std::string(kind_spelling(*kind)) + "'"};
        if (std::holds_alternative<Patt>(ctx[*value]))
            return Diag{DiagId::invalid_operation, node.span, "binding does not match its pattern"};
        if (std::holds_alternative<Concept>(ctx[*value]) || std::holds_alternative<Form>(ctx[*value]))
            return Diag{DiagId::invalid_operation, node.span, "binding does not satisfy its concept"};
        return Diag{DiagId::invalid_operation, node.span, "binding does not fit its type"};
    }
    return std::monostate{};
}
} // namespace islang
